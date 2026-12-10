# games

The desktop examples on a board: `hello`, `model` and `drive`, built from the same sources as on the desktop, run by
the ESP32 runtime (`components/lampwork_esp32`) on the board the target names. The runtime steers the example by the
board's tilt or a finger's drag, draws its HUD over the frame and plays its sounds.

## Why one project

One project runs any of the three: Kconfig picks which ("Lampwork games" in `idf.py menuconfig`; drive unless
changed). The examples need the same board brought up, the same settings and the same runtime; only the game
differs. So there is one project to learn and build, and the examples stay as the desktop has them: each a library
with a factory (`make_hello()`, ...) listed by name in `examples/examples.h`. This project adds nothing to their code.

## Boards

The target picks the board, and with it the board's glue, its settings and its partition table:

| Target | Board | Glue | State |
|---|---|---|---|
| esp32s31 | ESP-Mosaico | `boards/lampwork_board_esp_mosaico` | built with ESP-IDF 6.2; drive run, installed by the board's installer |
| esp32s3 | ESP32-S3-BOX-3 | `boards/lampwork_board_esp_box_3` | not built: no Xtensa toolchain was at hand |

Any other target stops the build with a message naming these. The bench (`../bench`) runs headless on any target.

## Build

```sh
idf.py --preview set-target esp32s31   # the ESP-Mosaico (ESP-IDF 6.2 or later: a preview target there)
idf.py menuconfig                      # optional: "Lampwork games" picks the example, its demo, the volume
idf.py build
```

On the ESP32-S3-BOX-3, `idf.py set-target esp32s3`, then `idf.py build flash monitor`: plain ESP-IDF flashing is
right there. Its glue has never been compiled, so expect to fix the calls marked `unverified` in it.

Built with ESP-IDF 6.2 for the ESP-Mosaico, the image is 678,320 bytes, 4.6% of the board's `main_app` partition
(0xdf0000). It takes 151,200 bytes of the chip's 503,744 of internal RAM (DIRAM) before it starts, about 40 KB of it
the engine's hot code in IRAM.

How it is put together:

- `main/idf_component.yml`: the engine, the runtime and the board's glue from this repository through
  `override_path`, the ESP Component Registry's way for examples. The glue comes by a rule on the target
  (`if: "target == esp32s31"`). The ESP-Mosaico's glue takes the board's BSP from the BSP's public repository, at
  the commit it pins. The project reaches into the repository for more than these, so a copy of it elsewhere needs
  the changes in [Your own game](#your-own-game).
- `../components/lampwork_examples`: the desktop examples' sources (`examples/hello`, `model`, `drive` and
  `examples.cpp`) as an ESP-IDF component, by relative path, unchanged.
- `CMakeLists.txt`: the board's settings first (its glue's `sdkconfig.defaults`), by the same target, then this
  project's `sdkconfig.defaults`.
- `sdkconfig.defaults.esp32s31`: the ESP-Mosaico's partition table (its glue's `partitions.csv`). ESP-IDF adds a
  `sdkconfig.defaults.<target>` by itself.
- `main/main.cpp`: brings the board up through its glue, makes the example and starts the runtime.
- `sdkconfig.mosaico_iris`: the overlay that builds the example for the board's own installer (below).

## On the board

- Tilting the board steers: x left and right, y forward and back. hello flies over its hills, model's cottage turns
  faster or back and the camera rises or falls, drive steers and drives.
- A finger's drag steers too, from where it went down.
- With "The example plays itself" on, the example runs its demo instead: hello's camera flies slowly by itself,
  model's cottage turns, drive's pilot drives a weaving loop.
- drive's engine is heard, with its start and its hard landings.

On the ESP-Mosaico, install it with the board's installer: the `sdkconfig.mosaico_iris` build, below. A build
without it goes on through the native flashing of the board's workspace,
[esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe) (clone it, run
`git submodule update --init submodule/esp-mosaico-utils` there, with Python 3.10 or later, and run `mosaico.py`
from its root). That runs ESP-IDF's `idf.py app-flash` through the workspace's Gateway, which writes only
`main_app` (0x210000). Build in the project's own `build` folder first, then, from the workspace:

```sh
python3 mosaico.py iris app-flash --project <path to this folder> --monitor   # then its console
```

Never run `idf.py flash`, the command the build prints. It also writes the bootloader (0x2000), the partition table
(0x8000) and a blank otadata (0x9000) over the board's own, and the board's bootloader is what takes it back to
Vibe Mode when the AI button is held. A build without ESP-Iris has its console on UART0 (the board's docs advise
against USB Serial/JTAG), and the installer can't reach it: hold the AI button while switching the board on to get
back to Vibe Mode. With the installer build, `python3 mosaico.py iris logs` reads the console over USB.

The log shows the board's parts coming up, the runtime's start-up and self-check, and a profile line every ten
seconds.

Run twice so far, on one ESP-Mosaico: drive, built for the board's installer and installed by it from Vibe Mode. It
ran at 29.5-29.9 frames a second (the cap is 30), the install was accepted, and the installer's call over Wi-Fi took
it back to Vibe Mode. Its profile lines, every 10 s (the first run):

```text
lampwork: 29.6 fps (cap 30), 29.6 sent: send 29.8 ms (worst 33.2), wait 11.4 ms, refresh 16.7 ms; hud 179 us;
mix worst 712 us; internal 207 KB free (least 167), PSRAM 30619 KB (least 30593); chip 34 C, battery 34 C;
touch late 47; cpu idle 61/39%, lw_game 60%, lw_send 21%, lw_audio 9%
```

(One line on the console; cut here.) Worth a look, not changed yet:

- The frame was drawn in PSRAM: internal RAM's largest block was 143,360 bytes, short of the frame and the
  runtime's reserve (147,968). The installer's README ("Threads and memory") says more.
- A frame took 29.6-29.8 ms to send (worst 33.3), not the 23 ms its bytes take on the bus, with the game drawing in
  PSRAM meanwhile.
- 47 to 53 touch reports came late every 10 s (`touch late`).
- Core 1, the game's, was 39-44% idle, the game task taking 56-60% of it.

The second run had the installer's later changes (`boards/lampwork_mosaico_iris`): the chip's USB Serial/JTAG
peripheral off, as Ridgeback has it, a 16 KB log ring and Wi-Fi's info lines off, and the screen.

- The profile lines were as before: 29.7-29.9 frames a second, send 29.6 ms (worst 33), internal 206 KB free (least
  167), chip 35-37 C.
- `python3 mosaico.py iris screenshot` saved the frame (240 x 240, the HUD on it); the first run's had failed. The
  Gateway's screen view (the mirror) followed the game, which held 29.2-29.6 frames a second while it was open, with
  ESP-Iris's task at 9-10% of a core.
- The log ring lost nothing (the first run's had lost its first 10 KB to a 4 KB ring), and Wi-Fi said no info lines.
  After a restart the install's acceptance line arrived, but the lines from about 1.7 s to 7.5 s didn't: the restart
  command's own console over Wi-Fi ended with them waiting, and ESP-Iris throws those away.
- After its install the board came back to the host over Wi-Fi only, not over USB, as on the first run. The bench and
  then Ridgeback, installed next on the same cable, came back over USB, and Ridgeback hadn't that morning: what
  decides it isn't known, and the USB Serial/JTAG change isn't shown to.

Not run yet: hello and model, a build without the installer (`app-flash`), and the engine changes since the second
run (the ball, the land helpers in hello and drive, the HUD's `no_score`).

## Installing it with the board's installer

The ESP-Mosaico installs apps through Vibe Mode's ESP-Iris, over USB or Wi-Fi (`mosaico.py iris app-update` in the
board's workspace, above). Built with `boards/lampwork_mosaico_iris`, the example takes part: it reports what the
installer checks, accepts its install once it is drawing, joins Vibe Mode's Wi-Fi network and goes back to Vibe Mode
when the installer asks. The Kconfig option `LAMPWORK_EXAMPLE_MOSAICO_IRIS` turns it on. It is off by
default, and ESP-Iris is then neither fetched nor built.

Turn it on with the `sdkconfig.mosaico_iris` overlay. `CMakeLists.txt` puts the component's settings (its
`sdkconfig.defaults`: the board's contract, ESP-Iris over USB and Wi-Fi) just before it, and the overlay names the
app on USB. Build in the project's own `build` folder, which is where the installer looks:

```sh
idf.py --preview -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.mosaico_iris" set-target esp32s31
idf.py --preview build
```

`set-target` starts from fresh settings. An existing `sdkconfig` with the option off would keep it off, so don't
skip it. Then, from the board's workspace, with the board on USB (or paired and on the same network):

```sh
python3 mosaico.py iris app-update --project <path to this folder> --skip-build --timeout 300
```

The installer checks the build first: the board's partition table, the contract's settings, the image. Then it
installs the build through Vibe Mode into `main_app`, replacing the app there, and waits for the new build to accept
it. The board's NVS stays, with Vibe Mode's settings and the app's saves. The log says `lw_iris: install accepted
(...)` once the example has drawn for 1.5 s, or once the network has been up for 1.5 s. `python3 mosaico.py iris
test enter-recovery` sends the board back to Vibe Mode, and so does holding the AI button while switching it on.

Built so with ESP-IDF 6.2, the image is 1,459,824 bytes, 10.0% of `main_app`, and takes 199,452 bytes of internal RAM
(DIRAM) before it starts: ESP-Iris, its USB stack (TinyUSB), Wi-Fi and the glue add 781,504 bytes of image and 48,252
bytes of internal RAM. The engine's hot code stays in IRAM. The build passes the installer's own checks of a build (its
artifacts, the contract's settings), and its partition table is byte for byte the board's.

## Your own game

For a game made with `lampwork new`, `lampwork build --board` makes this project with the game in place of the
examples, and builds it ([docs/board.md](../../../docs/board.md)). The steps below are for an ESP-IDF project of your
own.

This project reaches into the repository for the board's settings and partition table (`../../../boards`) and for
the examples (`../components/lampwork_examples`), so a copy of it elsewhere stops at its first configure. For a
project of your own on the ESP-Mosaico:

1. Copy this folder, `examples/esp32/games`, alone.
2. Beside its `CMakeLists.txt`, copy the board's settings, `boards/lampwork_board_esp_mosaico/sdkconfig.defaults`,
   as `sdkconfig.board`, and its partition table, `boards/lampwork_board_esp_mosaico/partitions.csv`. Delete
   `sdkconfig.defaults.esp32s3` and `sdkconfig.mosaico_iris`.
3. Make `CMakeLists.txt` this, with your project's name:

   ```cmake
   cmake_minimum_required(VERSION 3.22)
   set(COMPONENTS main)
   set(SDKCONFIG_DEFAULTS "sdkconfig.board;sdkconfig.defaults")
   include($ENV{IDF_PATH}/tools/cmake/project.cmake)
   project(my_game)
   ```

4. In `sdkconfig.defaults.esp32s31`, name the copy: `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"`.
5. Make `main/idf_component.yml` this:

   ```yaml
   dependencies:
     idf: ">=6.2"
     gkostadinov/lampwork_board_esp_mosaico:   # brings the runtime, the engine and the board's BSP
       git: https://github.com/gkostadinov/lampwork.git
       path: boards/lampwork_board_esp_mosaico
       version: v0.1.0
   ```

   That works once the engine and the runtime are in the ESP Component Registry too (v0.1.0 is tagged here, not
   uploaded yet). Until then, clone this repository and name its folders with `override_path` instead, as this project
   does: `gkostadinov/lampwork` (`components/lampwork`), `gkostadinov/lampwork_esp32` (`components/lampwork_esp32`)
   and `gkostadinov/lampwork_board_esp_mosaico` (`boards/lampwork_board_esp_mosaico`), each with
   `version: "0.1.*"`.
6. Write `main/main.cpp` with your `lampwork::Game`, as `boards/README.md` ("Using a glue") shows, and delete
   `main/Kconfig.projbuild` (the examples' choice).

Then `idf.py --preview set-target esp32s31` and `idf.py build`, as above. For the board's installer too, copy
`boards/lampwork_mosaico_iris/sdkconfig.defaults` as `sdkconfig.iris`, list it after the board's
(`"sdkconfig.board;sdkconfig.iris;sdkconfig.defaults"`), put your app's name in `CONFIG_ESP_IRIS_USB_PRODUCT` after
"ESP-Iris" in `sdkconfig.defaults`, and add the component as its README says (`boards/lampwork_mosaico_iris`).
