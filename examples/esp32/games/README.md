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
| esp32s31 | ESP-Mosaico | `boards/lampwork_board_esp_mosaico` | built with ESP-IDF 6.2; not yet run |
| esp32s3 | ESP32-S3-BOX-3 | `boards/lampwork_board_esp_box_3` | not built: no Xtensa toolchain was at hand |

Any other target stops the build with a message naming these. The bench (`../bench`) runs headless on any target.

## Build

```sh
idf.py --preview set-target esp32s31   # the ESP-Mosaico (ESP-IDF 6.2 or later: a preview target there)
idf.py menuconfig                      # optional: "Lampwork games" picks the example, its demo, the volume
idf.py build
```

Built with ESP-IDF 6.2 for the ESP-Mosaico, the image is 677,072 bytes, 4.6% of the board's `main_app` partition
(0xdf0000). It takes 150,812 bytes of the chip's 503,744 of internal RAM (DIRAM) before it starts, about 40 KB of it
the engine's hot code in IRAM.

How it is put together:

- `main/idf_component.yml`: the engine, the runtime and the board's glue from this repository through
  `override_path`, the ESP Component Registry's way for examples. A copy of this project outside the repository
  drops the `override_path` lines and gets the versions named there instead. The glue comes by a rule on the target
  (`if: "target == esp32s31"`). The ESP-Mosaico's glue takes the board's BSP from the BSP's public repository, at
  the commit it pins.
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

On the ESP-Mosaico the app goes in `main_app` (0x210000) and nothing else is written. The log shows the board's parts
coming up, the runtime's start-up and self-check, and a profile line every ten seconds.

These have not been run on a board yet.

## Installing it with the board's installer

The ESP-Mosaico installs apps through Vibe Mode's ESP-Iris, over USB or Wi-Fi (`mosaico.py iris app-update` in the
board's esp-mosaico-vibe workspace). Built with `boards/lampwork_mosaico_iris`, the example takes part: it reports
what the installer checks, accepts its install once it is drawing, joins Vibe Mode's Wi-Fi network and goes back to
Vibe Mode when the installer asks. The Kconfig option `LAMPWORK_EXAMPLE_MOSAICO_IRIS` turns it on. It is off by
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

Built so with ESP-IDF 6.2, the image is 1,457,600 bytes, 10.0% of `main_app`, and takes 199,056 bytes of internal RAM
(DIRAM) before it starts: ESP-Iris, its USB stack (TinyUSB) and Wi-Fi add 780,528 bytes of image and 48,244 bytes of
internal RAM. The engine's hot code stays in IRAM. The build passes the installer's own checks of a build (its
artifacts, the contract's settings), and its partition table is byte for byte the board's.

## Your own game

Copy this project and the examples component, put your `lampwork::Game` where the example is made in
`main/main.cpp`, and drop the `override_path` lines from `main/idf_component.yml` to take Lampwork from the ESP
Component Registry. The ESP-Mosaico's glue isn't in the registry: take it from this repository by git
(`boards/README.md`).
