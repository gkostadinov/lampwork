# Notes for coding agents working on Lampwork itself

This repository is the Lampwork 3D Engine: a C++17 engine for 3D games on the ESP32 (`components/lampwork`), its
ESP32 runtime and board glue, and the desktop tools that make, build, run and check games. These notes are for work
on Lampwork itself.

To make a game with Lampwork, read [docs/agents.md](docs/agents.md) instead (`bin/lampwork docs --page agents`). Make
the game's project outside this checkout (`bin/lampwork new ../my_game --name "My Game"`) and work there.

## Layout

```text
components/lampwork/        the engine: 29 .h and .cpp files side by side, C++17 and standard headers only; an
                            ESP-IDF component (idf_component.yml, Kconfig, iram.lf.in) and a plain CMake library
components/lampwork_esp32/  the ESP32 runtime (include/, src/): the panel's sender, the game task, sound, input,
                            NVS saves, the profile line and the boot self-check; test_apps/spin, its build check
boards/                     board glue: lampwork_board_esp_mosaico, lampwork_mosaico_iris (the board's installer),
                            lampwork_board_esp_box_3 (never compiled)
examples/                   hello, model and drive for the desktop; esp32/games and esp32/bench, the ESP-IDF
                            projects that run them on a chip
tests/                      lampwork_check.cpp: every example run headless and checked, at 240 x 240 and 320 x 240
tools/lampwork/             the lampwork command and its MCP server (Python 3.9 or later, standard library only),
                            mcp_setup.py (lampwork mcp --setup), the four templates, and their tests
tools/runner/               the headless runner and the SDL2 player a game is built with (lampwork_game.h)
tools/media/                make_media.py: the pictures in docs/media, from the engine's own frames
tools/quality/              the astyle and ruff settings the hooks use
tools/ci/                   esp_idf_build.sh: an ESP-IDF build of a project here, checked by idf_check.py
.github/workflows/ci.yml    CI: these gates on GitHub's runners (CONTRIBUTING.md, "What CI runs")
cmake/LampworkGame.cmake    lampwork_add_game()
bin/                        lampwork and lampwork.cmd, the command's launchers
pyproject.toml              the lampwork command as a Python package, carrying what a game's build reads from here
.cursor/, .vscode/          mcp.json: this checkout's MCP server, for agents working here in Cursor or VS Code
docs/, skills/, llms.txt    the docs (docs/README.md is their index), the Agent Skill for making games, the index for
                            language models
CHANGELOG.md                what changes in each version (Keep a Changelog)
```

## Before each commit

From the checkout (`build/` is ignored by git):

```sh
cmake -S . -B build -G Ninja -DLAMPWORK_STRICT=ON && cmake --build build   # no warnings: they are errors
(cd build && ctest)                                                        # 13 tests (12 without SDL2)
python3 -m unittest discover -s tools/lampwork/tests -t tools
ruff check --config tools/quality/ruff.toml tools
```

- `LAMPWORK_STRICT` turns on the engine's own warnings, as errors, as CI builds it; our other code builds with
  `-Werror` always. A game's build leaves the option off.
- Format the Python files you changed with `ruff format --config tools/quality/ruff.toml FILES`.
- Run the hooks in `.pre-commit-config.yaml` on the files you changed: whitespace and line endings, astyle for C and
  C++ (`tools/quality/astyle.yml`), ruff, and detect-secrets.
- After an engine change, also build with the sanitizers and run the checks there:
  `cmake -S . -B build-asan -G Ninja -DLAMPWORK_SANITIZE=ON && cmake --build build-asan && (cd build-asan && ctest)`.
- When anything the board compiles changes (`components/`, `boards/`, `examples/esp32/`, or the examples' sources),
  also build `examples/esp32/games` and `examples/esp32/bench` with ESP-IDF 6.2 or later, each from a fresh build
  directory, with `LDGEN_CHECK_MAPPING=1` in the environment. Their READMEs give the commands. Then ldgen stops on a
  mapping entry it cannot find, such as an object renamed away from `iram.lf.in`. Expect no warnings in Lampwork's
  sources, and the engine's hot objects in `.iram0.text` in the map file. `tools/ci/esp_idf_build.sh` makes such a
  build and checks both, with ESP-IDF's environment set up:
  `tools/ci/esp_idf_build.sh --all-hot examples/esp32/games esp32s31 build/games-esp32s31` (more options after the
  build folder go to `idf.py`, such as the installer's `-D SDKCONFIG_DEFAULTS=...`).
- Never flash a board. Never run `idf.py flash` on the ESP-Mosaico: it writes over the board's bootloader and
  partition table. Build, say what was built, and leave installing it to the owner.
- A new file that a game's build or `lampwork` reads (a source, a header, a template's file, a docs page in a new
  folder) has to be in `pyproject.toml`'s package data too, or an installed lampwork lacks it:
  `tools/lampwork/tests/test_package.py` checks the main ones. `uv build --wheel` (or `pip wheel .`) and a look at the
  wheel's files show what an install gets.

## The engine's rules

- **Portable C++17.** Standard headers only in `components/lampwork`; anything that needs ESP-IDF belongs in
  `components/lampwork_esp32` or a board's glue. The engine builds the same on a desktop and on a chip.
- **No allocation while a game plays.** Storage is fixed: members and pools sized by constants (`Fx::MAX`,
  `Scene::MAX`, `ModelFrame`'s limits...). Setup may allocate (`Model::hull` uses a `std::vector` while it builds a
  part), but nothing that runs in `step()` or `render()` may. A new pool gets a constant, and a line in the pool list
  in [docs/game-contract.md](docs/game-contract.md#memory).
- **Determinism.** The same build, seed and input give the same frames, byte for byte. No clocks, no `rand()`, no
  mutable statics: randomness comes from a `lampwork::Rng` the caller seeds. The tools' checks (`deterministic`,
  `reset_after_demo`) and the Ridgeback check below rest on it.
- **Per-call cost.** On the ESP32-S31 code runs from flash or PSRAM through a 16 KB instruction cache, and the cost
  of each call, not of each pixel, bounds the drawing (`components/lampwork/iram.lf.in`). The objects that file maps
  (`lampwork_common`, `lampwork_3d`, `lampwork_terrain`, `lampwork_sky`, `lampwork_audio`) run from internal RAM:
  40,384 bytes of `.iram0.text` in the ESP32-S31 example builds. Keep inner loops in them. A new hot file goes into
  `iram.lf.in`; `lampwork build --board` reads that list to check a game's map (`tools/lampwork/board.py`). Watch
  what it adds to internal RAM.
- **The frame's size is a build setting.** Use `lampwork::W` and `H`, never 240. CTest builds everything again at 320
  x 240 (`lampwork_check_320x240`).
- **The headers are the reference.** `lampwork docs --query` searches their declarations and comments, so give each
  new declaration a comment that says what it does, in what units, and what it costs.

## Ridgeback must not change

[Ridgeback](https://github.com/gkostadinov/ridgeback) plays on this engine. Before an engine change lands, the owner
builds Ridgeback's game against `components/lampwork` (its `games_*.h` includes pointed at Lampwork's headers, and
`-Dgames=lampwork`), checks that its 24 demo frames are byte for byte those of Ridgeback's own engine, and runs
Ridgeback's 159 self-checks. That check lives outside this repository.

A change that moves one pixel of an existing call fails it. Add new behaviour so that it is opt-in: a new function, a
new parameter whose default keeps the old output, or a setting that is off by default. If a change to existing output
is the point, say so in the commit message and why. If you could not run the check, say that too.

## Adding an engine feature

1. Declare it in the header, with its comment. Keep the calls that exist as they are (see above).
2. Give it fixed storage, and nothing allocated per frame.
3. Use it in an example or a template, and check it: `tests/lampwork_check.cpp` for the engine, and a scenario with
   expectations for a template (`tools/lampwork/templates/<name>/scenarios/`).
4. Run the gates above, and the ESP-IDF builds when the board compiles it. If it is hot, see "Per-call cost".
5. Update the docs: the pool list and the contract in `docs/game-contract.md`, `docs/how-it-works.md`, and the
   README's "Features" for a new part. Until a board has run it, add it to the README's "Not yet run on a chip".

## Docs

- `lampwork docs` serves `README.md`, `AGENTS.md` and `docs/*.md` as pages named by their file's stem (and over MCP
  as `lampwork://docs/<name>`); `docs/README.md`, the docs' index, is `index`. A new page in `docs/` shows up there:
  add it to the index, and to [llms.txt](llms.txt).
- The pages for people start at [docs/getting-started.md](docs/getting-started.md) and
  [docs/faq.md](docs/faq.md); setting up the MCP server is [docs/mcp.md](docs/mcp.md), and
  `lampwork docs --page mcp-tools` is made from the server's code. A change to what a user does or sees goes into
  [CHANGELOG.md](CHANGELOG.md) under Unreleased.
- A number says where it came from: a run (which board, build and date) or a constant in the code. Board numbers come
  only from a chip. The desktop's board estimate is not one.
- To quote code, put `<!-- quote: path/to/file -->` on the line before the fenced block. The block must be the file's
  lines exactly: `tools/lampwork/tests/test_repo_docs.py` checks it, and checks that relative links and pictures
  resolve.
- `python3 tools/media/make_media.py --build build` makes `docs/media` again from a desktop build, the README's
  montage and the social preview included. It needs ImageMagick's `magick` (with WebP) and `ffmpeg`. Run it when
  the engine or the templates draw differently.
- Keep [docs/agents.md](docs/agents.md), [docs/getting-started.md](docs/getting-started.md),
  [skills/lampwork/SKILL.md](skills/lampwork/SKILL.md), [llms.txt](llms.txt) and the templates' own `AGENTS.md`
  (`tools/lampwork/templates/`) telling the same loop with the same commands. The output shown in
  getting-started.md is real: run the commands again when it changes.

## Commits

- A commit message is one sentence in the present tense that says what is now true. For example: "Model::hull orders
  each face's corners by angles worked out once, so no face comes out crossed under -ffast-math".
- Keep commits small, one change each, with the gates passing.
