# hello

The smallest complete Lampwork scene, in about 120 lines: a sky with the sun,
clouds and far ridges, hills of value noise that fade into the haze, and a
camera flying over them.

- Input: x turns, y flies ahead or back. In demo mode the camera flies slowly by
  itself.
- What it shows: `Game`, `Sky` with a ridge profile, `Heightfield`, `Light` with
  fog, `in_view()` and `Scene` for drawing far to near.

To use it, link `lampwork_hello` and call `make_hello()` (`hello.h`). To watch it
on the desktop:

```sh
cmake -S . -B build -G Ninja && cmake --build build
build/tools/play/lampwork-play hello --seconds 10 --every 2 --input weave
```

To run it on a board, steered by tilt or touch: [`examples/esp32/games`](../esp32/games/README.md).
