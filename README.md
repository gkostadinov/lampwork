# Lampwork 3D Engine

3D games for the ESP32, in plain C++17.

Work in progress: the first release (v0.1) is being put together. The engine's
history comes from [Ridgeback](https://github.com/gkostadinov/ridgeback), the
open-world off-road game it grew up in.

## Make a game

You need Python 3.9 or later, CMake 3.19 or later and a C++17 compiler (and SDL2 for a window). From this checkout:

```sh
bin/lampwork new ../my_game --name "My Game"   # a project from a template, next to the checkout
cd ../my_game
lampwork build                                 # with bin/ on PATH, or python3 <checkout>/tools/lampwork
lampwork run                                   # then look at runs/smoke/sheet.png
lampwork check                                 # the checks a finished game passes
```

The template is a small game that works, to change into yours: `minimal` (the default, a boat gathering lanterns),
`drive` (a buggy on hills), `roll` (a marble rolled by tilting) or `explore` (a walk with no score); pick one with
`--template`, and `lampwork new --help` says what each shows of the engine.

Coding agents can use the same commands as MCP tools: configure an MCP client with
`{"mcpServers": {"lampwork": {"command": "python3", "args": ["<checkout>/tools/lampwork", "mcp"]}}}` (each new project
gets one as `.mcp.json`). [tools/lampwork/README.md](tools/lampwork/README.md) describes the command line and the MCP
server; `lampwork docs` lists the docs pages and the engine's headers, and `lampwork docs --query WORDS` searches them.

For a board, `lampwork build --board` makes the game an ESP-IDF app for the ESP-Mosaico (or `--target esp32p4`,
`esp32s3`) and builds it when ESP-IDF is set up in the shell. It never flashes: [docs/board.md](docs/board.md) says
how to put the build on the board, and what has run there.

## Start here

- [`examples/README.md`](examples/README.md): the example games on the
  desktop, how to build them with CMake, and Lampwork's checks (CTest).
- [`examples/esp32/README.md`](examples/esp32/README.md): the same examples
  on a board, and the bench.
- [`boards/README.md`](boards/README.md): the boards Lampwork knows, and how
  to describe your own.
- [`components/lampwork_esp32/README.md`](components/lampwork_esp32/README.md):
  the ESP32 runtime that runs a game on a chip.
- [`components/lampwork/README.md`](components/lampwork/README.md): the
  engine as a component of your own project.
- [`tools/lampwork/README.md`](tools/lampwork/README.md): the `lampwork`
  command line and its MCP server, for people and coding agents.

## Where it stands

| Where | State |
|---|---|
| Desktop (CMake) | builds; the checks pass (CTest) |
| ESP32-S31 (ESP-Mosaico) | built with ESP-IDF 6.2; run on one board, installed by its installer: drive at 29.7-29.9 frames a second, the bench's scenes at 25.7-29.9 |
| ESP32-P4 (no board: headless) | built with ESP-IDF 6.2; not yet run on a chip |
| ESP32-S3 (ESP32-S3-BOX-3) | its board glue written, never compiled |

Nothing is published yet: no release tag, nothing in the ESP Component
Registry. Until v0.1.0 is, clone this repository and use its folders, as the
examples do.
