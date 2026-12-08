# drive

A four-wheel vehicle on open land: rolling hills of dry dirt with patches of
grass.

- Input: x steers, y drives. Against the way it rolls, y brakes, then backs. In
  demo mode a pilot drives a wide, weaving loop.
- What it shows:
  - `Vehicle`: a rigid body on four sprung wheels, on a world that says how
    high the ground is, how it grips and how it drags (`VehicleWorld`).
  - `VehicleFx`, `Fx` and `Tracks`: dust from the dirt, turf from the grass,
    tracks behind the wheels, and dust settling on the body (a `ModelShader`
    of its own).
  - The body built once with the model API, and the wheels added each frame
    at their turn and steer (`ModelFrame`, `add_wheel`).
  - A chase camera, and the land's lit colours kept per cell (`CellCache`).
  - Sound: the engine's revs and load go to the host in the HUD
    (`Hud::engine`), with events for the engine starting (`EV_CRANK`) and a
    hard landing (`EV_THUD`). The host's `Mixer` plays them.

The HUD line shows the speed in km/h.

To use it, link `lampwork_drive` and call `make_drive()` (`drive.h`). To play it
on the desktop, in a window, or to run the bench's scene of it headless
(`bench.script`: 12 s driving ahead and weaving, a frame captured every 2 s):

```sh
cmake -S . -B build -G Ninja && cmake --build build
build/examples/drive_play
build/examples/drive_run examples/drive/bench.script --out build/runs/drive
```

To run it on a board, steered by tilt or touch: [`examples/esp32/games`](../esp32/games/README.md).
