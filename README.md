# Lampwork 3D Engine

3D games for the ESP32, in plain C++17.

Work in progress: the first release (v0.1) is being put together. The engine's
history comes from [Ridgeback](https://github.com/gkostadinov/ridgeback), the
open-world off-road game it grew up in.

## Start here

- [`examples/README.md`](examples/README.md): the example games on the
  desktop, how to build them with CMake, and Lampwork's checks (CTest).
- [`examples/esp32/README.md`](examples/esp32/README.md): the same examples
  on a board, and the bench.
- [`boards/README.md`](boards/README.md): the boards Lampwork knows, and how
  to describe your own.
- [`components/lampwork_esp32/README.md`](components/lampwork_esp32/README.md):
  the ESP32 runtime that runs a game on a chip.
- [`components/lampwork/README.md`](components/lampwork/README.md): the
  engine as a component of your own project.

## Where it stands

| Where | State |
|---|---|
| Desktop (CMake) | builds; the checks pass (CTest) |
| ESP32-S31 (ESP-Mosaico) | built with ESP-IDF 6.2; not yet run on a chip |
| ESP32-P4 (no board: headless) | built with ESP-IDF 6.2; not yet run on a chip |
| ESP32-S3 (ESP32-S3-BOX-3) | its board glue written, never compiled |

Nothing is published yet: no release tag, nothing in the ESP Component
Registry. Until v0.1.0 is, clone this repository and use its folders, as the
examples do.
