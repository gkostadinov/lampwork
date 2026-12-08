// SPDX-License-Identifier: Apache-2.0
// start() and the game task. Each turn the task reads the input, steps the game, draws it (unless it stands still),
// hears and saves what happened, draws the HUD over the frame, hands the frame to the panel's sender and rests out
// the rest of its frame time on an esp_timer (not the tick: at 100 Hz a tick delay comes in 10 ms steps). Warm or
// hot, the frame time grows: the cores rest between frames and the board settles instead of climbing on to where it
// would have to stop. With no cap (Config::fps 0: a bench), each turn follows the last at once.
//
// A still frame (Game::still(): a card or a map up, nothing behind it moving) is rendered once more, then kept: a
// copy of it as the game drew it (before the HUD) waits in PSRAM, and while the game stands still the frame is sent
// again only when its HUD changes, drawn over that copy, never over a frame that already has a HUD on it. Unchanged,
// nothing is drawn or sent (the panel keeps showing it), so a board left on a card runs cool.
#include <string.h>

#include <algorithm>
#include <atomic>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "internal.h"
#include "sdkconfig.h"
#include "soc/soc_caps.h"
#if SOC_TEMP_SENSOR_SUPPORTED
#include "driver/temperature_sensor.h"
#endif

namespace lampwork::esp32 {
namespace {
const char *TAG = "lampwork";
constexpr int64_t HEAT_LOOK_US = 2000000;  // the heat read every two seconds
constexpr float EASED_C = 4;               // back a step this far under its mark
constexpr float BATTERY_C = 20;            // a lithium cell wants to stay under about 45 C: its marks sit 20 C under the chip's
#ifdef CONFIG_LAMPWORK_ESP32_HEAT
constexpr float WARM_C = CONFIG_LAMPWORK_ESP32_WARM_C, HOT_C = CONFIG_LAMPWORK_ESP32_HOT_C;
constexpr int WARM_FPS = CONFIG_LAMPWORK_ESP32_WARM_FPS, HOT_FPS = CONFIG_LAMPWORK_ESP32_HOT_FPS;
#else
constexpr float WARM_C = 70, HOT_C = 73;
constexpr int WARM_FPS = 20, HOT_FPS = 15;
#endif
constexpr int64_t MIN_REST_US = 500;      // a shorter rest isn't taken
constexpr int64_t REST_EVERY_US = 100000; // a turn that runs over its time still rests 1 ms this often
constexpr size_t FRAME_BYTES = size_t(W) * H * sizeof(uint16_t);

struct {
    Game *game = nullptr;
    Board board;
    Config config;
    bool started = false;
    TaskHandle_t task = nullptr;
    esp_timer_handle_t timer = nullptr;
    SemaphoreHandle_t woken = nullptr;
#if SOC_TEMP_SENSOR_SUPPORTED
    temperature_sensor_handle_t tsens = nullptr;
#endif
    uint8_t *save = nullptr;  // the game's blob on EV_SAVE (PSRAM)
    Hud *hud = nullptr;       // (PSRAM: it is about 1.6 KB)
    HudPainter painter;       // the default HUD (the game task's: its layout is read there, by the hit tests)
    uint16_t *clean = nullptr;  // a still frame as the game (and on_frame) drew it, under the HUD (PSRAM; null: none)
} R;

std::atomic<uint32_t> shown_count{0};  // frames_shown(): the game task counts, any task reads

// What the default HUD draws from a Hud and a Menu, as one number (FNV-1a): a still frame's HUD is drawn again only
// when it changes. It holds every field the HUD draws, and those it may draw later (the buttons' icons, the cargo,
// the tip, the scan), but not the sound's and the vehicle's (heard or felt, never drawn): a game standing still under
// its menu while its land goes on sounding isn't drawn again for that. Words count up to their end.
struct Look {
    uint64_t h = 14695981039346656037ull;
    void bytes(const void *p, size_t n)
    {
        const uint8_t *b = static_cast<const uint8_t *>(p);
        for (size_t i = 0; i < n; ++i) {
            h = (h ^ b[i]) * 1099511628211ull;
        }
    }
    template <typename T>
    void add(const T &v)
    {
        bytes(&v, sizeof v);
    }
    void text(const char *s, size_t most)
    {
        size_t n = 0;
        while (s && n < most && s[n]) {
            ++n;
        }
        add(n);
        bytes(s, n);
    }
};

uint64_t look_of(const Hud &h, const Menu *m)
{
    Look k;
    k.add(h.score), k.add(h.lifetime), k.add(h.no_score), k.add(h.stage), k.add(h.night), k.add(h.quiet), k.add(h.scan);
    k.add(h.cargo), k.add(h.tip);
    k.add(h.meter), k.add(h.meter_color), k.text(h.meter_name, 64);
    k.add(h.meter2), k.add(h.meter2_color), k.text(h.meter2_name, 64);
    k.text(h.line, sizeof h.line);
    for (const HudButton &b : h.button) {
        k.text(b.label, sizeof b.label), k.add(b.on), k.add(b.icon);
    }
    k.text(h.toast, sizeof h.toast), k.add(h.toast_seq);
    k.add(h.cinematic), k.text(h.title, sizeof h.title), k.text(h.subtitle, sizeof h.subtitle);
    k.add(h.map);
    if (h.map) {
        const int marks = std::clamp(h.map_marks, 0, MAP_MARKS);
        k.add(marks), k.add(h.map_truck_x), k.add(h.map_truck_y), k.add(h.map_truck_yaw);
        for (int i = 0; i < marks; ++i) {
            const MapMark &mark = h.map_mark[i];
            k.add(mark.x), k.add(mark.y), k.add(mark.icon), k.add(mark.tone), k.text(mark.name, sizeof mark.name);
        }
    }
    const bool open = m && m->open;
    k.add(open);
    if (open) {
        const int rows = std::clamp(m->rows, 0, MENU_ROWS);
        k.add(m->seq), k.add(rows), k.add(m->title_icon);
        k.text(m->title, sizeof m->title), k.text(m->body, sizeof m->body), k.text(m->close, sizeof m->close);
        for (int i = 0; i < rows; ++i) {
            k.text(m->row[i], sizeof m->row[i]), k.text(m->note[i], sizeof m->note[i]), k.text(m->sub[i], sizeof m->sub[i]);
            k.add(m->enabled[i]), k.add(m->icon[i]), k.add(m->swatch[i]), k.add(m->pips[i]), k.add(m->plain[i]);
        }
    }
    return k.h;
}

struct Heat {
    int level = 0;  // 0 cool, 1 warm, 2 hot
    float chip = -1000, battery = -1000;  // (-1000: unknown)
    int64_t at = 0;
};

void timer_done(void *)
{
    xSemaphoreGive(R.woken);
}

void rest(int64_t us)
{
    if (esp_timer_start_once(R.timer, uint64_t(us)) == ESP_OK) {
        xSemaphoreTake(R.woken, portMAX_DELAY);
    }
}

float chip_c()
{
#if SOC_TEMP_SENSOR_SUPPORTED
    float c = 0;
    if (R.tsens && temperature_sensor_get_celsius(R.tsens, &c) == ESP_OK) {
        return c;
    }
#endif
    return -1000;
}

// The frame rate's cap at a heat level (0: none): Config::fps, eased when warm or hot.
int cap_at(int level)
{
    const int cap = std::max(0, R.config.fps), eased = level == 2 ? HOT_FPS : level == 1 ? WARM_FPS : 0;
    return eased && (!cap || eased < cap) ? eased : cap;
}

// The chip and the battery, every two seconds, and how far the game eases off for the hotter of them.
void update_heat(Heat &h, int64_t now)
{
    if (now < h.at) {
        return;
    }
    h.at = now + HEAT_LOOK_US;
    const bool eased_or_line = R.config.heat || CONFIG_LAMPWORK_ESP32_PROFILE_S > 0;
    if (!eased_or_line && !R.config.on_turn) {
        return;  // (neither the easing, a profile line nor on_turn reads them: no I2C for the battery on the game task)
    }
    h.chip = chip_c();
    if (!eased_or_line) {
        return;  // (only on_turn's chip_c: the battery isn't read)
    }
    float b = 0;
    if (R.board.battery_c && R.board.battery_c(R.board.ctx, &b)) {
        h.battery = b;
    }
    if (!R.config.heat) {
        return;
    }
    const float c = std::max(h.chip, h.battery > -100 ? h.battery + BATTERY_C : -1000.f);
    if (c < -100) {
        return;
    }
    int level = c >= HOT_C ? 2 : c >= WARM_C ? std::max(h.level, 1) : h.level;
    if (level == 2 && c < HOT_C - EASED_C) {
        level = 1;
    }
    if (level == 1 && c < WARM_C - EASED_C) {
        level = 0;
    }
    if (level != h.level) {
        const char *now_is = level > h.level ? (level == 2 ? "hot" : "warm") : (level ? "cooler" : "cool again");
        if (cap_at(level)) {
            ESP_LOGI(TAG, "%s (%.0f C): %d frames a second at most", now_is, double(c), cap_at(level));
        } else {
            ESP_LOGI(TAG, "%s (%.0f C): no cap on the frame rate", now_is, double(c));
        }
        h.level = level;
    }
}

void game_task(void *)
{
    Game &game = *R.game;
    Hud &hud = *R.hud;
    const Config &c = R.config;
    HudPainter &painter = R.painter;
    // A still frame may need drawing again (its HUD, or the app's): its copy is kept. Without room for one, a still
    // frame is rendered again each turn instead.
    const bool redrawn = c.hud || c.on_frame;
    Heat heat;
    int64_t last = esp_timer_get_time(), rested_at = last;
    int frames = 0, hud_draws = 0;
    int64_t hud_us = 0;
    bool map = false, menu_shown = false;
    bool kept = false;   // the frame the game stands still on is drawn (and in R.clean, when a HUD may be drawn again)
    uint64_t drawn = 0;  // the Look of the HUD drawn last over it
    float hud_dt = 0;    // seconds since the HUD was last drawn (its messages' clock)
    esp_err_t save_err = ESP_OK;  // (a failed save said once, until one goes through)
    for (;;) {
        const int64_t now = esp_timer_get_time();
        const float dt = std::min(0.1f, float(now - last) * 1e-6f);
        last = now;
        input::Targets targets;  // (the HUD as drawn last turn, on this task: its layout is safe to read)
        targets.hud = c.hud ? &painter : nullptr;
        targets.menu = menu_shown;
        Input in = input::make(c, game.wants(), map, targets, now);
        if (c.on_input) {
            c.on_input(c.ctx, in);
        }
        TurnTimes times;
        times.start_us = now;
        int64_t t0 = esp_timer_get_time();
        game.step(dt, in);
        int64_t t1 = esp_timer_get_time();
        times.step_us = uint32_t(t1 - t0);
        const bool still = game.still();
        kept = kept && still;
        const bool fresh = !still || !kept;  // (standing still: rendered once more, for the copy)
        uint16_t *frame = nullptr;
        if (fresh) {
            frame = present::back();
            t0 = esp_timer_get_time();
            game.render(frame);
            t1 = esp_timer_get_time();
            times.render_us = uint32_t(t1 - t0);
        }
        uint32_t events = game.take_events();
        new (&hud) Hud();
        game.hud(&hud);
        const Menu *menu = game.menu();
        if (c.on_events) {
            c.on_events(c.ctx, game, events, hud);
        }
        bool redraw = c.on_frame && c.on_frame(c.ctx, game, frame, hud);
        map = hud.map;
        audio::update(events, hud, menu, dt);
        if ((events & EV_SAVE) && R.save) {
            const int n = game.save(R.save, int(c.save_capacity));
            if (n > 0) {
                const esp_err_t err = save(c.save_key, R.save, std::min(size_t(n), c.save_capacity));
                if (err != ESP_OK && err != save_err) {
                    ESP_LOGW(TAG, "the game's save (%s) not handed to the store: %s", c.save_key, esp_err_to_name(err));
                }
                save_err = err;
            }
        }
        // The frame: rendered now, or a still one drawn again over its copy when its HUD changed (or the app's did);
        // else nothing is sent, and the panel keeps showing the last one.
        if (fresh && still) {
            if (R.clean) {
                memcpy(R.clean, frame, FRAME_BYTES);
            }
            kept = R.clean || !redrawn;
        }
        hud_dt += dt;
        uint64_t look = 0;
        if (c.hud && still) {  // (a message showing at the last draw: it fades, so it is drawn again until gone)
            look = look_of(hud, menu);
            redraw = redraw || look != drawn || painter.toast_shown();
        }
        if (!frame && redraw && R.clean) {
            frame = present::back();
            memcpy(frame, R.clean, FRAME_BYTES);
        }
        if (frame && c.hud) {
            t0 = esp_timer_get_time();
            painter.draw(frame, game.transposed(), hud, menu, hud_dt);
            t1 = esp_timer_get_time();
            times.hud_us = uint32_t(t1 - t0);
            hud_us += t1 - t0;
            ++hud_draws;
            hud_dt = 0, drawn = look;
            menu_shown = menu && menu->open;
        }
        if (frame) {
            const present::Shown shown = present::show(game.transposed());
            times.wait_us = shown.wait_us, times.send_us = shown.send_us, times.sent = true;
            shown_count.fetch_add(1, std::memory_order_relaxed);
        }
        ++frames;
        update_heat(heat, now);
        const int cap = cap_at(heat.level);
        const prof::Turn turn = {now, frames, hud_draws ? uint32_t(hud_us / hud_draws) : 0u, cap, heat.level, heat.chip, heat.battery};
        if (prof::tick(game, turn)) {
            frames = 0, hud_draws = 0, hud_us = 0;
        }
        int64_t frame_us = cap ? 1000000 / cap : 0;
        if (still) {
            frame_us = std::max(frame_us, int64_t(c.still_rest_ms) * 1000);
        }
        int64_t end = esp_timer_get_time();
        if (c.on_turn) {
            times.turn_us = uint32_t(end - now);
            times.chip_c = heat.chip;
            c.on_turn(c.ctx, game, times);
            end = esp_timer_get_time();
        }
        int64_t left = now + frame_us - end;
        if (left < MIN_REST_US && end - rested_at > REST_EVERY_US) {
            left = 1000;  // (now and then a rest all the same: the lower tasks on this core get a turn)
        }
        if (left >= MIN_REST_US) {
            rest(left);
            rested_at = esp_timer_get_time();
        }
    }
}

// A stage of start() failed: said, with what that means (what started before it stays; start() isn't tried again).
esp_err_t stopped_at(const char *stage, esp_err_t err)
{
    ESP_LOGE(TAG, "start() stopped at %s: %s (what started before it stays up; restart the chip to try again)", stage,
             esp_err_to_name(err));
    return err;
}
}  // namespace

BaseType_t spawn(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, int priority, int core, bool psram, TaskHandle_t *out)
{
    const BaseType_t on = core < 0 ? BaseType_t(tskNO_AFFINITY) : BaseType_t(std::min(core, portNUM_PROCESSORS - 1));
#if defined(CONFIG_SPIRAM) && defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM)
    if (psram) {
        if (xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, UBaseType_t(priority), out, on, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) ==
                pdPASS) {
            return pdPASS;
        }
        ESP_LOGW(TAG, "%s: no PSRAM for its %u-byte stack: it takes internal RAM", name, unsigned(stack));
    }
#elif defined(CONFIG_SPIRAM)
    if (psram) {  // (the classic ESP32's default)
        ESP_LOGW(TAG, "%s: its %u-byte stack in internal RAM, not PSRAM: CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM is off", name,
                 unsigned(stack));
    }
#else
    (void)psram;  // (no PSRAM: every stack is internal)
#endif
    // Internal RAM asked for by name: with CONFIG_FREERTOS_PLACE_TASK_STACKS_IN_EXT_RAM a plain create would put the
    // stack in PSRAM, and the store worker writes flash from its stack.
#if configSUPPORT_STATIC_ALLOCATION == 1
    return xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, UBaseType_t(priority), out, on, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    return xTaskCreatePinnedToCore(fn, name, stack, arg, UBaseType_t(priority), out, on);
#endif
}

uint32_t frames_shown()
{
    return shown_count.load(std::memory_order_relaxed);
}

void *psram_alloc(size_t bytes, size_t align)
{
    void *p = heap_caps_aligned_calloc(align, 1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : heap_caps_aligned_calloc(align, 1, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

esp_err_t start(Game &game, const Board &board, const Config &config)
{
    if (R.started) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = selfcheck::frame(board);
    if (err != ESP_OK) {
        return err;
    }
    // The NVS names, before anything starts: a name NVS won't take would otherwise only show as saves that never happen.
    if (config.save_key && !store::name_ok(config.save_key)) {
        ESP_LOGE(TAG, "Config::save_key \"%s\": NVS keys are 1 to 15 characters", config.save_key);
        return ESP_ERR_INVALID_ARG;
    }
    if (!store::started() && !store::name_ok(config.nvs_namespace)) {
        ESP_LOGE(TAG, "Config::nvs_namespace \"%s\": NVS namespaces are 1 to 15 characters",
                 config.nvs_namespace ? config.nvs_namespace : "");
        return ESP_ERR_INVALID_ARG;
    }
    R.started = true;  // (from here a failure is final: what started stays, and start() isn't run twice)
    R.game = &game, R.board = board, R.config = config;
    R.painter.style = config.hud_style;
    if (config.fps > 0) {
        ESP_LOGI(TAG, "starting on %s: the frame %dx%d, %d frames a second at most", board.name ? board.name : "a board", W, H, config.fps);
    } else {
        ESP_LOGI(TAG, "starting on %s: the frame %dx%d, no cap on the frame rate", board.name ? board.name : "a board", W, H);
    }
    lampwork::clock_us = [] {
        return int64_t(esp_timer_get_time());
    };
    selfcheck::stage("start");
#ifdef CONFIG_LAMPWORK_ESP32_LOG_DEFER
    if (logdefer::start() == ESP_OK) {
        logdefer::defer(audio::task());  // (a speaker started first)
    }
    selfcheck::stage("log");
#endif
    // The speaker first, if the app hasn't started it: its DMA buffers and stack need internal RAM.
    if (!audio::started() && board.audio_write) {
        if (start_audio(board, config.volume) == ESP_OK) {
            logdefer::defer(audio::task());
        }
        selfcheck::stage("speaker");
    }
    if (!store::started()) {
        store_start(config.nvs_namespace);  // (NVS unavailable: the game plays on, unsaved; the store logged why)
        selfcheck::stage("store");
    }
    err = present::start(board, config);
    if (err != ESP_OK) {
        return stopped_at("the panel", err);
    }
    selfcheck::stage("panel");
    err = input::start(board);
    if (err != ESP_OK) {
        return stopped_at("the input reader", err);
    }
    selfcheck::stage("input");
#if SOC_TEMP_SENSOR_SUPPORTED
    temperature_sensor_config_t tc = {};
    tc.range_min = 20, tc.range_max = 100;
    tc.clk_src = TEMPERATURE_SENSOR_CLK_SRC_DEFAULT;
    esp_err_t ts = temperature_sensor_install(&tc, &R.tsens);
    if (ts == ESP_OK && (ts = temperature_sensor_enable(R.tsens)) != ESP_OK) {
        temperature_sensor_uninstall(R.tsens);  // (the chip has one sensor: left installed, nothing else could install it)
    }
    if (ts != ESP_OK) {
        R.tsens = nullptr;
        ESP_LOGW(TAG, "the chip's temperature sensor is unavailable (%s; in use already?): no heat easing by it", esp_err_to_name(ts));
    }
#endif
    R.woken = xSemaphoreCreateBinary();
    esp_timer_create_args_t args = {};
    args.callback = timer_done;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name = "lw_game";
    R.hud = static_cast<Hud *>(psram_alloc(sizeof(Hud), alignof(Hud)));
    if (config.save_key && config.save_capacity) {
        R.save = static_cast<uint8_t *>(psram_alloc(config.save_capacity));
    }
    if (!R.woken || esp_timer_create(&args, &R.timer) != ESP_OK || !R.hud || (config.save_key && config.save_capacity && !R.save)) {
        return stopped_at("the game task's own memory", ESP_ERR_NO_MEM);
    }
    new (R.hud) Hud();
    // The frame the game draws into, in internal RAM if there is room: last, once everything else has what it needs.
    if (config.internal_frame) {
        present::claim_internal(config.internal_reserve);
        selfcheck::stage("frame");
    }
    // A still frame's copy, for its HUD drawn again alone: in PSRAM, or without PSRAM in internal RAM if the frame
    // and the reserve are free there as one block; else none (a still frame is rendered again each turn instead).
    if (config.hud || config.on_frame) {
        R.clean = static_cast<uint16_t *>(heap_caps_aligned_calloc(64, 1, FRAME_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!R.clean && heap_caps_get_total_size(MALLOC_CAP_SPIRAM) == 0 &&
                heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) >= FRAME_BYTES + config.internal_reserve) {
            R.clean = static_cast<uint16_t *>(heap_caps_aligned_calloc(64, 1, FRAME_BYTES, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        }
        ESP_LOGI(TAG, "a still frame's HUD drawn %s", R.clean ? esp_ptr_external_ram(R.clean) ? "over its copy in PSRAM" :
                 "over its copy in internal RAM" : "with the frame rendered again (no room for its copy)");
    }
    if (spawn(game_task, "lw_game", uint32_t(std::max(config.stack, 8192)), nullptr, config.priority, config.core, true, &R.task) != pdPASS) {
        return stopped_at("the game task", ESP_ERR_NO_MEM);
    }
    logdefer::defer(R.task);
    selfcheck::after_start();
    return ESP_OK;
}
}  // namespace lampwork::esp32
