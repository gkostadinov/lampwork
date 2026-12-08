// SPDX-License-Identifier: Apache-2.0
// The runtime's pieces, as they see each other (lampwork_esp32.h is what an app sees). Each piece keeps its own state
// in a small struct of handles and counters in internal RAM; what is large (frames, rings, buffers) is allocated, in
// PSRAM where there is any.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lampwork.h"
#include "lampwork_esp32.h"
#include "lampwork_hud.h"

namespace lampwork::esp32 {

// A task on core (-1: either; clamped to the cores there are), its stack in PSRAM when psram is set and the build
// allows it (else, or if that fails, in internal RAM, with a warning when there is PSRAM). Without psram the stack
// is always in internal RAM, whatever CONFIG_FREERTOS_PLACE_TASK_STACKS_IN_EXT_RAM says: flash may be written from
// it. pdPASS when it runs.
BaseType_t spawn(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, int priority, int core, bool psram,
                 TaskHandle_t *out = nullptr);
// Memory that works with or without PSRAM: PSRAM when there is any, else internal.
void *psram_alloc(size_t bytes, size_t align = 4);

namespace present {
// Where the frame goes on the board's panel: enlarged by scale (2 falls back to 1 where it doesn't fit), centred at
// x0, y0 (panel pixels, even). ESP_ERR_INVALID_SIZE: it doesn't fit at 1. No panel: ESP_OK, the frame at 0, 0.
struct Layout {
    int scale = 1, x0 = 0, y0 = 0;
};
esp_err_t place(const Board &board, Layout *out);
struct Stats {
    uint32_t frames;                       // sent since the last take
    uint32_t send_avg_us, send_worst_us;   // a frame out to the panel (following the scan included)
    uint32_t wait_avg_us;                  // the game task held up in present() by the frame before
    uint32_t refresh_us;                   // the panel's refresh period by its TE pin (0: none seen)
};
// The frames, the DMA chunks and the sender (no panel: the frames only). Not the internal frame: claim_internal().
esp_err_t start(const Board &board, const Config &config);
// The frame the game draws into in internal RAM, if the frame plus reserve is free there as one block (last).
void claim_internal(size_t reserve);
bool drawn_internal();
uint16_t *back();                 // the frame to draw into (game task)
// What handing a frame over took (microseconds): the wait for the frame before to go out, and that frame's send.
struct Shown {
    uint32_t wait_us = 0, send_us = 0;  // (send_us 0: none sent before, given up, or no panel)
};
Shown show(bool transposed);      // hands it to the sender (game task)
// The frame shown last, as the game drew it, copied into out (W x H, row by row), retried while the game moves on to
// the next (any task: copy_shown_frame()). None with no panel and the game drawing into the internal frame (render).
esp_err_t copy_shown(uint16_t *out);
void take_stats(Stats *out);
void brightness(int percent);
// Where the frame sits on the panel (panel pixels) and how much it is enlarged: for the touch's frame pixels.
int x0();
int y0();
int scale();
}  // namespace present

namespace audio {
bool started();
TaskHandle_t task();  // the speaker worker (null: none)
// A turn's sound (game task): the step's events, the game's HUD and its menu through the SoundPolicy (cued effects
// and calls, the state of what sounds on), waking the worker when something is to be heard; dt: seconds since the
// last call. Nothing without a speaker.
void update(uint32_t events, const Hud &hud, const Menu *menu, float dt);
uint32_t take_worst_us();  // the longest block (the policy's apply() and the mix) since the last take
}  // namespace audio

namespace input {
// The reader task, if the board has touch or an IMU; frame placement from present (after present::start).
esp_err_t start(const Board &board);
// What a finger presses, as the default HUD was last drawn (on the game task, which draws it: the hit tests read
// its layout there, between draws): its buttons (unless Config::button_at says where the app's are) and, while it
// shows a menu, the menu's rows and its close button, which then take every finger.
struct Targets {
    const HudPainter *hud = nullptr;  // (null: the default HUD is off)
    bool menu = false;                // a menu shown at its last draw
};
// The game's input for this step (game task). map: the game's full-screen map is up (every finger drags it).
Input make(const Config &config, uint32_t wants, bool map, const Targets &targets, int64_t now);
uint32_t take_skipped();  // touch reports that came late since the last take
}  // namespace input

namespace store {
bool started();
bool name_ok(const char *name);  // an NVS key or namespace: 1 to 15 characters
}  // namespace store

namespace logdefer {
// From now on the named tasks' log lines wait in a PSRAM ring for a low-priority task to print them.
esp_err_t start();
void defer(TaskHandle_t task);  // (up to four)
}  // namespace logdefer

namespace prof {
// The runtime's own numbers for the line (game task).
struct Turn {
    int64_t now;
    int frames;        // since the last line
    uint32_t hud_us;   // the default HUD's draw, on average since the last line (0: none drawn)
    int fps_cap;       // the cap now (eased when hot; 0: none)
    int heat;          // 0 cool, 1 warm, 2 hot
    float chip_c;      // (-1000: no sensor)
    float battery_c;   // (-1000: none)
};
// Makes the line every Kconfig period and logs it; true when it did (frames then start over).
bool tick(Game &game, const Turn &turn);
}  // namespace prof

namespace selfcheck {
void stage(const char *what);  // free internal RAM after a stage of start()
esp_err_t frame(const Board &board);  // the frame against the panel: before anything is allocated
void after_start();  // what start() set up: where the frame is drawn, the engine's hot code in IRAM
}  // namespace selfcheck

}  // namespace lampwork::esp32
