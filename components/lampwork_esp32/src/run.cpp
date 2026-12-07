// SPDX-License-Identifier: Apache-2.0
// start() and the game task. Each turn the task reads the input, steps the game, draws it (unless it stands still),
// hears and saves what happened, hands the frame to the panel's sender and rests out the rest of its frame time on an
// esp_timer (not the tick: at 100 Hz a tick delay comes in 10 ms steps). Warm or hot, the frame time grows: the
// cores rest between frames and the board settles instead of climbing on to where it would have to stop.
#include <string.h>

#include <algorithm>
#include <new>

#include "esp_heap_caps.h"
#include "esp_log.h"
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
} R;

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

// The chip and the battery, every two seconds, and how far the game eases off for the hotter of them.
void update_heat(Heat &h, int64_t now)
{
    if (now < h.at) {
        return;
    }
    h.at = now + HEAT_LOOK_US;
    if (!R.config.heat && CONFIG_LAMPWORK_ESP32_PROFILE_S == 0) {
        return;  // (neither the easing nor a profile line reads them: no I2C for the battery on the game task)
    }
    h.chip = chip_c();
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
        ESP_LOGI(TAG, "%s (%.0f C): %d frames a second at most", level > h.level ? (level == 2 ? "hot" : "warm") : (level ? "cooler" : "cool again"),
                 double(c), level == 2 ? HOT_FPS : level == 1 ? WARM_FPS : R.config.fps);
        h.level = level;
    }
}

void game_task(void *)
{
    Game &game = *R.game;
    Hud &hud = *R.hud;
    const Config &c = R.config;
    Heat heat;
    int64_t last = esp_timer_get_time(), rested_at = last;
    int still = 0, frames = 0;
    bool map = false;
    esp_err_t save_err = ESP_OK;  // (a failed save said once, until one goes through)
    for (;;) {
        const int64_t now = esp_timer_get_time();
        const float dt = std::min(0.1f, float(now - last) * 1e-6f);
        last = now;
        Input in = input::make(c, game.wants(), map, now);
        if (c.on_input) {
            c.on_input(c.ctx, in);
        }
        game.step(dt, in);
        // Standing still (a card or a map up, nothing behind it moving), the frame drawn last is kept: drawn twice, so
        // both frames hold it, then left as it is, so a board left on a card runs cool.
        still = game.still() ? std::min(still + 1, 3) : 0;
        uint16_t *frame = nullptr;
        if (still <= 2) {
            frame = present::back();
            game.render(frame);
        }
        uint32_t events = game.take_events();
        new (&hud) Hud();
        game.hud(&hud);
        const bool changed = c.on_frame && c.on_frame(c.ctx, game, frame, hud, events);
        map = hud.map;
        audio::play(events, hud);
        audio::set_state(hud);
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
        if (frame || changed) {
            present::show(game.transposed());
        }
        ++frames;
        update_heat(heat, now);
        int cap = std::max(1, c.fps);
        cap = heat.level == 2 ? std::min(cap, HOT_FPS) : heat.level == 1 ? std::min(cap, WARM_FPS) : cap;
        const prof::Turn turn = {now, frames, cap, heat.level, heat.chip, heat.battery};
        if (prof::tick(game, turn)) {
            frames = 0;
        }
        int64_t frame_us = 1000000 / cap;
        if (still > 2) {
            frame_us = std::max(frame_us, int64_t(c.still_rest_ms) * 1000);
        }
        const int64_t end = esp_timer_get_time();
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
    ESP_LOGI(TAG, "starting on %s: the frame %dx%d, %d frames a second at most", board.name ? board.name : "a board", W, H, config.fps);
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
    if (spawn(game_task, "lw_game", uint32_t(std::max(config.stack, 8192)), nullptr, config.priority, config.core, true, &R.task) != pdPASS) {
        return stopped_at("the game task", ESP_ERR_NO_MEM);
    }
    logdefer::defer(R.task);
    selfcheck::after_start();
    return ESP_OK;
}
}  // namespace lampwork::esp32
