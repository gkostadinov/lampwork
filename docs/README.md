<!-- SPDX-License-Identifier: Apache-2.0 -->
# Lampwork's docs

Lampwork is a 3D engine for ESP32 boards in plain C++17, drawn in software, with a command line and an MCP server that
make, build, run and check games on a desktop. These pages say how to use it; the engine's headers in
`components/lampwork` are its API reference, and `lampwork docs --query WORDS` searches them.
`lampwork docs --page NAME` reads any page here by its file's name (this one is `index`).

## Start here

| Page | For | What it holds |
|---|---|---|
| [getting-started.md](getting-started.md) | anyone new to Lampwork | what to install on each system, then a game from a template: build, run, the contact sheet, a change, the checks, a window, a board app |
| [faq.md](faq.md) | anyone with a question | why software rendering, frame size, speed, sound, saves, determinism, chips and boards, and troubleshooting |
| [../CHANGELOG.md](../CHANGELOG.md) | anyone updating | what changed in each version |

## Making games

| Page | For | What it holds |
|---|---|---|
| [game-contract.md](game-contract.md) | anyone writing a game | the rules a game keeps: the calls, the frame and its budget, memory, determinism, the HUD, what the checks test |
| [agents.md](agents.md) | a coding agent making a game, or a person directing one | the loop, scenarios, `inspect()`, contact sheets, the board's budget, the mistakes that come up |
| [mcp.md](mcp.md) | whoever sets up a coding agent | the MCP server: its tools, prompt and resources, setup for each client, an example session, troubleshooting |
| [../tools/lampwork/README.md](../tools/lampwork/README.md) | anyone using the command line | every command, the templates, installing it without a clone, the MCP protocol's details (`lampwork docs --page cli` and `--page mcp-tools` give the commands and the tools from the code) |

## Boards and the engine inside

| Page | For | What it holds |
|---|---|---|
| [board.md](board.md) | anyone putting a game on a board | `lampwork build --board`, each board's state, installing a build, and what never to run |
| [how-it-works.md](how-it-works.md) | anyone curious, or working on the engine | a frame through the engine and the ESP32 runtime, with measured numbers |
| [../components/lampwork/README.md](../components/lampwork/README.md) | anyone using the engine in a project of their own | the engine as an ESP-IDF component or a CMake library |
| [../boards/README.md](../boards/README.md), [../examples/README.md](../examples/README.md) | anyone porting or reading examples | the board glue, and the examples |

## Working on Lampwork itself

| Page | For | What it holds |
|---|---|---|
| [../AGENTS.md](../AGENTS.md) | a coding agent (or a person) changing Lampwork | the layout, the rules, the build and the checks |
| [../CONTRIBUTING.md](../CONTRIBUTING.md) | anyone sending a change | the checks to run first, and what CI runs |

For language models there is [llms.txt](../llms.txt), an index of these pages and the headers, and an Agent Skill in
[skills/lampwork/SKILL.md](../skills/lampwork/SKILL.md) with the loop in short.

## The pictures

The pictures in these pages are Lampwork's own frames, from runs with a fixed seed and input, made again by
`tools/media/make_media.py` ([AGENTS.md](../AGENTS.md#docs)). It also makes
[media/social-preview.png](media/social-preview.png), a picture for the repository's social preview (GitHub's
Settings, Social preview: 1280 x 640): the four templates, and the name in the engine's own bitmap font.
