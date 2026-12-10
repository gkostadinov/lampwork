# Template Title: notes for coding agents

A game made with the Lampwork 3D Engine: C++17, a 240 x 240 RGB565 frame drawn in software, made to run on an ESP32
board (33 ms a frame there). The game is `game/template_id.cpp` (class `TemplateGame`), started from the `drive`
template (a buggy racing the clock over rolling hills, from flag to flag): change it, and its README.md, into your game.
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
lampwork docs --query Vehicle   # the engine's API as it is: declarations and their comments
```

Every command takes `--json` (`mcp` only with `--setup`) for its result as JSON (`lampwork docs --page cli` lists every
option). For each feature, write a scenario in `scenarios/` whose `"expect"` entries say what must happen
(`lampwork docs --page scenarios`), run it, and look at its sheet. A game is done when `lampwork check --full` passes.
The scenarios it comes with:

- `smoke`: full throttle to the first flag, a turn and the action;
- `idle`: no input, the buggy stands while the clock runs down;
- `flags`: the bot drives the course for 50 s, flag after flag;
- `out_of_time`: the clock set to 5 s, the warning, then the run over.

`inspect()` is the game's readout of what the HUD doesn't show (here `x z speed flag dist time air tipped`): keep it
up to date with what you are working on. Each capture's is printed under its picture on the sheet and kept in
report.json, and expectations test it: `{"at": "3s", "inspect": "speed", "op": ">", "value": 5}`. `debug()` gives
scenarios shortcuts (`{"at": "1s", "debug": [1, 5]}`): 1 sets the time left, 2 the score, 3 puts the next flag that
many metres ahead.

With an MCP client, `lampwork mcp` offers the same commands as tools: `lampwork_build`, `lampwork_run` (it returns the
contact sheet as an image), `lampwork_check` and `lampwork_docs`. A project made from a checkout, or by an installed
lampwork command that lasts, has a `.mcp.json` that starts it in this folder; it holds this machine's path, so it isn't
committed (`.gitignore`). Without one (a project made through uvx, or this folder on another machine),
`lampwork mcp --setup` prints each client's setup.

## What to change first

- The goal: `place_flag()` says where the next flag stands and `reach_flag()` what reaching it gives (a point,
  `FLAG_TIME` seconds, a level every fifth). Make flags gates, deliveries or a lap; for a free drive, drop the clock
  (the meter and the `EV_OVER` in `step()`) and keep the score.
- The land: `Land::height()` (three sizes of hills from `value_noise`) and `Land::surface()` (dirt or grass: grip,
  rolling drag, dust or torn turf). Steeper hills want a buggy with more power, or they stop it.
- The buggy: `build_body()` makes its body once from parts (`lampwork docs --query Model`); `car_.spec` is its
  physics (mass, springs, power, grip: `VehicleSpec` in lampwork_vehicle.h). `HULL` is where it hits the ground
  when it rolls.
- The camera: `chase()` (how far behind and above, where it looks).
- The look: `reset()` sets the sun, the sky's colours and the grass (`LandColours`); `draw_cell()` paints the land.

## What the board asks of a game

- No allocation in `step()` or `render()`: fixed arrays and members, sized up front.
- `reset(seed, demo)` sets every member: the same seed and input must give the same frames. No clock, no `rand()`:
  use `lampwork::Rng` seeded in `reset()` (`lampwork check` refuses `rand()`, `time()` and clocks).
- `render()` draws all W x H pixels each frame; use `lampwork::W` and `H`, not 240.
- Little stack: the board's game task has 24 KB, so no big local arrays.
- 33 ms a frame: each polygon costs the board far more than its pixels. `lampwork run` prints a board estimate from
  what the engine drew, and `lampwork check` warns when it is over (a guide, not a board's measurement; pixels a game
  writes in its own loops aren't counted). Here the
  land's reach (`REACH`), the bushes and the wheels' faces are what to trim first.
- The vehicle steps in fixed short steps (`STEP`) whatever the frame's time: keep it so, or its springs blow up.
- Held input (`x`, `y`, `left`, ...) lasts while held; `action`, taps, `button` and `choice` last one frame.
- `draw_box` takes 0xRRGGBB colours, `Camera::poly_world` takes RGB565 (`hex()` converts).
- `Hud::meter_name` points at static text; meters stay in 0..1.
- The title demo (`reset(seed, true)`) plays itself and never ends.
