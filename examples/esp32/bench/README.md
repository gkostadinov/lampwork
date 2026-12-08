# bench

Lampwork's bench: fixed scenes, run back to back on a chip, each summed up in one JSON line on the console. Numbers
published for Lampwork (a platform table in a README, a release note) come from these lines, as printed.

## What it runs

Each scene is one of the desktop examples with a fixed seed and a scripted input, for a set time of the game's own.
The game is stepped 1/30 s at a time whatever the chip's speed, so every chip draws the same frames. They are the
frames `lampwork-play` draws on the desktop with the options in the last column (`main/scenes.h`).

| Scene | Seed | Input | Seconds | Frames | The same run on the desktop |
|---|---|---|---|---|---|
| hello | 1 | weave: ahead, steering from side to side | 10 | 300 | `lampwork-play hello --seconds 10 --input weave --seed 1` |
| model | 1 | none: its demo turns it | 8 | 240 | `lampwork-play model --seconds 8 --demo --seed 1` |
| drive | 1 | weave | 12 | 360 | `lampwork-play drive --seconds 12 --input weave --seed 1` |

The scenes run on the ESP32 runtime's own game task (`lampwork_esp32`: core 1, priority 3, its stack in PSRAM), as
a game does, with these differences:

- No cap on the frame rate (`Config::fps` 0): each turn follows the last at once. The task still rests 1 ms every
  100 ms, so the lower tasks on its core run.
- No heat easing (`Config::heat` off), so a warm chip isn't slowed to 20 frames a second. The chip's temperature is
  in each line instead.
- No profile line, and no saves.
- The game's input is the scene's script. On a board, the touch panel and the IMU are still read, as in a game, but
  what they read is not used.

Every turn is timed by the runtime (`Config::on_turn`; see the runtime's README, "Timing each turn"). After the last
frame of a scene its line is made, between two turns, and the next scene's example is made. The first scene starts a
second after the runtime does, once the boot's log lines are out. When the last line is printed, the log says
`bench: done`, and on a board the last frame stays on the glass with a message. Reset the chip to run it again.

## On a board, or headless

- **On the board** the target names, by default. The board's glue brings up the panel, the speaker, the touch panel
  and the IMU, as for a game. A turn then includes handing the frame to the panel, and the speaker plays the
  scenes' sounds.

  | Target | Board |
  |---|---|
  | esp32s31 | ESP-Mosaico (`boards/lampwork_board_esp_mosaico`) |
  | esp32s3 | ESP32-S3-BOX-3 (`boards/lampwork_board_esp_box_3`, not built yet: no Xtensa toolchain was at hand) |

- **Headless** (Kconfig `LAMPWORK_BENCH_HEADLESS`, "Lampwork bench" in menuconfig): the runtime runs on a null
  board, with no panel, speaker or input. Frames are drawn, with the HUD over them, but not sent. A turn is then the
  CPU's work alone, which any chip can measure, a chip without a display too. A target with no board here, such as
  the ESP32-P4, is always headless.

## Build

The engine, the runtime and the board's glue come from this repository through `override_path`
(`main/idf_component.yml`). The ESP-Mosaico's glue takes the board's BSP from the BSP's public repository.

```sh
# On the ESP-Mosaico (ESP-IDF 6.2 or later)
idf.py --preview set-target esp32s31
idf.py build

# Headless on the ESP-Mosaico's chip: its settings, with no board brought up
idf.py --preview -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci.headless" set-target esp32s31
idf.py --preview -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.ci.headless" build

# Headless on any other chip, such as the ESP32-P4
idf.py set-target esp32p4
idf.py build

# On the ESP-Mosaico, for the board's own installer (below)
idf.py --preview -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.mosaico_iris" set-target esp32s31
idf.py --preview build
```

The settings come in this order:

1. The board's, when the target has one (its glue's `sdkconfig.defaults`, added by `CMakeLists.txt`).
2. The bench's own (`sdkconfig.defaults`): PSRAM, `malloc()` trying it first, code run from PSRAM (XIP), `-O2` and
   no profile line. On a chip with no board here, these are all the settings there are.
3. The board's partition table (`sdkconfig.defaults.esp32s31`: the ESP-Mosaico's, from its glue).
4. For the board's installer only: `boards/lampwork_mosaico_iris/sdkconfig.defaults` (added by `CMakeLists.txt` just
   before the overlay), then `sdkconfig.mosaico_iris`.

ESP-IDF 6.2 builds the ESP32-P4 for chip revision 3.1 and later, at 400 MHz. For an earlier P4, turn on
`CONFIG_ESP32P4_SELECTS_REV_LESS_V3`; it then runs at 360 MHz.

Built with ESP-IDF 6.2 (the ldgen mapping check on, no warnings in Lampwork's sources):

| Build | Image | Of the ESP-Mosaico's `main_app` (0xdf0000) | Internal RAM (DIRAM) used |
|---|---|---|---|
| esp32s31, on the ESP-Mosaico | 681,328 B | 4.7% | 151,340 B of 503,744 |
| esp32s31, on the ESP-Mosaico, for the board's installer | 1,462,128 B | 10.0% | 199,568 B of 503,744 |
| esp32s31, headless | 449,952 B | 3.1% | 133,251 B of 503,744 |
| esp32p4, headless | 459,872 B | (a 1 MB app partition) | 140,132 B of 655,360 |

In each, the engine's hot code (`LAMPWORK_HOT_IN_IRAM`: `lampwork_common`, `lampwork_3d`, `lampwork_terrain`,
`lampwork_sky`, `lampwork_audio`) is all in IRAM in the map file, about 40 KB of it.

## Run

Write the app to the board and open its console (`idf.py monitor`). On the ESP-Mosaico, the app goes in `main_app`
(0x210000) and nothing else is written.

On the ESP-Mosaico the board's own installer can put the bench there instead, over USB or Wi-Fi. Build it with the
`sdkconfig.mosaico_iris` overlay (above), which turns on `LAMPWORK_EXAMPLE_MOSAICO_IRIS` and brings
`boards/lampwork_mosaico_iris` with ESP-Iris, headless too. Build in the project's own `build` folder, then, from
the board's esp-mosaico-vibe workspace:

```sh
python3 mosaico.py iris app-update --project <path to this folder> --skip-build --timeout 300
python3 mosaico.py iris logs     # the lines, over USB
```

The bench accepts its install once the first scene is drawing (`boards/lampwork_mosaico_iris/README.md`), joins
Vibe Mode's Wi-Fi network if one is set there, and says so in each line (`iris`). With Wi-Fi up, the radio's work
is in the numbers: compare lines with the same `iris`. `python3 mosaico.py iris test enter-recovery` sends the board
back to Vibe Mode.

The bench has not been run on a chip yet.

## Reading a line

A line for each scene, as soon as it ends:

```json
{"bench":"lampwork","format":3,"scene":"drive","target":"esp32s31","board":"ESP-Mosaico","iris":"off",
 "cpu_mhz":320,"idf":"v6.2","app":"v0.1.0","frame":"240x240","seed":1,"input":"weave","demo":false,"seconds":12,
 "frames":360,"drawn":"internal","step_ms":{"p50":...,"p95":...,"max":...},"render_ms":{...},"hud_ms":{...},
 "wait_ms":{...},"send_ms":{...},"turn_ms":{...},"fps":...,"fps_cpu":...,"wall_s":...,"internal_min":...,
 "psram_min":...,"iram":true,"chip_c":...}
```

(Shown on several lines here; the bench prints each on one line, so `grep '^{"bench"'` picks them out of the log.)

| Field | What it is |
|---|---|
| `format` | the line's layout; a new field or a changed meaning raises it (2: `iris` added; 3: `app` added) |
| `scene`, `seed`, `input`, `demo`, `seconds`, `frames` | what ran: the scene, as in the table above, and the frames drawn |
| `target`, `board`, `cpu_mhz`, `idf`, `frame` | where: the chip, the board (`null board` headless), the CPU's clock, ESP-IDF's version and the frame's size |
| `iris` | the board's installer: `off` (not built for it, or ESP-Iris didn't start), `usb`, or `usb+wifi` (on Vibe Mode's Wi-Fi network, the radio running) |
| `drawn` | where the game drew: `internal` (a frame in internal RAM, copied to PSRAM as it is shown) or `psram`. The runtime takes internal RAM only when there is room for it |
| `step_ms` | `Game::step()`: the example's game logic |
| `render_ms` | `Game::render()`: drawing the frame, the engine's work |
| `hud_ms` | the default HUD drawn over the frame |
| `wait_ms` | handing the frame over while the frame before was still going out to the panel (null headless) |
| `send_ms` | a frame's send to the panel, from waiting for its scan to its last chunk out, on the sender's task (null headless) |
| `turn_ms` | the whole turn on the game task: the above, and the input, the sound, the frame's copy to PSRAM, the heat read |
| `fps` | frames over the turns' time: the rate the chip sustained, the panel's wait included |
| `fps_cpu` | frames over the turns' time less the waits: the rate the game task's own work allows. Headless, the same as `fps` |
| `wall_s` | the scene's time on the clock, from its first turn to its last |
| `internal_min`, `psram_min` | the least free internal RAM and PSRAM during the scene, bytes (the example's making included) |
| `iram` | the engine's hot code is in IRAM: `draw_mesh`, `fill_poly` and `in_view` all are |
| `chip_c` | the chip's temperature at the scene's end, read every 2 s (null: no sensor) |

Each timed part is given as `p50` (the typical frame), `p95` (the slow ones: one frame in twenty is slower) and
`max` (the worst frame), in milliseconds.

How to read them:

- **The frame's time is the turn's.** `render_ms` is most of it; `step_ms` and `hud_ms` are small. On the
  ESP-Mosaico a frame takes about 23 ms to go out to its 480 x 480 panel, more than one of its refreshes, so frames
| `app` | the build's version (ESP-IDF's `PROJECT_VER`): by default `git describe` of the repository it was built in, the commit, with `-dirty` when it had uncommitted changes |
  sent behind the panel's scan show at most every other refresh: 30 frames a second. `fps` near 30 there means the
  panel is the limit; `fps_cpu` says how much room the chip has left.
- **`max` is often a scene's first frames**: the example's caches being filled and the code first fetched into the
  instruction cache. Compare p50 and p95 between chips and builds, and look at `max` for hitches.
- **`drawn` changes everything about `render_ms`.** A frame in PSRAM goes through the data cache at every span. Two
  runs with different `drawn` don't compare.
- **`iram` false**: the engine's hot code fell out of IRAM (a mapping dropped, or `LAMPWORK_HOT_IN_IRAM` off).
  The numbers are slower than the engine's and shouldn't be published.
- **`chip_c`**: heat easing is off, so a hot chip runs at full rate here, which a game wouldn't (the runtime eases
  to 20 frames a second from 70 C). Let a warm board cool before a run you compare.
- **Headless and on-board lines don't compare**: headless has no panel's wait, no sender on the other core and no
  speaker.

## Publishing numbers

Quote the lines as the bench printed them, with their `target`, `board`, `iris`, `cpu_mhz`, `idf`, `app` and
`drawn`, from a build of a commit of this repository (an `app` without `-dirty`). Say which lines are headless.
Don't quote `lampwork-play`'s desktop times or a game's profile line as a chip's numbers: they measure other things.
