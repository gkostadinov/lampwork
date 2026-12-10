# lampwork_esp32

The ESP32 runtime for the Lampwork 3D game engine. It runs one `lampwork::Game` on an ESP32 at a steady frame
rate, and it does not depend on any one board. It does the following:

- reads the touch panel and the IMU and turns them into each step's `lampwork::Input`, taps on the HUD's buttons
  and the menu's rows included;
- steps and draws the game, pacing each frame with an esp_timer;
- draws the game's HUD and menus over the frame (see [The HUD](#the-hud));
- sends the frame to the panel in DMA chunks, just behind the panel's scan (TE pin);
- feeds the speaker from the engine's mixer (see [Sound](#sound));
- saves the game's progress to NVS;
- prints a profile line.

The HUD and the sound are the ones every Lampwork host shares: the engine's `lampwork::HudPainter`
(`lampwork_hud.h`) and `lampwork::SoundPolicy` (`lampwork_sound.h`). A game looks, plays and sounds on a board as it
does on the desktop.

A small glue component describes the board in a `lampwork::esp32::Board` (`lampwork_esp32_board.h`). It brings up
the panel, speaker, touch panel and IMU through the board's BSP, and fills in handles and callbacks. A `Board` left
as constructed is a null board: frames are drawn but not sent, and nothing is heard or read. It builds and runs on
any target.

ESP-IDF 5.4 or later (declared; only ESP-IDF 6.2 has built it). Built for the ESP32-S31 (a preview target in ESP-IDF
6.2) and the ESP32-P4 (see `test_apps/spin`). It has run on one ESP-Mosaico (ESP32-S31), in the games example
(`examples/esp32/games`, drive at 29.7-29.9 frames a second) and the bench (25.7-29.9); not yet on the P4. The Xtensa chips
(ESP32-S3, ESP32) have not been compiled.

## Use

In the app's `main/idf_component.yml`, once the ESP Component Registry has v0.1.0 (it is tagged here, and not
uploaded there yet; until then, clone this repository and name its `components/lampwork_esp32` and
`components/lampwork` with `override_path`, as the examples do):

```yaml
dependencies:
  gkostadinov/lampwork_esp32: "0.1.*"   # brings the engine with it
```

Add your board's glue too (`boards/README.md`). In `app_main`:

```cpp
#include "lampwork_board_esp_mosaico.h"            // your board's glue
#include "lampwork_esp32.h"

extern "C" void app_main(void)
{
    lampwork::esp32::Board board;                  // (left as constructed: the null board)
    lampwork::esp32::esp_mosaico::init(&board);    // the glue brings the board up and fills the Board in

    lampwork::esp32::start_audio(board, 30);       // 1. the speaker, before anything else takes internal RAM
    start_radios();                                // 2. Wi-Fi, Bluetooth: the app's own

    static MyGame game;
    lampwork::esp32::Config config;
    config.nvs_namespace = "mygame";
    config.save_key = "save";                      // EV_SAVE saves Game::save()'s blob under this key
    lampwork::esp32::store_start(config.nvs_namespace);
    uint8_t blob[512];
    size_t len = 0;
    if (lampwork::esp32::load("save", blob, sizeof(blob), &len) != ESP_OK || !game.resume(1, blob, int(len))) {
        game.reset(1, false);
    }
    ESP_ERROR_CHECK(lampwork::esp32::start(game, board, config));  // 3. the rest, then the game task
}
```

`start()` brings things up in the order internal RAM needs, and logs the free internal RAM after each stage:

1. the deferred log;
2. the speaker, unless `start_audio()` already started it;
3. the store;
4. the panel's frames and DMA chunks, and the sender;
5. the input reader;
6. the chip's temperature sensor;
7. the internal frame, last;
8. the still frame's copy (in PSRAM);
9. the game task.

Start the speaker first and the radios before `start()`. The speaker's DMA buffers and its task's stack must come
from internal RAM, and Wi-Fi and Bluetooth take a lot of it.

`start()` checks the frame against the panel and the NVS names (`save_key`, `nvs_namespace`: 1 to 15 characters)
before it starts anything. A failure after that is final: what had started stays up, idle, and `start()` returns
`ESP_ERR_INVALID_STATE` from then on. Treat it as fatal (`ESP_ERROR_CHECK`) or restart the chip. The store and the
speaker are not failures: without them the game runs unsaved or silent, and the log says why.

## Tasks

| Task | Core | Priority | Stack | Does |
|---|---|---|---|---|
| `lw_game` | 1 | 3 | 24 KB, PSRAM | `Game::step()`, `render()`, the HUD and its hit tests, the sound policy's `update()`, the app's hooks, pacing, heat, profile |
| `lw_send` | 0 | 8 | 4 KB, internal | the frame out in DMA chunks; `row_shade` and `row_hook` |
| `lw_audio` | 0 | 9 | 4 KB, internal | the sound policy's `apply()` and the mixer, 128 samples a block (2.7 ms at 48 kHz); the speaker callbacks |
| `lw_input` | 0 | 6 | 4 KB, PSRAM | touch and IMU, 100 times a second; `read_touch`, `read_motion` |
| `lw_store` | any | 2 | 4 KB, internal | every NVS read and write; `SaveDone` callbacks |
| `lw_log` | any | 1 | 3 KB, PSRAM | prints the game's and the speaker's log lines |

The cores and priorities are in Kconfig. On a single-core chip, everything runs on core 0. The stacks in PSRAM need
`CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM` (see [Memory](#memory)).

- **The game task** never writes flash. Its stack is in PSRAM, and while flash is written the cache is off. Saves
  go to the store worker as copies. The app's hooks (`button_at`, `on_input`, `on_events`, `on_frame`, `on_turn`)
  run on it, inside its frame time: keep them short, never write flash from them (call `save()`), and never hand a
  stack buffer to DMA. It owns the HUD: the hit tests read where the HUD last drew its buttons and rows on this task,
  between draws, never on the input reader's.
- **The speaker worker** runs above the sender on the same core. A mixed block is short, but a sender blending
  every chunk (a card over the whole screen) runs long enough to starve a lower task. It and the game task share
  the sound policy without waiting for each other: cues go through a ring, the state through a triple buffer
  (`lampwork_sound.h`).
- **The sender** waits for the panel's TE edge, then writes behind the scan, top to bottom. Keep the panel at its
  native rotation: a mirrored or swapped scan tears. A wrong TE pin is noticed after three missed edges, and frames
  then go out unsynchronised.
- **The log printer:** the game task and the speaker worker never print to the console. A 450-byte line held a
  game task for 28-34 ms while the UART took it (measured in Ridgeback's board app, which this runtime is adapted
  from). Their lines wait in a ring in PSRAM, and `lw_log` prints them.
  This is made for Log V1, ESP-IDF's default. Log V2 (`CONFIG_LOG_VERSION_2`) holds the console's lock across every
  line, a deferred task's too: the game task then still waits for the lock while another task prints, `lw_log`'s
  own lines included. Fewer hitches than without the deferred log, but not none; the log warns at start.

## Memory

The frame is `lampwork::W` x `lampwork::H` RGB565: 115,200 bytes at 240 x 240.

- **The frames:** two in PSRAM, read by the sender.
- **The still frame's copy:** with the HUD on (or `on_frame` set), a third frame in PSRAM keeps a still frame as the
  game drew it, so its HUD can be drawn again alone (see [The HUD](#the-hud)). Without PSRAM it takes internal RAM
  only when the frame plus `Config::internal_reserve` is free there as one block; without it, a still frame is
  rendered again each turn.
- **The internal frame:** the game draws into a third frame in internal RAM when the frame plus
  `Config::internal_reserve` (32 KB) is free there as one block, after everything else has started. It is copied
  into a PSRAM frame as it is shown. Otherwise the game draws straight into the PSRAM frames. The log says which
  (`drawn in internal RAM` or `drawn in PSRAM`).
- **The DMA chunks:** two in internal RAM, each the frame's width on the panel x `Board::chunk_rows` rows. At 2x on
  a 480-pixel panel with 16 rows, that is 15 KB each.
- **Internal RAM** also holds the mixer and its blocks (about 2 KB), the sound policy (652 bytes), the HUD's painter
  (184 bytes) and the internal stacks in the table above. Everything else is in PSRAM, the game's `Hud` (1.7 KB)
  included.

On a target without PSRAM, everything is in internal RAM. Set `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0` so that the
game's own allocations go to PSRAM.

The task stacks in PSRAM (the game task, the input reader, the log printer) need
`CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM`. It is on by default on every chip but the classic ESP32. Without it, or
when PSRAM has no room, those stacks take about 31 KB of internal RAM, and the log warns for each. The internal
stacks are asked for as internal, so `CONFIG_FREERTOS_PLACE_TASK_STACKS_IN_EXT_RAM` doesn't move them: the store
worker writes flash from its stack.

On the ESP32-S31, IRAM and DRAM are the same 512 KB. The engine's hot code in IRAM (LAMPWORK_HOT_IN_IRAM) comes out
of the same internal RAM as the heap and the internal frame.

## Describing a board

Fill in what the board has; leave the rest as constructed.

- **Panel**
  - `panel`, `panel_io`: from the BSP, initialised and switched on. The runtime takes over the IO's transfer-done
    callback.
  - `width`, `height`: the panel's pixels.
  - `scale`: 2 doubles the frame both ways. A frame that doesn't fit doubled is shown at 1; a smaller frame is
    centred, with black around it.
  - `swap_bytes`: the panel takes the high byte first. True for SPI, QSPI and most 8080 panels.
  - `chunk_rows`: panel rows a DMA transfer carries.
  - `te_gpio`: the tearing-effect pin, or -1 for none. Without one, frames go out as the game task's pacing hands
    them over.
  - `set_brightness`: the backlight or the panel's own brightness.
- **Speaker:** `audio_open`, `audio_write` and `audio_close`, with 16-bit PCM at 48 kHz in `audio_channels`.
  `audio_write` returns once its DMA has taken the samples, which paces the worker.
- **Input**
  - `read_touch`: the fingers in panel pixels. Return `ESP_ERR_NOT_FINISHED` when the controller has no new
    report.
  - `read_motion`: the accelerometer in g and the gyroscope in degrees a second, in the sensor's own axes.
  - `imu_map`: which sensor axes point along the screen. Bits 0-1 are the sensor axis pointing right, and bit 2
    flips it. Bits 3-4 are the axis pointing up the screen, and bit 5 flips it. 8 means x right, y up.
- **Battery:** `battery_c`, the battery's temperature, for heat easing.

For example, an ESP-Mosaico glue sets:

- the CO5300 480 x 480 QSPI panel and its IO, at 2x, TE on GPIO 43, bytes swapped;
- the ES8311 speaker through esp_codec_dev;
- CST9220 touch;
- a BMI270 IMU with map 8;
- the panel's brightness command.

Board glue lives in its own component, next to the board's BSP. This runtime depends on no BSP: only on esp_lcd (it
draws through the panel handle and takes over its IO's transfer-done callback) and on ESP-IDF's own drivers (GPIO for
the TE pin, the temperature sensor, NVS).

## The HUD

After `Game::render()` the game task draws the game's `Hud` and its open `Menu` into the frame with the default HUD
(`lampwork::HudPainter`, `lampwork_hud.h`): the score, meters, status line, buttons, messages, map marks, the
cinematic title and the menu's card, in the engine's own pixel font. `Config::hud_style` sets its look, and its
`corner` the display's rounded corners in frame pixels (40 by default, the ESP-Mosaico's; 0 for a square display).

- **Taps** go to what the HUD last drew. A finger that goes down on one of its buttons presses it: `Input::button`
  when the finger lifts still on the button, or at once while the tilt steers. That finger never steers or taps.
  While a menu shows, every finger is the menu's: one let go on the row it went down on chooses it
  (`Input::choice`; -2 for the close button), and no tap, drag or action reaches the game. A finger already down as
  the menu opened stops driving the game until the menu closes, and a shake isn't the action (`Input::shake` is
  still set). The tilt still steers, so a game stops behind its card whatever must stop. Elsewhere a quick tap is the
  game's (`Input::tap_x`, `tap_y` and the action). The hit tests run on the game task, which draws the HUD, against
  its layout as last drawn.
- **Still frames.** While `Game::still()` says the frame wouldn't change (a card or a map up, nothing behind it
  moving), the frame is rendered once more and copied, before its HUD, to PSRAM. From then on it is sent again only
  when its HUD changes: a message fading in or out, a new score, the menu's words, or `on_frame` saying the app's
  own HUD changed. The HUD is then drawn over the copy, never over a frame that already has one on it. Unchanged,
  nothing is drawn or sent, and the panel keeps showing the last frame.
- **Cost.** On a desktop (Apple silicon, the engine at -O3), Spin's HUD (a score, a status line, two buttons) takes
  about 5 us to draw, a HUD with a meter, a stage and three buttons about 8 us, a message adds about 2 us, and
  Spin's menu (three rows, the whole frame dimmed behind its card) about 21 us. Telling whether a still frame's HUD
  changed takes under 0.5 us. On a board the profile line gives the HUD's average draw (`hud ... us`).
- **The app's own drawing:** `Config::on_frame` gets each frame the game renders before the HUD goes over it (null on
  a still turn: what the app drew into the last one stays, kept with the copy).
- **An app with a HUD of its own** turns this one off (`Config::hud = false`) and draws its own, into the frame in
  `on_frame` or at the panel's resolution:
  - `Config::row_shade` says how bright the game shows behind a card, per row, and `Config::row_hook` draws the HUD's
    pixels over each panel row. Both run on the sender task, so keep them short and in IRAM. Double-buffer the HUD:
    the game task draws into one copy while the hooks read the other, and swaps when it finishes. Return `true` from
    `on_frame` when the HUD changed, so that a still frame is sent again.
  - `Config::button_at` returns the app's button under a frame pixel, or -1 (it also stands in for the default
    HUD's buttons when that is on).
  - Menu rows: in `Config::on_input`, hit-test `Input::tap_x` and `tap_y` (a quick tap, in the frame's pixels,
    given once as the finger lifts) against the rows the app drew. Set `Input::choice` to the row, or -2 for the
    way out, and clear `Input::action` so the tap isn't also the game's action.
- **What only the app knows** goes in `on_input`: `Input::level`, `pad`, `camera`, `show_speed` and `module`.

## The controls

- **Tilt** (`Config::tilt`, with an IMU): the board's tilt steers. `Input::absolute` is set, and the turn of the
  board is in `Input::turn`. The level is taken where the board is held at the first frame, and again after
  `level_tilt()`, which an app calls as a run starts or resumes. About 29 degrees is full steering. A game with
  pedals (`WANT_PEDALS`) waits for about 3.5 degrees. `Config::tilt_flip` turns forward round.
- **A finger's drag** steers instead, from where it went down. With the tilt steering and `WANT_DRAG_LOOK`, it looks
  round (`Input::look`).
- **The action:** a quick tap, a second finger, or a shake. A shake isn't the action for `WANT_NO_SHAKE`. A tap on
  the HUD's buttons or on a menu is theirs, not the action (see [The HUD](#the-hud)).
- **The halves:** a finger held on either half sets `Input::left` or `right`.
- **Two thumbs** (`WANT_TWO_THUMBS`, tilt off): a thumb on the left half steers and one on the right drives. A finger
  along the top looks round, and its tap is the action.
- **A full-screen map** (`Hud::map`): every finger drags it.

## Sound

The speaker worker plays the engine's mixer (`lampwork::Mixer`, `lampwork_audio.h`) through the default sound
policy every Lampwork host shares (`lampwork::SoundPolicy`, `lampwork_sound.h`), so a game sounds on a board as it
does on the desktop. Each turn, after `Config::on_events`, the game task hands the policy the step's events, the
game's HUD and its menu (`update()`); before each block the worker lets it play its cues and set the mixer
(`apply()`). Neither waits for the other.

- **Effects, from the step's events:** each `EV_*` with a sound is its effect, at most two a step, the weightiest
  first. The specific event is heard in place of the plain one the engine raises with it (`EV_SHIMMER` over
  `EV_LEVEL`, `EV_WRECK` over `EV_HIT`, and so on); `EV_SAVE` is never heard.
- **An animal's call:** with `EV_CALL`, `Hud::call` at `Hud::call_level`.
- **What sounds on,** from the HUD: the engine, the land's bed, the tyres, the water, the winch, the music and a
  run's pulse. It lapses to silence 0.3 s after the game task last handed it over.
- **Under a menu or the map** (or with `set_sound_mode(lampwork::SOUND_PAUSED)`), the engine settles to an idle and
  the land is softer. `SOUND_TITLE` and `SOUND_OFF` are there too.

The rules in full are in `lampwork_sound.h`. To change what is heard, edit the step in `Config::on_events`, which runs
first: clear an event's bit to mute it (`events &= ~lampwork::EV_HIT`), or clear it and set another's to play that
effect instead. Zero a HUD field (or set `Hud::engine` below 0) to silence what it drives. `sound()` is the policy's
game-task side, for the app's hooks: the player's settings (`settings.sound`, `settings.music`) and the app's own
effects (`play(lampwork::SND_START)` as a run starts). The level is `set_volume()`'s: `set_volume(0)` silences
everything and closes the speaker at once.

The speaker opens when something is to be heard and closes after about 0.6 s of quiet, through the board's
`audio_open` and `audio_close`.

## Haptics and the app's own reactions

`Config::on_events` gets each step's events and the game's HUD on the game task, before they are heard, saved and
drawn: buzz a motor on `EV_PICKUP` or `EV_HIT`, rumble by `Hud::jolt`, light LEDs by `Hud::tip`. The runtime has no
haptics of its own; a board's glue exposes its motor (the ESP-Mosaico's `buzz()`).

## Saves

`save()` copies a blob to PSRAM and returns at once. The store worker writes it, and a newer save of the same key
replaces one still waiting. A blob the game can do without (a photo, a copy set aside) passes `keep_free`, the bytes
of the required blobs that must still be rewritable after it. NVS writes a blob's new copy before erasing the old
one, so an optional blob never takes the room the saves need. `load()` waits for the worker, after any saves asked
for before it. The NVS namespace is the app's. NVS is never erased here: a full or newer NVS is reported, and saves
then fail.

## Kconfig ("Lampwork ESP32 runtime")

| Option | Default | |
|---|---|---|
| `LAMPWORK_ESP32_FPS` | 30 | frames a second at most (`Config::fps` 0: no cap, see [Timing each turn](#timing-each-turn)) |
| `LAMPWORK_ESP32_HEAT` | y | ease off when hot: |
| `LAMPWORK_ESP32_WARM_C`, `WARM_FPS` | 70, 20 | - warm: 20 frames a second from 70 C |
| `LAMPWORK_ESP32_HOT_C`, `HOT_FPS` | 73, 15 | - hot: 15 frames a second from 73 C |
| `LAMPWORK_ESP32_STILL_REST_MS` | 30 | a still frame's rest |
| `LAMPWORK_ESP32_INTERNAL_FRAME` | y | draw into internal RAM when there is room |
| `LAMPWORK_ESP32_INTERNAL_FRAME_RESERVE` | 32768 | internal RAM left free besides it |
| `LAMPWORK_ESP32_LOG_DEFER` | y | the game's and the speaker's lines printed by `lw_log` (made for Log V1) |
| `LAMPWORK_ESP32_LOG_RING` | 4096 | the deferred log's ring, bytes of PSRAM |
| `LAMPWORK_ESP32_PROFILE_S` | 10 | the profile line's period, s (0: none) |
| Tasks: `*_CORE`, `*_PRIORITY`, `GAME_STACK` | see above | |

With heat easing, the step back down comes 4 C under each mark. The battery counts at its reading + 20 C.

## The profile line

Every 10 seconds the game task logs a line, which `profile_line()` also returns. It shows:

- the frame rate and its cap;
- the frames sent, with the send's average and worst time and the game's wait;
- the panel's refresh;
- the default HUD's average draw;
- the mixer's worst block;
- free internal RAM and PSRAM, with their low-water marks;
- the chip's temperature (and the battery's);
- touch reports that came late;
- each core's idle share and the three busiest tasks;
- the game's own sections (`Game::profile()`).

The cores' share needs `CONFIG_FREERTOS_USE_TRACE_FACILITY` and `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS`.

## Timing each turn

`Config::on_turn` gets what each turn took, at its end on the game task (`TurnTimes`, in microseconds):

- `Game::step()`, `Game::render()` (0 on a still turn) and the default HUD's draw;
- the wait to hand the frame over while the frame before was still going out;
- that frame before's send, from its first chunk, just behind the panel's scan, to its last out. The sender's wait
  for the scan (the TE edge, up to a refresh) isn't in it. It is known once the frame is out, so it comes a turn
  late, and is 0 without a panel;
- the whole turn, all the game task did for the frame but its rest;
- the chip's temperature as last read (every 2 s).

With `Config::fps` at 0 there is no cap: each turn follows the last at once, and the turns' times say what the board
can sustain. The task still rests 1 ms every 100 ms, so the lower tasks on its core run. Turn heat easing off
(`Config::heat`) for that too, or a warm chip caps the rate at 20. `examples/esp32/bench` is built on these: fixed
scenes, timed this way, one JSON line each.

`frames_shown()` counts the frames handed to the sender since `start()`, from any task. It is for whatever waits on
the game having drawn, such as the ESP-Mosaico installer's health check (`boards/lampwork_mosaico_iris`).

## The frame shown, for a screenshot

`copy_shown_frame(out)` copies the frame shown last (handed to the sender; with the null board, the last one drawn)
into `out`: `lampwork::W` x `lampwork::H` native RGB565 pixels, row by row (a transposed frame turned back), as the
game and `on_frame` drew it, with the default HUD over it. What the sender adds on the way to the panel isn't in it:
the doubling, the dimmed rows, `row_shade` and `row_hook`'s drawing. It is for a screenshot or a mirror of the
display, as the ESP-Mosaico installer's screen view takes it (`boards/lampwork_mosaico_iris`). Any task.

The game never waits for it. A frame is drawn over only once the one after it is shown, so a copy made while no newer
frame was shown is whole; one that a newer frame overtook is made again, three times at most (then
`ESP_ERR_TIMEOUT`, and `out` may mix two frames' rows). The game task's part is a store and a memory fence a frame;
the copy (115,200 bytes out of PSRAM, strided when the frame is transposed) is the caller's, on its own task. With
no panel and the game drawing into the internal frame (`Config::internal_frame` claimed it; see [Memory](#memory)),
which is then never copied out, there is nothing kept to copy (`ESP_ERR_NOT_SUPPORTED`). On a chip without PSRAM the
frames themselves are in internal RAM, and are copied as usual. Before the first frame, `ESP_ERR_INVALID_STATE`. An
app that never calls it pays only that store and fence.

## The boot self-check

- The frame is checked against the panel before anything is allocated.
- The frame's alignment is checked.
- Free internal RAM and its largest block are logged after each stage of `start()`.
- The log says whether the engine's hot code (`lampwork::draw_mesh`) is in IRAM. If it isn't, that is a warning,
  not a failure: drawing works but is slower. A mapping dropped by a renamed component or a missing linker
  fragment shows up here.

## Licence

Apache-2.0, as the engine. Parts are adapted from Ridgeback's and Glimdock's board apps by the same authors.
