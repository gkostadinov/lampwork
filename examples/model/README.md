# model

A cottage built from parts with the model API, lit by the sun and turning on a
lawn.

- Input: x turns it faster or back the other way, y raises or lowers the
  camera. In demo mode it turns by itself.
- What it shows:
  - `Model`: boxes, a roof swept from its gable outline (`loft_x`), a bush from
    a point cloud (`hull`), and a TV aerial drawn by a callback (`special`).
  - Detail printed on faces (`decal`): the door, windows with glazing bars,
    round gable windows, the mailbox slot.
  - `draw_model()` with a `ModelShader` and a dark outline round the shape (a
    W x H mask).
  - A soft shadow under it (`Camera::tint_world`).

The HUD line counts the model's parts, faces and decals.

To use it, link `lampwork_model` and call `make_model()` (`model.h`). To play it
on the desktop, in a window, or to run the bench's scene of it headless
(`bench.script`: 8 s of its demo, a frame captured every 2 s):

```sh
cmake -S . -B build -G Ninja && cmake --build build
build/examples/model_play
build/examples/model_run examples/model/bench.script --out build/runs/model
```

To run it on a board, steered by tilt or touch: [`examples/esp32/games`](../esp32/games/README.md).
