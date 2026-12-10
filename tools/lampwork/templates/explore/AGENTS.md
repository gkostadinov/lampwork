# Template Title: notes for coding agents

A game made with the Lampwork 3D Engine: C++17, a 240 x 240 RGB565 frame drawn in software, made to run on an ESP32
board (33 ms a frame there). The game is `game/template_id.cpp` (class `TemplateGame`), started from the `explore`
template (a calm walk through a valley finding five landmarks, with no score): change it, and its README.md, into your
game. `lampwork.json` lists its sources and, when a Lampwork checkout made the project, that checkout (`lampwork_dir`,
relative to this folder); without one, the game builds against the sources of whichever lampwork runs it.

## The loop

`lampwork` is the lampwork command: `bin/lampwork` in a Lampwork checkout (put the folder on PATH), the installed
command, or `uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork`, which needs no install.

```sh
lampwork build              # compile; errors come back as file:line: message, with hints
lampwork run smoke          # play scenarios/smoke.json headless into runs/smoke/
                            # then look at runs/smoke/sheet.png (the captures, labelled) and report.json
lampwork check              # the checks a finished game passes; --full adds the slow ones
lampwork docs --query Menu  # the engine's API as it is: declarations and their comments
```

Every command takes `--json` (`mcp` only with `--setup`) for its result as JSON (`lampwork docs --page cli` lists every
option). For each feature, write a scenario in `scenarios/` whose `"expect"` entries say what must happen
(`lampwork docs --page scenarios`), run it, and look at its sheet. A game is done when `lampwork check --full` passes.
The scenarios it comes with:

- `smoke`: a walk to the ring of stones, the journal opened and a row picked, then a turn towards it;
- `idle`: no input, the walker stands still;
- `landmarks`: the bot walks the valley for a minute, from landmark to landmark;
- `every_landmark`: a shortcut to each landmark in turn, the fanfare and the title when all five are found.

A game with no score still has things to test: here the HUD's status line (`{"hud": "line", ...}`), the journal
(`{"menu": "open", ...}`, `{"menu": "title", ...}`), the events (`EV_DISCOVER`, `EV_FANFARE`) and `inspect()`, the
game's readout of what the HUD doesn't show (here `x z facing found nearest dist guide journal`): keep it up to date
with what you are working on. Each capture's is printed under its picture on the sheet and kept in report.json, and
expectations test it: `{"at": "end", "inspect": "found", "op": ">=", "value": 3}`. `debug()` gives scenarios a
shortcut (`{"at": "1s", "debug": [1, 2]}`): 1 takes the walker to that landmark's doorstep.

With an MCP client, `lampwork mcp` offers the same commands as tools: `lampwork_build`, `lampwork_run` (it returns the
contact sheet as an image), `lampwork_check` and `lampwork_docs`. A project made from a checkout, or by an installed
lampwork command that lasts, has a `.mcp.json` that starts it in this folder; it holds this machine's path, so it isn't
committed (`.gitignore`). Without one (a project made through uvx, or this folder on another machine),
`lampwork mcp --setup` prints each client's setup.

## What to change first

- The landmarks: the `MARK` table (where each stands, its name, its line in the journal, its icon) and the
  `build_...()` functions that make each from parts once, in the constructor (`lampwork docs --query Model`). Each
  says where the walk can't go (`Blocks`), a metre or more wider than the walls.
- The valley: `base_height()` (the hills, its sides, the lake's bowl), `tree()` (where the pines grow) and `walk()`
  (what stops the walker). A flight instead of a walk is `EYE` and `WALK` raised and the trees no obstacle.
- What finding gives: `discover()` (the message, the save, the fanfare when all are found) and `open_journal()`
  (the rows). Collecting, a photo mode, or a story told landmark by landmark are all changes here.
- The look: `reset()` sets the sun, the sky's colours and the grass; `cell_colour()` paints the meadows and the lake.

## What the board asks of a game

- No allocation in `step()` or `render()`: fixed arrays and members, sized up front.
- `reset(seed, demo)` sets every member: the same seed and input must give the same frames. No clock, no `rand()`:
  use `lampwork::Rng` seeded in `reset()` (`lampwork check` refuses `rand()`, `time()` and clocks).
- `render()` draws all W x H pixels each frame; use `lampwork::W` and `H`, not 240.
- Little stack: the board's game task has 24 KB, so no big local arrays (the outline's mask is a member).
- 33 ms a frame: each polygon costs the board far more than its pixels. `lampwork run` prints a board estimate from
  what the engine drew, and `lampwork check` warns when it is over (a guide, not a board's measurement; pixels a game
  writes in its own loops aren't counted). Here a pine
  is ten polygons: thick woods in view are the first thing over, then the land's reach (`REACH`).
- Held input (`x`, `y`, `left`, ...) lasts while held; `action`, taps, `button` and `choice` last one frame. While the
  journal is open the world waits, and `still()` tells the host it may keep the last frame.
- `Hud::no_score` hides the score; `Hud::line` and toasts carry the news instead.
- The title demo (`reset(seed, true)`) plays itself and never ends.
