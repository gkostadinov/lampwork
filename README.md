<div align="center">

# Lampwork 3D Engine

**A 3D game engine for the ESP32, in plain C++17, with an MCP server for AI coding agents.**

Lampwork is a software renderer and 3D game engine for ESP32 microcontrollers: an ESP-IDF component and a plain CMake
library for embedded games on chips with no GPU. It draws low-poly 3D worlds on the chip's own CPU (land, sky and
weather, light and fog, models, effects and a four-wheel vehicle), measured at 26 to 30 frames a second on an
ESP32-S31. On a desktop, its command line and MCP server make, build, run and check games, for people and for AI
coding agents.

[Getting started](docs/getting-started.md) · [Docs](docs/README.md) · [MCP](docs/mcp.md) · [Examples](examples/README.md) · [Ridgeback](https://github.com/gkostadinov/ridgeback)

[![CI](https://github.com/gkostadinov/lampwork/actions/workflows/ci.yml/badge.svg)](https://github.com/gkostadinov/lampwork/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/gkostadinov/lampwork)](https://github.com/gkostadinov/lampwork/releases)
[![Licence: Apache-2.0](https://img.shields.io/github/license/gkostadinov/lampwork)](LICENSE)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599c)](components/lampwork/README.md)
[![ESP-IDF 6.2](https://img.shields.io/badge/ESP--IDF-6.2-e7352c)](examples/esp32/README.md)
[![Tested on an ESP32-S31](https://img.shields.io/badge/tested_on-ESP32--S31-e7352c)](#on-the-chip-esp32-s31-performance)
[![MCP server](https://img.shields.io/badge/MCP-server-6e56cf)](docs/mcp.md)

<img src="docs/media/montage.webp" width="480" alt="Low-poly 3D frames from Lampwork's four game templates, drawn in software by the ESP32 engine, in turn: a red buggy kicking up dust on brown hills as Flag 3! +12 s shows, a sailing boat on the water at sunset picking up its fifteenth glowing lantern, a walk up to a stone tower among pine trees, and a blue marble rolling on a green chequered island as Level 2! shows">

<sub>The four templates' title demos, each playing itself: the engine's own frames with the default HUD over them,
doubled as the ESP-Mosaico's 480 x 480 panel shows them. Rendered on a desktop by <code>lampwork run</code>
(<a href="tools/media/make_media.py">tools/media/make_media.py</a>).</sub>

</div>

<details open>
<summary><b>Contents</b></summary>

- [A software 3D renderer for the ESP32](#a-software-3d-renderer-for-the-esp32) and
  [made with Lampwork: Ridgeback](#made-with-lampwork-ridgeback)
- [On the chip: ESP32-S31 performance](#on-the-chip-esp32-s31-performance)
- [Quick start](#quick-start)
- [Make games with an AI coding agent (MCP server)](#make-games-with-an-ai-coding-agent-mcp-server)
- [Templates and examples](#templates-and-examples)
- [Features](#features) and [how it works](#how-it-works)
- [What it does not do](#what-it-does-not-do) and
  [supported chips and boards](#supported-chips-and-boards-esp32-s31-esp32-p4-esp32-s3)
- [Use the engine in your own ESP-IDF or CMake project](#use-the-engine-in-your-own-esp-idf-or-cmake-project)
- [Docs](#docs), [history](#history), [contributing](#contributing) and [licence](#licence)

</details>

## A software 3D renderer for the ESP32

A software 3D engine for games on ESP32 boards, with the tools to make those games. There is no GPU on these chips,
so Lampwork draws every frame on the CPU, one flat-shaded polygon at a time, and keeps to what a microcontroller can
afford.

- **3D on the CPU.** A camera, clipped flat-shaded polygons drawn far to near (the painter's algorithm, no depth
  buffer), into a 240 x 240 RGB565 frame (another size per build). There are no textures and no asset files: models
  are built in code and filled in flat colours, so the look is low-poly.
- **Made for microcontrollers.** Plain C++17 with standard headers only. Nothing is allocated while a game plays:
  every pool has a fixed size. On the ESP32-S31 the frame is drawn in PSRAM and the engine's hot code (about 40 KB)
  runs from internal RAM.
- **A game is one class.** A `lampwork::Game` with `reset()`, `step()`, `render()`, `hud()` and `ending()`. The same
  seed and input give the same frames, byte for byte, so a game can be tested like any other code.
- **The same game on a desktop and on a board.** The engine builds as a plain CMake library and as an ESP-IDF
  component. An ESP32 runtime runs the game on a board: it sends each frame to the panel in DMA chunks, paces the game
  at 30 frames a second, runs the speaker, touch and tilt, and saves to NVS.
- **Tools for people and coding agents.** `lampwork new` makes a game from one of four templates; `build`, `run`
  (headless, with a contact sheet), `check` (up to 16 checks a finished game passes) and `play` (a window) work on it;
  `build --board` makes it an ESP-IDF app. `lampwork mcp` serves the same to MCP clients as five tools.

### Made with Lampwork: Ridgeback

<table>
  <tr>
    <td align="center" width="50%">
      <a href="https://github.com/gkostadinov/ridgeback"><img src="docs/media/ridgeback-thunderstorm-pine-ridge.png" width="360" alt="Ridgeback, an ESP32 off-road game: a thunderstorm in Pine Ridge, a lightning bolt forking down behind the pines from a grey sky streaked with rain as an orange 4x4 drives a trail past a lamp"></a>
      <br><sub>A thunderstorm in Pine Ridge</sub>
    </td>
    <td align="center" width="50%">
      <a href="https://github.com/gkostadinov/ridgeback"><img src="docs/media/ridgeback-trail-devils-backbone.png" width="360" alt="Ridgeback, an ESP32 off-road game: an orange 4x4 on a red ridge above a cliff on Red Mesa, flags ahead and flat-topped mesas on the horizon under a pink sky"></a>
      <br><sub>Devil's Backbone, a ridge crawl on Red Mesa</sub>
    </td>
  </tr>
</table>

**[Ridgeback](https://github.com/gkostadinov/ridgeback)** is a 3D open-world off-road game for the ESP-Mosaico board
(ESP32-S31): a 4x4 expedition through generated lands, with weather and night, a winch and a garage, on the board's
480 x 480 AMOLED screen. Lampwork grew up in it ([history](#history)). On the board, a build on the way to Ridgeback
0.4.0 played at 24 to 30 frames a second (29 to 30 in most places), its frames taking 22 to 38 ms to draw.

<sub>Two of Ridgeback's own frames, drawn on a desktop by its showcase tool (<code>tools/showcase</code>), by the
same authors and under the same licence. Ridgeback 0.4.x builds the engine from its own bundled copy, which Lampwork
was cut from.</sub>

## On the chip: ESP32-S31 performance

Measured on one ESP-Mosaico (an ESP32-S31 at 320 MHz), built with ESP-IDF 6.2 for the board's installer, in December
2026.

**The `drive` example, played as a game:**

| Measure | On the board |
|---|---|
| Frames a second | 29.7 to 29.9, against a cap of 30 |
| Sending a frame to the 480 x 480 panel | 29.6 ms (worst 33 ms) |
| Drawing the HUD | 0.18 ms |
| The game task | 56% of a core |
| Internal RAM free | 206 KB (167 KB at the least) |
| Chip temperature | 35 to 37 C |

**[The bench](examples/esp32/bench/README.md)**, the examples run back to back as fast as the chip goes:

| Scene | Frames a second | As the CPU alone could | Drawing a frame (p50) |
|---|---|---|---|
| `hello` | 25.7 | 56.2 | 17.2 ms |
| `model` | 26.1 | 65.5 | 14.8 ms |
| `drive` | 29.9 | 40.8 | 23.9 ms |

Sending the frame to the panel (about 30 ms) is the limit, not the CPU. The frame is drawn in PSRAM, and the engine's
hot code (about 40 KB) runs from internal RAM. [How it works](docs/how-it-works.md#on-an-esp32) follows a frame
through the runtime, with these numbers.

> [!NOTE]
> Only the ESP32-S31 has run Lampwork so far, and nothing merged after 2026-12-08 has run on a chip yet:
> [supported chips and boards](#supported-chips-and-boards-esp32-s31-esp32-p4-esp32-s3).

## Quick start

You need Python 3.9 or later, CMake 3.19 or later, a C++17 compiler, git, and SDL2 for the window
([the packages for each system](docs/getting-started.md#what-you-need)). Then:

```sh
git clone https://github.com/gkostadinov/lampwork
cd lampwork
export PATH="$PWD/bin:$PATH"     # the lampwork command is bin/lampwork
lampwork new ../marble-hill --name "Marble Hill" --template roll
cd ../marble-hill
lampwork build                   # ok, or the first compiler error as file:line with a hint
lampwork run                     # plays scenarios/smoke.json headless; look at runs/smoke/sheet.png
lampwork check                   # the checks a finished game passes (--full for all 16)
lampwork play                    # a window to play it in
```

```text
build (desktop): ok in 2.8 s
smoke: 300 frames (10 s), score 1, not over
  expect: 7 of 7 held
check: 12 of 12 passed, all passed (0.7 s)
```

<sub>Lines from that run, cut short. [Getting started](docs/getting-started.md) goes through each step with its whole
output, then a change to the game and a build for a board.</sub>

A game is one class. This is the `hello` example's step and frame, from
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

[docs/game-contract.md](docs/game-contract.md) has the rules a game keeps: no allocation while playing, the same
frames from the same seed and input, a frame's budget on a board.

## Make games with an AI coding agent (MCP server)

`lampwork mcp` is a [Model Context Protocol](https://modelcontextprotocol.io) server. A coding agent's app or command
line starts it and gets Lampwork's command line as tools:

| Tool | What it does |
|---|---|
| `lampwork_new` | makes a game project from a template |
| `lampwork_build` | builds it for the desktop, or as an ESP-IDF app for a board; errors come back as `file:line: message` with a hint |
| `lampwork_run` | plays a scenario headless and returns the score, the HUD, the events, each expectation held or not, and the contact sheet as an image |
| `lampwork_check` | runs the checks a finished game passes |
| `lampwork_docs` | reads the docs, and searches the engine's headers for declarations and their comments |

It also offers a `new_game` prompt, and the docs and headers as resources. No clone is needed: each client starts the
server with [uv](https://docs.astral.sh/uv/)'s `uvx`, which fetches Lampwork from GitHub.

```sh
# Claude Code
claude mcp add --scope user lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
# Codex CLI
codex mcp add lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
# Antigravity CLI
agy mcp add lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
# GitHub Copilot's command line (VS Code's Copilot reads what it writes)
copilot mcp add lampwork -- uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork mcp
```

<p>
<a href="https://cursor.com/install-mcp?name=lampwork&config=eyJjb21tYW5kIjoidXZ4IiwiYXJncyI6WyItLWZyb20iLCJnaXQraHR0cHM6Ly9naXRodWIuY29tL2drb3N0YWRpbm92L2xhbXB3b3JrQHYwLjEuMCIsImxhbXB3b3JrIiwibWNwIl19"><img src="https://img.shields.io/badge/Cursor-Add_the_lampwork_server-000000" alt="Add the lampwork MCP server to Cursor"></a>
<a href="https://vscode.dev/redirect?url=vscode%3Amcp%2Finstall%3F%257B%2522name%2522%253A%2522lampwork%2522%252C%2522type%2522%253A%2522stdio%2522%252C%2522command%2522%253A%2522uvx%2522%252C%2522args%2522%253A%255B%2522--from%2522%252C%2522git%252Bhttps%253A%252F%252Fgithub.com%252Fgkostadinov%252Flampwork%2540v0.1.0%2522%252C%2522lampwork%2522%252C%2522mcp%2522%255D%257D"><img src="https://img.shields.io/badge/VS_Code-Install_the_lampwork_server-0098FF" alt="Install the lampwork MCP server in VS Code"></a>
</p>

The two buttons open Cursor or VS Code with the same line filled in, for you to confirm. For Claude Desktop, Gemini
CLI, Windsurf (now Devin Desktop), Zed and other clients, [docs/mcp.md](docs/mcp.md#setup-for-each-client) has each
one's setup.
With a clone, `bin/lampwork mcp --setup` prints every client's setup with your checkout's path in it, and changes
nothing.

> [!TIP]
> uvx needs uv and git. Its first start fetches and builds Lampwork, which can take longer than a client waits for a
> server, so run it once in a terminal first:
> `uvx --from git+https://github.com/gkostadinov/lampwork@v0.1.0 lampwork --version`.
> Building a game still needs CMake and a C++17 compiler on the machine.

**What the agent sees.** `lampwork_run` and `lampwork_check` send the run's contact sheet as an image, so an agent
that reads images looks at the game it is making: a scene that is all sky, a HUD it can't read, or a marble that never
moved while every expectation held.

<p align="center">
<img src="docs/media/contact-sheet.png" width="736" alt="A contact sheet from the roll template's smoke run: six captures from 0 to 8.3 seconds of a blue marble rolling on a green chequered island, each labelled with its time and frame, with the game's readout such as x=0.0 y=1.1 z=0.0 speed=0.2 under each">
</p>

**The loop an agent follows** with the server, from an idea to a game that passes every check
([docs/agents.md](docs/agents.md) has it step by step):

```mermaid
sequenceDiagram
    participant A as Coding agent
    participant S as lampwork mcp
    A->>S: lampwork_new: a project from the nearest template
    S-->>A: its files, and what to do next
    loop a step at a time
        Note over A: changes the game's C++ and writes a scenario for the feature
        A->>S: lampwork_build
        S-->>A: ok, or the first error as file:line with a hint
        A->>S: lampwork_run with a scenario
        S-->>A: expectations held or not, events, the contact sheet as an image
    end
    A->>S: lampwork_check with full: true
    S-->>A: each check passed or failed, and why
```

For coding agents there is also:

- [docs/agents.md](docs/agents.md): the loop an agent follows to make a game, scenarios with expectations,
  `inspect()`, contact sheets and the board's budget;
- [skills/lampwork/SKILL.md](skills/lampwork/SKILL.md): the same loop as an Agent Skill;
- [llms.txt](llms.txt): an index of the docs and headers for language models;
- [AGENTS.md](AGENTS.md): the rules for working on Lampwork itself;
- `.cursor/mcp.json` and `.vscode/mcp.json`, which start this checkout's server in Cursor and VS Code, and the
  `.mcp.json` each new project gets, for clients that read one.

## Templates and examples

A project starts from a template: a small game that works, to change into yours (`lampwork new --template NAME`).

| `minimal` (the default) | `drive` | `roll` | `explore` |
|---|---|---|---|
| <img src="docs/media/template-minimal.png" width="200" alt="Low-poly 3D frame from the minimal template: a small sailing boat on dark water at sunset, a glowing lantern to its right, a Daylight meter and the score"> | <img src="docs/media/template-drive.png" width="200" alt="Low-poly 3D frame from the drive template: a buggy on green hills, a Time meter and the message Flag 1! +12 s"> | <img src="docs/media/template-roll.png" width="200" alt="Low-poly 3D frame from the roll template: a blue marble on a green chequered island over the sea, pink gems ahead"> | <img src="docs/media/template-explore.png" width="200" alt="Low-poly 3D frame from the explore template: pine trees in a grassy valley at dusk, the line 1 of 5 found, Old Tower 63 m ahead left"> |
| a boat on a lake gathering lanterns before dark | a buggy racing the clock over rolling hills from flag to flag | a marble rolled by tilting, gathering gems on an island over the sea | a calm walk finding five landmarks in a valley, with no score |
| water drawn by rows, meshes, glows, the sky, a meter, a save | a `Vehicle` on a `Heightfield`, dust and tracks, a chase camera, a timer | `draw_ball`, a `Heightfield` in a `Scene`, a fall that ends the run, a best score | `Model` landmarks, a journal `Menu`, toasts, a status line, a cinematic title |

<p align="center">
<img src="docs/media/drive.gif" width="480" alt="The drive template: a dark red buggy drives away from the camera over brown and green hills towards a chequered flag under a tall beam of light, raising dust; a Time meter, the score and the line Next flag 42 m count down as it goes">
<br>
<sub>The <code>drive</code> template driving to its first flag, as <code>lampwork run</code> draws it.</sub>
</p>

The [examples](examples/README.md) are three small games that show one part each, on the desktop and on a chip
([`examples/esp32`](examples/esp32/README.md)):

<table>
  <tr>
    <td align="center" width="33%">
      <img src="docs/media/example-hello.png" width="240" alt="The hello example: green hills of flat triangles fading into a pale haze, a bright sun and small clouds in a blue sky">
      <br><sub><a href="examples/hello/README.md"><code>hello</code></a>: a sky, hills of value noise in the haze, a flying camera</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/media/example-model.png" width="240" alt="The model example: a cottage with a red roof, a chimney, windows and a door, built from parts, on a green lawn">
      <br><sub><a href="examples/model/README.md"><code>model</code></a>: a cottage built from parts, with decals and an outline</sub>
    </td>
    <td align="center" width="33%">
      <img src="docs/media/example-drive.png" width="240" alt="The drive example: an orange four-wheel truck from behind on brown ground, dust rising and tracks behind it">
      <br><sub><a href="examples/drive/README.md"><code>drive</code></a>: a four-wheel vehicle on open land, with dust, tracks and engine sound</sub>
    </td>
  </tr>
</table>

## Features

The engine ([`components/lampwork`](components/lampwork/README.md)) is about 8,600 lines in 29 files, C++17 with
standard headers only. Its headers are the API reference: `lampwork docs --query WORDS` searches their declarations
and comments.

| Part | What it does | Header |
|---|---|---|
| Camera and meshes | perspective projection, near-plane clipping, flat-shaded meshes drawn far faces first, particles | [`lampwork_3d.h`](components/lampwork/lampwork_3d.h) |
| Land | a `Heightfield` from the game's own height function, cached round the camera; a `Scene` of land cells and the game's items sorted far to near | [`lampwork_terrain.h`](components/lampwork/lampwork_terrain.h) |
| Sky and weather | a gradient from haze to zenith, two layers of far ridges, the sun's glow, a storm front coming, drifting clouds, a flock of birds | [`lampwork_sky.h`](components/lampwork/lampwork_sky.h) |
| Light and fog | sky light, the sun, a fill, gloss and a rim; distance fog; three-shade ramps; point lights at night | [`lampwork_light.h`](components/lampwork/lampwork_light.h) |
| Models | built in code from convex parts (boxes, prisms, lofts, hulls), with decals, a cut plane for water or snow, and an outline | [`lampwork_model.h`](components/lampwork/lampwork_model.h) |
| Effects | dust, smoke, powder and spray; mud, grit and drops; splats, foam, tracks and ripples; snow, leaves and rain round the camera | [`lampwork_fx.h`](components/lampwork/lampwork_fx.h) |
| Four-wheel vehicle | springs, dampers, bump stops and anti-roll bars; grip by load and surface; open or locked differentials, low range, aired-down tyres; a winch | [`lampwork_vehicle.h`](components/lampwork/lampwork_vehicle.h) |
| Ball | a lit ball of flat faces (an 80-face icosphere), for marbles and the like | [`lampwork_ball.h`](components/lampwork/lampwork_ball.h) |
| Sound | a 48 kHz mono mixer: effects, an engine, surfaces under the tyres, wind, rain, birds and crickets, animals and sparse music; integer maths in the sample loop | [`lampwork_audio.h`](components/lampwork/lampwork_audio.h), [`lampwork_sound.h`](components/lampwork/lampwork_sound.h) |
| HUD and menus | the score, meters, a status line, buttons, messages, map marks, a cinematic title and menu cards, in the engine's own bitmap font, with taps matched to what was drawn | [`lampwork_hud.h`](components/lampwork/lampwork_hud.h) |
| Helpers | RGB565 colour maths, a seeded `Rng`, value noise, the polygon filler, and draw counters for each frame | [`lampwork_common.h`](components/lampwork/lampwork_common.h) |

Around the engine:

| Folder | What it is |
|---|---|
| [`components/lampwork_esp32`](components/lampwork_esp32/README.md) | the ESP32 runtime: sends each frame to the panel behind its scan in DMA chunks, doubled for a 480-pixel panel; paces the game task and eases off when the chip is hot; runs the speaker, touch and tilt; saves to NVS; logs a profile line |
| [`boards`](boards/README.md) | board glue: the ESP-Mosaico's, its installer's (ESP-Iris), and the ESP32-S3-BOX-3's (never compiled) |
| [`tools/lampwork`](tools/lampwork/README.md) | the `lampwork` command line and its MCP server, and the four templates; every command takes `--json` |
| [`tools/runner`](tools/runner/lampwork_game.h) | the headless runner and the SDL2 player each game is built with (`lampwork_add_game()`, `cmake/LampworkGame.cmake`) |
| [`examples`](examples/README.md) | `hello`, `model` and `drive` on the desktop, and as ESP-IDF projects: `games` and the bench |

## How it works

```mermaid
flowchart LR
    subgraph desktop["On a desktop"]
        CLI["lampwork command line<br/>and MCP server"]
        RUN["headless runner<br/>and SDL2 player"]
    end
    subgraph yours["Your game"]
        G["a lampwork::Game:<br/>reset, step, render, hud"]
    end
    subgraph engine["components/lampwork: the engine"]
        E["3D, land, sky, light,<br/>models, effects, vehicle"]
        HS["HUD, sound,<br/>48 kHz mixer"]
    end
    subgraph chip["On an ESP32"]
        RT["components/lampwork_esp32:<br/>game task, frame sender,<br/>speaker, input, saves"]
    end
    PANEL[["480 x 480 panel"]]
    CLI -->|"new, build, run, check"| RUN
    CLI -->|"build --board"| RT
    RUN --> G
    RT --> G
    G --> E
    RUN --> HS
    RT --> HS
    RT -->|"each frame doubled,<br/>in DMA chunks"| PANEL
```

A frame usually starts with the sky, which writes every pixel. The land's cells in view and the game's own things
(models, effects, a ball, a vehicle) go into a `Scene`, are sorted far first, and are drawn in turn, so the nearer
paint over the farther. The host then draws the HUD over the frame and plays the game's sound. On a desktop the host is
the runner or the player; on a board it is the ESP32 runtime, which hands each frame to a sender task (on the other
core, by default). The whole story, with measured numbers, is in [docs/how-it-works.md](docs/how-it-works.md).

## What it does not do

- **No textures.** Polygons are filled in one colour each (flat shading), with decals, glows and fog for detail.
- **No depth buffer.** Things are drawn far to near and the nearer paint over the farther; a game orders its own.
- **One frame size per build**: 240 x 240 unless the build sets another (`LAMPWORK_FRAME_W`, `LAMPWORK_FRAME_H`).
- **No physics beyond the vehicle.** A game moves everything else itself.
- **No asset files.** Models are built in code from boxes, prisms, lofts and hulls; sounds are made by the mixer.
- **A chip with a floating-point unit and PSRAM** for a real game. The ESP32-S2 and the C-series have no FPU (and
  most of them no PSRAM): they are not supported. The original ESP32 is untested.
- **Tested on one board.** See below.

## Supported chips and boards (ESP32-S31, ESP32-P4, ESP32-S3)

| Chip or board | State |
|---|---|
| ESP32-S31 (ESP-Mosaico) | built with ESP-IDF 6.2 and run on one board, installed by its installer: [the numbers above](#on-the-chip-esp32-s31-performance) |
| ESP32-P4 (no board: headless) | the bench and all four templates build with ESP-IDF 6.2; nothing has run on a P4 yet |
| ESP32-S3 (ESP32-S3-BOX-3) | its board glue written, never compiled |
| ESP32, ESP32-S2, C-series | not supported (the S2 and the C-series: no FPU) or untested (the original ESP32) |
| Desktop | Linux with GCC and macOS with Apple Clang, in CI |

[CI](.github/workflows/ci.yml) runs on each push to `main` and each pull request: the desktop build with warnings as
errors and CTest on Linux and macOS, the sanitizers, the Python tests, the installed package, and ESP-IDF builds for
the ESP32-P4 ([what CI runs](CONTRIBUTING.md#what-ci-runs)). It runs nothing on a chip.

### Not yet run on a chip

Everything merged after the second board run on 2026-12-08: the ball, the land helpers in `hello` and `drive`,
`Hud::no_score`, `inspect()`, the draw counters, a fix to `Model::hull`, the templates, and any game built by
`lampwork build --board`.

v0.1.0 is the first release: [its tag and notes](https://github.com/gkostadinov/lampwork/releases/tag/v0.1.0)
are on GitHub, and nothing is in the ESP Component Registry or on PyPI yet. Clone the repository at the tag
(`git clone --branch v0.1.0 https://github.com/gkostadinov/lampwork`), or start the command with uvx as above,
and use its folders, as the examples do. The [changelog](CHANGELOG.md) lists what 0.1.0 holds.

## Use the engine in your own ESP-IDF or CMake project

- **ESP-IDF:** the component is `components/lampwork`, not the repository's root. Name it in `main/idf_component.yml`
  with `override_path` (as the examples do), or as a git dependency at the v0.1.0 tag with
  `path: components/lampwork` under it ([components/lampwork/README.md](components/lampwork/README.md)). The ESP32
  runtime and the board glue come the same way once the ESP Component Registry has the engine and the runtime;
  until then, by `override_path` ([components/lampwork_esp32/README.md](components/lampwork_esp32/README.md)).
- **Plain CMake:** `add_subdirectory()` the repository and link `lampwork::lampwork`; `lampwork_add_game()` then builds
  a game's runner and player. Added to another project, it builds only the engine: `LAMPWORK_BUILD_EXAMPLES`,
  `LAMPWORK_BUILD_TESTS` and `LAMPWORK_BUILD_TOOLS` are on only when Lampwork is the top-level project.
  `LAMPWORK_FRAME_W` and `LAMPWORK_FRAME_H` set the frame's size, `LAMPWORK_SANITIZE` builds everything with
  AddressSanitizer and UndefinedBehaviorSanitizer, and `LAMPWORK_STRICT` builds the engine's own sources with
  warnings as errors, as Lampwork's CI does (off by default, so a new compiler's warning never stops a game's build).
- **On a board without writing the app:** `lampwork build --board` makes a game an ESP-IDF app for the ESP-Mosaico
  (or `--target esp32p4`, headless, or `esp32s3`) and builds it when ESP-IDF is set up in the shell. It never
  flashes: [docs/board.md](docs/board.md) says how to put the build on the board.

## Docs

| Page | For |
|---|---|
| [docs/getting-started.md](docs/getting-started.md) | anyone new: what to install, then a game from a template to a board app, with real output |
| [docs/mcp.md](docs/mcp.md) | setting up the MCP server in each client, an example session, troubleshooting |
| [docs/agents.md](docs/agents.md) | making games with a coding agent: the loop, scenarios, contact sheets, the board's budget |
| [docs/game-contract.md](docs/game-contract.md) | the rules a game keeps, beside `components/lampwork/lampwork.h` |
| [docs/how-it-works.md](docs/how-it-works.md) | a frame inside the engine, and on an ESP32 |
| [docs/board.md](docs/board.md) | putting a game on a board |
| [docs/faq.md](docs/faq.md) | questions, and fixes for common errors |
| [tools/lampwork/README.md](tools/lampwork/README.md) | every command and option, and the MCP protocol's details |
| [docs/README.md](docs/README.md) | the index of every page, and who it is for |
| [CHANGELOG.md](CHANGELOG.md) | what changes in each version |
| [AGENTS.md](AGENTS.md), [CONTRIBUTING.md](CONTRIBUTING.md) | working on Lampwork itself: the rules, the checks, what CI runs |
| [llms.txt](llms.txt), [skills/lampwork](skills/lampwork/SKILL.md) | an index for language models, and an Agent Skill |

`lampwork docs --page NAME` reads this README, AGENTS.md and the pages in `docs/` in a terminal, and the MCP server
serves them as resources.

## History

Lampwork began as the engine of Glimdock's Games app for the ESP-Mosaico and grew up in
[Ridgeback](https://github.com/gkostadinov/ridgeback), an open-world off-road game for the same board. It was cut out
of Ridgeback's `engine/components/games_engine` (namespace `games`) with `git filter-repo`, so its history in this
repository is that engine's history.

Built against Lampwork (its headers behind include shims, and `-Dgames=lampwork`), Ridgeback's 24 demo frames come
out byte for byte the same as with its own engine, and its 159 checks pass (checked on 2026-12-10). The maintainer
runs that check before an engine change lands ([AGENTS.md](AGENTS.md#ridgeback-must-not-change)). Ridgeback 0.4.x
still builds its bundled copy of the engine; moving it to Lampwork as a dependency is planned for a later version.

## Contributing

Bug reports, fixes and new parts are welcome, as issues and pull requests. [CONTRIBUTING.md](CONTRIBUTING.md) lists the
checks to run before sending a change and what CI runs; [AGENTS.md](AGENTS.md) has the engine's rules (portable
C++17, no allocation while a game plays, determinism, the cost of each call) and the steps for adding a part. An
engine change must not move a pixel of what an existing call draws.

## Licence

Lampwork is under the Apache License 2.0: see [LICENSE](LICENSE) and [NOTICE](NOTICE). Each C, C++ and Python source
file starts with an `SPDX-License-Identifier` line. The HUD's bitmap font is Lampwork's own, drawn glyph by glyph in
[`lampwork_font.cpp`](components/lampwork/lampwork_font.cpp), so no third-party font is bundled. The two Ridgeback
pictures in `docs/media` are Ridgeback's frames, drawn by its showcase tool, by the same authors and under the same
licence.

ESP32 is a trademark of Espressif Systems (Shanghai) Co., Ltd. Lampwork is an independent project, not affiliated
with or endorsed by Espressif.
