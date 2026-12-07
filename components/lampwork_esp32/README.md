# lampwork_esp32

The ESP32 runtime for the Lampwork 3D game engine. It runs one `lampwork::Game` on an ESP32 at a steady frame
rate, and it does not depend on any one board. It does the following:

- reads the touch panel and the IMU and turns them into each step's `lampwork::Input`;
- steps and draws the game, pacing each frame with an esp_timer;
- sends the frame to the panel in DMA chunks, just behind the panel's scan (TE pin);
- feeds the speaker from the engine's mixer;
- saves the game's progress to NVS;
- prints a profile line.

A small glue component describes the board in a `lampwork::esp32::Board` (`lampwork_esp32_board.h`). It brings up
the panel, speaker, touch panel and IMU through the board's BSP, and fills in handles and callbacks. A `Board` left
as constructed is a null board: frames are drawn but not sent, and nothing is heard or read. It builds and runs on
any target.

ESP-IDF 5.4 or later. Built so far for the ESP32-S31 (a preview target in ESP-IDF 6.2) and the ESP32-P4 (see
`test_apps/spin`). The Xtensa chips (ESP32-S3, ESP32) have not been compiled yet.

## Use

```cpp
#include "lampwork_esp32.h"

extern "C" void app_main(void)
{
    static MyBoardGlue glue;                       // the board's BSP brought up: the panel, the speaker, ...
    lampwork::esp32::Board board = glue.board();   // what the runtime needs of it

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
8. the game task.

Start the speaker first and the radios before `start()`. The speaker's DMA buffers and its task's stack must come
from internal RAM, and Wi-Fi and Bluetooth take a lot of it.

## Tasks

| Task | Core | Priority | Stack | Does |
|---|---|---|---|---|
| `lw_game` | 1 | 3 | 24 KB, PSRAM | `Game::step()`, `render()`, the app's hooks, pacing, heat, profile |
| `lw_send` | 0 | 8 | 4 KB, internal | the frame out in DMA chunks; `row_shade` and `row_hook` |
| `lw_audio` | 0 | 9 | 4 KB, internal | the mixer, 128 samples a block (2.7 ms at 48 kHz); the speaker callbacks |
| `lw_input` | 0 | 6 | 4 KB, PSRAM | touch and IMU, 100 times a second; `read_touch`, `read_motion` |
| `lw_store` | any | 2 | 4 KB, internal | every NVS read and write; `SaveDone` callbacks |
| `lw_log` | any | 1 | 3 KB, PSRAM | prints the game's and the speaker's log lines |

The cores and priorities are in Kconfig. On a single-core chip, everything runs on core 0.

- **The game task** never writes flash. Its stack is in PSRAM, and while flash is written the cache is off. Saves
  go to the store worker as copies.
- **The speaker worker** runs above the sender on the same core. A mixed block is short, but a sender blending
  every chunk (a card over the whole screen) runs long enough to starve a lower task.
- **The sender** waits for the panel's TE edge, then writes behind the scan, top to bottom. Keep the panel at its
  native rotation: a mirrored or swapped scan tears. A wrong TE pin is noticed after three missed edges, and frames
  then go out unsynchronised.
- **The log printer:** the game task and the speaker worker never print to the console. A 450-byte line held a
  game task for 28-34 ms while the UART took it. Their lines wait in a ring in PSRAM, and `lw_log` prints them.

## Memory

The frame is `lampwork::W` x `lampwork::H` RGB565: 115,200 bytes at 240 x 240.

- **The frames:** two in PSRAM, read by the sender.
- **The internal frame:** the game draws into a third frame in internal RAM when the frame plus
  `Config::internal_reserve` (32 KB) is free there as one block, after everything else has started. It is copied
  into a PSRAM frame as it is shown. Otherwise the game draws straight into the PSRAM frames. The log says which
  (`drawn in internal RAM` or `drawn in PSRAM`).
- **The DMA chunks:** two in internal RAM, each the frame's width on the panel x `Board::chunk_rows` rows. At 2x on
  a 480-pixel panel with 16 rows, that is 15 KB each.
- **Internal RAM** also holds the mixer and its blocks (about 2 KB) and the internal stacks in the table above.
  Everything else is in PSRAM.

On a target without PSRAM, everything is in internal RAM. Set `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0` so that the
game's own allocations go to PSRAM.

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
  - `imu_map`: which sensor axes point along the screen, in Glimdock's encoding. Bits 0-1 are the sensor axis
    pointing right, and bit 2 flips it. Bits 3-4 are the axis pointing up the screen, and bit 5 flips it. 8 means
    x right, y up.
- **Battery:** `battery_c`, the battery's temperature, for heat easing.

For example, an ESP-Mosaico glue sets:

- the CO5300 480 x 480 QSPI panel and its IO, at 2x, TE on GPIO 43, bytes swapped;
- the ES8311 speaker through esp_codec_dev;
- CST9220 touch;
- a BMI270 IMU with map 8;
- the panel's brightness command.

Board glue lives in its own component, next to the board's BSP. This runtime depends only on esp_lcd's types.

## The HUD, its buttons and the game's menus

The engine leaves the HUD to the app: `Game::hud()` says what to show and `Game::menu()` says which card is open.
The app draws them in one of two ways:

- **Into the frame:** in `Config::on_frame`, which gets the frame after `Game::render()`. On a still frame the frame
  is `nullptr` and isn't drawn again.
- **At the panel's resolution:** with `Config::row_shade` (how bright the game shows behind a card, per row) and
  `Config::row_hook` (the HUD's pixels over each panel row). Both run on the sender task, so keep them short and in
  IRAM. Double-buffer the HUD: the game task draws into one copy while the hooks read the other, and swaps when it
  finishes. Return `true` from `on_frame` when the HUD changed, so that a still frame is sent again.

Taps are mapped like this:

- **HUD buttons** (`Hud::button`): set `Config::button_at` to return the button under a frame pixel, or -1. A finger
  that goes down on a button presses it. The press arrives as `Input::button` when the finger lifts still on the
  button, or at once while the tilt steers. That finger never steers or taps.
- **Menu rows** (`Game::menu()` open): in `Config::on_input`, hit-test `Input::tap_x` and `tap_y` against the rows
  the app drew. A tap is quick, in the frame's pixels, and given once as the finger lifts. Set `Input::choice` to
  the row, or -2 for the way out. Clear `Input::action` so the tap isn't also the game's action.
- **What only the app knows** also goes in `on_input`: `Input::level`, `pad`, `camera`, `show_speed` and `module`.

## The controls

- **Tilt** (`Config::tilt`, with an IMU): the board's tilt steers. `Input::absolute` is set, and the turn of the
  board is in `Input::turn`. The level is taken where the board is held at the first frame, and again after
  `level_tilt()`, which an app calls as a run starts or resumes. About 29 degrees is full steering. A game with
  pedals (`WANT_PEDALS`) waits for about 3.5 degrees. `Config::tilt_flip` turns forward round.
- **A finger's drag** steers instead, from where it went down. With the tilt steering and `WANT_DRAG_LOOK`, it looks
  round (`Input::look`).
- **The action:** a quick tap, a second finger, or a shake. A shake isn't the action for `WANT_NO_SHAKE`.
- **The halves:** a finger held on either half sets `Input::left` or `right`.
- **Two thumbs** (`WANT_TWO_THUMBS`, tilt off): a thumb on the left half steers and one on the right drives. A finger
  along the top looks round, and its tap is the action.
- **A full-screen map** (`Hud::map`): every finger drags it.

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
| `LAMPWORK_ESP32_FPS` | 30 | frames a second at most |
| `LAMPWORK_ESP32_HEAT` | y | ease off when hot: |
| `LAMPWORK_ESP32_WARM_C`, `WARM_FPS` | 70, 20 | - warm: 20 frames a second from 70 C |
| `LAMPWORK_ESP32_HOT_C`, `HOT_FPS` | 73, 15 | - hot: 15 frames a second from 73 C |
| `LAMPWORK_ESP32_STILL_REST_MS` | 30 | a still frame's rest |
| `LAMPWORK_ESP32_INTERNAL_FRAME` | y | draw into internal RAM when there is room |
| `LAMPWORK_ESP32_INTERNAL_FRAME_RESERVE` | 32768 | internal RAM left free besides it |
| `LAMPWORK_ESP32_LOG_DEFER` | y | the game's and the speaker's lines printed by `lw_log` |
| `LAMPWORK_ESP32_LOG_RING` | 4096 | the deferred log's ring, bytes of PSRAM |
| `LAMPWORK_ESP32_PROFILE_S` | 10 | the profile line's period, s (0: none) |
| Tasks: `*_CORE`, `*_PRIORITY`, `GAME_STACK` | see above | |

With heat easing, the step back down comes 4 C under each mark. The battery counts at its reading + 20 C.

## The profile line

Every 10 seconds the game task logs a line, which `profile_line()` also returns. It shows:

- the frame rate and its cap;
- the frames sent, with the send's average and worst time and the game's wait;
- the panel's refresh;
- the mixer's worst block;
- free internal RAM and PSRAM, with their low-water marks;
- the chip's temperature (and the battery's);
- touch reports that came late;
- each core's idle share and the three busiest tasks;
- the game's own sections (`Game::profile()`).

The cores' share needs `CONFIG_FREERTOS_USE_TRACE_FACILITY` and `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS`.

## The boot self-check

- The frame is checked against the panel before anything is allocated.
- The frame's alignment is checked.
- Free internal RAM and its largest block are logged after each stage of `start()`.
- The log says whether the engine's hot code (`lampwork::draw_mesh`) is in IRAM. If it isn't, that is a warning,
  not a failure: drawing works but is slower. A mapping dropped by a renamed component or a missing linker
  fragment shows up here.

## Licence

Apache-2.0, as the engine. Parts are adapted from Ridgeback's and Glimdock's board apps by the same authors.
