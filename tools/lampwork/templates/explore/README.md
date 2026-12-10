# Template Title

What the game is and how it plays (write this). Started from Lampwork's `explore` template: a calm walk through a
valley at golden hour, finding the five landmarks that stand in it. There is no score and no end.

Controls: y walks (back to step back), x turns; the action, or the Journal button, opens the journal, whose rows point
the way to a landmark. Landmarks found are kept between walks.

## Build and play

You need CMake 3.19 or later, a C++17 compiler, Python 3.9 or later and, for the window, SDL2. `lampwork` is the
lampwork command: `bin/lampwork` in a Lampwork checkout (put that folder on PATH), or the installed command.

```sh
lampwork build             # build/desktop/
lampwork run               # plays scenarios/smoke.json into runs/smoke/
lampwork run landmarks     # the bot walks the valley for a minute
lampwork play              # opens a window
lampwork check             # determinism, allocations, the HUD's limits and more
```

`lampwork.json` names the game's sources and, when a Lampwork checkout made the project, that checkout (`lampwork_dir`,
relative to this folder); without one, the game builds against the sources of whichever lampwork runs it. The
`LAMPWORK_DIR` environment variable overrides both.
