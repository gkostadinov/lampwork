// SPDX-License-Identifier: Apache-2.0
// Lampwork's board glue for Espressif's ESP-Mosaico (ESP32-S31). init() brings the board's parts up through its BSP
// (esp-mosaico-bsp) and describes them to the runtime (lampwork_esp32_board.h):
// - the CO5300 480 x 480 AMOLED on QSPI at 40 MHz, at its native rotation: the 240 x 240 frame doubled to fill it,
//   sent behind the panel's scan (its TE pin, GPIO 43), its brightness by the panel's own command;
// - the ES8311 codec's speaker, 16-bit stereo at 48 kHz;
// - the CST9220 touch panel and the BMI270 IMU (axis map 8: x to the screen's right, y up it), on the board's I2C;
// - the battery gauge's temperature, for heat easing (read only: nothing is written to the gauge);
// - the vibration motor, for the app (motor(), buzz(): the runtime has no haptics of its own).
//
// The glass has rounded corners, of about CORNER_RADIUS panel pixels (half that in frame pixels at 2x): what is drawn
// there doesn't show. Keep HUD buttons and text out of them.
//
// Memory: the glue's own state is a few dozen bytes of internal RAM. The BSP's drivers take a little internal RAM
// as init() brings them up (the speaker's I2S DMA buffers, about 12 KB, the panel's SPI bus and the I2C devices); the
// frames and the panel's DMA chunks are the runtime's, allocated in lampwork::esp32::start().
#pragma once

#include "esp_err.h"
#include "lampwork_esp32_board.h"

namespace lampwork::esp32::esp_mosaico {

constexpr int CORNER_RADIUS = 80;  // the glass's rounded corners, panel pixels (40 frame pixels at 2x)

struct Options {
    bool speaker = true;   // the ES8311 and its I2S link (false: none, and no internal RAM taken for it)
    bool touch = true;
    bool imu = true;
    bool battery = true;   // the battery's temperature for heat easing (Board::battery_c)
    bool motor = true;     // the vibration motor (motor(), buzz())
    int brightness = 80;   // the panel's, 0..100, set as it comes up
};

// Brings up what options ask for, the speaker first (its I2S DMA buffers come out of internal RAM, which the radios
// take a lot of), then the panel, touch, IMU, battery gauge and motor, and fills *board in (a part that didn't come
// up is left out of it, with a warning in the log). Call it first in app_main, then lampwork::esp32::start_audio(),
// the radios and lampwork::esp32::start(). Returns the panel's error when the panel didn't come up (the rest of
// *board is still filled in: the game then runs without a panel), else ESP_OK. Once, from app_main (again: *board as
// the first call filled it in).
esp_err_t init(Board *board, const Options &options = Options());

// The vibration motor at percent of its strength, 0..100 (0: off; it starts turning at about 28), until changed.
// Any task (an LEDC duty change: about 10 us).
void motor(int percent);
// The motor at percent for ms milliseconds, then off (an esp_timer turns it off). A newer buzz replaces one still
// going. Any task.
void buzz(int percent, int ms);

}  // namespace lampwork::esp32::esp_mosaico
