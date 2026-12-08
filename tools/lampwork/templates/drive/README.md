# Template Title

What the game is and how it plays (write this). Started from Lampwork's `drive` template: a buggy racing the clock
over rolling hills, from one chequered flag to the next.

Controls: x steers; y drives (held against the way the buggy rolls, it brakes, then backs up); the action puts a
rolled or stuck buggy back on its wheels. Each flag adds time; when the clock runs out, the run is over.

## Build and play

You need CMake 3.19 or later, a C++17 compiler, Python 3.9 or later and, for the window, SDL2. `lampwork` is
`bin/lampwork` in your Lampwork checkout (put that folder on PATH), or `python3 <checkout>/tools/lampwork`.

```sh
lampwork build       # build/desktop/
lampwork run         # plays scenarios/smoke.json into runs/smoke/
lampwork run flags   # the bot drives the course for 50 s
lampwork play        # opens a window
lampwork check       # determinism, allocations, the HUD's limits and more
```

`lampwork.json` names the game's sources and the Lampwork checkout it builds against (`lampwork_dir`, relative to
this folder); the `LAMPWORK_DIR` environment variable overrides it.
