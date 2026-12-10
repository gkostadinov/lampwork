# Template Title: notes for coding agents

A game made with the Lampwork 3D Engine: C++17, a 240 x 240 RGB565 frame drawn in software, made to run on an ESP32
board (33 ms a frame there). The game is `game/template_id.cpp` (class `TemplateGame`), started from the `minimal`
template (a boat gathering lanterns on a lake): change it, and its README.md, into your game. `lampwork.json` lists its
sources and, when a Lampwork checkout made the project, that checkout (`lampwork_dir`, relative to this folder); without
one, the game builds against the sources of whichever lampwork runs it.

## The loop

`lampwork` is the lampwork command: `bin/lampwork` in a Lampwork checkout (put the folder on PATH), the installed
command, or `uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork`, which needs no install.

```sh
lampwork build              # compile; errors come back as file:line: message, with hints
lampwork run smoke          # play scenarios/smoke.json headless into runs/smoke/
                            # then look at runs/smoke/sheet.png (the captures, labelled) and report.json
lampwork check              # the checks a finished game passes; --full adds the slow ones
lampwork docs --query Hud   # the engine's API as it is: declarations and their comments
```

Every command takes `--json` (`mcp` only with `--setup`) for its result as JSON (`lampwork docs --page cli` lists every
option). For each feature, write a scenario in `scenarios/` whose `"expect"` entries say what must happen
(`lampwork docs --page scenarios`), run it, and look at its sheet. A game is done when `lampwork check --full` passes.

`inspect()` is the game's readout of what the HUD doesn't show (`x=12.5 speed=4.1 mode=climb`): keep it up to date
with what you are working on. Each capture's is printed under its picture on the sheet and kept in report.json, and
expectations test it: `{"at": "4s", "inspect": "speed", "op": ">", "value": 3}`.

With an MCP client, `lampwork mcp` offers the same commands as tools: `lampwork_build`, `lampwork_run` (it returns the
contact sheet as an image), `lampwork_check` and `lampwork_docs`. A project made from a checkout, or by an installed
lampwork command that lasts, has a `.mcp.json` that starts it in this folder; it holds this machine's path, so it isn't
committed (`.gitignore`). Without one (a project made through uvx, or this folder on another machine),
`lampwork mcp --setup` prints each client's setup.

## What to change first

- The goal: `gather()` says what a lantern gives and `place()` where the next one floats; the daylight (`DAYLIGHT`,
  `LANTERN_LIGHT`) is the run's clock, its meter on the HUD.
- The boat: the constants at the top (`SPEED`, `TURN`, `BURST`), `step()` for how it moves and `boat()` for how it
  looks.
- The look: `water()` draws the lake row by row, `lantern()` and `wake()` the rest; `reset()` sets the sky.
- A game of another kind may be nearer another template (a vehicle on hills, a tilted marble, a walk with no score):
  `lampwork new --help` lists them.

## What the board asks of a game

- No allocation in `step()` or `render()`: fixed arrays and members, sized up front.
- `reset(seed, demo)` sets every member: the same seed and input must give the same frames. No clock, no `rand()`:
  use `lampwork::Rng` seeded in `reset()` (`lampwork check` refuses `rand()`, `time()` and clocks).
- `render()` draws all W x H pixels each frame; use `lampwork::W` and `H`, not 240.
- Little stack: the board's game task has 24 KB, so no big local arrays.
- 33 ms a frame: each polygon costs the board far more than its pixels. `lampwork run` prints a board estimate from
  what the engine drew, and `lampwork check` warns when it is over (a guide, not a board's measurement). It leaves out
  pixels a game writes in its own loops, such as `water()`'s rows here: only a chip measures those.
- Held input (`x`, `y`, `left`, ...) lasts while held; `action`, taps, `button` and `choice` last one frame.
- `draw_box` takes 0xRRGGBB colours, `Camera::poly_world` takes RGB565 (`hex()` converts).
- Ready-made: land from a `Heightfield` with `draw_land()` (or `add_cells()` and `draw_land_cell()` among other things
  in a `Scene`, coloured by `LandColours`: lampwork_terrain.h), and a lit ball with `draw_ball()` (lampwork_ball.h).
- `Hud::meter_name` points at static text; meters stay in 0..1.
- The title demo (`reset(seed, true)`) plays itself and never ends.
