// SPDX-License-Identifier: Apache-2.0
// A Lampwork app on the ESP-Mosaico, installed by the board's own installer: ESP-Iris (esp_iris, from the board's
// utilities repository) over USB or Wi-Fi, as Vibe Mode installs any app (mosaico.py iris app-update). Optional: an
// app without this component builds and runs as before, but then goes onto the board only by flashing it.
//
// It keeps the board's contract for an app (Recovery ABI 2, layout mosaico-retained-test-2m-v2):
// - start(): ESP-Iris's boot probe, then ESP-Iris over USB (and over Wi-Fi once the board is on a network), with
//   what the installer asks of a running app: the hashes of the bootloader and the partition table, the last system
//   update's result, the call that sends the board back to Vibe Mode, and the screen its screenshots and mirror
//   read (the frame shown last: lampwork::esp32::copy_shown_frame());
// - confirm(): the install accepted once the game is drawing and settled (else the board rolls it back);
// - join_wifi(): the network Vibe Mode's settings name (Settings > Shared information);
// - leave(): back to Vibe Mode, as the board's own apps go.
// A crash loop sends the board back to Vibe Mode too (ESP-Iris's: three crashes in a row, each within 30 s of start).
//
// The settings it needs are in this component's sdkconfig.defaults; its CMakeLists.txt stops the build when one of
// the contract's is off. The app's partition table must be the board's (boards/lampwork_board_esp_mosaico).
//
// Flash: the board's records are NVS writes and the install's acceptance an otadata write, each made on a task with
// an internal stack (app_main's, this component's worker or ESP-Iris's service task), never on the game task (its
// stack is in PSRAM). NVS is never erased: a damaged or newer NVS is reported, and ESP-Iris stays up so that a fixed
// build can be installed.
//
// Memory: ESP-Iris's tasks (stacks of 3.3 KB, 2 KB for USB and 4 KB for its service worker, by this component's
// settings) and its USB endpoint buffers take internal RAM; its wire, log and service buffers are in PSRAM. Wi-Fi
// takes more once joined. This component's worker has a 4 KB internal stack; its own state is a few dozen bytes.
#pragma once

#include "esp_err.h"

namespace lampwork::esp32::mosaico_iris {

// When confirm() accepts the install (the README's "When the install is accepted").
struct Options {
    int settle_ms = 1500;    // join_wifi()'s network up this long (none joined: the game drawing this long)
    int at_most_ms = 21500;  // from confirm(): accepted then even if the network never came up (the game drawing)
};

// The boot probe (a crash loop goes back to Vibe Mode from here), NVS (the app's and the board's sysmeta partition,
// never erased: a damaged one is logged, and the rest goes on), the installer's records, calls and screen, then
// ESP-Iris itself. First in app_main, before the board's glue: a build that fails later in its start-up stays
// reachable to the installer. It may wait up to 1.5 s for a console host on USB (ESP-Iris's
// USB_CONSOLE_HOST_WAIT_MS; not an error).
// ESP_OK: ESP-Iris is up. Else ESP-Iris's error (the game can still run; the board then goes back to Vibe
// Mode by its AI button held at power-on); called again: ESP_ERR_INVALID_STATE. Once, from app_main.
esp_err_t start();

// Joins the Wi-Fi network named in Vibe Mode's shared settings (wifi_ssid, wifi_password: read, never written or
// logged), power save off (the ESP32-S31 drops connections with it on), and joins again 2 s after each drop. ESP-Iris
// then listens on it too. Wi-Fi's driver logs its warnings and errors only (the "wifi" tag at ESP_LOG_WARN; an app
// may set it again after this call). clock: the clock set from pool.ntp.org (SNTP) once on the network, and kept.
// After lampwork::esp32::start_audio() (Wi-Fi takes a lot of internal RAM) and before lampwork::esp32::start().
// ESP_ERR_NOT_FOUND: no network named there, or one Wi-Fi couldn't take (ESP-Iris then over USB only); else Wi-Fi's
// own error. Its timer and event handlers stay for good. Once, from app_main.
esp_err_t join_wifi(bool clock = false);
// Whether join_wifi()'s network is up (an address on it). Any task.
bool wifi_up();

// Starts the worker (lw_iris: a 4 KB internal stack) that accepts the install once the game has drawn (a frame
// handed to the panel: lampwork::esp32::frames_shown()) and then: join_wifi()'s network has been up for settle_ms, or
// at_most_ms has gone by since this call; with no network joined, once the game has drawn for settle_ms. At once
// when the app leaves for Vibe Mode (leave(), or the installer's call). Then it waits for leave(). The installer
// waits up to 45 s for the acceptance (ESP-Iris's health timeout); an install left unaccepted is rolled back when the
// board next restarts. After lampwork::esp32::start(). ESP_ERR_INVALID_STATE: start() hasn't succeeded, or called
// again; ESP_ERR_NO_MEM: no room for the worker. Once.
esp_err_t confirm(const Options &options = Options());
// Whether this boot has accepted the install. Any task.
bool confirmed();

// Back to Vibe Mode: hands the leaving to the worker and returns. The worker waits for the saves asked for before
// (lampwork::esp32::save()), accepts the install if the game has drawn, checks Vibe Mode's image, records the boot
// intent and has ESP-Iris restart the board in 0.5 s. If that fails, the game goes on (logged), and leave() may be
// called again. ESP_ERR_INVALID_STATE: no worker (confirm() not called or failed). Any task.
esp_err_t leave();

}  // namespace lampwork::esp32::mosaico_iris
