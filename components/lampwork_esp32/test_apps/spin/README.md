# Spin: the lampwork_esp32 build check

The smallest app on the runtime: a sky over hills and a box turning in front of it, with a score, a Save button
and a save. It runs on a null board (no panel, speaker, touch panel or IMU), so frames are drawn but not sent. It
sets the app hooks (`button_at`, `on_input`, `on_frame`), calls `start_audio()`, the store (`store_start`, `load`,
`save`) and the sound policy (`sound()`) directly, and calls the rest of the API once after `start()` (`set_volume`,
`set_sound_mode`, `brightness`, `level_tilt`, `profile_line`), all harmless on a null board. So every function is compiled and linked. The row hooks (`row_shade`, `row_hook`) and
`swap565` are a panel's and aren't exercised here. CI and anyone changing the runtime can build it for a chip
without a board package.

The game itself is in `main/spin_game.h`; `main/main.cpp` is the app around it. The board glues' on-board checks
(`boards/*/test_apps`, such as the ESP-Mosaico's `smoke`) run the same game on their boards.

The engine and the runtime come from this repository through `override_path` in `main/idf_component.yml`, so the
build downloads nothing. An app of your own lists their registry versions instead (see the runtime's README).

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
idf.py -B build_minimal -D SDKCONFIG=build_minimal/sdkconfig \
    -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci.minimal" build
```

Built for ESP32-S31 and ESP32-P4. Xtensa chips (ESP32, ESP32-S3) are not compiled yet.

On any board with PSRAM it runs as it is. The log shows where the frame is drawn, the self-check, and a profile
line every ten seconds.
