<!-- SPDX-License-Identifier: Apache-2.0 -->
# The game contract

What a Lampwork game promises its host, and what the host does with it. Read it beside
[`components/lampwork/lampwork.h`](../components/lampwork/lampwork.h), which has the `Game` interface, `Input`,
`Hud`, `Menu` and the `EV_*` events with every field's comment. This page gives the rules the header can't: the order
of the calls, the frame's budget on a board, memory, determinism, and what the tools check. It points to the headers
for signatures instead of copying them; `lampwork docs --query WORDS` searches them.

A host is whatever runs the game: the ESP32 runtime on a board (`components/lampwork_esp32`), the desktop runner and
player (`tools/runner`), or an app of your own.

## The Game interface

A game is a class derived from `lampwork::Game`. Five methods are required; the rest have defaults that do nothing.

| Method | The host calls it | The game |
|---|---|---|
| `reset(seed, demo)` | to start a run: `demo` true for the title screen's demo, false for a played run | sets every member again, from the seed alone |
| `step(dt, in)` | once a frame, `dt` in seconds | moves the world on by `dt` with this frame's `Input` |
| `render(frame)` | after `step()`, unless `still()` said the frame wouldn't change | draws every pixel of the `W` x `H` frame |
| `hud(out)` | once a frame, after `step()` | fills in the `Hud`: the score, meters, line, buttons, messages, sound |
| `ending()` | when `over()` has turned true | says why the run ended, for the game-over card |
| `menu()` | once a frame | a `Menu` card to show, or null |
| `wants()` | as input is made | `WANT_*` flags: what the controls mean for this game |
| `still()` | after `step()` | true when `render()` would draw the same frame again (a card up, nothing moving) |
| `save(buf, cap)`, `load(buf, n)`, `resume(seed, buf, n)` | on `EV_SAVE`, and at start with a save | its progress as a blob, and back |
| `progress()` | by a host that shows it | how much is done, per mille, or -1 |
| `inspect(out, cap)` | by the tools, between frames | a `key=value` readout of what the HUD doesn't show |
| `debug(op, arg)` | by scenarios and the developer's keys | the game's own shortcuts (`op` and `arg` are the game's) |
| `transposed()` | at any time (every frame on a board) | true when the frame is drawn column by column (`x * H + y`); the same answer all run |
| `scanned(colour)` | after `Hud::scan` asked for a colour | the colour the host's camera took, or -1 |
| `profile(out, cap)` | every so often, when the host set `lampwork::clock_us` | where its drawing time went |

`over()`, `score()`, `take_events()` and `set_bot()` are not virtual. The game sets the protected members `over_`,
`score_` and `events_` (`events_ |= EV_PICKUP`), and `demo_` itself in `reset()` (`demo_ = demo;`): the host only
passes the flag. `bot_` is the one the host sets, through `set_bot()`.

To name the game to the desktop tools, one of its `.cpp` files ends with `LAMPWORK_GAME(Class, "id", "Title")`
([`tools/runner/lampwork_game.h`](../tools/runner/lampwork_game.h)). A project made by `lampwork new` has it already.

## A frame, as the host runs it

```mermaid
flowchart LR
    I[Input made<br>touch, tilt, keys, script] --> S["step(dt, in)"]
    S --> Q{"still()?"}
    Q -- no --> R["render(frame)"]
    Q -- yes --> K[keep the last frame]
    R --> E["take_events(), hud(), menu()"]
    K --> E
    E --> P[HUD and menu drawn<br>over the frame]
    E --> N[sound: events and Hud<br>to the mixer]
    E --> V[EV_SAVE: save the blob]
    P --> O[frame shown or captured]
```

On the ESP32 runtime the game task does this once a turn (`components/lampwork_esp32/src/run.cpp`): input, the
app's `on_input`, `step()`, `still()`, `render()` (unless still), `take_events()`, `hud()`, `menu()`, the app's
`on_events` and `on_frame`, the sound, the save on `EV_SAVE`, the HUD drawn over the frame, and the frame handed to
the panel's sender. The desktop runner keeps the same order. The default HUD and sound are the same code on both
(`lampwork_hud.h`, `lampwork_sound.h`), so a game looks and sounds on a board as it does in the runner.

- `hud()` is given the same `Hud` each frame on some hosts, as the last call left it. Set every field you use in
  every call, and read none you haven't set in this call.
- `take_events()` is called once a frame. Raise each event in the step it happens: `events_ |= EV_PICKUP`.
- `render()` may be skipped while `still()` is true; the host then keeps the last frame and draws only the HUD again
  when it changes. Say `still()` only when nothing behind the card moves.

### A run's life

```mermaid
stateDiagram-v2
    [*] --> Demo: reset(seed, true)
    Demo --> Played: reset(seed, false)
    [*] --> Played: reset(seed, false)
    [*] --> Played: resume(seed, save)
    Played --> Over: over() turns true
    Over --> Played: reset(seed, false)
    Over --> Demo: reset(seed, true)
```

The title demo plays itself and never ends. A board starts the game with its demo or a played run, as the app says;
`lampwork build --board` makes an app that goes on from the save when there is one, else starts afresh with seed 1.
`set_bot(true)`, called before `reset()`, asks a game that has a pilot to play a real run by itself (a run that can
end), for tests.

## The frame and its budget

- The frame is `lampwork::W` x `lampwork::H` pixels of RGB565 in the CPU's byte order, 4-byte aligned, `W` even. It
  is 240 x 240 unless the build sets `LAMPWORK_FRAME_W` and `LAMPWORK_FRAME_H` (16 to 1024 each); everything built
  against the engine gets the same size. Use `W` and `H`, never 240: `lampwork check --full` builds the game at
  320 x 240 too.
- `render()` draws all of it every frame. The sky (`Sky::draw`) writes every pixel, so a scene usually starts there.
- On a board the runtime caps the game at 30 frames a second (Kconfig `LAMPWORK_ESP32_FPS`), so a frame has 33 ms.
  On the ESP-Mosaico the frame's send to its 480 x 480 panel takes about 30 ms on the other core (measured 29.6 ms,
  worst 33), while the game task draws the next frame. `step()`, `render()` and the HUD together have to fit in
  33 ms too.
- What that bought, measured on one ESP-Mosaico (ESP32-S31 at 320 MHz, December 2026): the `drive` example
  `render()` p50 23.9 ms, `hello` 17.2 ms, `model` 14.8 ms; the default HUD 0.18 ms. The `drive` example played at
  29.7 to 29.9 frames a second, the game task using 56% of a core. Ridgeback, the off-road game the engine grew up
  in, takes 22 to 38 ms a frame there and plays at 24 to 30 frames a second.
- A warm board slows down: the runtime caps the frame rate at 20 from 70 C and at 15 from 73 C (Kconfig), and steps
  back 4 C under each mark.
- On the board code runs from flash and PSRAM through a 16 KB instruction cache, and the frame is drawn in PSRAM:
  each call and each polygon costs far more than its pixels. Fewer, larger polygons are cheaper than many small
  ones. The engine's hottest code is kept in internal RAM ([how-it-works.md](how-it-works.md)).
- On a desktop the draw counters (`lampwork::Stats`, `lampwork_common.h`) let `lampwork run` estimate a board's time
  for each frame, and `lampwork check` warns when a run's p95 is over 33 ms. It is a rough guide, about 9 ms off on
  scenes it was not fitted to; only a chip measures (`examples/esp32/bench`). It counts only the engine's draws:
  pixels a game writes in its own loops (the `minimal` template's `water()` rows, say) are not in it.

## Memory

- **Nothing is allocated in `step()` or `render()`.** Every engine object is a fixed pool: a `Scene` holds 2,400
  items, `Fx` 240 puffs, `Motes` 600, `Splats` 320, `Tracks` 640, `Particles` 160, a `ModelFrame` 2,200 corners and
  380 faces, `Light` 4 glows. A full pool drops what comes after (`Scene::add` returns false). Size your own arrays
  up front, as members. `lampwork check` counts allocations in the second half of a 60 s run and fails on any.
- **Keep big objects off the stack.** The board's game task has a 24 KB stack (in PSRAM). On a 64-bit desktop a
  `Scene` is 38 KB, a `Heightfield` 48 KB, a `ModelFrame` 82 KB, `Splats` 51 KB: make them members of the game.
  `lampwork check --full` measures the stack `step()` and `render()` take (`stack_24k`).
- **Where the game lives.** On the board the game object is made with `new`, which tries PSRAM first, so its
  members are in PSRAM; internal RAM goes to the engine's hot code, the DMA chunks, the sound and the radios.
- **A frame is 115,200 bytes** at 240 x 240. The game never keeps one of its own: it is handed the frame to draw.

## Determinism

The same build, seed and input give the same frames. The tools rest on it: a scenario is a test only because its
run comes out the same each time.

- Everything that changes comes from `reset(seed, demo)`, `step(dt, in)` and the calls above. `reset()` sets every
  member again, including what the demo changed (the camera, timers, effects, caches).
- Random numbers come from `lampwork::Rng`, seeded in `reset()`. No `rand()`, `time()`, `std::chrono`, clocks or
  `std::random_device`: `lampwork check` finds them in the game's sources and fails `deterministic`.
- No state in static or global variables: the checks make fresh game objects and compare them.
- `lampwork::clock_us` is for `profile()` only. The runner leaves it unset.
- No pointer values used as numbers, and no reading of memory the game didn't set.
- The same frames hold for one build. Another compiler, CPU or flag (the engine builds with `-ffast-math`) gives
  frames that are close but not equal, so compare a board's frames with a desktop's by eye, not by hash.
- On a board `dt` is the time the last turn really took, at most 0.1 s. The runner steps 1/30 s each frame unless a
  script asks for `dt jitter` (0 to 0.25 s, with a stall), which `lampwork check --full` runs (`dt_robust`). A game
  that steps its physics in fixed short steps inside `step()` (as `Vehicle` does) stays stable at any `dt`.

## The HUD and the menu

The game describes its HUD; the host draws it, with the engine's default HUD (`lampwork::HudPainter`,
[`lampwork_hud.h`](../components/lampwork/lampwork_hud.h)) on every host that has one. The game never draws words
itself.

<p>
<img src="media/template-drive.png" width="240" alt="The drive template's HUD: a Time meter top left, the score 1 at the top, the message Flag 1! +12 s under it, and the status line Next flag 54 m, best 1 at the bottom, over a buggy on green hills">
<img src="media/menu-explore.png" width="240" alt="The explore template's journal: a Menu card titled Journal, the line You found The Ring of Stones, five rows of landmarks with notes such as found and ahead right, and a Close button">
</p>

<sub>Left: a `Hud` (the `drive` template). Right: a `Menu` (the `explore` template's journal). Both drawn by the
default HUD, from `lampwork run`'s captures.</sub>

- **`Hud`**: the score (and `lifetime`, the best so far, or `no_score` for a game with none), up to two meters
  (0..1, each with a colour and a name), `stage`, a status `line` (63 bytes), up to four `button`s (a label of about
  six characters at 240 pixels, an icon, on or off), a `toast` shown when `toast_seq` changes (two lines at most),
  `quiet`, a `cinematic` title (past 0.5 the HUD's words and buttons hide), a full-screen `map` with up to 40
  `map_mark`s, and the fields the sound reads.
- **Not drawn by the default HUD yet**, on the desktop or on a board: the icons (`HudButton::icon`, `Menu::icon` and
  `title_icon`, `MapMark::icon`), `Hud::cargo`'s gauge, `Hud::tip`'s warning lights and `Hud::scan`'s camera view.
  They are for a host that draws its own. A game that needs one shown draws it in its frame.
- **`meter_name` and `meter2_name` are pointers**, not copies: the host may draw the `Hud` after the next step, from
  another thread. Point at text that stays, such as a string literal.
- **Map marks are in panel pixels**, twice the frame's (0..2W), as the reference board shows the frame doubled.
  Everything else the game gives (`Input::tap_x`, the frame) is in frame pixels.
- **`Menu`**: a card with a title, a body, up to six rows (words, a note, an icon, a second line, a swatch, pips; a
  row not `enabled` can't be chosen; a `plain` row only tells) and a way out. Change `seq` whenever its words change.
  While a menu is open every tap is the menu's: a row chosen comes back as `Input::choice` (its index), the close
  button as -2.
- **Buttons** come back as `Input::button` (0..3) in the frame they were tapped.
- The default HUD keeps 40 frame pixels clear of the corners (the ESP-Mosaico's rounded glass); keep the game's own
  important pixels out of them too.

`lampwork check`'s `hud_limits` runs the game and fails on a meter outside 0..1, a number that isn't finite, text not
ended within its array, a meter name that changes from frame to frame, or a `still()` that wasn't.

## Input

`Input` is the same on every host, filled from what it has: tilt and touch on a board, keys on a desktop, a script
in the runner. `lampwork.h` comments each field.

- **Held** input lasts while held: `x`, `y` (-1..1, x right, y forward or up the screen), `turn` (radians this step),
  `left`, `right`, `module_left`, `module_right`, `look`. `absolute` says `x` and `y` come from a position held (a
  tilt, where level is the middle) rather than a drag's push.
- **One-frame** input lasts one step: `action` (a quick tap, a second finger or a shake on a board), `tap_x` and
  `tap_y` (where a quick tap was, in frame pixels), `button`, `choice`, `shake`.
- `wants()` changes how a board makes it: `WANT_PEDALS` (the module's buttons are pedals), `WANT_DRAG_LOOK` (a drag
  looks round while the tilt steers), `WANT_TWO_THUMBS` (left thumb steers, right thumb drives), `WANT_NO_SHAKE`.
- On the board the tilt steers by default (about 29 degrees is full steering), a drag steers without an IMU, and a
  tap on the HUD's buttons or a menu is theirs, never the game's action
  ([`components/lampwork_esp32/README.md`](../components/lampwork_esp32/README.md), "The controls").

## Sound

The game makes no sound calls. It says what happened and what is going on, and the host's sound policy
(`lampwork::SoundPolicy`, [`lampwork_sound.h`](../components/lampwork/lampwork_sound.h)) plays it through the
engine's 48 kHz mixer:

- **Events**: each `EV_*` bit raised in a step plays its effect (`EV_X` is `1 << SND_X`), at most two a step, the
  weightiest first. A specific event is heard in place of the plain one raised with it (`EV_SHIMMER` over `EV_LEVEL`).
  `EV_SAVE` is not a sound. `lampwork.h` says which event suits which moment.
- **What sounds on**, from the `Hud`: the engine (`engine` 0..1, -1 for none, its load, whine and slip), the ground
  under the tyres, water, a winch, the land's bed (wind, rain, birds, crickets, a falls), an animal's call with
  `EV_CALL`, the music's mood and key, and a run's pulse. Leave a field at 0 for silence.

## Saves

- `save(buf, capacity)` writes the game's progress and returns its size (0: nothing to keep). `load()` takes it back
  after `reset(seed, false)`; `resume(seed, blob, size)` does both and may set up only what the save needs.
- Raise `EV_SAVE` when progress is worth keeping now. The host then calls `save()` and stores the blob: in NVS on a
  board (namespace `lw_<id>`, shortened for a long id, key `save`, up to 8,192 bytes in an app made by
  `lampwork build --board`), in a file in the runner (up to 64 KB).
- Keep the blob small and versioned: a version first, new fields only at the end, a newer version refused
  (`load()` returns false), and never write over a blob you couldn't read.
- `lampwork check`'s `save_roundtrip` saves, loads into a fresh game and saves again; the bytes must be the same.

## What the runner and the checks assume

The runner (`<id>_run`) plays a script at a fixed 1/30 s, with no clock, every frame stepped, rendered and its HUD
drawn as a board would, and writes `report.json`, PNGs, a contact sheet and a hash of every frame. `lampwork check`
builds on it. A game that keeps the rules above passes; each check's failure says what to fix:

| Check | What it assumes |
|---|---|
| `build_strict` | the game's sources build with `-Wall -Wextra -Werror` |
| `deterministic` | the smoke scenario played twice gives the same frames; no clock or `rand()` in the sources |
| `not_blank`, `moves`, `input_matters` | frames have content from 1 s on, change within the first second, and differ with input from the idle scenario's |
| `demo_never_ends` | 60 s of the title demo without `over()` |
| `reset_after_demo` | after 10 s of demo, `reset(seed, false)` plays as a fresh game does |
| `no_play_alloc` | no allocation in `step()` or `render()` in the second half of a 60 s run |
| `hud_limits`, `save_roundtrip`, `expectations` | as above, and every scenario's `expect` entries |
| `board_budget` | warns (never fails) when a run's p95 board estimate is over 33 ms |
| `--full`: `sanitize`, `dt_robust`, `stack_24k`, `frame_320x240` | clean under ASan and UBSan; odd `dt`; at most 24 KB of stack; a 320 x 240 frame |

`lampwork docs --page checks` and `--page scenarios` have the details, and
[docs/agents.md](agents.md) the loop that uses them.
