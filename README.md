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

To put a game on an ESP32 board, give it an ESP-IDF app made from `examples/esp32/games`:
[docs/board.md](docs/board.md) says how.
