# Board glue

The ESP32 runtime (`components/lampwork_esp32`) runs a game on an ESP32 but knows no board. A board glue component
brings a board's parts up through the board's BSP and describes them to the runtime in a `lampwork::esp32::Board`
(`lampwork_esp32_board.h`): the panel and how the frame goes onto it, the speaker, the touch panel, the IMU and a
few extras. An app calls the glue's `init()` once, first thing in `app_main`.

| Component | Board | Chip | BSP | State |
|---|---|---|---|---|
| `lampwork_board_esp_mosaico` | ESP-Mosaico | ESP32-S31 | esp-mosaico-bsp, from its public repository at a pinned commit | built with ESP-IDF 6.2; run once (the games example, the bench); by git only (not in the ESP Component Registry) |
| `lampwork_board_esp_box_3` | ESP32-S3-BOX-3 | ESP32-S3 | `espressif/esp-box-3` (esp-bsp) | **not built**: written from the BSP's documented API |

Each glue also has a `sdkconfig.defaults` with the settings an app on that board needs, each line commented. Copy it
into your app (for example as `sdkconfig.board`, listed first in `SDKCONFIG_DEFAULTS`). A path into
`managed_components/` fails the first configure: ESP-IDF checks the defaults files before the component manager
downloads the glue. (The examples here list it by its path in the repository.)

One more component here isn't a glue but goes with one:

| Component | Board | What it is | State |
|---|---|---|---|
| `lampwork_mosaico_iris` | ESP-Mosaico | Optional: the app installed by the board's own installer (Vibe Mode's ESP-Iris, over USB or Wi-Fi), with the board's contract for an app, Vibe Mode's Wi-Fi network and the way back to Vibe Mode. ESP-Iris comes from the board's utilities repository, under its own licence | built with ESP-IDF 6.2; run once (installs, acceptance, Wi-Fi, back to Vibe Mode); by git only |

See `lampwork_mosaico_iris/README.md`. The examples (`examples/esp32`) build with it behind a Kconfig option, off by
default.

## ESP-Mosaico

`lampwork::esp32::esp_mosaico::init(&board)` (`lampwork_board_esp_mosaico.h`) brings up and describes:

- **The panel:** the CO5300 480 x 480 AMOLED on QSPI at 40 MHz, from the BSP's two-argument `bsp_display_new()`
  and its `bsp_display_get_panel_io()`, at the panel's native rotation.
  - Scale 2: the 240 x 240 frame is doubled to fill the panel.
  - TE on GPIO 43: each frame goes out just behind the panel's scan, so the glass never shows two frames at once.
    That caps the frame rate at every other refresh (30 frames a second).
  - Bytes swapped (QSPI takes RGB565 high byte first), and DMA chunks of 16 panel rows (two of 15 KB).
  - Brightness through the panel's own command (`bsp_display_brightness_set()`).
  - **Rounded corners:** about `CORNER_RADIUS` (80) panel pixels of each corner don't show, which is 40 frame
    pixels. The runtime's default HUD keeps clear of them (`Config::hud_style.corner`, 40 by default); keep an
    app's own HUD buttons and text out of them too.
- **The speaker:** the ES8311 codec, through the BSP's `bsp_audio_codec_speaker_init()` and esp_codec_dev, at
  16-bit stereo and 48 kHz. The codec stays at a fixed level and the runtime's volume scales the mix. It opens when
  a sound starts and powers down after a quiet spell.
- **Touch:** the CST9220, through `bsp_touch_new()`. A poll with no new report returns `ESP_ERR_NOT_FINISHED`, so
  the runtime keeps the fingers as they were instead of seeing a lift.
- **The IMU:** the BMI270, started at 100 Hz with 4 g and 2000 degrees a second. Each poll reads both sensors in
  one I2C transfer. Axis map 8: x to the screen's right, y up it.
- **The battery:** the BQ27220 gauge's temperature, for heat easing. It is only read; the gauge is never written.
- **The motor:** `esp_mosaico::motor(percent)` and `esp_mosaico::buzz(percent, ms)`, for the app to call. The
  runtime has no haptics of its own: map the step's events or `Hud::jolt` to it in `Config::on_events`.

`init()` brings the speaker up first, because its I2S DMA buffers (about 12 KB) come out of internal RAM. Its
`Options` leave out any part.

The settings (`sdkconfig.defaults`): 16 MB of QIO flash, PSRAM at 250 MHz with the code run from it (XIP),
`malloc()` trying PSRAM first, `-O2`, the FreeRTOS run-time stats for the profile line, a 100 Hz tick (the runtime
paces with esp_timer, never with ticks) and the panel's TE output. The BSP's LVGL adapter stays on, because the
BSP's display sources don't build without it. Lampwork never starts LVGL, and the linker drops it. The chip's USB
Serial/JTAG peripheral stays off (the USB-C port is the chip's high-speed USB, the peripheral's D- pad is the camera
module's D2, and the console is on UART0): ESP-IDF's startup turns it off in a build without its driver, and a build
with ESP-Iris, which brings the driver in, sets `USJ_ENABLE_USB_SERIAL_JTAG` to n (`lampwork_mosaico_iris`).

The partition table (`partitions.csv`) is the board's own firmware's. An app goes in `main_app` (0xdf0000 bytes, about
14 MB, at 0x210000) and keeps its saves in `nvs`; the other partitions are the board's. Copy `partitions.csv` into
the app's project folder, byte for byte (the board's installer checks the table), and name it in the app's settings:

```
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"
```

(`examples/esp32/games`, "Your own game", has the whole of it.)

The BSP is ESP-IDF 6.2 or later. The ESP32-S31 is a preview target there: `idf.py --preview set-target esp32s31`.

`test_apps/smoke` is the on-board check: the runtime's build-check game on the board through this glue. The
examples run on it too (`examples/esp32`).

To have the board's own installer put an app there (over USB or Wi-Fi, through Vibe Mode), add
`lampwork_mosaico_iris` too (its README).

## ESP32-S3-BOX-3

**Not built yet.** No Xtensa toolchain was at hand when this glue was written, so it has been neither compiled nor
run. It follows esp-bsp's documented API, and each call that was not checked against the BSP's or the driver's
sources is marked `unverified` in `src/esp_box_3.cpp`. Build it and check those first. Its version ranges in
`idf_component.yml` are unverified too.

`lampwork::esp32::esp_box_3::init(&board)` (`lampwork_board_esp_box_3.h`) brings up and describes:

- **The panel:** the 320 x 240 SPI LCD, from esp-bsp's three-argument `bsp_display_new()`, which tells the ST7789
  and the ILI9341 apart.
  - Scale 1: the 240 x 240 frame is centred as it is, with 40 black columns on each side. (A 320 x 240 frame would
    need the engine's frame size made configurable, and it would draw a third more pixels on the slowest chip.)
  - No TE pin: frames go out as the game task's esp_timer pacing hands them over, so a fast turn can show a tear.
  - Bytes swapped, DMA chunks of 16 rows (two of 7.5 KB), brightness by the backlight's PWM.
- **The speaker:** the ES8311, through `bsp_audio_codec_speaker_init()`, as on the ESP-Mosaico.
- **Touch:** through `bsp_touch_new()`. A lift counts only once two polls in a row read no fingers, in case a poll
  falls between two of the controller's reports.
- **The IMU:** the ICM-42607-P, through the icm42670 driver on the BSP's I2C bus (at 0x68 or 0x69, whichever
  answers), at 100 Hz with 4 g and 2000 degrees a second. Axis map 8 is unverified: check that tilting the board's
  right side down steers right.
- No battery gauge and no motor.

The settings (`sdkconfig.defaults`): 16 MB of QIO flash, octal PSRAM at 80 MHz with the code run from it (XIP),
`malloc()` trying PSRAM first, both cores at 240 MHz, a 32 KB instruction cache, `-O2`, the run-time stats and a
100 Hz tick. The data cache stays at 32 KB: 64 KB would take another 32 KB of internal RAM, so measure first.

esp-bsp also publishes BSPs without LVGL (`*_noglib`). One for the BOX-3 would spare the build LVGL; it has not
been tried here.

## Using a glue

The ESP-Mosaico's glue is not in the ESP Component Registry. The registry takes no git dependencies, and the board's
BSP is published only in its own repository, so an app takes the glue from this repository by git. In the app's
`main/idf_component.yml`:

```yaml
dependencies:
  gkostadinov/lampwork_board_esp_mosaico:   # brings the runtime and the engine with it, and the board's BSP
    git: https://github.com/gkostadinov/lampwork.git
    path: boards/lampwork_board_esp_mosaico
    version: v0.1.0                         # a release's tag or a commit: pin one
```

That works once the engine and the runtime are in the ESP Component Registry too (v0.1.0 is tagged here; the
registry has no copy yet).
Until then, clone this repository and name the glue, `components/lampwork_esp32` and `components/lampwork` with
`override_path`, as the examples do.

A glue whose dependencies are all in the registry (the ESP32-S3-BOX-3's) can go in the registry itself, and an app
then names its version instead.

In `app_main`:

```cpp
#include "lampwork_board_esp_mosaico.h"
#include "lampwork_esp32.h"

extern "C" void app_main(void)
{
    lampwork::esp32::Board board;
    lampwork::esp32::esp_mosaico::init(&board);  // 1. the board, its speaker first
    lampwork::esp32::start_audio(board, 30);     // 2. the speaker's worker, while internal RAM is free
    start_radios();                              // 3. Wi-Fi, Bluetooth: the app's own
    static MyGame game;
    game.reset(1, false);
    lampwork::esp32::Config config;
    ESP_ERROR_CHECK(lampwork::esp32::start(game, board, config));  // 4. the rest, then the game task
}
```

## Writing glue for your own board

A glue is a small component with one header and one source file. Its `init()` brings the board's parts up through
the BSP, fills in a `Board` and hands it back. Look at `lampwork_board_esp_mosaico` for a whole one; it is about
250 lines.

### 1. Bring the parts up, the speaker first

The speaker's I2S DMA buffers and the codec's driver need internal RAM, which Wi-Fi, Bluetooth and the runtime's
internal frame take a lot of. Bring it up first, then the panel, the touch panel and the IMU. Leave the panel at
its native rotation: the runtime writes each frame down its rows, as the panel scans, and a mirrored or swapped
scan tears.

### 2. Fill in the Board

Fill in only what the board has. A `Board` left as constructed is a null board: frames are drawn but not sent, and
nothing is heard or read.

| Field | What to put there |
|---|---|
| `name` | the board's name, for the log |
| `ctx` | your glue's state, if the callbacks need it (handed to each of them) |
| `panel` | the esp_lcd panel, initialised and switched on |
| `panel_io` | its IO. The runtime takes over its `on_color_trans_done` callback to know when a DMA chunk is free. Leave it null if `esp_lcd_panel_draw_bitmap()` has copied the pixels when it returns (RGB and MIPI-DSI panels without a DMA2D copy) |
| `width`, `height` | the panel's pixels |
| `scale` | 2 to double the frame (a 480-pixel panel), else 1. A frame smaller than the panel is centred |
| `swap_bytes` | true if the panel takes RGB565 high byte first (SPI, QSPI and most 8080 panels) |
| `chunk_rows` | panel rows a DMA transfer carries (a multiple of `scale`); two chunks, each the frame's width on the panel by `chunk_rows`, live in internal RAM. Size the BSP's SPI bus (`max_transfer_sz`) for at least one chunk if it asks |
| `te_gpio` | the panel's tearing-effect pin, or -1. Without one, frames go out as they are made, and may tear |
| `imu_map` | which sensor axes point along the screen (see the header). 8 is x right, y up, z out of the glass |

### 3. Write the callbacks

Every callback gets `ctx` first and runs on the runtime task named here, never in an interrupt.

| Callback | Runs on | Must |
|---|---|---|
| `set_brightness(ctx, percent)` | the task that called `lampwork::esp32::brightness()`, once the frame going out has gone | set the backlight or the panel's brightness, 0..100. The panel's link is free: a panel command may be sent |
| `audio_open(ctx)` | `lw_audio` (internal stack, core 0, priority 9) | ready the codec for 16-bit PCM at 48 kHz in `audio_channels` channels, and return false if it can't (it is tried again a second later at the soonest, while there is something to hear) |
| `audio_write(ctx, pcm, frames)` | `lw_audio` | play `frames` samples a channel, interleaved, and return once the DMA has taken them: that paces the worker. Return false when the codec has stopped |
| `audio_close(ctx)` | `lw_audio` | power the codec down; called after about 0.6 s of quiet |
| `read_touch(ctx, out)` | `lw_input` (stack in PSRAM, 100 times a second) | fill the fingers (0..2) in panel pixels and return `ESP_OK`. Return `ESP_ERR_NOT_FINISHED` when the controller has no new report, so the runtime keeps the last fingers (for up to 150 ms) instead of seeing a lift |
| `read_motion(ctx, out)` | `lw_input` | fill the accelerometer in g and the gyroscope in degrees a second, in the sensor's own axes |
| `battery_c(ctx, celsius)` | `lw_game` (stack in PSRAM), every 2 s, for the profile line and the heat easing (not read with both off) | read the battery's temperature; return false if it can't |

The audio callbacks are optional together: set `audio_write` for a speaker, and `audio_open` and `audio_close` if
the codec has to be opened and powered down.

### 4. Mind the threads and the memory

- **Shared buses.** Touch, the IMU and the codec's control often share one I2C bus, and their callbacks run on
  different tasks. ESP-IDF's I2C master driver locks the bus for each transfer; a driver that doesn't needs a lock
  of its own.
- **PSRAM stacks.** The input reader and the game task have their stacks in PSRAM. Never write flash from their
  callbacks (the cache is off while flash is written), and never hand a buffer on their stacks to DMA.
- **Keep callbacks short.** The input reader polls every 10 ms, and the speaker worker has 2.7 ms a block.
- **Small state.** Keep the glue's own state to a few handles in internal RAM. The frames and the DMA chunks are
  the runtime's.
- **Extras.** Anything the runtime has no field for (a motor, LEDs, buttons) the glue exposes in its own header for
  the app, as the ESP-Mosaico's `motor()` and `buzz()`.

### 5. Check it on the board

Start with the panel alone and the rest of the `Board` left empty. The boot log shows the panel's line (its size,
where the frame sits, whether frames follow the TE scan), where the frame is drawn (`drawn in internal RAM` or `in
PSRAM`) and the self-check. A profile line follows every ten seconds: the frame rate, the send's time and the
panel's refresh. Then add the speaker, the touch panel and the IMU one at a time. Tilting the board's right side
down should steer right; if it doesn't, change `imu_map`.
