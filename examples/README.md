# Examples

Three small games, each a `lampwork::Game` in a library of its own:

| Example | What it shows |
|---|---|
| [`hello`](hello/README.md) | The smallest complete scene: a sky, hills of value noise in the haze, a flying camera |
| [`model`](model/README.md) | The model API: a cottage built from parts, with decals and an outline, turning in the sun |
| [`drive`](drive/README.md) | A four-wheel vehicle on open land, with dust, tracks and engine sound |

`examples.h` lists them by name (`lampwork_examples`), for the checks, the ESP32 apps and the desktop tools.

## On the desktop

The build makes two programs for each example, as `lampwork_add_game()` does for any game
(`cmake/LampworkGame.cmake`):

- `<name>_play`: a window to play it in (when SDL2 is found). The arrow keys steer; `--help` lists the other keys.
- `<name>_run`: the headless runner. It plays a script (its format is at the top of `tools/runner/script.cpp`) and
  writes `report.json`, PNGs of the frames the script captures, a contact sheet and a hash of every frame.

Each example's `bench.script` plays the bench's scene of it ([`esp32/bench`](esp32/bench/README.md)) and captures
a frame every 2 s. CTest plays each one, and the checks (`tests`) run the examples too.

```sh
cmake -S . -B build -G Ninja && cmake --build build
build/examples/drive_play                                                    # a window
build/examples/drive_run examples/drive/bench.script --out build/runs/drive  # headless: build/runs/drive/
(cd build && ctest)                                                          # the checks
```

## On an ESP32

[`esp32`](esp32/README.md) has the ESP-IDF projects that build the same sources, unchanged, for a chip:

- [`esp32/games`](esp32/games/README.md): one of the examples on a board (the ESP-Mosaico; the ESP32-S3-BOX-3
  written but not built yet), steered by tilt or touch, with its HUD and sounds.
- [`esp32/bench`](esp32/bench/README.md): the examples as fixed scenes, timed as fast as the chip goes, on a board
  or headless on any chip, a JSON line per scene. Lampwork's numbers come from it: on its second run, on the
  ESP-Mosaico, hello 25.7, model 26.1 and drive 29.9 frames a second.
