// SPDX-License-Identifier: Apache-2.0
// Lampwork's board glue for Espressif's ESP32-S3-BOX-3. init() brings the board's parts up through esp-bsp's BSP
// (espressif/esp-box-3) and describes them to the runtime (lampwork_esp32_board.h):
// - the 320 x 240 SPI LCD (an ST7789 or an ILI9341, told apart by the BSP), the 240 x 240 frame centred on it as it
//   is (40 black columns each side), its backlight's brightness by PWM. The panel has no TE pin: frames go out as the
//   game task's esp_timer pacing hands them over, so a fast turn can show a tear;
// - the ES8311 codec's speaker, 16-bit stereo at 48 kHz;
// - the touch panel;
// - the ICM-42607-P IMU through the icm42670 driver.
//
// Not built yet: this glue was written against the BSP's and the drivers' documented API where no Xtensa toolchain
// was at hand, and has not been compiled or run. Each call not checked against its sources is marked "unverified"
// in the source; check those first when building it.
//
// Memory: the glue's own state is a few dozen bytes of internal RAM. The BSP's drivers take a little internal RAM as
// init() brings them up (the speaker's I2S DMA buffers, the panel's SPI bus, the I2C devices); the frames and the
// panel's DMA chunks (two of 240 x 16 pixels, 7.5 KB each) are the runtime's, allocated in lampwork::esp32::start().
#pragma once

#include "esp_err.h"
#include "lampwork_esp32_board.h"

namespace lampwork::esp32::esp_box_3 {

struct Options {
    bool speaker = true;  // the ES8311 and its I2S link (false: none, and no internal RAM taken for it)
    bool touch = true;
    bool imu = true;
    int brightness = 80;  // the backlight's, 0..100, set as the panel comes up
};

// Brings up what options ask for, the speaker first (its I2S DMA buffers come out of internal RAM, which the radios
// take a lot of), then the panel, touch panel and IMU, and fills *board in (a part that didn't come up is left out of
// it, with a warning in the log). Call it first in app_main, then lampwork::esp32::start_audio(), the radios and
// lampwork::esp32::start(). Returns the panel's error when the panel didn't come up (the rest of *board is still
// filled in: the game then runs without a panel), else ESP_OK. Once, from app_main (again: *board as the first call
// filled it in).
esp_err_t init(Board *board, const Options &options = Options());

}  // namespace lampwork::esp32::esp_box_3
