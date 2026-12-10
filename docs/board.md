<!-- SPDX-License-Identifier: Apache-2.0 -->
# A game on a board

`lampwork build --board` makes a game made with `lampwork new` into an ESP-IDF app for a chip, and builds it with
ESP-IDF when ESP-IDF is set up in the shell. It never flashes a board: it says how to put the build on one, and that
is left to you.

```sh
lampwork build --board                     # the ESP-Mosaico (esp32s31): build/board/esp32s31
lampwork build --board --installer         # the same, for the board's own installer: build/board/esp32s31-installer
lampwork build --board --target esp32p4    # an ESP32-P4 with no board, headless: build/board/esp32p4
lampwork build --board --target esp32s3    # the ESP32-S3-BOX-3: build/board/esp32s3
lampwork build --board --clean             # the app and its ESP-IDF build made afresh
```

`--json` prints the result as one JSON document, and the MCP tool `lampwork_build` takes the same options (`board`,
`target`, `installer`, `clean`).

| `--target` | Board | ESP-IDF | State |
|---|---|---|---|
| `esp32s31` (the default) | the ESP-Mosaico (`boards/lampwork_board_esp_mosaico`) | 6.2 or later; a preview target there | Lampwork's `drive` example and the bench have run on one. The `minimal` and `roll` templates build this way with no warnings (`drive` and `explore` have been built for the ESP32-P4 only); no game built this way has run on a board yet |
| `esp32p4` | none: headless, on a null board | 5.4 or later (built with 6.2) | all four templates build with no warnings; nothing has run on an ESP32-P4 yet |
| `esp32s3` | the ESP32-S3-BOX-3 (`boards/lampwork_board_esp_box_3`) | 5.4 or later | its glue has never been compiled, so the build may fail in it |

Other chips get no board build: the ESP32-S2 and the C-series have no floating-point unit (and most of them no
PSRAM), and the original ESP32 is untested.

## What it does

1. It makes the app in `build/board/<target>/` (`<target>-installer/` with `--installer`) from the game's
   `lampwork.json` and the Lampwork checkout it names. It is made afresh on each run, and a file is written only
   when it changes, so a rebuild stays short. Change the game, not the app: the next run writes over it.
2. When ESP-IDF is set up in the shell (`idf.py` on `PATH` and `IDF_PATH` set, as `. <esp-idf>/export.sh` leaves
   them), it runs, in the app's folder:

   ```sh
   idf.py --preview set-target esp32s31   # (--preview for the esp32s31 only)
   idf.py --preview build
   ```

   `set-target` runs on the first build, with `--clean`, and when the app's settings change (its `CMakeLists.txt`,
   `sdkconfig.defaults` or `main/idf_component.yml`, the board's settings in the checkout, or the ESP-IDF in use);
   it starts ESP-IDF's settings afresh, so the app's `sdkconfig` is deleted first. Otherwise only `build` runs.
   These two are all it runs of `idf.py`: never `flash`, `app-flash`, `monitor` or `erase-flash`.
3. It reports the errors and warnings in the game's and Lampwork's sources (with the first error's hint, as the
   desktop build does) and counts the rest, ESP-IDF's own. Then the image, its size and its share of the app's
   partition, and whether the engine's hot code is in IRAM: the objects `components/lampwork/iram.lf.in` names
   (`lampwork_common`, `lampwork_3d`, `lampwork_terrain`, `lampwork_sky`, `lampwork_audio`), read from the
   linker's map, each with its code in `.iram0.text` and none in flash. An object a game doesn't link is listed as
   not linked (the `minimal` template uses nothing of `lampwork_terrain`). The build's whole log is the app's
   `lampwork-build.log`.

Without ESP-IDF in the shell, it makes the app and prints the commands to build it. A first build compiles all of
ESP-IDF's parts: the `minimal` and `roll` templates' first builds took 66 to 98 s for the ESP-Mosaico and 22 to 33 s
for the ESP32-P4 on the machine they were measured on, with nothing to fetch, and a rebuild with nothing changed
0.7 s.

The first build for the ESP-Mosaico needs the network. ESP-IDF's component manager fetches the board's BSP and, with
`--installer`, ESP-Iris from their GitHub repositories, and the components they name from ESP-IDF's component
registry (the panel's, touch's and sound's drivers, LVGL and, for ESP-Iris, TinyUSB) into the app's
`managed_components/`. The headless `esp32p4` build fetches nothing. To build against copies of the BSP and ESP-Iris
you already have, make a copy of the Lampwork checkout, name them there by `override_path` in place of `git`, `path`
and `version` in its two board manifests, and set the game's `lampwork_dir` (in `lampwork.json`) to that copy:

```yaml
# boards/lampwork_board_esp_mosaico/idf_component.yml
  esp-mosaico-bsp:
    override_path: "/path/to/esp-mosaico-bsp/components/esp-mosaico-bsp"
# boards/lampwork_mosaico_iris/idf_component.yml
  esp_iris:
    override_path: "/path/to/esp-mosaico-utils/ESP-Iris/components/esp_iris"
```

The registry's components are still fetched, unless the component manager has them in its cache.

## The app, file by file

The app is `examples/esp32/games` with the game in place of the examples. These are the steps to make one by hand,
which is what the command does. Its paths are relative, from the app to the checkout and to the game's sources, so
it names no folder of the machine; ESP-IDF's `build/`, `managed_components/`, `dependencies.lock` and `sdkconfig`
are made in it, all inside the project's `build/` and out of git.

- `CMakeLists.txt`: the ESP-IDF project, named by the game's id. Its settings, in this order: the board's (its glue's
  `sdkconfig.defaults`), then, with `--installer`, the installer's (`boards/lampwork_mosaico_iris/sdkconfig.defaults`),
  then the app's own. It stops with a message when the build's target is another chip.
- `sdkconfig.defaults`: the app's own settings.
  - `esp32s31`: the board's partition table, its glue's `partitions.csv`. The app goes in `main_app` (0xdf0000
    bytes at 0x210000) and keeps its saves in the board's `nvs`; the other partitions are the board's own firmware's.
    With `--installer`, the app's name on USB too: `CONFIG_ESP_IRIS_USB_PRODUCT="ESP-Iris Mosaico <id>"`.
  - `esp32p4`: with no board, the settings the bench has headless: PSRAM, `malloc()` trying it first, the app's code
    run from it (XIP), `-O2`, and FreeRTOS's run-time stats for the runtime's profile line.
  - `esp32s3`: ESP-IDF's larger single-app partition table (one app partition of 1.5 MB).
- `main/CMakeLists.txt`: the game's sources (`lampwork.json`'s `sources`) and `main.cpp`, with
  `-Wall -Wextra -Werror` as on the desktop, and the checkout's `tools/runner` for `lampwork_game.h`, which the
  game's `LAMPWORK_GAME(...)` line comes from.
- `main/idf_component.yml`: the engine (`components/lampwork`), the ESP32 runtime (`components/lampwork_esp32`), the
  board's glue and, with `--installer`, `boards/lampwork_mosaico_iris`, each from the checkout through
  `override_path`, as Lampwork's examples take them. The ESP-Mosaico's glue brings the board's BSP from its public
  repository, at the commit it pins, and the installer's component brings ESP-Iris from the board's utilities
  repository: ESP-IDF's component manager fetches them on the first build, so that build needs the network.
- `main/main.cpp`: brings the board up through its glue, keeps the HUD off the ESP-Mosaico's rounded corners, starts
  the speaker, makes the game (`lampwork_new_game()`, from its `LAMPWORK_GAME` line) and starts the runtime at volume
  30. A run goes on from its save when there is one, else starts afresh with seed 1. Saves go to NVS, in the namespace
  `lw_<id>` under the key `save`, up to 8192 bytes; an id over 12 characters doesn't fit NVS's 15, so its namespace
  is `lw_`, the id's first 7 characters, `_` and 4 hex digits of the id's SHA-256. With `--installer`, ESP-Iris starts
  before all else, joins Vibe Mode's Wi-Fi after the speaker, and accepts the install once the game is drawing and
  settled (else the board rolls it back). Headless (`esp32p4`), the board is a null board: frames are drawn, with the
  HUD, but not sent, and the game plays its title demo; the log's profile line, every 10 s, says how fast.
- `README.md`: how to build it by hand and put it on the board.

For an ESP-IDF project of your own rather than one made by `lampwork new`, `examples/esp32/games/README.md` ("Your
own game") starts from that project instead, and `boards/README.md` says what each board's glue brings up.

## Putting it on the board

On the ESP-Mosaico, install it with the board's own installer: build it with `--installer`, then, from the board's
workspace, [esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe), with the board on USB (or paired and
on the same network):

```sh
python3 mosaico.py iris app-update --project <the app's folder> --skip-build --timeout 300
python3 mosaico.py iris logs   # its log, over USB or Wi-Fi
```

The command prints the first line with the app's folder filled in. The installer checks the build, writes it into
`main_app` and waits for the game to accept the install; the board's NVS stays, with Vibe Mode's settings and the
game's saves. `examples/esp32/games/README.md` ("Installing it with the board's installer") says more.

A build without `--installer` can go on through the workspace's native flashing, `python3 mosaico.py iris app-flash
--project <the app's folder> --monitor`, which writes only `main_app`. That is untried with an app made this way.

Never run `idf.py flash` on the ESP-Mosaico, the command ESP-IDF's build prints. It writes over the board's own
bootloader (0x2000), partition table (0x8000) and otadata (0x9000), and the board's bootloader is what takes it back
to Vibe Mode when the AI button is held.

On the other boards, ESP-IDF's own flashing is right: `idf.py -p <port> flash monitor` in the app's folder, by hand.

## What has been built

Made from the templates by `lampwork new` and built with ESP-IDF 6.2 by `lampwork build --board`, on 2026-12-08
(`drive` and `explore` on 2026-12-10):

| Template | Target | Image | Share of the app partition | Engine code in IRAM |
|---|---|---|---|---|
| `roll` | `esp32s31` | 590,288 bytes | 4.0% of `main_app` | 40,814 bytes |
| `roll` | `esp32s31 --installer` | 1,371,536 bytes | 9.4% of `main_app` | 40,814 bytes |
| `roll` | `esp32p4` | 365,520 bytes | 34.9% of 1 MB | 41,034 bytes |
| `minimal` | `esp32s31` | 580,864 bytes | 4.0% of `main_app` | 40,922 bytes |
| `minimal` | `esp32s31 --installer` | 1,362,080 bytes | 9.3% of `main_app` | 40,922 bytes |
| `minimal` | `esp32p4` | 356,128 bytes | 34.0% of 1 MB | 41,204 bytes |
| `drive` | `esp32p4` | 446,864 bytes | 42.6% of 1 MB | 44,060 bytes |
| `explore` | `esp32p4` | 394,128 bytes | 37.6% of 1 MB | 40,360 bytes |

Each had no warnings in the game's and Lampwork's sources, and the engine's hot code all in IRAM (`minimal` without
`lampwork_terrain`). The installer builds' partition table is byte for byte the board's. None of these has run on a
board yet.

On the desktop, `lampwork check`'s `board_budget` estimates each frame's time on a board from what it drew, a rough
guide only; `examples/esp32/bench` measures a chip.
