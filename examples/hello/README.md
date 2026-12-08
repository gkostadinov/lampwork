# hello

The smallest complete Lampwork scene, in about 100 lines: a sky with the sun,
clouds and far ridges, hills of value noise that fade into the haze, and a
camera flying over them.

- Input: x turns, y flies ahead or back. In demo mode the camera flies slowly by
  itself.
- What it shows: `Game`, `Sky` with a ridge profile, `Heightfield`, `Light` with
  fog, `in_view()` and `Scene` for drawing far to near.

To use it, link `lampwork_hello` and call `make_hello()` (`hello.h`). To play it
on the desktop, in a window, or to run the bench's scene of it headless
(`bench.script`: 10 s flying ahead and weaving, a frame captured every 2 s):

```sh
cmake -S . -B build -G Ninja && cmake --build build
build/examples/hello_play
build/examples/hello_run examples/hello/bench.script --out build/runs/hello
```

To run it on a board, steered by tilt or touch: [`examples/esp32/games`](../esp32/games/README.md).
