# The lampwork tools

`tools/lampwork` makes, builds, runs and checks games made with the Lampwork 3D Engine. It is a command line for
people, scripts and coding agents, and an MCP server that offers the same commands as tools to MCP clients. Both use
Python 3.9 or later and its standard library only, and need nothing from the network. Building a game needs CMake 3.19
or later and a C++17 compiler (Ninja is used when installed); `lampwork play` needs SDL2. Building it for a board needs
ESP-IDF (6.2 or later for the ESP-Mosaico), which fetches the board's parts on the first build.

This page is the reference. To start, read [docs/getting-started.md](../../docs/getting-started.md); for the loop a
coding agent works in, [docs/agents.md](../../docs/agents.md) (the same loop, short, is an Agent Skill in
[skills/lampwork](../../skills/lampwork/SKILL.md)); to set the MCP server up in a client,
[docs/mcp.md](../../docs/mcp.md).

## The command line

```sh
python3 tools/lampwork <command> [options]    # from a Lampwork checkout
bin/lampwork <command> [options]              # the same (POSIX shells; PYTHON picks the interpreter)
bin\lampwork.cmd <command> [options]          # the same (Windows)
lampwork <command> [options]                  # installed as a package (below)
```

| Command | What it does |
|---|---|
| `new DIR [--name TITLE] [--id ID] [--template NAME]` | makes a game project from a template (below) in a new folder (in one that exists) outside the checkout |
| `build [--sanitize] [--clean]` | compiles the game for the desktop; errors come back as `file:line: message`, with hints |
| `build --board [--target CHIP] [--installer] [--clean]` | makes the game an ESP-IDF app for a board and builds it with ESP-IDF (below) |
| `run [SCENARIO] [--input STR] [--seconds S] [--seed N] [--capture SPEC]` | plays a scenario headless: a report, PNGs and a contact sheet in `runs/<name>/` |
| `check [--full] [--only NAMES]` | the checks a finished game passes (`--full` adds the slow ones) |
| `docs [--page NAME] [--query WORDS]` | the docs and the public headers (`--page lampwork_3d.h`), and a search of the headers |
| `play [--seed N] [--demo] [--scale 2-4]` | opens the game in a window |
| `mcp [--project DIR]` | the MCP server on stdio (below) |
| `mcp --setup [CLIENT] [--uvx]` | prints what an MCP client needs to start that server, ready to paste or run; changes nothing |

Every command takes `--project DIR` (default: the current folder, or the nearest one above it with a `lampwork.json`),
and `--json`, which prints the result as one JSON document (`mcp` only with `--setup`: serving, its output is the
protocol's): that JSON is the contract the MCP server, CI and the docs build on. Exit status: 0 ok; 1 the command ran
and failed (a build error, a crash, a failed expectation or check); 2 the command was asked for wrongly.
`lampwork docs --page cli` has every option, `--page scenarios` the scenario format and `--page checks` the checks.

`lampwork build --board` makes the game an ESP-IDF app in `build/board/<target>/` (`esp32s31`, the ESP-Mosaico, by
default; `esp32p4` headless; `esp32s3`, the ESP32-S3-BOX-3, whose glue has never been compiled), and builds it when
ESP-IDF is set up in the shell, with `idf.py set-target` and `build` only. Its result has the image's size and share of
the app partition and whether the engine's hot code is in IRAM; without ESP-IDF, the commands to build it. It never
flashes: it prints how to install the build (`--installer` builds it for the ESP-Mosaico's own installer). `lampwork
docs --page board` says what it makes and how to put it on the board.

A game's loop (with `bin/` on the PATH):

```sh
lampwork new ../marble --name "Marble Hill"
cd ../marble
lampwork build                         # fix the first error first
lampwork run smoke                     # then look at runs/smoke/sheet.png
lampwork run --input "y=1@0s-4s; action@5s" --seconds 6 --capture every=0.5s
lampwork check && lampwork check --full
```

`lampwork new` starts a game from one of these templates (`--template`, `lampwork_new`'s `template`), each a small
game that works, its scenarios, a README.md and an AGENTS.md that says what to change first:

| Template | The game | What of the engine it shows |
|---|---|---|
| `minimal` (the default) | a boat on a lake gathering lanterns before dark | water drawn row by row, meshes, glows, the sky, a meter, a save |
| `drive` | a buggy racing the clock over rolling hills, from flag to flag | `Vehicle` and its effects on a `Heightfield`, a body built as a `Model`, a chase camera, a timer |
| `roll` | a marble rolled by tilting, gathering gems on an island over the sea | `draw_ball`, tilt input, the island's cells in a `Scene`, a fall that ends the run, a best score |
| `explore` | a calm walk finding five landmarks in a valley, with no score | `Model` landmarks with outlines, a `Menu` (a journal), toasts, a status line, `Hud::no_score`, a cinematic title |

Each comes with `smoke` and `idle` scenarios, and `drive`, `roll` and `explore` with two of their own (`flags` and
`out_of_time`, `gems` and `fall`, `landmarks` and `every_landmark`). Each passes `lampwork check --full` within the
board's estimated budget.

A game can say what its HUD doesn't show through `Game::inspect()`, a line of `key=value` pairs (`x=12.5 speed=4.1
mode=climb`): a run records it with each capture and at the end, prints it under each picture on the contact sheet and
in its summary, and a scenario's expectations test it (`{"at": "2s", "inspect": "speed", "op": ">", "value": 3}`).

A run also counts what each frame drew (the engine's draw counters, `lampwork::Stats`: polygons, pixels and rows by
how they were filled) and estimates from them each frame's time on a board: report.json's `draw` has each counter's
p50, p95 and max, `board_ms` and what weighs most, the summary its p95, and `lampwork check`'s `board_budget` warns
(never fails) when a run's p95 is over the board's 33 ms, naming the frames and what to draw less of. A scenario can
hold a game to it: `{"report": "draw.board_ms.p95", "op": "<", "value": 30}`. The estimate is about 18.3 us for each
polygon, line, glow or puff and 0.041 us a pixel, fitted to five of Ridgeback's scenes against rough times from an
ESP32-S31 board (the ESP-Mosaico). It is a rough guide, not a measurement: on a scene left out of the fit it is about
9 ms off, and it puts Ridgeback's slowest views (38 ms on the board) at 25 to 30 ms, so a frame under the budget here
can still be over it on a chip. It counts only what the engine draws: pixels a game writes in its own loops, such as
the `minimal` template's `water()` rows, are not in it. To measure, run a game on a chip: `examples/esp32/bench`
times its scenes there.

A project's `lampwork.json` records the checkout relative to the project, and its README and AGENTS.md name commands as
`lampwork <command>`, so a project names no folder of this machine's; only `.mcp.json` (left out of git by the project's
`.gitignore`) holds the checkout's absolute path. A project made by an installed lampwork records no checkout at all: it
builds against the sources of whichever lampwork runs it. Two builds of a project never share a build folder: the second
waits for the first (`build/<kind>.lock` names who holds it), and a build, run or check stopped by a signal or a timeout
stops the programs it started (each runs in a process group of its own).

## Installing it without a clone

The repository is also a Python package ([pyproject.toml](../../pyproject.toml)): the command line and the MCP server,
with a copy of what a game's build reads from Lampwork (the engine, the ESP32 runtime, the board glue, the runner,
`cmake/`), the templates, and the pages and headers `lampwork docs` serves. Installed, `lampwork` is a command on
`PATH`; uvx runs it with nothing installed, which is how an MCP client can start the server without a clone:

```sh
uv tool install git+https://github.com/gkostadinov/lampwork@v0.1.0            # or pipx install, or pip install, the same URL
uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp     # no install: uv's cache holds it
```

Both need git, and uvx needs uv. Building games still needs CMake and a C++17 compiler (and ESP-IDF for a board): the
package brings only the Python side and the sources. An installed lampwork works as a checkout's does, with two
differences. `lampwork new` records no checkout in `lampwork.json`, so the project builds against the sources of
whichever lampwork runs it, and still builds after an upgrade or after uv empties its cache. And it writes `.mcp.json`
only when a `lampwork` command on `PATH` will last: uvx runs one from uv's cache, which can be emptied, so a project
made through uvx gets none, and `lampwork new` says so.

## The MCP server

`python3 tools/lampwork mcp` speaks the Model Context Protocol on stdin and stdout. `lampwork mcp --setup [CLIENT]`
prints what each MCP client needs to start it, with this lampwork's command filled in (`--uvx`: the line that needs no
clone), as a command to run or a block to paste; it never changes a client's settings.
[docs/mcp.md](../../docs/mcp.md) has each client's setup, an example session and troubleshooting. A generic MCP
client's configuration (the path is your Lampwork checkout's):

```json
{
  "mcpServers": {
    "lampwork": {
      "command": "python3",
      "args": ["/path/to/lampwork/tools/lampwork", "mcp"]
    }
  }
}
```

On Windows use `"command": "py", "args": ["-3", "C:/path/to/lampwork/tools/lampwork", "mcp"]`. `lampwork new`
writes this file as `.mcp.json` in each new project, so a client that reads a project's `.mcp.json` starts the server
in the project's folder. Every tool takes `project`, the game's folder; its default is the server's `--project DIR`,
else the `LAMPWORK_PROJECT` environment variable (set it under `"env"` in the configuration), else the server's working
folder.

| Tool | What it does |
|---|---|
| `lampwork_new` | makes a project (`project`, `name`, `id`, `template`) |
| `lampwork_build` | builds it (`sanitize`, `clean`), or for a board (`board`, `target`, `installer`) |
| `lampwork_run` | plays a scenario (`scenario`, `input`, `seconds`, `seed`, `view`, `capture`, `sanitize`, `image`) |
| `lampwork_check` | runs the checks (`full`, `only`, `image`) |
| `lampwork_docs` | reads a page or searches the headers (`page`, `query`, `limit`); read-only |

Each tool calls the same Python code as its command and answers with:

- `structuredContent`: the command's `--json` result, described by the tool's `outputSchema`;
- a text summary that leads with what matters: the first compiler error and its hint, the failed expectations or
  checks and how to see them again;
- for `lampwork_run` and `lampwork_check`, the contact sheet as a PNG image (`image: false` leaves it out);
- the result as JSON text too, for clients that don't read `structuredContent` (not for `lampwork_docs`, whose text
  is the whole result).

A failure in the game (a build error, a crash, a failed expectation or check) or a wrong argument is a tool result
with `isError: true`, so the agent can read it and fix the game. An unknown tool or a malformed request is a
JSON-RPC error.

There is a prompt, `new_game` (arguments `idea` and an optional `name`), that walks an agent through the loop, and the
docs as resources: `lampwork://docs/<page>` for each page and `lampwork://headers/<file>` for each public header.
`lampwork docs --page mcp-tools` lists every argument of each tool, from the code.

### Protocol

- Transport: stdio, JSON-RPC 2.0, one message a line. Only protocol messages go to stdout; the server's notes go to
  stderr, and so does anything else in the process that would write to stdout. Programs it starts read nothing from
  its stdin.
- Versions: `2026-07-28` is served statelessly: each request carries
  `io.modelcontextprotocol/protocolVersion` and `io.modelcontextprotocol/clientCapabilities` in `params._meta` (a
  request without them is answered with -32602), and results carry `resultType`, the server's identity in `_meta`,
  and caching hints on lists. `server/discover` lists the versions, capabilities and instructions. `2025-11-25`,
  `2025-06-18` and `2025-03-26` clients open with `initialize`; the server answers with the version they asked for, or
  `2025-11-25` when it doesn't know theirs, and serves their later requests by it. A request naming an unknown version
  in `_meta` gets -32022 with the supported list.
- `ping` is answered for the older versions (2026-07-28 has none). `subscriptions/listen` is acknowledged with no
  notification types, since nothing the server lists changes while it runs.
- Tool calls run one at a time, in order, on a worker thread, so the server keeps answering (a cancellation, a docs
  search, the lists) while a build runs. `notifications/cancelled` drops a call that hasn't started, and stops one
  that has, with the programs it started (the build tool and compilers, the runner); neither is answered.
- Shutdown: the end of its input is the client going away: the server drops the calls that haven't started, stops
  the running one and its programs, and exits. SIGTERM (and SIGHUP; CTRL_BREAK on Windows) does the same before the
  server exits, so a client that escalates to signals leaves nothing building.
- Not offered: logging, completions, resource subscriptions, list-changed notifications, progress notifications,
  pagination (every list fits on one page) and batches.

## Tests

```sh
python3 -m unittest discover -s tools/lampwork/tests -t tools   # unit tests: no build, under a second
python3 tools/lampwork/tests/end_to_end.py                      # the command line, end to end, every template
python3 tools/lampwork/tests/mcp_end_to_end.py                  # the MCP server over stdio, both protocol eras
```

From a CMake build of the checkout, `ctest` runs them as `lampwork_cli_unit`, `lampwork_cli_end_to_end` and
`lampwork_mcp_end_to_end`. The end-to-end tests make projects in a temporary folder; `--work DIR` and `--keep` keep
them to look at. The command line's makes a project from each template, builds it once, runs its smoke scenario and
checks it (`--template NAME` for fewer); the MCP server's makes one from each, and builds only the default.

## The code

| Module | What it holds |
|---|---|
| `cli.py` | the command line: parsing, dispatch, output |
| `project.py` | `lampwork.json`, and finding a project |
| `new.py`, `templates/` | `lampwork new` and its templates |
| `build.py`, `diagnostics.py` | building with CMake, and reading the compiler's messages |
| `scenario.py`, `expect.py` | scenarios and `--input` turned into the runner's script, and expectations |
| `run.py`, `checks.py` | runs and checks |
| `docs.py` | the pages, and the header search |
| `mcp_server.py` | the MCP protocol on stdio |
| `mcp_tools.py`, `mcp_prompts.py`, `mcp_resources.py` | the MCP tools, prompt and resources |
| `mcp_setup.py` | `lampwork mcp --setup`: each MCP client's setup for the server |
| `images.py`, `schema_check.py` | the contact sheet made small for an image block, and a small JSON Schema checker |
