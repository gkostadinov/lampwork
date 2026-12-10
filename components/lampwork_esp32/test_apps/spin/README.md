# Spin: the lampwork_esp32 build check

The smallest app on the runtime: a sky over hills and a box turning in front of it, with a score, a save and the
runtime's default HUD: a Save and a Menu button, and a menu (the box waits behind it, so the frame stands still)
whose rows make the box turn faster or slower or count from 0, each saying so in a message. It runs on a null board
(no panel, speaker or IMU), so frames are drawn but not sent, with a scripted finger instead of a touch panel.

The finger taps the Menu button, the menu's Faster row twice and its close button, every twelve seconds. It finds
them where the default HUD draws them: before `start()`, a `HudPainter` of the app's own, with the runtime's style,
draws Spin's HUD and its menu into a scratch frame and its hit tests say where they are. So on any chip the
runtime's hit tests, its menu and a still frame's HUD drawn again over its copy all run; the log shows each press
(`spin: pressed: button 1`, `menu row 0`, `menu row -2`) and the HUD's draw time in the profile line.

It sets the app hooks (`on_input`, `on_events`, `on_frame`), calls `start_audio()`, the store (`store_start`,
`load`, `save`) and the sound policy (`sound()`) directly, and calls the rest of the API once after `start()`
(`set_volume`, `set_sound_mode`, `brightness`, `level_tilt`, `profile_line`), all harmless on a null board. So every
function is compiled and linked. The row hooks (`row_shade`, `row_hook`), `button_at` and `swap565` are an app's
own HUD's and aren't exercised here. The turn's timing hook (`on_turn`) and a run with no cap on the frame rate
(`Config::fps` 0) are the bench's (`examples/esp32/bench`), which builds the same way. Anyone changing the runtime
can build it for a chip without a board package, and CI does, for the ESP32-P4 in both its configurations
(`.github/workflows/ci.yml`).

The game itself is in `main/spin_game.h`; `main/main.cpp` is the app around it. The board glues' on-board checks
(`boards/*/test_apps`, such as the ESP-Mosaico's `smoke`) run the same game on their boards.

The engine and the runtime come from this repository through `override_path` in `main/idf_component.yml`, so the
build downloads nothing. An app of your own lists their registry versions instead, once the registry has v0.1.0 (see
the runtime's README).

```sh
idf.py --preview set-target esp32s31   # or: idf.py set-target esp32p4
idf.py build
idf.py size-components
```

`sdkconfig.defaults` turns on PSRAM (the frames, the game's stack and the deferred log live there), the FreeRTOS
run-time stats that the profile line reads, and speed over size.

`sdkconfig.ci.minimal` builds the other side of every option the runtime branches on: no PSRAM, no run-time stats,
no heat easing, no deferred log, no internal frame and no profile line.

```sh
idf.py --preview -B build_minimal -D SDKCONFIG=build_minimal/sdkconfig \
    -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci.minimal" set-target esp32s31 build
```

(Or `set-target esp32p4`, without `--preview`. Without a target, ESP-IDF takes the classic ESP32, which this hasn't
been compiled for.)

Built for ESP32-S31 and ESP32-P4. Xtensa chips (ESP32, ESP32-S3) are not compiled yet.

It should run as it is on any chip with PSRAM. It has been built (ESP32-S31, ESP32-P4), not run. The log shows
where the frame is drawn, the self-check, the finger's presses, and a profile line every ten seconds.
