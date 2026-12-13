# Contributing to Lampwork

Bug reports, fixes and new parts are welcome, as issues and pull requests on GitHub. This page lists the checks to run
before sending a change, and what CI runs on it. [AGENTS.md](AGENTS.md) has the same checks, with the engine's rules
(portable C++17, no allocation while a game plays, determinism, per-call cost) and the steps for adding an engine
feature: read it before changing the engine.

## Before you send a change

From the checkout, with CMake 3.19 or later, a C++17 compiler (GCC or Clang), Ninja and Python 3.9 or later. SDL2 is
optional: without it the build leaves out the player and its test. `build/` is ignored by git.

```sh
cmake -S . -B build -G Ninja -DLAMPWORK_STRICT=ON && cmake --build build   # no warnings: they are errors
(cd build && ctest)                                                        # 13 tests (12 without SDL2)
python3 -m unittest discover -s tools/lampwork/tests -t tools
ruff check --config tools/quality/ruff.toml tools
```

- `LAMPWORK_STRICT` turns on the engine's own warnings, as errors, as the examples, the tools and the checks always
  have theirs. It is off by default, so a new compiler's warning in the engine never stops a game's build.
- Format the Python files you changed with `ruff format --config tools/quality/ruff.toml FILES`, and run the hooks in
  `.pre-commit-config.yaml` on the files you changed (`pre-commit run --files FILES`): whitespace and line endings,
  astyle for C and C++, ruff, and detect-secrets.
- After an engine change, build with the sanitizers and run the checks there too:
  `cmake -S . -B build-asan -G Ninja -DLAMPWORK_SANITIZE=ON && cmake --build build-asan && (cd build-asan && ctest)`.
- When anything the board compiles changes (`components/`, `boards/`, `examples/esp32/`, or the examples' sources),
  build the ESP32 projects too, with ESP-IDF 6.2 or later and its environment set up (`. "$IDF_PATH/export.sh"`).
  `tools/ci/esp_idf_build.sh` builds one from a fresh build folder with ldgen's mapping check on, then checks that
  Lampwork's sources gave no warnings and that the engine's hot code is in IRAM:

  ```sh
  tools/ci/esp_idf_build.sh --all-hot examples/esp32/games esp32s31 build/games-esp32s31   # the ESP-Mosaico
  tools/ci/esp_idf_build.sh --all-hot examples/esp32/bench esp32p4 build/bench-esp32p4     # headless
  ```

  Options after the build folder go to `idf.py`. The projects' READMEs give their other configurations, such as the
  board's installer ([examples/esp32/games](examples/esp32/games/README.md)).
- Don't run `idf.py flash` on the ESP-Mosaico: it writes over the board's bootloader and partition table. Install a
  build through the board's installer instead ([docs/board.md](docs/board.md)).
- A new file that a game's build or `lampwork` reads goes into `pyproject.toml`'s package data as well, so an
  installed lampwork has it ([AGENTS.md](AGENTS.md#before-each-commit)).
- A change to what a user does or sees gets a line in [CHANGELOG.md](CHANGELOG.md) under Unreleased, and a page it
  changes stays true: [docs/getting-started.md](docs/getting-started.md) shows real output, and
  [docs/mcp.md](docs/mcp.md) each client's setup (`lampwork mcp --setup` prints it from the code).
- A release moves Unreleased in [CHANGELOG.md](CHANGELOG.md) under the new version, sets it in `VERSION`
  (`tools/lampwork/__init__.py`), `CMakeLists.txt` and every `idf_component.yml`, and moves the version in the
  docs' uvx lines (a test checks them against `VERSION`). Publishing its GitHub release runs
  `.github/workflows/publish.yml`, which checks the versions agree with the tag, then uploads the package to PyPI
  and the engine and the runtime to the ESP Component Registry, by trusted publishing (no tokens).
- An engine change must not move a pixel of what an existing call draws.
  [Ridgeback](https://github.com/gkostadinov/ridgeback) plays on this engine, and its frames are checked against its
  own engine's ([AGENTS.md](AGENTS.md#ridgeback-must-not-change)). That check needs a Ridgeback checkout, and the
  maintainer runs it. If a change to existing output is the point, say so in the pull request, and why.

## What CI runs

[.github/workflows/ci.yml](.github/workflows/ci.yml), on each push to `main` and each pull request:

| Job | What it runs |
|---|---|
| Desktop | the build above with `LAMPWORK_STRICT`, and CTest: on Linux with GCC and SDL2, and on macOS with Apple Clang and no SDL2 |
| Sanitizers | the `LAMPWORK_SANITIZE` build and CTest, on Linux with GCC |
| Python | the `lampwork` command's unit tests on Python 3.9 and on a current 3.x, and ruff |
| Installed package | `pip install .` into a virtual environment, then the command line's and the MCP server's end-to-end tests through the installed `lampwork`, and the MCP server's again through `uvx --from` the checkout, on Linux |
| ESP-IDF | in Espressif's `espressif/idf:v6.0` image, for the ESP32-P4 (headless): the bench, and Spin (the runtime's build check) in both its configurations, each through `tools/ci/esp_idf_build.sh` |

CI does not build for the ESP32-S31 yet. The chip needs ESP-IDF 6.2, where it is a preview target, and Lampwork's
board builds have used ESP-IDF's master branch at 6.2, not a release; its builds go into CI once there is a release
image of 6.2 to pin. CI runs nothing on a chip, and it does not run the Ridgeback check.

## Commits

- One change a commit, with the checks above passing.
- A commit message is one sentence in the present tense that says what is now true. For example: "Model::hull orders
  each face's corners by angles worked out once, so no face comes out crossed under -ffast-math".

Lampwork is under the Apache License 2.0 ([LICENSE](LICENSE)). As its section 5 says, a contribution you send is
under the same licence unless you say otherwise.
