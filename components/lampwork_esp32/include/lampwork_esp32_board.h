// SPDX-License-Identifier: Apache-2.0
// What the Lampwork ESP32 runtime (lampwork_esp32.h) needs of a board: the panel and how the frame goes onto it,
// the speaker, the touch panel, the IMU and a few extras, each as a handle or a callback that a small glue
// component fills in (it brings the parts up through the board's BSP first). Every part is optional: a Board left
// as constructed is a null board (no panel: frames are drawn but not sent; no speaker; no input), which builds and
// runs on any target.
//
// The runtime copies the struct at start(): the handles and ctx must stay valid from then on. Every callback gets
// ctx as its first argument and runs on the runtime's task named beside it, never in an interrupt. The struct
// itself takes no memory beyond its own few hundred bytes.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_lcd_types.h"

namespace lampwork::esp32 {

// Fingers on the glass, in panel pixels (the panel's own orientation: the frame is sent unrotated).
struct Touch {
    int n = 0;                      // fingers down, 0..2
    int16_t x[2] = {}, y[2] = {};
};

// The IMU, in the sensor's own axes (Board::imu_map turns them into the screen's).
struct Motion {
    float accel[3] = {};  // g: a board lying still reads about 1 g pointing up, away from the ground
    float gyro[3] = {};   // degrees a second, right-handed about each axis
};

struct Board {
    const char *name = "null board";  // for the log
    void *ctx = nullptr;              // handed to every callback below

    // ---- The panel (null: none; the runtime then draws frames without sending them) ----------------------------
    // The panel, already initialised and switched on. The runtime owns it from start(): it sends every frame with
    // esp_lcd_panel_draw_bitmap() from its sender task, a chunk of rows at a time, always top to bottom (keep the
    // panel at its native rotation: a mirrored or swapped scan tears).
    esp_lcd_panel_handle_t panel = nullptr;
    // The panel's IO, whose transfer-done callback the runtime takes over (esp_lcd_panel_io_register_event_callbacks)
    // to know when a DMA chunk may be refilled. Null: esp_lcd_panel_draw_bitmap() must have copied the pixels when it
    // returns (true of RGB and MIPI-DSI panels without a DMA2D copy).
    esp_lcd_panel_io_handle_t panel_io = nullptr;
    int width = 0, height = 0;  // the panel's pixels
    // The frame (lampwork::W x lampwork::H) on the panel: 1 as it is, 2 doubled both ways. A frame smaller than the
    // panel is centred, the rest black; one that doesn't fit at 2 is shown at 1, and one that doesn't fit at 1 stops
    // start() (ESP_ERR_INVALID_SIZE).
    int scale = 1;
    bool swap_bytes = true;  // the panel takes RGB565 high byte first (SPI, QSPI and most 8080 panels)
    // Panel rows a DMA transfer carries (a multiple of scale). Two chunks of (scale x lampwork::W) x chunk_rows
    // pixels live in internal DMA memory: 16 rows at 2x on a 480-pixel panel is 15 KB each.
    int chunk_rows = 16;
    // The panel's tearing-effect pin: each frame then starts right behind the panel's scan, so the glass never shows
    // two frames at once. -1: none (frames are sent as they come; the game task's esp_timer pacing alone sets the
    // rate).
    int te_gpio = -1;
    // The backlight or the panel's own brightness, 0..100 (null: none). On the task that calls
    // lampwork::esp32::brightness(), once the frame going out has gone (an AMOLED takes it as a panel command on the
    // panel's own link, which the sender then leaves free).
    void (*set_brightness)(void *ctx, int percent) = nullptr;

    // ---- The speaker (audio_write null: none) -------------------------------------------------------------------
    // 16-bit PCM at 48 kHz in audio_channels channels (interleaved), on the speaker worker task (lampwork_esp32.h).
    // audio_open readies it to play (false: not now; tried again a second later at the soonest, while there is
    // something to hear); audio_write plays frames (samples a channel) and returns once its DMA has taken them, which
    // paces the worker (false: closed, as after a quiet spell); audio_close powers it down after about 0.6 s of quiet.
    // Open and close may be null.
    bool (*audio_open)(void *ctx) = nullptr;
    bool (*audio_write)(void *ctx, const int16_t *pcm, int frames) = nullptr;
    void (*audio_close)(void *ctx) = nullptr;
    int audio_channels = 2;  // 1: mono as mixed; 2: the mono mix on both

    // ---- Input (on the input task, 100 times a second; its stack is in PSRAM: never write flash here) ----------
    // The fingers now, in panel pixels: ESP_OK with *out filled; ESP_ERR_NOT_FINISHED when the controller had no new
    // report (the last fingers are kept, for up to 150 ms: a lift is never invented); any other error: no fingers.
    esp_err_t (*read_touch)(void *ctx, Touch *out) = nullptr;
    // The accelerometer and gyroscope now (ESP_OK), in the sensor's axes.
    esp_err_t (*read_motion)(void *ctx, Motion *out) = nullptr;
    // Which sensor axes point along the screen (Glimdock's encoding, so ESP-Mosaico's stored value can be used as
    // it is): bits 0-1 the sensor axis (0 x, 1 y, 2 z) pointing to the screen's right, bit 2 set when it points left
    // instead; bits 3-4 the sensor axis pointing up the screen (to its top edge), bit 5 set when it points down.
    // The third axis is worked out from these two (a right-handed sensor). 8: x right, y up, z out of the glass.
    uint8_t imu_map = 8;

    // ---- Extras ------------------------------------------------------------------------------------------------
    // The battery's temperature (true: *celsius set; null: none), on the game task every 2 s, for the profile line
    // and the heat easing (not read with both off): with heat easing on, the hotter of the chip and the battery
    // + 20 C counts (a lithium cell wants to stay under about 45 C).
    bool (*battery_c)(void *ctx, float *celsius) = nullptr;
};

}  // namespace lampwork::esp32
