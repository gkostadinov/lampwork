# Examples

Three small games, each a `lampwork::Game` in a library of its own:

| Example | What it shows |
|---|---|
| [`hello`](hello/README.md) | The smallest complete scene: a sky, hills of value noise in the haze, a flying camera |
| [`model`](model/README.md) | The model API: a cottage built from parts, with decals and an outline, turning in the sun |
| [`drive`](drive/README.md) | A four-wheel vehicle on open land, with dust, tracks and engine sound |

`examples.h` lists them by name (`lampwork_examples`), for the desktop's player and the checks.

## On the desktop

`tools/play` (`lampwork-play`) runs one headless with a scripted input or its demo for a set time, writes a frame
as a PNG every few seconds and prints a line with its average step and render times. Each example's README shows a
run. The checks (`tests`) run them too.

```sh
cmake -S . -B build -G Ninja && cmake --build build
build/tools/play/lampwork-play drive --seconds 12 --every 2 --input weave
ctest --test-dir build    # the checks
```

## On an ESP32

[`esp32`](esp32/README.md) has the ESP-IDF projects that build the same sources, unchanged, for a chip:

- [`esp32/games`](esp32/games/README.md): one of the examples on a board (the ESP-Mosaico; the ESP32-S3-BOX-3
  written but not built yet), steered by tilt or touch, with its HUD and sounds.
- [`esp32/bench`](esp32/bench/README.md): the examples as fixed scenes, timed as fast as the chip goes, on a board
  or headless on any chip, a JSON line per scene. Lampwork's numbers will come from it (none yet: on its one run, on
  the ESP-Mosaico, its lines didn't reach the host).
