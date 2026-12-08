# Smoke: the ESP-Mosaico's on-board check

Spin, the runtime's build-check game (`components/lampwork_esp32/test_apps/spin/main/spin_game.h`), on the
ESP-Mosaico through `lampwork_board_esp_mosaico`: the panel, the speaker, touch, the IMU, the battery's heat and the
motor, all from the real glue.

- Tilting the board left or right turns the box faster or back.
- A tap counts, with a pickup's sound and a short buzz of the motor (`Config::on_events`).
- The runtime's default HUD shows the count at the top, a status line, and two buttons along the bottom, clear of
  the glass's rounded corners:
  - Save saves the count, with a message; the next start goes on from it.
  - Menu opens Spin's menu. The box waits behind it, so the frame stands still. Its rows make the box turn faster
    or slower or count from 0, each with a message over the still frame; Close closes it.

The engine, the runtime and the glue come from this repository through `override_path` in `main/idf_component.yml`.
The glue brings the board's BSP from its public repository, at the commit its `idf_component.yml` pins.

```sh
idf.py --preview set-target esp32s31
idf.py build
idf.py size-components
```

The settings are the glue's `sdkconfig.defaults` (listed first in `CMakeLists.txt`), then the app's own: the board's
partition table (the glue's `partitions.csv`). The app goes in `main_app`, 0xdf0000 bytes (about 14 MB) at
0x210000. Built with ESP-IDF 6.2, the image is about 0.57 MB of it.

## On the board

Smoke has not been run on a board yet. It writes only its own partition, so the board's other partitions (its own
firmware's) stay as they were. The board's own tooling installs apps into `main_app` and may expect more of an app
than this table, such as its recovery hooks: check the board's documentation before writing smoke to it.

The log shows the board's parts coming up (`lw_mosaico: up: ...`), the runtime's start-up with free internal RAM
after each stage, where the frame is drawn, the self-check, and a profile line every ten seconds (with the HUD's
draw time). On the glass: a sky over hills, a box turning in front of it at 30 frames a second, the count at the top
and the Save and Menu buttons at the bottom.
