# Template Title

A game made with the Lampwork 3D Engine: a small boat on a lake at dusk, gathering floating lanterns before night
falls. Steer with x, throttle with y, and use the action for a burst of speed; each lantern scores and gives back a
little daylight.

## Build and play

You need CMake 3.19 or later, a C++17 compiler, Python 3.9 or later and, for the window, SDL2.

```sh
python3 @LAMPWORK_DIR@/tools/lampwork build   # build/desktop/
python3 @LAMPWORK_DIR@/tools/lampwork run     # plays scenarios/smoke.json into runs/smoke/
python3 @LAMPWORK_DIR@/tools/lampwork play    # opens a window
python3 @LAMPWORK_DIR@/tools/lampwork check   # determinism, allocations, the HUD's limits and more
```

`lampwork.json` names the game's sources and the Lampwork checkout it builds against; the `LAMPWORK_DIR`
environment variable overrides it.
