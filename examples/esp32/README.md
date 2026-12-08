# The examples on an ESP32

ESP-IDF projects that run the desktop examples (`../hello`, `../model`, `../drive`) on a chip, from the same
sources, unchanged:

| Project | What it is |
|---|---|
| [`games`](games/README.md) | One of the examples on a board, as a game: steered by the board's tilt or a finger, with its HUD and sounds. Kconfig picks which |
| [`bench`](bench/README.md) | Fixed scenes of the examples, run back to back as fast as the chip goes, each summed up in a JSON line on the console. On a board, or headless on any chip. Lampwork's numbers will come from it (none yet: on its one run its lines didn't reach the host) |
| `components/lampwork_examples` | The desktop examples' sources as an ESP-IDF component, for the two projects (no project of its own) |

Both run on the ESP32 runtime (`components/lampwork_esp32`) and pick the board by the target:

| Target | Board | Glue |
|---|---|---|
| esp32s31 | ESP-Mosaico | `boards/lampwork_board_esp_mosaico`, with its settings and partition table |
| esp32s3 | ESP32-S3-BOX-3 | `boards/lampwork_board_esp_box_3` (not built yet: no Xtensa toolchain was at hand) |

`games` needs a board and stops on any other target with a message naming these. `bench` runs headless there, such
as on the ESP32-P4.

On the ESP-Mosaico, both can also be built for the board's own installer (Vibe Mode's ESP-Iris, `mosaico.py iris
app-update` in the board's workspace, [esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe)) with the
`sdkconfig.mosaico_iris` overlay. It turns on the Kconfig option `LAMPWORK_EXAMPLE_MOSAICO_IRIS` (off by default)
and brings `boards/lampwork_mosaico_iris`, which fetches ESP-Iris from the board's utilities repository. Each
project's README says how, under "Installing it with the board's installer" and "Run", and how to put a build
without it on the board. Never write either to the ESP-Mosaico with `idf.py flash`, the command a build prints: it
writes over the board's own bootloader and partition table.

The engine, the runtime and the glue come from this repository through `override_path` in each project's
`main/idf_component.yml`, so a change to them here is in the next build. The ESP-Mosaico's glue takes the board's
BSP from the BSP's public repository, at the commit it pins: a build fetches it once into the component manager's
cache. To build against a BSP checkout of your own, build a copy of the project whose glue names it with
`override_path` instead of its git source.

Built with ESP-IDF 6.2, from a fresh build directory each, with the ldgen mapping check on (`LDGEN_CHECK_MAPPING=1`):

| Build | Image | Of the ESP-Mosaico's `main_app` (0xdf0000) |
|---|---|---|
| `games`, esp32s31 (drive) | 678,448 B | 4.6% |
| `games`, esp32s31 (drive), for the board's installer | 1,459,952 B | 10.0% |
| `bench`, esp32s31 on the ESP-Mosaico | 683,664 B | 4.7% |
| `bench`, esp32s31 on the ESP-Mosaico, for the board's installer | 1,465,296 B | 10.0% |
| `bench`, esp32s31 headless | 452,304 B | 3.1% |
| `bench`, esp32p4 headless | 462,208 B | (a 1 MB app partition) |

None has warnings in Lampwork's sources, and in each the engine's hot code is in IRAM in the map file.

What has run, on one ESP-Mosaico, each built for the board's installer and installed by it (`games`' and `bench`'s
READMEs say more):

- `games` (drive), twice: 29.5-29.9 frames a second (the cap is 30), accepted, and back to Vibe Mode when asked over
  Wi-Fi. On the second run the installer's screenshots and screen view showed the game.
- `bench`, twice: the first run's lines never reached the host; the second's did, over USB: hello 25.7, model 26.1
  and drive 29.9 frames a second, each held back by sending the frame to the panel (about 30 ms), not by the CPU.

Not run yet: hello and model as games, a build without the installer (`app-flash`), the bench headless, the ESP32-P4,
and the engine changes since the second run (the ball, the land helpers in hello and drive).
