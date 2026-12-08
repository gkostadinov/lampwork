# Notes for coding agents

This checkout is the Lampwork 3D Engine (`components/lampwork/`, C++17, games for ESP32 boards that also build and run
on a desktop) and its tools (`tools/lampwork`, `tools/runner`).

To make a game, make a project outside the checkout and work in its loop:

```sh
bin/lampwork new ../my_game --name "My Game" --template minimal   # or drive, roll, explore: the nearest
cd ../my_game        # then read AGENTS.md and game/<id>.cpp there
lampwork build       # fix the first error first
lampwork run         # look at runs/smoke/sheet.png: is the scene what you meant?
lampwork check       # a game is done when this passes, with --full too
```

`lampwork` is `bin/lampwork` here (put the folder on PATH), or `python3 tools/lampwork`. MCP clients get the same
commands as tools from `python3 tools/lampwork mcp` (`lampwork docs --page mcp`).

Look the engine's API up instead of guessing: `lampwork docs` lists the pages and headers, `lampwork docs --query
WORDS` searches the headers' declarations and comments, and `--page scenarios`, `--page checks` and `--page cli`
explain the scenario format, the checks and every option.
