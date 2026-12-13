<!-- SPDX-License-Identifier: Apache-2.0 -->
# Changelog

What changes in each version of Lampwork. The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and versions follow [Semantic Versioning](https://semver.org/spec/v2.0.0.html). The engine, the ESP32 runtime and the
`lampwork` command share one version (each component's `idf_component.yml`, and `VERSION` in
`tools/lampwork/__init__.py`).

## [Unreleased]

## [0.1.1] - 2026-12-13

Lampwork on PyPI and in the ESP Component Registry.

### Added

- **On PyPI:** `pip install lampwork` (or `uv tool install lampwork`, `pipx install lampwork`) installs the command
  and the MCP server, with the engine's sources, the templates and the docs.
- **In the ESP Component Registry:** `gkostadinov/lampwork` (the engine) and `gkostadinov/lampwork_esp32` (the
  ESP32 runtime, which brings the engine). A board's glue still comes by git.
- **A publish workflow** (`.github/workflows/publish.yml`): a release published on GitHub checks that its tag and
  every version agree, then uploads the package to PyPI and both components to the registry by trusted publishing,
  with no tokens stored anywhere.

### Changed

- The no-clone line is `uvx lampwork@0.1.1 mcp`: uv downloads the package from PyPI, so it needs neither git nor a
  build. `lampwork mcp --setup --uvx` and the Cursor and VS Code buttons give the same line.

## [0.1.0] - 2026-12-11

The first version: the engine taken out of [Ridgeback](https://github.com/gkostadinov/ridgeback) with its history.
Tagged v0.1.0 on GitHub; nothing is in the ESP Component Registry or on PyPI yet.

### Added

- **The engine** (`components/lampwork`), C++17 with standard headers only: a camera and meshes drawn as
  flat-shaded polygons in software into a 240 x 240 RGB565 frame (another size per build), light and fog, a sky with
  clouds and weather, land from a height function, models built in code from convex parts, effects (dust, smoke,
  spray, tracks, snow), glows and decals, a lit ball, a four-wheel vehicle, a 48 kHz mixer, and the default HUD and
  sound every host shares. Nothing is allocated while a game plays. It builds as an ESP-IDF component and as a plain
  CMake library.
- **The ESP32 runtime** (`components/lampwork_esp32`): sends each frame to the panel in DMA chunks, paces the game at
  30 frames a second and eases off when the chip is hot, runs the speaker, touch and tilt, saves to NVS, and logs a
  profile line.
- **Board glue** for the ESP-Mosaico (ESP32-S31), where Lampwork has run, and the ESP32-S3-BOX-3, whose glue has never
  been compiled; and a headless ESP32-P4 build, which builds and has not run on a chip.
- **The `lampwork` command line** (`tools/lampwork`, Python 3.9 or later, standard library only): `new` makes a game
  from one of four templates (`minimal`, `drive`, `roll`, `explore`), `build` compiles it with errors as
  `file:line: message` and hints, `run` plays scenarios headless with expectations and a contact sheet, `check` runs
  the checks a finished game passes, `docs` reads the pages and searches the headers, `play` opens a window, and
  `build --board` makes the game an ESP-IDF app and builds it. Every command takes `--json`.
- **An MCP server** (`lampwork mcp`): the commands as five tools that return the contact sheet as an image, a
  `new_game` prompt, and the docs and headers as resources, over stdio for MCP 2026-07-28 and the three versions
  before it. `lampwork mcp --setup` prints the setup for Claude Code, Claude Desktop, Cursor, VS Code and the
  Copilot CLI, Codex CLI, Antigravity CLI, Gemini CLI, Windsurf and Zed. `.cursor/mcp.json` and `.vscode/mcp.json`
  start it for work on this checkout.
- **A Python package** (`pyproject.toml`) that carries the engine's sources, so
  `uvx --from git+https://github.com/gkostadinov/lampwork lampwork mcp`, `uv tool install`, `pipx` and `pip` run the
  command and the server with no clone.
- **The headless runner and the SDL2 player** every game is built with (`tools/runner`, `lampwork_add_game()`).
- **Examples** (`hello`, `model`, `drive`) and a bench that measures them on a chip.
- **Docs**: [getting started](docs/getting-started.md), the [game contract](docs/game-contract.md),
  [how it works](docs/how-it-works.md), [boards](docs/board.md), [coding agents](docs/agents.md),
  [the MCP server](docs/mcp.md) and [questions](docs/faq.md); `AGENTS.md`, `llms.txt` and an Agent Skill for coding
  agents.
- **CI** (`.github/workflows/ci.yml`): the desktop build with warnings as errors and CTest on Linux and macOS, the
  sanitizers, the Python tests on 3.9 and the newest 3.x, the installed package through pip and uvx, and ESP-IDF builds
  for the ESP32-P4.

### Measured

On one ESP-Mosaico (ESP32-S31 at 320 MHz, ESP-IDF 6.2, December 2026): the `drive` example played at 29.7 to 29.9
frames a second against a cap of 30, and Ridgeback, built on the engine, at 24 to 30 (29 to 30 in most places). Nothing merged after
2026-12-08 has run on a chip yet.

[Unreleased]: https://github.com/gkostadinov/lampwork/compare/v0.1.1...HEAD
[0.1.1]: https://github.com/gkostadinov/lampwork/releases/tag/v0.1.1
[0.1.0]: https://github.com/gkostadinov/lampwork/releases/tag/v0.1.0
