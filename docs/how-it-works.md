<!-- SPDX-License-Identifier: Apache-2.0 -->
# How it works

Lampwork draws a game's frame on the CPU, one flat polygon at a time, and leaves showing it, its words and its
sound to a host. On an ESP32 that host is the runtime in `components/lampwork_esp32`; on a desktop it is the runner
and the player in `tools/runner`. This page follows a frame through both. Numbers come from the code's constants or
from measurements on one ESP-Mosaico (an ESP32-S31 at 320 MHz, ESP-IDF 6.2, December 2026), and say which.

## The parts

```mermaid
flowchart TB
    subgraph game["Your game (a lampwork::Game)"]
        G["reset, step, render, hud, menu"]
    end
    subgraph engine["components/lampwork: the engine (C++17, standard headers only)"]
        D["lampwork_3d: camera, meshes, particles"]
        T["lampwork_terrain: Heightfield, Scene, the land drawn"]
        S["lampwork_sky, lampwork_light"]
        M["lampwork_model, lampwork_ball"]
        F["lampwork_fx, lampwork_vehicle"]
        C["lampwork_common: colour, Rng, noise, the polygon filler"]
        A["lampwork_audio: the 48 kHz mixer"]
        H["lampwork_hud, lampwork_sound: what every host shares"]
    end
    subgraph hosts["Hosts"]
        E["components/lampwork_esp32 + a board's glue (boards/)"]
        R["tools/runner: the runner and the player"]
    end
    G --> D & T & S & M & F
    D & T & S & M & F --> C
    E & R --> G
    E & R --> H
    H --> A
```

The engine has no ESP-IDF, RTOS or operating system calls, so the same sources build as an ESP-IDF component and as
a plain CMake library. Everything that touches hardware or a clock is the host's.

## Inside render()

There is no depth buffer. Things are drawn far to near and the nearer paint over the farther (the painter's
algorithm), so the order is the whole of the work.

```mermaid
flowchart LR
    SK["Sky::draw<br>every pixel"] --> SC["Scene: land cells in view<br>+ the game's own items"]
    SC --> SO["Scene::sort<br>far first"]
    SO --> DR["each item drawn<br>as its turn comes"]
    DR --> FR["the frame<br>W x H RGB565"]
    FR --> HU["the host: HUD and menu<br>drawn over it"]
```

1. **The sky** (`lampwork_sky.h`) writes every pixel: a gradient from the haze to the zenith and two layers of far
   ridges, worked out in 2 x 2 pixel blocks, then the sun's glow, a storm front, clouds and birds. Whatever the land
   covers is drawn over.
2. **The land** (`lampwork_terrain.h`) is a `Heightfield`: the game's height function, worked out once a lattice
   point and kept in a 64 x 64 cache round the camera. Each cell in view (`in_view()`) goes into a `Scene` with its
   depth. The game adds its own things to the same scene: models, effects, a ball, a vehicle.
3. **`Scene::sort()`** orders the items far first (a `Scene` holds 2,400), and the game draws each as it comes. A cell
   is two flat triangles, coloured by the game and lit by a `Light`: sky light, the sun, a fill, gloss, and fog by
   distance (`lampwork_light.h`).
4. **Models** (`lampwork_model.h`) are convex parts built once. A convex part's faces turned to the camera never
   overlap, so only the parts need ordering, by the axes on which their boxes are apart. Decals lie on the faces, and
   a dark outline can go round the silhouette.
5. **Effects** (`lampwork_fx.h`: dust, smoke, spray, chunks, splats, tracks, ripples, motes) live in fixed pools and
   are drawn one by one, so each sorts with everything else.
6. Every polygon ends in `lampwork_common`'s filler, row by row, in one colour. Flat shading is the look, and it keeps
   a polygon's cost mostly in its setup.

The draw counters (`lampwork::Stats`) count what a frame filled: polygons, rows, pixels, glows, puffs, sky pixels.
The desktop tools read them to estimate a board's time for each frame; on the board they are off unless Kconfig's
`LAMPWORK_STATS` turns them on.

<p>
<img src="media/frame-drive.png" width="240" alt="The drive template's frame as render() drew it at 240 by 240: a dark buggy from behind on green hills under a blue sky, with no words on it">
<img src="media/template-drive.png" width="480" alt="The same frame doubled to 480 by 480 with the default HUD over it: a Time meter, the score 1, the message Flag 1! +12 s and the line Next flag 54 m, best 1">
</p>

<sub>Left: the frame as `render()` drew it (the `drive` template at 6 s). Right: the same frame with the default HUD
drawn over it and doubled, as the ESP-Mosaico's 480 x 480 panel shows it. Both from `lampwork run --view both`.</sub>

## The host's part of a frame

After `render()` the host asks the game for its `Hud`, `Menu` and events. The default HUD (`lampwork::HudPainter`,
`lampwork_hud.h`) draws the score, meters, line, buttons, messages and menu card into the frame in the engine's own
pixel font, and remembers where it drew the buttons and rows so a tap can be matched to them. The default sound
(`lampwork::SoundPolicy`, `lampwork_sound.h`) turns the events into at most two effects a step and the `Hud`'s sound
fields into what sounds on, for the mixer (`lampwork_audio.h`: 48 kHz, mono, 16-bit, integer maths in the sample
loop). Every host uses the same two, so a frame captured by the runner is the frame a board shows.

## On an ESP32

`lampwork::esp32::start()` (`lampwork_esp32.h`) brings the parts up in the order internal RAM needs: the deferred
log, the speaker (unless `start_audio()` started it first), the store, the panel's frames and sender, the input
reader, the temperature sensor, the internal frame (last) and the still frame's copy. Then it starts the game task.

```mermaid
flowchart LR
    subgraph core1["Core 1"]
        GT["lw_game (priority 3, 24 KB stack in PSRAM)<br>input, step, render, HUD,<br>sound's game side, saves asked, pacing, heat"]
    end
    subgraph core0["Core 0"]
        SE["lw_send (8)<br>frame out in DMA chunks,<br>doubled, behind the scan"]
        AU["lw_audio (9)<br>SoundPolicy::apply + Mixer::mix,<br>128 samples a block"]
        IN["lw_input (6)<br>touch and IMU, 100 a second"]
    end
    ST["lw_store (2)<br>NVS writes"]
    LG["lw_log (1)<br>prints the game's log lines"]
    GT -- "frame handed over" --> SE
    SE -- "QSPI + TE" --> P[(panel)]
    GT -- "cues, state" --> AU
    AU --> SP[(speaker)]
    IN -- "fingers, tilt" --> GT
    GT -- "a copy of the save" --> ST
    ST --> NV[(NVS)]
    GT -- "lines" --> LG
```

Cores, priorities and stacks are Kconfig's defaults ("Lampwork ESP32 runtime"); on a single-core chip everything runs
on core 0.

### The presenter

- **Frames.** Two frames in PSRAM are what the sender reads. The game draws into a third in internal RAM when the
  frame plus `Config::internal_reserve` (32 KB) is free there as one block after everything else has started, and
  that frame is copied to PSRAM as it is shown; otherwise it draws straight into PSRAM. On the ESP-Mosaico with the
  board's installer (Wi-Fi and ESP-Iris up), internal RAM's largest block was 139,264 to 143,360 bytes, short of the
  147,968 needed, so the frame was drawn in PSRAM. The measured numbers on this page are with the frame there.
- **Sending behind the scan.** The sender waits for the panel's tearing-effect (TE) edge, then writes the frame down
  the panel's rows just behind its scan, so the glass never shows two frames at once. 460,800 bytes over QSPI at
  40 MHz is about 23 ms on the wire, more than the panel's 16.7 ms refresh, so a frame shows at most every other
  refresh: 30 frames a second. Measured, a send took 29.6 ms (worst 33).
- **DMA chunks, not a panel buffer.** Two chunks in internal RAM, each the frame's width on the panel by 16 panel
  rows (15 KB each at 2x on the 480-pixel panel). The sender makes one chunk's rows while the other goes out:
  each frame row doubled into two panel rows, the bytes swapped for QSPI, and optionally the odd rows dimmed
  (`Config::dim_rows`), the rows behind a card shaded, and an app's own HUD rows drawn (`row_shade`, `row_hook`).
- A board without a TE pin gets frames as the game task's pacing hands them over, which can tear.

### The game task

- **Pacing.** Each turn it reads the input, steps and draws the game, draws the HUD, hands the frame over and rests
  out the rest of its frame time on an `esp_timer`, not the RTOS tick (at 100 Hz a tick comes in 10 ms steps). The
  cap is 30 frames a second. A turn that runs over still rests 1 ms every 100 ms, so the lower tasks on its core
  run. `dt` is the time the last turn took, at most 0.1 s.
- **Heat.** Every 2 s it reads the chip's temperature (and the battery's, through the glue, counted 20 C hotter).
  From 70 C it caps the game at 20 frames a second, from 73 C at 15, and steps back 4 C under each mark: the cores
  rest between frames and the board settles. In the measured runs the chip stayed at 35 to 37 C.
- **Still frames.** While `Game::still()` is true the frame isn't rendered again: a copy of it, before its HUD,
  waits in PSRAM, and it is sent again only when its HUD changes. Unchanged, nothing is drawn or sent.
- **The cost, measured.** Playing the `drive` example at 29.7 to 29.9 frames a second, the game task took 56% of a
  core, the HUD 0.18 ms a frame, and internal RAM had 206 KB free (167 KB at the least).

### Sound, input, saves and the log

- **The speaker worker** runs on core 0 above the sender. Before each block of 128 samples (2.7 ms at 48 kHz) it lets
  the sound policy play its cues and set the mixer, then mixes. The game task hands over the state through a triple
  buffer and the cues through a ring, so neither waits for the other. The speaker opens when something is to be heard
  and closes after about 0.6 s of quiet.
- **The input reader** polls touch and the IMU 100 times a second and makes each step's `Input`: the tilt (taken
  level at the first frame), a drag, taps matched against the HUD as last drawn, the action.
- **Saves** go to the store worker, the runtime's one task that writes flash, because its stack is in internal RAM
  (while flash is written the cache is off, and the game task's stack is in PSRAM). `save()` copies the blob to PSRAM and
  returns at once; NVS is never erased.
- **The log.** The game task and the speaker worker never print to the console themselves: a long line printed by a
  game task held it 28 to 34 ms while the UART took it (measured in Ridgeback's board app). Their lines wait in a
  ring in PSRAM and `lw_log` prints them.
- **The profile line**, every 10 s: frames a second and the cap, the send's time and worst, the wait, the panel's
  refresh, the HUD's draw, the mixer's worst block, free internal RAM and PSRAM with their lows, the chip's
  temperature, each core's idle share with the three busiest tasks, and the game's own `profile()`.

### The hot code in IRAM

On the ESP32-S31 code runs from flash or PSRAM through a 16 KB instruction cache, and the drawing makes many short
calls that can miss in it. The engine's component keeps its hottest objects in internal RAM: a linker fragment,
`components/lampwork/iram.lf.in`, maps `lampwork_common`, `lampwork_3d`, `lampwork_terrain`, `lampwork_sky` and
`lampwork_audio` as `noflash` (Kconfig `LAMPWORK_HOT_IN_IRAM`, on by default). That is about 40 KB of code
(40,384 bytes in the examples' builds for the ESP-Mosaico).

Three things guard it, because a dropped mapping costs drawing time without failing anything:

- The fragment names the component's archive, which depends on how the component was added (`liblampwork.a`,
  `libgkostadinov__lampwork.a`). ESP-IDF ignores a fragment whose archive doesn't exist, without a word, so
  `CMakeLists.txt` writes the fragment from the component's real name.
- With `LDGEN_CHECK_MAPPING=1` in the environment, ESP-IDF's linker script generator stops the build when a mapping
  names an object it can't find. The examples' builds quoted in this repository were made so; set it for yours too.
  `lampwork build --board` also reads the linker's map and says whether each hot object's code is in IRAM.
- At boot the runtime logs whether `lampwork::draw_mesh` is in IRAM, and warns if it isn't.

On the ESP32-S31 IRAM and DRAM are the same 512 KB, so the hot code comes out of the same internal RAM as the heap and
the internal frame. Turn `LAMPWORK_HOT_IN_IRAM` off when internal RAM is short.

## On a desktop

The runner (`<id>_run`, built by `lampwork_add_game()` in `cmake/LampworkGame.cmake`) plays a script at a fixed
1/30 s with no clock, draws the default HUD as a board would, and writes `report.json`, PNGs of the captures (the
frame, or the panel doubled with the HUD), a contact sheet and a hash of every frame. It counts allocations in
`step()` and `render()`, can measure their stack, and estimates a board's time from the draw counters. The player
(`<id>_play`) opens the game in an SDL2 window. `lampwork run` and `lampwork check` drive the runner
([tools/lampwork/README.md](../tools/lampwork/README.md)).

The same build replays a run exactly. A board's frames are close to the desktop's but not equal: another compiler,
another maths library and `-ffast-math` round differently.
