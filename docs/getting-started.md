<!-- SPDX-License-Identifier: Apache-2.0 -->
# Getting started

This page takes you from nothing to a game of your own: made from a template, built, played headless with a contact
sheet to look at, changed, checked, opened in a window, and made into an app for an ESP32 board. It is for a person
at a terminal; with a coding agent, [mcp.md](mcp.md) sets up the same steps as tools, and [agents.md](agents.md) is
the loop an agent follows. The output below is real, cut short where it says so, with the folders shortened to `~`.

## What you need

Python 3.9 or later, CMake 3.19 or later, a C++17 compiler (GCC or Clang) and git. Ninja makes builds faster, and
SDL2 is only for `lampwork play`'s window. ESP-IDF is only for a board build, and you can leave it until the end.

| System | Install |
|---|---|
| Debian, Ubuntu | `sudo apt install git cmake ninja-build g++ python3 libsdl2-dev` |
| Fedora | `sudo dnf install git cmake ninja-build gcc-c++ python3 SDL2-devel` |
| Arch | `sudo pacman -S git cmake ninja gcc python sdl2` |
| macOS | `xcode-select --install` (Apple's compiler, git and Python), then with Homebrew `brew install cmake ninja sdl2` |
| Windows | untested: Python from python.org, CMake, and Visual Studio's C++ tools; use `bin\lampwork.cmd` for `lampwork` |

CI builds and tests Lampwork on Linux with GCC and SDL2, and on macOS with Apple Clang and no SDL2.

## Get Lampwork

```sh
git clone https://github.com/gkostadinov/lampwork
cd lampwork
export PATH="$PWD/bin:$PATH"          # lampwork is bin/lampwork; add this line to your shell's start-up file to keep it
lampwork --version
```

```text
lampwork 0.1.0
```

Or, with no clone, install the command (it carries the engine's sources and templates):
`uv tool install git+https://github.com/gkostadinov/lampwork@v0.1.0`, or `pipx install` the same URL. Everything below
works the same either way.

## Make a game

A game lives in its own folder, outside the checkout. `lampwork new` copies a template, a small game that works, for
you to change into yours: `minimal` (a boat gathering lanterns at dusk), `drive` (a buggy racing flag to flag),
`roll` (a marble tilted round an island) or `explore` (a calm walk finding landmarks).

```sh
mkdir -p ~/games && cd ~/games
lampwork new marble-hill --name "Marble Hill" --template roll
```

```text
made Marble Hill (marble_hill, class MarbleHillGame) in ~/games/marble-hill from the roll template:
  .gitignore
  .mcp.json
  AGENTS.md
  CMakeLists.txt
  README.md
  game/marble_hill.cpp
  lampwork.json
  scenarios/fall.json
  scenarios/gems.json
  scenarios/idle.json
  scenarios/smoke.json
next:
  cd marble-hill
  lampwork build
  lampwork run smoke
  lampwork check
```

The whole game is `game/marble_hill.cpp`: one class with `reset()`, `step()`, `render()` and `hud()`. The scenarios
are tests that play it. `AGENTS.md` says what to change first, for you or an agent.

## Build it

```sh
cd marble-hill
lampwork build
```

```text
build (desktop): ok in 2.6 s
  runner: build/desktop/marble_hill_run
  player: build/desktop/marble_hill_play (lampwork play)
```

A compiler error comes back as `file:line: message` with a hint; fix the first one first. With no SDL2 there is no
player, and the line says so: everything but `lampwork play` works without it.

## Run it headless

`lampwork run` plays a scenario with no window, as fast as the machine can: `scenarios/smoke.json` by default, ten
seconds of tilting, a gem and a hop. It judges the scenario's expectations and writes pictures.

```sh
lampwork run
```

```text
smoke: 300 frames (10 s), score 1, not over
  hud: stage 1, line "4 gems left · best 1", ambient_wind 0.5, ambient_birds 0.2, music 1
  inspect: x=-4.2 y=1.1 z=-2.1 speed=1.9 level=1 gems_left=4 to_edge=13.9
  events: EV_PICKUP x1, EV_POWER x1, EV_SAVE x1, EV_THUD x1
  expect: 7 of 7 held
    ok   EV_PICKUP count >= 1 by 4s (frame 120): it was 1
    ok   inspect.speed at 2s (frame 60) > 2: it was 4
    ok   inspect.y at 8.3s (frame 249) > 1.5: it was 2.4
    ok   EV_POWER count >= 1: it was 1
    ok   inspect.to_edge at end > 3: it was 13.9
    ok   hud.score at end >= 1: it was 1
    ok   over is false: it was false
  board estimate: p95 15.6 ms of 33 (p50 15.0, max 15.6), most from fill_poly: a rough guide, not a measurement
  sheet: runs/smoke/sheet.png
  report: runs/smoke/report.json
```

- `hud` is what the HUD shows at the end, and `inspect` is the game's own readout (`inspect()` in the game).
- `events` are what the game raised: a sound, a save, a pickup.
- `expect` are the scenario's tests, each with what the run showed.
- The board estimate guesses the frame time on an ESP32 board from what each frame drew. It is a rough guide (about
  9 ms off on scenes it wasn't fitted to), never a measurement: only a chip measures.

## Read the contact sheet

`runs/smoke/sheet.png` is the run on one picture: a capture every two seconds and one at 8.3 s, each with its time
and frame, and the readout under it.

<img src="media/contact-sheet.png" width="736" alt="A contact sheet: six captures from 0 to 8.3 seconds of a blue marble rolling on a green chequered island under a blue sky, with pink gems ahead and the line 5 gems left, best 0, later 4 gems left, best 1; under each, its time and frame and a readout such as x=0.0 y=1.1 z=0.0 speed=0.2">

<sub>The roll template's smoke run. The frames are the same for every project made from it (a run is deterministic);
only the title line differs, here `Lampwork roll`, in yours `Marble Hill`.</sub>

Read it left to right, top to bottom. The marble rolls ahead to the first gem (the score goes from 0 to 1 by 4 s, and
the line from 5 gems left to 4), stops, goes right and back, and at 8.3 s it is in the air: `y=2.4`, above the 1.1 of
a marble on the ground. Look at the sheet after every change: a run whose expectations all hold can still show the
wrong scene, a HUD you can't read, or nothing moving.

## Change one thing

In `game/marble_hill.cpp`, the constants at the top set how the game plays. Make the hop higher:

```cpp
constexpr float HOP = 5.5f, HOP_WAIT = 0.6f;  // the action: m/s up, and the wait before the next
```

becomes

```cpp
constexpr float HOP = 8, HOP_WAIT = 0.6f;     // the action: m/s up, and the wait before the next
```

```sh
lampwork build && lampwork run
```

```text
build (desktop): ok in 0.3 s
...
smoke: 300 frames (10 s), score 1, not over
...
    ok   inspect.y at 8.3s (frame 249) > 1.5: it was 3.2
```

(cut short.) The marble is 3.2 m up at 8.3 s, where it was 2.4. A scenario of your own, with an `expect` entry for
the thing you changed, keeps it that way: [agents.md](agents.md#scenarios-a-test-for-each-feature) has the format,
and `lampwork docs --page scenarios` every field.

## Check it

`lampwork check` runs the checks a finished game passes: it builds with every warning as an error, plays the game
twice to see the frames are the same, makes sure input matters and the title demo never ends, counts allocations
while it plays, and more.

```sh
lampwork check
```

```text
ok   build_strict      built with -Wall -Wextra -Werror, no warnings
ok   deterministic     two runs gave the same 300 frames
ok   not_blank         5 captures, at least 321 colours each
ok   input_matters     the smoke scenario's input changed the frames
ok   moves             30 different frames in the first second
ok   demo_never_ends   60 s of demo, never over
ok   reset_after_demo  after 10 s of demo, the run matches a fresh game's
ok   no_play_alloc     no allocations in step() or render()
ok   hud_limits        no HUD or menu warnings in the smoke, idle, demo and 60 s runs
ok   save_roundtrip    8 bytes saved, loaded and saved again the same (the next frame differs: fine for a save that keeps progress, not the moment)
ok   expectations      19 expectations held
ok   board_budget      p95 estimates under a board's 33 ms: the smoke scenario 15.6 ms, the idle run 15.1 ms, ...
check: 12 of 12 passed, all passed (0.6 s)
```

`lampwork check --full` adds the slow ones: the sanitizers, odd frame times, the board's stack and a 320 x 240 frame.
`lampwork docs --page checks` says what each one tests.

## Play it

```sh
lampwork play
```

```text
keys:
  arrows, WASD         steer: x left and right, y up (forward) and down
  Q, E                 turn left, right
  space                the action
  ...
  F2, F3, F4           2x, 3x, 4x (- and = smaller, larger)
  P pause, R a new run, F12 a screenshot (PNG), Esc quit
Marble Hill, seed 1, playing
```

(cut short.) A window opens with the game at 3x, with no sound yet. `--demo` shows the title demo, `--bot` lets the
game's pilot play, and `--dim` dims the odd rows as a board's panel does.

## Put it on a board

`lampwork build --board` makes the game an ESP-IDF app for the ESP-Mosaico (an ESP32-S31 board), the board Lampwork
has run on. Without ESP-IDF in the shell, it makes the app and says how to build it:

```sh
lampwork build --board
```

```text
board app for the ESP-Mosaico (esp32s31): made in build/board/esp32s31, not built: ESP-IDF isn't set up in this shell (no idf.py on PATH)
  to build it, with ESP-IDF 6.2 or later exported in the shell (. <esp-idf>/export.sh):
    cd ~/games/marble-hill/build/board/esp32s31
    idf.py --preview set-target esp32s31
    idf.py --preview build
  (or run this again once ESP-IDF is set up)
...
```

(cut short: it goes on with how to install the build on the board, and the one command never to run there.) With
ESP-IDF set up, it builds. Here for the ESP32-P4, headless (the game with no screen or controls), whose first build
fetches nothing; the ESP-Mosaico's first build fetches the board's support package:

```sh
. ~/esp/esp-idf/export.sh
lampwork build --board --target esp32p4
```

```text
lampwork: building build/board/esp32p4 with ESP-IDF from fresh settings (a first build takes minutes)
board build for the ESP32-P4, headless: ok in 28.3 s, 0 errors, 0 warnings in the game's and Lampwork's sources
  app: build/board/esp32p4 (made from lampwork.json: change the game, not the app)
  image: build/board/esp32p4/build/marble_hill.bin, 365,488 bytes, 34.9% of the app partition (0x100000)
  the engine's hot code is in IRAM (41,034 bytes)
  full log: build/board/esp32p4/lampwork-build.log
note: Headless: no board here, so the runtime runs on a null board. [...] ESP-IDF 6.2 builds Lampwork for the ESP32-P4, but it hasn't run on one yet. [...]
```

`lampwork build --board` never flashes a board. Putting the build on one is your step, with the board's own tools:
[board.md](board.md) says how for each board, and why never to run `idf.py flash` on the ESP-Mosaico. Only the
ESP32-S31 (the ESP-Mosaico) has run Lampwork so far, and no game made by `lampwork new` has run on a board yet.

## Where next

- [agents.md](agents.md): the loop, scenarios, `inspect()`, the board's budget and the mistakes that come up.
- [game-contract.md](game-contract.md): the rules a game keeps (no allocation while playing, no clock, the frame).
- [how-it-works.md](how-it-works.md): how the engine draws a frame in software.
- [mcp.md](mcp.md): the same steps as tools for a coding agent.
- [faq.md](faq.md): questions and troubleshooting.
