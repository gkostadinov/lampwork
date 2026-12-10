# Template Title: notes for coding agents

A game made with the Lampwork 3D Engine: C++17, a 240 x 240 RGB565 frame drawn in software, made to run on an ESP32
board (33 ms a frame there). The game is `game/template_id.cpp` (class `TemplateGame`), started from the `roll` template
(a marble rolled by tilting, gathering gems on an island over the sea): change it, and its README.md, into your game.
`lampwork.json` lists its sources and, when a Lampwork checkout made the project, that checkout (`lampwork_dir`,
relative to this folder); without one, the game builds against the sources of whichever lampwork runs it.

## The loop

`lampwork` is the lampwork command: `bin/lampwork` in a Lampwork checkout (put the folder on PATH), the installed
command, or `uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork`, which needs no install.

```sh
lampwork build              # compile; errors come back as file:line: message, with hints
lampwork run smoke          # play scenarios/smoke.json headless into runs/smoke/
                            # then look at runs/smoke/sheet.png (the captures, labelled) and report.json
lampwork check              # the checks a finished game passes; --full adds the slow ones
lampwork docs --query draw_ball   # the engine's API as it is: declarations and their comments
```

Every command takes `--json` (`mcp` only with `--setup`) for its result as JSON (`lampwork docs --page cli` lists every
option). For each feature, write a scenario in `scenarios/` whose `"expect"` entries say what must happen
(`lampwork docs --page scenarios`), run it, and look at its sheet. A game is done when `lampwork check --full` passes.
The scenarios it comes with:

- `smoke`: tilted to the first gem, stopped, steered about, then a hop;
- `idle`: no tilt, the marble settles in the middle;
- `gems`: the bot rolls from gem to gem for 40 s, through a whole set to the next level;
- `fall`: tilted ahead and held, the marble rolls off the edge and the run is over.

A tilt is held input, `"absolute"` (a position the player holds, not a push): in a scenario,
`{"from": "0s", "to": "2s", "hold": {"y": 0.7, "absolute": true}}`. `inspect()` is the game's readout of what the HUD
doesn't show (here `x y z speed level gems_left to_edge`): keep it up to date with what you are working on. Each
capture's is printed under its picture on the sheet and kept in report.json, and expectations test it:
`{"at": "end", "inspect": "to_edge", "op": ">", "value": 3}`. `debug()` gives scenarios shortcuts
(`{"at": "1s", "debug": [1, 0]}`): 1 gathers every gem left, 2 sets the score.

With an MCP client, `lampwork mcp` offers the same commands as tools: `lampwork_build`, `lampwork_run` (it returns the
contact sheet as an image), `lampwork_check` and `lampwork_docs`. A project made from a checkout, or by an installed
lampwork command that lasts, has a `.mcp.json` that starts it in this folder; it holds this machine's path, so it isn't
committed (`.gitignore`). Without one (a project made through uvx, or this folder on another machine),
`lampwork mcp --setup` prints each client's setup.

## What to change first

- The feel: `GRAVITY`, `TILT`, `DRAG` and `HOP` at the top, and `roll()`/`step()` (a ball on a slope is pushed by
  5/7 of the gravity along it, plus the tilt). Lower drag makes ice; more tilt, a faster game.
- The island: `height()` (flat in the middle, hills, then the cliff) and `rim()` (how far the edge is, round it). A
  maze, ramps or holes in the middle make it a different game; the fall is `pos_.y < FALL`.
- The goal: `new_gems()` (how many, where) and `gather()` (a point, the next level when a set is gone). Coins against
  a clock, a race to a hole, or pushing other balls off are all a change here.
- The marble: `draw_marble()` (`draw_ball()`'s colour, gloss and how fine its faces are, the band that shows it roll).
- The look: `reset()` sets the sun, the sky and the grass; `cell_colour()` mows the chequer and puts sand on the rim;
  `sea()` and the clouds are the drop below.

## What the board asks of a game

- No allocation in `step()` or `render()`: fixed arrays and members, sized up front.
- `reset(seed, demo)` sets every member: the same seed and input must give the same frames. No clock, no `rand()`:
  use `lampwork::Rng` seeded in `reset()` (`lampwork check` refuses `rand()`, `time()` and clocks).
- `render()` draws all W x H pixels each frame; use `lampwork::W` and `H`, not 240.
- Little stack: the board's game task has 24 KB, so no big local arrays.
- 33 ms a frame: each polygon costs the board far more than its pixels. `lampwork run` prints a board estimate from
  what the engine drew, and `lampwork check` warns when it is over (a guide, not a board's measurement; pixels a game
  writes in its own loops aren't counted). Here the
  island's cells are most of it: a bigger island wants bigger cells (`CELL`).
- Held input (`x`, `y`, `left`, ...) lasts while held; `action`, taps, `button` and `choice` last one frame.
- `draw_box` takes 0xRRGGBB colours, `Camera::poly_world` takes RGB565 (`hex()` converts).
- The title demo (`reset(seed, true)`) plays itself and never ends: here it puts a fallen marble back.
