# Template Title

What the game is and how it plays (write this). Started from Lampwork's `roll` template: a marble on an island
floating high over the sea, rolled by tilting, gathering gems.

Controls: tilt (x and y, held: on a board, the device itself) rolls the marble; the action makes it hop. Each gem
scores, and a whole set gathered brings the next, one gem more. Roll off the edge and the run is over; the best score
is kept.

## Build and play

You need CMake 3.19 or later, a C++17 compiler, Python 3.9 or later and, for the window, SDL2. `lampwork` is the
lampwork command: `bin/lampwork` in a Lampwork checkout (put that folder on PATH), or the installed command.

```sh
lampwork build       # build/desktop/
lampwork run         # plays scenarios/smoke.json into runs/smoke/
lampwork run gems    # the bot rolls from gem to gem for 40 s
lampwork play        # opens a window
lampwork check       # determinism, allocations, the HUD's limits and more
```

`lampwork.json` names the game's sources and, when a Lampwork checkout made the project, that checkout (`lampwork_dir`,
relative to this folder); without one, the game builds against the sources of whichever lampwork runs it. The
`LAMPWORK_DIR` environment variable overrides both.
