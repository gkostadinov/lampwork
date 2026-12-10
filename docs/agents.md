<!-- SPDX-License-Identifier: Apache-2.0 -->
# Making games with coding agents

This page is for a coding agent (or a person directing one) making a game with Lampwork. Everything here works from
a shell with the `lampwork` command line, or from an MCP client with the same commands as tools
([mcp.md](mcp.md) sets that up). An agent working on Lampwork itself reads [AGENTS.md](../AGENTS.md) instead, and a
person new to Lampwork starts at [getting-started.md](getting-started.md).

The same loop, short, is an Agent Skill in [skills/lampwork/SKILL.md](../skills/lampwork/SKILL.md), and
[llms.txt](../llms.txt) lists the pages and headers to read.

## What an agent needs

- A clone of this repository (the checkout), or the `lampwork` command installed from it
  ([mcp.md](mcp.md#the-command-that-starts-it)). The game is made in its own folder, outside the checkout.
- Python 3.9 or later, CMake 3.19 or later and a C++17 compiler. SDL2 only for `lampwork play`'s window.
- For a board build, ESP-IDF (6.2 or later for the ESP-Mosaico) set up in the shell. Never needed for the loop.

`lampwork` is `bin/lampwork` in the checkout (put that folder on `PATH`), `python3 <checkout>/tools/lampwork`, or the
installed command. Every command takes `--json` (`mcp` only with `--setup`) and then prints one JSON document; exit
status 0 is ok, 1 means the command ran and the game failed (a build error, a crash, a failed expectation or check), 2
means it was asked for wrongly.

## The loop

```sh
lampwork new ../marble --name "Marble Hill" --template roll   # minimal, drive, roll or explore: the nearest idea
cd ../marble
lampwork build                 # errors come back as file:line: message, with a hint; fix the first one first
lampwork run                   # plays scenarios/smoke.json headless: look at runs/smoke/sheet.png
lampwork run --input "y=0.7 absolute=1@0s-2.2s; action@3s" --seconds 4 --capture every=1s
lampwork check                 # the checks a finished game passes
lampwork check --full          # and the slow ones: sanitizers, odd frame times, the stack, a 320 x 240 frame
```

Then change `game/<id>.cpp` a step at a time, and after each step build, run and look. A game is done when
`lampwork check --full` passes and the contact sheets show the game you meant.

1. **Pick the template nearest the idea.** Each is a small game that works and passes `lampwork check --full`:
   `minimal` (a boat gathering lanterns: water, meshes, glows, the sky, a meter, a save), `drive` (a buggy racing
   flag to flag on hills: `Vehicle`, a body built as a `Model`, a chase camera, a timer), `roll` (a marble tilted
   round an island: `draw_ball`, land cells in a `Scene`, a fall that ends the run), `explore` (a walk finding
   landmarks, with no score: `Model` landmarks, a `Menu`, toasts, a cinematic title). `lampwork new --help` lists them.
2. **Read what it made**: `game/<id>.cpp` (the whole game), `AGENTS.md` in the project (what to change first, and the
   rules), `scenarios/smoke.json`.
3. **Look the engine up instead of guessing.** `lampwork docs --query "Hud meter_name"` searches the headers'
   declarations and comments; `lampwork docs --page lampwork_terrain.h` reads a header; `lampwork docs` lists the
   pages, among them `game-contract` (the rules a game keeps), `scenarios`, `checks` and `cli`.

<p>
<img src="media/template-minimal.png" width="200" alt="The minimal template: a small sailing boat on dark water at sunset, a glowing lantern on the right, a Daylight meter and the score 1">
<img src="media/template-drive.png" width="200" alt="The drive template: a buggy on green hills with a Time meter, the score 1 and the message Flag 1! +12 s">
<img src="media/template-roll.png" width="200" alt="The roll template: a blue marble on a green chequered island over the sea, small pink gems ahead, the line 4 gems left, best 1">
<img src="media/template-explore.png" width="200" alt="The explore template: pine trees on a grassy valley under a dusky sky, the line 1 of 5 found, Old Tower 63 m ahead left, and a Journal button">
</p>

<sub>The four templates, from `lampwork run` on each one's smoke scenario.</sub>

## Scenarios: a test for each feature

A scenario is a JSON file in `scenarios/`: a seed, held and one-frame input, captures, and `expect` entries that say
what must happen. `lampwork run <name>` plays it headless and judges it. For example, a scenario you might write in a
project made from `roll`, `scenarios/first_gem.json`:

```json
{"description": "Tilt ahead to the first gem, then stop",
 "seed": 1,
 "seconds": 5,
 "inputs": [{"from": "0s", "to": "2.2s", "hold": {"y": 0.7, "absolute": true}},
            {"from": "2.2s", "to": "4s", "hold": {"y": -0.8, "absolute": true}}],
 "capture": {"every": "1s"},
 "expect": [{"event": "EV_PICKUP", "count": 1, "by": "4s", "note": "the first gem lies straight ahead"},
            {"at": "2s", "inspect": "speed", "op": ">", "value": 2},
            {"at": "end", "hud": "score", "op": ">=", "value": 1},
            {"over": false}]}
```

`lampwork run first_gem` prints each expectation with what the run showed (`ok   inspect.speed at 2s (frame 60) > 2:
it was 4`), the HUD and the readout at the end, the events, and where the sheet and `report.json` are. `lampwork
check` runs every scenario's expectations again.

- Held input (`hold`: `x`, `y`, `turn`, `absolute`, `left`, `right`, `look`, `weave`) lasts from `from` up to `to`;
  one-frame input (`action`, `tap`, `button`, `choice`, `shake`, `debug`, `save`, `roundtrip`) happens `at` a time.
- Times are seconds as a string (`"2.5s"`) or a frame number (`75`, 30 a second). A range's ends are both seconds or
  both frames: `"0s"` to `"4"` is refused, and `"0s"` to `4` ends at frame 4.
- Keep `smoke.json` a short run that uses the controls, and `idle.json` the same seed with no input: the checks
  compare them.
- `--input` is the same in one line for a quick try: `"y=1@0s-4s; tap=120,200@5s; action@6s"`.

`lampwork docs --page scenarios` has every field and operator.

## inspect(): what the HUD doesn't show

`Game::inspect()` is the game's readout for the tools, `key=value` pairs such as `x=12.5 speed=4.1 mode=climb`. The
runner records it with each capture and at the end, prints it under each picture on the contact sheet, and
expectations test it (`{"at": "2s", "inspect": "speed", "op": ">", "value": 2}`). Keep it up to date with what you
are working on, the keys that matter first: the sheet shows about three lines of it, and the runner cuts it at 256
bytes.

`Game::debug(op, arg)` gives scenarios shortcuts into the game (`{"at": "1s", "debug": [1, 5]}`): put the player at
a gate, set the fuel low, and the scenario tests the mechanic at once. The comment above each template's `debug()`
lists its shortcuts.

## Contact sheets: look at every run

Each run writes `runs/<name>/sheet.png`: the captures side by side (up to 24), each with its time and the game's
readout under it, the HUD drawn as a board shows it. Look at it after every change. Is the scene what you meant? Does
it move? Can you read the HUD? A run whose expectations hold can still look wrong.

<img src="media/contact-sheet.png" width="736" alt="A contact sheet from the roll template's smoke run: six captures from 0 to 8.3 seconds of a blue marble rolling on a green island, each labelled with its time and frame, with a readout line such as x=0.0 y=1.1 z=0.0 speed=0.2 under each">

<sub>The `roll` template's smoke run, as `lampwork run` writes it.</sub>

## With an MCP client

`lampwork mcp` serves the commands as MCP tools on stdio: `lampwork_new`, `lampwork_build`, `lampwork_run`,
`lampwork_check` and `lampwork_docs`. `lampwork_run` and `lampwork_check` return the contact sheet as an image with
their result. `lampwork mcp --setup` prints each client's setup with this checkout's command filled in; with no clone,
`uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp` starts it. `lampwork new` writes a
`.mcp.json` into each project, which clients that read a project's `.mcp.json` pick up; for any other client:

```json
{"mcpServers": {"lampwork": {"command": "python3", "args": ["<checkout>/tools/lampwork", "mcp"]}}}
```

The server also offers a prompt, `new_game` (an `idea` and an optional `name`), that walks through the loop, and the
pages and headers as resources (`lampwork://docs/<page>`, `lampwork://headers/<file>`). Every tool takes `project`,
the game's folder. [mcp.md](mcp.md) has the setup for each client, an example session and troubleshooting, and
[tools/lampwork/README.md](../tools/lampwork/README.md) the protocol's details.

## The board's budget

A game made this way runs on an ESP32 board, where a frame has 33 ms (30 frames a second at most) and the CPU is
far slower than a desktop's. Measured on one ESP-Mosaico (ESP32-S31 at 320 MHz), the `drive` example draws a frame
in about 24 ms (p50) and Ridgeback, a full game, in 22 to 38 ms.

- `lampwork run` prints a board estimate for the run (`board estimate: p95 15.1 ms of 33`), worked out from what
  each frame drew (the engine's draw counters), and names what weighs most. `lampwork check`'s `board_budget` warns
  when a run's p95 is over 33 ms. A scenario can hold the game to it: `{"report": "draw.board_ms.p95", "op": "<",
  "value": 30}`.
- The estimate is a rough guide, fitted to five scenes of Ridgeback and about 9 ms off on others. It is not a
  measurement: never quote it as a chip's speed. Only a chip measures (`examples/esp32/bench`).
- It counts only what the engine draws. Pixels a game writes in its own loops, such as the `minimal` template's
  `water()` rows, are not in it, so a game that draws that way must be measured on a chip.
- Each polygon costs the board far more than its pixels: trim the land's reach, small far things and faces you can't
  see before anything else.
- The rest of what the board asks (no allocation while playing, little stack, no clock) is in
  [game-contract.md](game-contract.md), and `lampwork check` tests it.

## On a board

`lampwork build --board` makes the game an ESP-IDF app for the ESP-Mosaico (`--target esp32p4` headless,
`esp32s3` for the ESP32-S3-BOX-3, whose glue has never been compiled) and builds it when ESP-IDF is set up in the
shell. It never flashes. Putting a build on a board is the owner's step: [board.md](board.md) says how, and never to
run `idf.py flash` on the ESP-Mosaico. No game made by `lampwork new` has run on a board yet.

## Mistakes that come up

- Allocating in `step()` or `render()`: a `std::vector` that grows, a `std::string`, `new`. Size arrays up front.
- A member `reset()` doesn't set again, `rand()`, `time()` or a clock: two runs differ and `deterministic` fails.
- Big objects as locals (a `Scene` is 38 KB, the board's game task has 24 KB of stack): make them members.
- `240` written where `lampwork::W` or `H` belongs: `frame_320x240` fails.
- A colour in the wrong form: `draw_box` takes `0xRRGGBB`, `Camera::poly_world` RGB565 (`hex()` converts).
- `Hud::meter_name` pointing at a buffer that changes; a meter outside 0..1.
- Treating `action`, taps, `button` or `choice` as held (they last one frame), or `x` and `y` as one-frame.
- A title demo that can end (`demo_never_ends`), or a demo that leaves state a played run then sees.
- Mixing time forms in a range (`"0s"` to `4` ends at frame 4), or a scenario whose expectations hold while its
  sheet shows the wrong scene.
- Editing `build/board/...`: the next `lampwork build --board` writes over it. Change the game.
