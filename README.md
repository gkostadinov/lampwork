# Lampwork 3D Engine

3D games for the ESP32, in plain C++17. Lampwork draws each frame on the CPU, as flat-shaded polygons: land, sky and
weather, light and fog, models, effects and a four-wheel vehicle. It mixes the game's sound at 48 kHz and allocates
nothing while a game plays. An ESP32 runtime runs the game on a board. On a desktop, a command line and an MCP server
make, build, run and check games, for people and for coding agents.

Work in progress: v0.1 is being put together.

## On the chip

Measured on one ESP-Mosaico (an ESP32-S31 at 320 MHz), built with ESP-IDF 6.2 for the board's installer, in December
2026:

- **The `drive` example, played as a game:** 29.7 to 29.9 frames a second against a cap of 30. Each frame went to the
  480 x 480 panel in 29.6 ms (worst 33), the HUD took 0.18 ms, and the game task 56% of a core. 206 KB of internal
  RAM stayed free (167 KB at the least), and the chip ran at 35 to 37 C.
- **The bench** ([`examples/esp32/bench`](examples/esp32/bench/README.md)), the examples run back to back as fast as
  the chip goes:

  | Scene | Frames a second | As the CPU alone could | Drawing a frame (p50) |
  |---|---|---|---|
  | `hello` | 25.7 | 56.2 | 17.2 ms |
  | `model` | 26.1 | 65.5 | 14.8 ms |
  | `drive` | 29.9 | 40.8 | 23.9 ms |

  Sending the frame to the panel (about 30 ms) is the limit, not the CPU. The frame is drawn in PSRAM, and the
  engine's hot code (about 40 KB) runs from internal RAM.
- **[Ridgeback](https://github.com/gkostadinov/ridgeback)** 0.4.0, the open-world off-road game the engine grew up
  in, plays at 26 to 29 frames a second on the same board. Its frames take 22 to 38 ms to draw.

<p align="center">
<img src="docs/media/montage.webp" width="480" alt="The four templates' title demos in turn: a red buggy kicking up dust on brown hills as Flag 3! +12 s shows, a sailing boat on the water at sunset picking up its fifteenth glowing lantern, a walk up to a stone tower among pine trees, and a blue marble rolling on a green chequered island as Level 2! shows">
</p>
<p align="center"><sub>The four templates' title demos, each playing itself: the engine's own frames, the default HUD over
them, doubled as the ESP-Mosaico's 480 x 480 panel shows them. Rendered on a desktop by <code>lampwork run</code>
(<a href="tools/media/make_media.py">tools/media/make_media.py</a>).</sub></p>

## Make a game

You need Python 3.9 or later, CMake 3.19 or later, a C++17 compiler, and SDL2 for a window. From this checkout:

```sh
bin/lampwork new ../my_game --name "My Game"   # a project from a template, next to the checkout
cd ../my_game
lampwork build                                 # with bin/ on PATH, or python3 <checkout>/tools/lampwork
lampwork run                                   # then look at runs/smoke/sheet.png
lampwork check                                 # the checks a finished game passes (--full for the slow ones)
lampwork play                                  # play it in a window
```

A project starts from a template, a small game that works, to change into yours. Pick one with `--template`:

| `minimal` (the default) | `drive` | `roll` | `explore` |
|---|---|---|---|
| <img src="docs/media/template-minimal.png" width="200" alt="A small sailing boat on dark water at sunset, a glowing lantern to its right"> | <img src="docs/media/template-drive.png" width="200" alt="A buggy on green hills, a Time meter and the message Flag 1! +12 s"> | <img src="docs/media/template-roll.png" width="200" alt="A blue marble on a green chequered island over the sea, pink gems ahead"> | <img src="docs/media/template-explore.png" width="200" alt="Pine trees in a grassy valley at dusk, the line 1 of 5 found, Old Tower 63 m ahead left"> |
| a boat gathering lanterns before dark | a buggy racing the clock from flag to flag | a marble rolled by tilting, gathering gems | a walk finding five landmarks, with no score |

<p align="center">
<img src="docs/media/drive.gif" width="480" alt="The drive template: a dark red buggy drives away from the camera over brown and green hills towards a chequered flag under a tall beam of light, raising dust; a Time meter, the score and the line Next flag 42 m count down as it goes">
</p>
<p align="center"><sub>The <code>drive</code> template driving to its first flag, as <code>lampwork run</code> draws it.</sub></p>

`lampwork new --help` says what each shows of the engine. A game is a class with `reset()`, `step()`, `render()`,
`hud()` and `ending()`. This is the `hello` example's step and frame, from
[`examples/hello/hello.cpp`](examples/hello/hello.cpp):

<!-- quote: examples/hello/hello.cpp -->
```cpp
    void step(float dt, const Input &in) override
    {
        time_ += dt;
        const float turn = demo_ ? 0.12f * sinf(time_ * 0.15f) : in.x, ahead = demo_ ? 0.3f : in.y;
        yaw_ += turn * 1.4f * dt;
        eye_.x += sinf(yaw_) * ahead * 12 * dt;
        eye_.z += cosf(yaw_) * ahead * 12 * dt;
        eye_.y += (land_.ground(eye_.x, eye_.z).h + 5 - eye_.y) * std::min(1.f, dt * 3);  // eased to 5 m over the land
        aim();
    }

    void render(uint16_t *fb) override
    {
        sky_.draw(fb, cam_, light_, style_, time_);  // every pixel: the land goes over it
        // The land's cells in view, far ones first: the painter's algorithm, with no depth buffer. Each triangle lit
        // by the sun and fogged by distance.
        draw_land(fb, cam_, land_, scene_, REACH, [&](int i, int j, int, const V3 & n, const V3 & mid) {
            return light_.px(GRASS.at(i, j, n, mid, seed_), n, mid, cam_.pos);
        });
    }
```

<p>
<img src="docs/media/example-hello.png" width="240" alt="The hello example: green hills of flat triangles fading into a pale haze, a bright sun and small clouds in a blue sky">
<img src="docs/media/example-model.png" width="240" alt="The model example: a cottage with a red roof, a chimney, windows and a door, built from parts, on a green lawn">
<img src="docs/media/example-drive.png" width="240" alt="The drive example: an orange four-wheel truck from behind on brown ground, dust rising and tracks behind it">
</p>
<sub>The three examples, <code>hello</code>, <code>model</code> and <code>drive</code>, as their runners draw them
(<a href="examples/README.md">examples/README.md</a>).</sub>

[docs/game-contract.md](docs/game-contract.md) has the rules a game keeps: no allocation while playing, the same
frames from the same seed and input, a frame's budget on a board.

**On a board**, `lampwork build --board` makes the game an ESP-IDF app for the ESP-Mosaico (or `--target esp32p4`,
headless, or `esp32s3`) and builds it when ESP-IDF is set up in the shell. The first build for the ESP-Mosaico needs
the network, for the board's parts. It never flashes: [docs/board.md](docs/board.md) says how to put the build on the
board.

**Coding agents** use the same commands, or the same tools over MCP:
`{"mcpServers": {"lampwork": {"command": "python3", "args": ["<checkout>/tools/lampwork", "mcp"]}}}` (each new
project gets one as `.mcp.json`). [docs/agents.md](docs/agents.md) is the loop for an agent, and
[skills/lampwork](skills/lampwork/SKILL.md) the same as an Agent Skill.

## What is in the box

| Folder | What it is |
|---|---|
| [`components/lampwork`](components/lampwork/README.md) | The engine, about 8,600 lines in 29 files, standard C++ headers only: the camera and meshes, light and fog, sky and weather, land from a height function, models built from convex parts, effects (dust, smoke, spray, tracks, snow), a four-wheel vehicle, a lit ball, the 48 kHz mixer, and the default HUD and sound every host shares. An ESP-IDF component and a plain CMake library |
| [`components/lampwork_esp32`](components/lampwork_esp32/README.md) | The ESP32 runtime: sends each frame to the panel behind its scan in DMA chunks, doubled for a 480-pixel panel; paces the game task and eases off when the chip is hot; runs the speaker, touch and tilt; saves to NVS; logs a profile line |
| [`boards`](boards/README.md) | Board glue: the ESP-Mosaico's, its installer's (ESP-Iris), and the ESP32-S3-BOX-3's (never compiled) |
| [`tools/lampwork`](tools/lampwork/README.md) | The `lampwork` command line and its MCP server, and the four templates |
| [`tools/runner`](tools/runner/lampwork_game.h) | The headless runner and the SDL2 player each game is built with (`lampwork_add_game()`, `cmake/LampworkGame.cmake`) |
| [`examples`](examples/README.md) | `hello`, `model` and `drive` on the desktop, and as ESP-IDF projects ([`examples/esp32`](examples/esp32/README.md)): `games` and the bench |

## What it does not do

- **No textures.** Polygons are filled in one colour each (flat shading), with decals, glows and fog for detail.
- **No depth buffer.** Things are drawn far to near and the nearer paint over the farther; a game orders its own.
- **One frame size per build**: 240 x 240 unless the build sets another (`LAMPWORK_FRAME_W`, `LAMPWORK_FRAME_H`).
- **No physics beyond the vehicle.** A game moves everything else itself.
- **No asset files.** Models are built in code from boxes, prisms, lofts and hulls; sounds are made by the mixer.
- **A chip with a floating-point unit and PSRAM** for a real game. The ESP32-S2 and the C-series have no FPU (and
  most of them no PSRAM): they are not supported. The original ESP32 is untested.
- **Tested on one board.** See below.

## Where it stands

| Where | State |
|---|---|
| Desktop (CMake) | built and its checks run (CTest) on macOS with Apple Clang |
| ESP32-S31 (ESP-Mosaico) | built with ESP-IDF 6.2 and run on one board, installed by its installer: the numbers above |
| ESP32-P4 (no board: headless) | the bench and all four templates build with ESP-IDF 6.2; nothing has run on a P4 yet |
| ESP32-S3 (ESP32-S3-BOX-3) | its board glue written, never compiled |
| Other chips | not supported (ESP32-S2, C-series: no FPU) or untested (the original ESP32) |
| CI (`.github/workflows/ci.yml`) | written, not yet run on GitHub: its desktop, sanitizer and Python steps were run on macOS with Apple Clang, and its ESP32-P4 builds with ESP-IDF 6.2; GCC on Linux, Python 3.9 and the ESP-IDF v6.0 image are untried |

Not yet run on a chip: everything merged after the second board run on 2026-12-08 (the ball, the land helpers in
`hello` and `drive`, `Hud::no_score`, `inspect()`, the draw counters, a fix to `Model::hull`, the templates), and any
game built by `lampwork build --board`.

Nothing is published yet: no release tag, nothing in the ESP Component Registry. Until v0.1.0 is, clone this
repository and use its folders, as the examples do.

## Use the engine in a project of your own

- **ESP-IDF:** the component is `components/lampwork`, not the repository's root. Name it in `main/idf_component.yml`
  with `override_path` (as the examples do), or, once v0.1.0 is published, as a git dependency with
  `path: components/lampwork` under it ([components/lampwork/README.md](components/lampwork/README.md)). The ESP32
  runtime and the board glue come the same way ([components/lampwork_esp32/README.md](components/lampwork_esp32/README.md)).
- **Plain CMake:** `add_subdirectory()` the repository and link `lampwork::lampwork`; `lampwork_add_game()` then builds
  a game's runner and player. Added to another project, it builds only the engine: `LAMPWORK_BUILD_EXAMPLES`,
  `LAMPWORK_BUILD_TESTS` and `LAMPWORK_BUILD_TOOLS` are on only when Lampwork is the top-level project.
  `LAMPWORK_FRAME_W` and `LAMPWORK_FRAME_H` set the frame's size, `LAMPWORK_SANITIZE` builds everything with
  AddressSanitizer and UndefinedBehaviorSanitizer, and `LAMPWORK_STRICT` builds the engine's own sources with
  warnings as errors, as Lampwork's CI does (off by default, so a new compiler's warning never stops a game's build).

## Docs

| Page | For |
|---|---|
| [docs/game-contract.md](docs/game-contract.md) | the rules a game keeps, beside `components/lampwork/lampwork.h` |
| [docs/how-it-works.md](docs/how-it-works.md) | a frame inside the engine, and on an ESP32 |
| [docs/board.md](docs/board.md) | putting a game on a board |
| [docs/agents.md](docs/agents.md) | making games with a coding agent: the loop, MCP, scenarios, contact sheets |
| [tools/lampwork/README.md](tools/lampwork/README.md) | the command line and the MCP server |
| [AGENTS.md](AGENTS.md) | working on Lampwork itself |
| [CONTRIBUTING.md](CONTRIBUTING.md) | the checks to run before sending a change, and what CI runs |
| [llms.txt](llms.txt), [skills/lampwork](skills/lampwork/SKILL.md) | an index for language models, and an Agent Skill |
| [components](components/lampwork/README.md), [boards](boards/README.md), [examples](examples/README.md) | each folder's own README |

The headers are the API reference: `lampwork docs --query WORDS` searches their declarations and comments.

## History

Lampwork began as the engine of Glimdock's Games app for the ESP-Mosaico and grew up in
[Ridgeback](https://github.com/gkostadinov/ridgeback), an open-world off-road game for the same board. Its history in
this repository is the engine's history from Ridgeback.

## Licence

Apache License 2.0: see [LICENSE](LICENSE) and [NOTICE](NOTICE).

ESP32 is a trademark of Espressif Systems (Shanghai) Co., Ltd. Lampwork is an independent project, not affiliated
with or endorsed by Espressif.
