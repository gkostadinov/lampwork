<!-- SPDX-License-Identifier: Apache-2.0 -->
# Questions and troubleshooting

Short answers, with links to the page that has the long one. Setting the MCP server up has its own troubleshooting in
[mcp.md](mcp.md#troubleshooting).

## The engine

### Why does it draw in software?

The ESP32 chips Lampwork is for have no 3D graphics unit, so the CPU draws every polygon into a frame in memory, and
a runtime sends that frame to the panel. The same C++ draws the same frames on a desktop, which is what lets the
tools build, play and check a game there in seconds, with no board. The cost is the CPU's time: on the ESP-Mosaico
the `drive` example draws a frame in 23.9 ms (p50) of the 33 ms a frame has.
[how-it-works.md](how-it-works.md) follows a frame through.

### What does it draw, and what doesn't it?

Flat-shaded polygons (one colour each, lit by a light model), with land from a height function, a sky with weather,
fog, models built in code from boxes, prisms, lofts and hulls, effects (dust, smoke, spray, tracks, snow), glows and
decals, a lit ball and a four-wheel vehicle. There are no textures, no depth buffer (things are drawn far to near),
no physics beyond the vehicle, and no asset files. The README's
[What it does not do](../README.md#what-it-does-not-do) has the list.

### How big is a frame?

240 x 240 pixels of RGB565 (115,200 bytes), unless a build sets `LAMPWORK_FRAME_W` and `LAMPWORK_FRAME_H` (16 to 1024
each). The ESP-Mosaico's runtime doubles it for the board's 480 x 480 panel. A game uses `lampwork::W` and `H`, never
240: `lampwork check --full` builds every game at 320 x 240 as well to catch it.
[game-contract.md](game-contract.md#the-frame-and-its-budget) has the frame's rules and budget.

### How fast is it?

Measured on one ESP-Mosaico (an ESP32-S31 at 320 MHz, ESP-IDF 6.2, December 2026): the `drive` example played at 29.7
to 29.9 frames a second against a cap of 30, and Ridgeback, a full game built on the engine, at 24 to 30. Sending the
frame to the panel (about 30 ms) is the limit there, not the CPU. `lampwork run` prints a board estimate for each run
on a desktop: a rough guide fitted to a few scenes, about 9 ms off on others, never a measurement.

### Is there sound?

On a board, yes. A game doesn't play samples: it raises events (`EV_PICKUP`, `EV_THUD`, ...) and sets the HUD's
sound fields (the wind, birds, music). The default sound policy turns those into effects for the engine's mixer
(48 kHz, mono, 16-bit, integer maths, no sound files), and the ESP32 runtime plays the mix through the board's
speaker. On a desktop, `lampwork run` reports the events and the sound fields, but nothing is heard: `lampwork play`
has no sound yet. [how-it-works.md](how-it-works.md#sound-input-saves-and-the-log) says more.

### How do saves work?

A game's `save()` writes its progress (a best score, a level) as a small blob, and `load()` reads it back; the game
raises `EV_SAVE` when there is something to keep. On a board the runtime writes it to NVS, in flash, up to the
app's `save_capacity` bytes (8,192 by default), and the app goes on from it at the next start. On a desktop, `lampwork check` tests that a save loads and
saves again the same (`save_roundtrip`), and a scenario can save and load in the middle of a run (`save`,
`roundtrip`).

### Is it deterministic?

Yes, for one build: the same build, seed and input give the same frames, which is what makes a scenario a test.
Random numbers come from `lampwork::Rng`, seeded in `reset()`; `rand()`, `time()` and clocks are not allowed, and
`lampwork check` fails `deterministic` when it finds them. Another compiler, CPU or flag gives frames that are close
but not equal, so a board's frames and a desktop's are compared by eye, not by hash.
[game-contract.md](game-contract.md#determinism) has the rules.

## Boards and chips

### Which chips and boards does it run on?

| Chip | Board | State |
|---|---|---|
| ESP32-S31 | the ESP-Mosaico | built with ESP-IDF 6.2 and run on one board: the measurements on these pages |
| ESP32-P4 | none: headless, on a null board | builds with no warnings; has not run on an ESP32-P4 yet |
| ESP32-S3 | the ESP32-S3-BOX-3 | its glue has never been compiled, so a build may fail in it |

The ESP32-S2 and the C-series have no floating-point unit (and most of them no PSRAM), so they are not supported; the
original ESP32 is untested. A real game wants a chip with an FPU and PSRAM. [board.md](board.md) has each board.

### What runs on a desktop, and what only on a board?

On a desktop: the whole engine, the game, the HUD and the sound's logic, played headless by `lampwork run` and
`lampwork check`, or in a window (with no sound yet) by `lampwork play`. That is where a game is made. On a board:
the ESP32 runtime, which sends frames to the panel, paces the game at 30 frames a second (fewer when the chip is
hot), reads touch and tilt, plays the sound and writes saves to flash. Frame times are only real on a board.

### Does a game made with `lampwork new` run on a board?

`lampwork build --board` makes it an ESP-IDF app. All four templates build that way for the ESP32-P4, and `minimal`
and `roll` for the ESP-Mosaico, with no warnings. No game made by `lampwork new` has run on a board yet: only
Lampwork's own examples (`drive` and the bench) and Ridgeback have, on the ESP-Mosaico.

### Which displays does it drive?

The engine draws into a frame in memory and knows no display; a board's glue tells the ESP32 runtime how to send the
frame to its panel ([boards/README.md](../boards/README.md)). The ESP-Mosaico's glue drives its 480 x 480 AMOLED
over QSPI, with the 240 x 240 frame doubled, and has run on one board. The ESP32-S3-BOX-3's glue, for its 320 x 240
SPI LCD, has never been compiled. Another panel needs a glue of its own, written against that board's BSP.

### Can I use it with Arduino or PlatformIO?

Lampwork builds as an ESP-IDF component and as a plain CMake library, and has been tried with those two builds and
no others. The engine is portable C++17 with standard headers only, so it may build elsewhere, but there is no
Arduino library or PlatformIO manifest, and neither has been tried.

### Why won't `lampwork build --board` flash my board?

It never flashes: putting a build on a board is the owner's step, with that board's own tools. On the ESP-Mosaico,
`idf.py flash` (the command ESP-IDF's build prints) writes over the board's own bootloader and partition table, so
[board.md](board.md) says how to install a game there instead.

## Troubleshooting

### `cmake isn't installed (or not on PATH)`

Install CMake 3.19 or later, a C++17 compiler and Ninja: [getting-started.md](getting-started.md#what-you-need) has
the package names for each system. If a terminal finds `cmake` but an MCP client doesn't, the client was started
without your shell's `PATH`: see [mcp.md](mcp.md#troubleshooting).

### `player: none, as SDL2 wasn't found`

Only `lampwork play` needs SDL2. Install it (`brew install sdl2`, `apt install libsdl2-dev`,
`dnf install SDL2-devel`, `pacman -S sdl2`), then `lampwork build --clean`.

### `linker notes about this machine's set-up, not the game`

`LDFLAGS` names `-L` folders that don't exist, often left by a package manager's set-up. The build counts them apart
from the game's warnings and goes on. Build with `LDFLAGS` and `CPPFLAGS` unset to be rid of them:
`env -u LDFLAGS -u CPPFLAGS lampwork build`.

### `lampwork new` refuses the folder

The project goes in a new or empty folder outside the Lampwork checkout (a game is its own project, with its own
git). Make it next to the checkout, or anywhere else.

### `deterministic` fails

Something in the game changes between two runs of the same input: `rand()`, `time()` or a clock, a member that
`reset()` doesn't set again, or state in a static or global variable. [game-contract.md](game-contract.md#determinism)
lists what to look for.

### `no_play_alloc` fails

The game allocates while it plays: a `std::vector` that grows, a `std::string`, `new`. Size arrays up front, as
members. [agents.md](agents.md#mistakes-that-come-up) has the other mistakes that come up.

### A board build says ESP-IDF isn't set up

`lampwork build --board` builds only when `idf.py` is on `PATH`: run ESP-IDF's `export.sh` in the shell first (6.2 or
later for the ESP-Mosaico). Without it, the app is still made, and the command says how to build it.

### A run's expectations hold, but the game looks wrong

Look at the contact sheet (`runs/<name>/sheet.png`) after every change: expectations test numbers, and only the
sheet shows the scene. Add an expectation for what was wrong, so it stays fixed.
