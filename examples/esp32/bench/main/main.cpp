// SPDX-License-Identifier: Apache-2.0
// Lampwork's bench (README.md): fixed scenes (scenes.h) run back to back on the ESP32 runtime's own game task with no
// cap on the frame rate, every turn timed (Config::on_turn), each scene summed up in one JSON line on the console.
//
// On the board the target names (the ESP-Mosaico for esp32s31), the frame goes to its panel and the sound to its
// speaker, as a game runs there. Headless (Kconfig "Lampwork bench"; always, on a target with no board here), the
// board is a null board: no panel, speaker or input, so a turn is the game's step, its render and the HUD: the CPU's
// cost on any chip.
//
// Threads: the scenes are timed and summed up on the game task (on_turn), between turns; app_main says each scene's
// beginning and end and prints its line as they come (a queue), so the console's UART never holds the game task. Once
// all are done, app_main prints the lines again every 30 s: a console that comes later (the board's installer's log
// only reaches the host once its link is up) still gets them whole.
#include <stdarg.h>
#include <stdio.h>

#include <algorithm>

#include "esp_app_desc.h"
#include "esp_clk_tree.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lampwork_3d.h"
#include "lampwork_common.h"
#include "lampwork_esp32.h"
#include "lampwork_terrain.h"
#include "scenes.h"
#include "sdkconfig.h"
#ifdef CONFIG_LAMPWORK_EXAMPLE_MOSAICO_IRIS
#include "lampwork_mosaico_iris.h"
#endif
#if !defined(CONFIG_LAMPWORK_BENCH_HEADLESS) && CONFIG_IDF_TARGET_ESP32S31
#include "lampwork_board_esp_mosaico.h"
#elif !defined(CONFIG_LAMPWORK_BENCH_HEADLESS) && CONFIG_IDF_TARGET_ESP32S3
#include "lampwork_board_esp_box_3.h"
#endif

namespace {
const char *TAG = "bench";
// A second after start() before the first scene: the boot's log lines printed, the panel's first frames out.
constexpr int64_t LEAD_IN_US = 1000000;
constexpr int LINE = 1024;  // a scene's JSON line, at most
constexpr int AGAIN_MS = 30000;  // the lines printed again this often once all are done

// What the game task tells app_main, as it happens: scene i begun, scene i's line made (it ended, or couldn't start),
// or all done.
enum class Said : uint8_t { BEGUN, LINE, DONE };
struct News {
    Said said;
    int8_t scene;
};

// The parts of a turn timed, by the names in the JSON line.
enum Part { STEP, RENDER, HUD, WAIT, SEND, TURN, PARTS };
const char *const PART_NAMES[PARTS] = {"step", "render", "hud", "wait", "send", "turn"};

struct {
    bench::Bench game;
    // Said once, before start().
    const char *board = "";
    const char *iris = "off";  // the board's installer: off, usb, or usb+wifi (on Vibe Mode's network: radios on)
    bool panel = false;  // frames go to a panel (headless: no wait or send to time)
    bool iram = false;   // the engine's hot code in IRAM
    unsigned cpu_mhz = 0;
    int capacity = 0;    // turns a scene's samples hold: its frames
    // The scene under way (the game task's).
    uint32_t *samples[PARTS] = {};  // each part's microseconds, a turn each (PSRAM)
    int n[PARTS] = {};
    int64_t lead_in_at = 0, first_us = 0, last_us = 0;
    int64_t turn_total = 0, wait_total = 0;
    float chip_c = -1000;
    bool internal_frame = false;
    // The lines: written by the game task, then the news queued for app_main to print (the queue hands them over).
    char *lines = nullptr;  // SCENE_COUNT x LINE (PSRAM)
    int frames_done[bench::SCENE_COUNT] = {};
    float wall_done[bench::SCENE_COUNT] = {};
    QueueHandle_t news = nullptr;  // a scene's beginning and its line each, then the end: never full
} B;

// To app_main (game task; never waits: the queue holds all there is to say).
void tell(Said said, int scene)
{
    const News n = {said, int8_t(scene)};
    xQueueSend(B.news, &n, 0);
}

// A JSON line made a piece at a time (cut short at LINE, which no line comes near).
struct Line {
    char *out;
    int len = 0;
    __attribute__((format(printf, 2, 3))) void add(const char *format, ...)
    {
        if (len >= LINE - 1) {
            return;
        }
        va_list args;
        va_start(args, format);
        const int n = vsnprintf(out + len, size_t(LINE - len), format, args);
        va_end(args);
        len = n < 0 ? len : std::min(LINE - 1, len + n);
    }
};

// The line's opening: what was run, and where.
void opening(Line &line, int i)
{
    const bench::Scene &s = bench::SCENES[i];
    line.add("{\"bench\":\"lampwork\",\"format\":3,\"scene\":\"%s\",\"target\":\"%s\",\"board\":\"%s\",\"iris\":\"%s\",\"cpu_mhz\":%u,"
             "\"idf\":\"%s\",\"app\":\"%s\",\"frame\":\"%dx%d\",\"seed\":%u,\"input\":\"%s\",\"demo\":%s,\"seconds\":%d",
             s.example, CONFIG_IDF_TARGET, B.board, B.iris, B.cpu_mhz, esp_get_idf_version(), esp_app_get_description()->version, lampwork::W,
             lampwork::H, unsigned(s.seed), s.input, s.demo ? "true" : "false", s.seconds);
}

// A part's p50, p95 and the worst, in ms (nearest rank), or null when it wasn't timed.
void part(Line &line, Part p)
{
    const int n = B.n[p];
    if (n == 0) {
        line.add(",\"%s_ms\":null", PART_NAMES[p]);
        return;
    }
    uint32_t *v = B.samples[p];
    std::sort(v, v + n);
    const auto rank = [&](int pct) {
        return double(v[std::max(1, (pct * n + 99) / 100) - 1]) / 1000;
    };
    line.add(",\"%s_ms\":{\"p50\":%.3f,\"p95\":%.3f,\"max\":%.3f}", PART_NAMES[p], rank(50), rank(95), double(v[n - 1]) / 1000);
}

// Scene i's line, from its turns, handed to app_main to print.
void sum_up(int i)
{
    Line line{B.lines + i * LINE};
    opening(line, i);
    const int frames = B.n[TURN];
    line.add(",\"frames\":%d,\"drawn\":\"%s\"", frames, B.internal_frame ? "internal" : "psram");
    for (int p = 0; p < PARTS; ++p) {
        part(line, Part(p));
    }
    // What it could sustain: frames over the turns' time (a panel's wait in it), and over the game task's own work.
    const double turns_s = double(B.turn_total) / 1e6, work_s = double(B.turn_total - B.wait_total) / 1e6;
    line.add(",\"fps\":%.1f,\"fps_cpu\":%.1f,\"wall_s\":%.2f", turns_s > 0 ? frames / turns_s : 0.0, work_s > 0 ? frames / work_s : 0.0,
             double(B.last_us - B.first_us) / 1e6);
    line.add(",\"internal_min\":%u", unsigned(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0) {
        line.add(",\"psram_min\":%u", unsigned(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM)));
    } else {
        line.add(",\"psram_min\":null");
    }
    line.add(",\"iram\":%s", B.iram ? "true" : "false");
    if (B.chip_c > -100) {
        line.add(",\"chip_c\":%.1f}", double(B.chip_c));
    } else {
        line.add(",\"chip_c\":null}");
    }
    B.frames_done[i] = frames, B.wall_done[i] = float(double(B.last_us - B.first_us) / 1e6);
    tell(Said::LINE, i);
}

// Scene i, its memory's low-water marks counted from now (the example before's freed first). One that can't start
// says so in its line, and the next is begun.
void begin(int i)
{
    for (; i < bench::SCENE_COUNT; ++i) {
        std::fill(B.n, B.n + PARTS, 0);
        B.first_us = B.last_us = B.turn_total = B.wait_total = 0;
        heap_caps_monitor_local_minimum_free_size_stop();  // (not running yet before the first: ESP_FAIL, harmless)
        B.game.begin(-1);  // (the example before freed, before the marks start)
        heap_caps_monitor_local_minimum_free_size_start();
        if (B.game.begin(i)) {
            tell(Said::BEGUN, i);
            return;
        }
        Line line{B.lines + i * LINE};
        opening(line, i);
        line.add(",\"error\":\"no example %s\"}", bench::SCENES[i].example);
        B.frames_done[i] = -1;
        tell(Said::LINE, i);
    }
    B.game.finish();
    tell(Said::DONE, -1);
}

// Where the game draws: internal RAM or PSRAM (the runtime's choice, at start()).
bool on_frame(void *, lampwork::Game &, uint16_t *frame, const lampwork::Hud &)
{
    if (frame) {
        B.internal_frame = esp_ptr_internal(frame);
    }
    return false;
}

void add(Part p, uint32_t us)
{
    if (B.n[p] < B.capacity) {
        B.samples[p][B.n[p]++] = us;
    }
}

// Each turn's times, once its frame is handed over; a scene's last sums it up and begins the next.
void on_turn(void *, lampwork::Game &, const lampwork::esp32::TurnTimes &t)
{
    bench::Bench &g = B.game;
    if (g.done()) {
        return;
    }
    if (g.scene() < 0) {  // (the lead-in)
        B.lead_in_at = B.lead_in_at ? B.lead_in_at : t.start_us;
        if (t.start_us - B.lead_in_at >= LEAD_IN_US) {
            begin(0);
        }
        return;
    }
    B.first_us = B.first_us ? B.first_us : t.start_us;
    B.last_us = t.start_us + t.turn_us;
    add(STEP, t.step_us), add(RENDER, t.render_us), add(HUD, t.hud_us), add(TURN, t.turn_us);
    if (B.panel) {
        add(WAIT, t.wait_us);
        if (t.send_us && g.frame() > 1) {  // (the first turn's send is the frame before the scene's)
            add(SEND, t.send_us);
        }
    }
    B.turn_total += t.turn_us, B.wait_total += t.wait_us;
    B.chip_c = t.chip_c;
    if (g.scene_done()) {
        sum_up(g.scene());
        begin(g.scene() + 1);
    }
}

// Scene i's line, whole: under stdout's lock, which every printf and log line takes, so another task's line (Wi-Fi's,
// the installer's worker's, the runtime's log printer's) can't land inside it or between it and its newline.
void print_line(int i)
{
    flockfile(stdout);
    fputs(B.lines + i * LINE, stdout);
    fputc('\n', stdout);
    fflush(stdout);
    funlockfile(stdout);
}

// The engine's hot code is in IRAM (LAMPWORK_HOT_IN_IRAM): a function from three of its objects in IRAM.
bool hot_in_iram()
{
    const void *const hot[] = {reinterpret_cast<const void *>(&lampwork::draw_mesh), reinterpret_cast<const void *>(&lampwork::fill_poly),
                               reinterpret_cast<const void *>(&lampwork::in_view)
                              };
    bool all = true;
    for (const void *f : hot) {
        all = all && esp_ptr_in_iram(f);
    }
    ESP_LOGI(TAG, "the engine's hot code (draw_mesh %p, fill_poly %p, in_view %p): %s", hot[0], hot[1], hot[2], all ? "in IRAM" : "not all in IRAM");
    return all;
}
}  // namespace

extern "C" void app_main(void)
{
#ifdef CONFIG_LAMPWORK_EXAMPLE_MOSAICO_IRIS
    // The board's installer before all else: a build that fails further on stays reachable to it.
    namespace iris = lampwork::esp32::mosaico_iris;
    const bool reachable = iris::start() == ESP_OK;
    B.iris = reachable ? "usb" : "off";
#endif
    lampwork::esp32::Board board;  // (left as constructed: the null board, headless)
    lampwork::esp32::Config config;
#if !defined(CONFIG_LAMPWORK_BENCH_HEADLESS) && CONFIG_IDF_TARGET_ESP32S31
    lampwork::esp32::esp_mosaico::init(&board);
    config.hud_style.corner = lampwork::esp32::esp_mosaico::CORNER_RADIUS / 2;
#elif !defined(CONFIG_LAMPWORK_BENCH_HEADLESS) && CONFIG_IDF_TARGET_ESP32S3
    lampwork::esp32::esp_box_3::init(&board);
    config.hud_style.corner = 0;
#endif
    lampwork::esp32::start_audio(board, 30);  // (as a game does, first; a null board has no speaker)
#ifdef CONFIG_LAMPWORK_EXAMPLE_MOSAICO_IRIS
    if (reachable && iris::join_wifi() == ESP_OK) {  // (on Vibe Mode's network: the radio's cost is in the lines)
        B.iris = "usb+wifi";
    }
#endif
    B.board = board.name, B.panel = board.panel != nullptr;
    B.iram = hot_in_iram();
    uint32_t hz = 0;
    esp_clk_tree_src_get_freq_hz(SOC_MOD_CLK_CPU, ESP_CLK_TREE_SRC_FREQ_PRECISION_CACHED, &hz);
    B.cpu_mhz = unsigned((hz + 500000) / 1000000);
    for (const bench::Scene &s : bench::SCENES) {
        B.capacity = std::max(B.capacity, s.frames());
    }
    const uint32_t caps[] = {MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT};
    for (uint32_t c : caps) {
        if (!B.samples[0]) {
            B.samples[0] = static_cast<uint32_t *>(heap_caps_calloc(size_t(B.capacity) * PARTS, sizeof(uint32_t), c));
        }
        if (!B.lines) {
            B.lines = static_cast<char *>(heap_caps_calloc(bench::SCENE_COUNT, LINE, c));
        }
    }
    B.news = xQueueCreate(2 * bench::SCENE_COUNT + 1, sizeof(News));
    if (!B.samples[0] || !B.lines || !B.news) {
        ESP_LOGE(TAG, "no memory for the samples and the lines");
        return;
    }
    for (int p = 1; p < PARTS; ++p) {
        B.samples[p] = B.samples[0] + p * B.capacity;
    }

    // As fast as the turns go, never eased by heat (its temperature goes in each line instead), the HUD as the
    // examples have it, no saves.
    config.fps = 0;
    config.heat = false;
    config.nvs_namespace = "lw_bench";
    config.on_frame = on_frame;
    config.on_turn = on_turn;
    ESP_LOGI(TAG, "%d scenes on %s at %u MHz, back to back with no cap on the frame rate: a JSON line each", bench::SCENE_COUNT, B.board,
             B.cpu_mhz);
    const esp_err_t err = lampwork::esp32::start(B.game, board, config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "the runtime didn't start: %s", esp_err_to_name(err));
        return;
    }
#ifdef CONFIG_LAMPWORK_EXAMPLE_MOSAICO_IRIS
    if (reachable) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(iris::confirm());  // the install accepted once the scenes are drawing and settled
    }
#endif
    // Each scene's beginning and end as the game task tells them (a stall shows as a scene begun that never ends),
    // with its line.
    const int n = bench::SCENE_COUNT;
    for (News news = {Said::BEGUN, 0}; news.said != Said::DONE;) {
        xQueueReceive(B.news, &news, portMAX_DELAY);
        const int i = news.scene;
        if (news.said == Said::BEGUN) {
            ESP_LOGI(TAG, "scene %d of %d (%s, %d s of its time) begins", i + 1, n, bench::SCENES[i].example, bench::SCENES[i].seconds);
        } else if (news.said == Said::LINE && B.frames_done[i] < 0) {
            ESP_LOGW(TAG, "scene %d of %d (%s) can't begin: no such example; its line:", i + 1, n, bench::SCENES[i].example);
            print_line(i);
        } else if (news.said == Said::LINE) {
            ESP_LOGI(TAG, "scene %d of %d (%s) ends: %d frames in %.1f s; its line:", i + 1, n, bench::SCENES[i].example,
                     B.frames_done[i], double(B.wall_done[i]));
            print_line(i);
        }
    }
    ESP_LOGI(TAG, "done: %d scenes; their lines again every %d s", n, AGAIN_MS / 1000);
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(AGAIN_MS));
        ESP_LOGI(TAG, "the %d scenes' lines again:", n);
        for (int i = 0; i < n; ++i) {
            print_line(i);
        }
    }
}
