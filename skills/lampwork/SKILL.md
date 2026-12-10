---
name: lampwork
description: Makes, builds, runs and checks 3D games for the ESP32 with the Lampwork 3D Engine (C++17, a 240 x 240 frame drawn in software). Use when asked to make or change a Lampwork game, when working in a game project that has a lampwork.json, or when building such a game for an ESP32 board such as the ESP-Mosaico.
---

# Making a Lampwork game

A Lampwork game is one C++17 class, a `lampwork::Game`, that steps a world and draws a 240 x 240 RGB565 frame in
software. It runs on an ESP32 board, where a frame has 33 ms, and on a desktop, where the `lampwork` tools build it,
play it headless and check it. Work on the desktop; the board comes last.

`lampwork` is `bin/lampwork` in a Lampwork checkout (put that folder on `PATH`), `python3 <checkout>/tools/lampwork`,
or the command installed with `uv tool install git+https://github.com/gkostadinov/lampwork@v0.1.0`. Every command takes
`--json` (`mcp` only with `--setup`) for its result as one JSON document. Exit status 0 is ok, 1 the game failed, 2 a
wrong command.

## The loop

```sh
lampwork new ../my_game --name "My Game" --template minimal   # outside the checkout; or drive, roll, explore
cd ../my_game                  # read AGENTS.md, game/<id>.cpp and scenarios/smoke.json there first
lampwork build                 # fix the first error first: file:line: message, with a hint
lampwork run                   # plays scenarios/smoke.json headless; look at runs/smoke/sheet.png
lampwork check                 # the checks a finished game passes
lampwork check --full          # and the slow ones; the game is done when this passes
```

1. Pick the template nearest the idea: `minimal` (a boat gathering lanterns), `drive` (a buggy on hills, a
   `Vehicle`), `roll` (a tilted marble, `draw_ball`), `explore` (a walk with a `Menu`, no score).
2. Change `game/<id>.cpp` a step at a time. After each step: `lampwork build`, `lampwork run`, and look at the
   contact sheet. Is the scene what you meant? Does it move? Can you read the HUD?
3. For each feature write `scenarios/<feature>.json` with the input that uses it and `expect` entries that say what
   must happen, and play it with `lampwork run <feature>`:

   For example, one you might write for the `minimal` template, ahead to the first lantern and then the burst
   (`scenarios/first_lantern.json`):

   ```json
   {"description": "Ahead to the first lantern, then the burst", "seed": 1, "seconds": 6,
    "inputs": [{"from": "0s", "to": "5s", "hold": {"y": 1}}, {"at": "5s", "action": true}],
    "capture": {"every": "1s"},
    "expect": [{"event": "EV_PICKUP", "count": 1, "by": "5s"},
               {"at": "2s", "inspect": "speed", "op": ">", "value": 2},
               {"event": "EV_POWER", "count": 1},
               {"over": false}]}
   ```

   For a quick try, the same input in one line: `lampwork run --input "y=1@0s-5s; action@5s" --seconds 6`.
4. Keep `Game::inspect()` up to date: `key=value` pairs (`x=12.5 speed=4.1 mode=climb`), the keys that matter first.
   The sheet prints it under each picture and expectations test it. `Game::debug(op, arg)` gives scenarios shortcuts
   into the game: in the `drive` template, `{"at": "1s", "debug": [1, 5]}` sets the time left to 5 s. The
   comment above each template's `debug()` lists its shortcuts.
5. Run `lampwork check`, fix what fails (each failure says how, and how to see it again), then `lampwork check --full`.

Look the engine up instead of guessing a signature: `lampwork docs --query "Hud meter_name"` searches the headers,
`lampwork docs --page game-contract` reads the rules, `--page scenarios` the scenario format, `--page checks` the
checks. With an MCP client, `lampwork mcp` offers the same commands as tools (`lampwork_new`, `lampwork_build`,
`lampwork_run`, `lampwork_check`, `lampwork_docs`); `lampwork mcp --setup` prints a client's setup, and a project
made from a checkout has a `.mcp.json` for it ([docs/mcp.md](../../docs/mcp.md)).

## What the board asks of every game

- No allocation in `step()` or `render()`: fixed arrays and members, sized up front.
- `reset(seed, demo)` sets every member: the same seed and input give the same frames. No `rand()`, `time()` or
  clock: use `lampwork::Rng` seeded in `reset()`.
- `render()` draws every pixel each frame; use `lampwork::W` and `H`, not 240.
- Little stack: the board's game task has 24 KB, so no big local arrays or engine objects as locals.
- Held input (`x`, `y`, `left`, ...) lasts while held; `action`, taps, `button` and `choice` last one frame.
- `draw_box` takes `0xRRGGBB` colours, `Camera::poly_world` RGB565 (`hex()` converts).
- `Hud::meter_name` points at text that stays (a string literal); meters stay in 0..1.
- The title demo (`reset(seed, true)`) plays itself and never ends.
- 33 ms a frame on the board: `lampwork run` prints a board estimate and `lampwork check` warns over 33 ms. It is a
  rough guide from the draw counters, not a measurement. Fewer polygons first: the land's reach, small far things.

## Mistakes that come up

- Making the project inside the Lampwork checkout (`lampwork new` refuses), or editing the checkout instead of the
  game.
- A `std::vector` that grows, a `std::string` built each frame, or `new` while playing: `no_play_alloc` fails.
- State in static or global variables, or a member the demo changed and `reset()` doesn't set again:
  `deterministic` or `reset_after_demo` fails.
- Mixing time forms in a range: `"0s"` to `4` ends at frame 4 (`"0s"` to `"4"` is refused). Write `"4s"`.
- Trusting a scenario whose expectations hold without looking at its sheet.
- Quoting the desktop's board estimate as a chip's speed.

## On a board

`lampwork build --board` makes the game an ESP-IDF app for the ESP-Mosaico in `build/board/esp32s31/` (`--installer` for
the board's own installer, in `build/board/esp32s31-installer/`; `--target esp32p4` headless) and builds it when ESP-IDF
is set up in the shell; the first build for the ESP-Mosaico needs the network, for the board's parts. Don't edit that
app: the next build writes over it. Never flash a board yourself and never run `idf.py flash` on the ESP-Mosaico (it
writes over the board's bootloader): say what was built and leave installing it to the owner
(`lampwork docs --page board`).
