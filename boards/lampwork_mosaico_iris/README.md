# lampwork_mosaico_iris

Optional glue that lets the ESP-Mosaico's own installer put a Lampwork app on the board. The installer is ESP-Iris,
the link Vibe Mode uses to install apps over USB or Wi-Fi (`mosaico.py iris app-update` in the board's workspace,
[esp-mosaico-vibe](https://github.com/esp-mosaico/esp-mosaico-vibe): clone it, run
`git submodule update --init submodule/esp-mosaico-utils` there, with Python 3.10 or later, and run `mosaico.py`
from its root). Without this component an app builds and runs as before, but the only way onto the board is
flashing it (`mosaico.py iris app-flash`, which writes only the app: `examples/esp32/games/README.md`).

With it, an app:

- **is reachable by the installer** (`start()`). ESP-Iris runs over the USB-C port, and over Wi-Fi once the board is
  on a network. The app reports what the installer checks before it installs: the hashes of the bootloader and the
  partition table, and the result of the last system update.
- **accepts its own install** (`confirm()`) once the game is drawing and settled. An install that is never accepted
  is rolled back.
- **joins the Wi-Fi network** named in Vibe Mode's settings (`join_wifi()`).
- **shows the installer its screen** (`start()`): the installer's screenshots and screen mirror read the frame the
  game showed last.
- **goes back to Vibe Mode** when the app asks (`leave()`), when the installer asks, or after a crash loop.

It follows the board's contract for an app: Recovery ABI 2, partition layout `mosaico-retained-test-2m-v2`, product
contract `esp-mosaico/v2`. The contract's values (partition names, NVS namespaces and keys, the boot intent's
values, the layout of the update record) come from the board's utilities
(`mosaico-tools/include/mosaico_recovery_contract.h` in esp-mosaico-utils). The code that keeps it is Lampwork's,
written against ESP-Iris's public API.

ESP32-S31 only, with ESP-IDF 6.2 or later, like the board's glue.

Built with ESP-IDF 6.2 into the examples (`examples/esp32`), and those builds pass the installer's offline checks of
a build. Run on one ESP-Mosaico, twice, in the games example (drive) and the bench: each was installed from Vibe
Mode, joined Vibe Mode's Wi-Fi network, accepted its install, and went back to Vibe Mode at the installer's call (over
Wi-Fi, and over USB from the bench). On the second run, with the USB Serial/JTAG peripheral off, the 16 KB log ring,
Wi-Fi's info lines off and the screen: screenshots and the mirror showed the game (drive at 29.2-29.6 frames a second
with the mirror open, against 29.7-29.9; ESP-Iris's task took 9-10% of a core), the ring lost nothing and Wi-Fi said
no info lines. After its install the games build came back to the host over Wi-Fi only, not USB, while the bench, and
then Ridgeback, came back over USB: whether a build comes back over USB isn't settled, and nothing here is known to
cause it.

## ESP-Iris is not part of Lampwork

ESP-Iris (`esp_iris`) is fetched by the component manager from the board's utilities repository,
[esp-mosaico/esp-mosaico-utils](https://github.com/esp-mosaico/esp-mosaico-utils), at the commit pinned in
`idf_component.yml`. It comes under its own terms, not Lampwork's: that repository's `LICENSES.md` puts the ESP-Iris
component under Apache-2.0, with its licence text in `ESP-Iris/components/esp_iris/LICENSE`. It brings
`espressif/esp_tinyusb` and `espressif/tinyusb` from the ESP Component Registry for its USB link, and
`espressif/mdns` (fetched and compiled, none of it linked here), each under its own licence too. Nothing of ESP-Iris
is copied into this repository.

For the same reason, this component isn't in the ESP Component Registry: the registry takes no git dependencies. An
app takes it from this repository by git, as it takes the board's glue (`boards/README.md`).

## Use

In the app's `main/idf_component.yml`, beside the board's glue:

```yaml
dependencies:
  gkostadinov/lampwork_mosaico_iris:   # brings ESP-Iris with it, from the board's utilities repository
    git: https://github.com/gkostadinov/lampwork.git
    path: boards/lampwork_mosaico_iris
    version: v0.1.0                    # a release's tag or a commit: pin one
```

That works once the engine and the runtime are in the ESP Component Registry too, as the glue beside it needs
(v0.1.0 is tagged here; the registry has no copy yet). Until then, clone this repository and name this folder
with `override_path`, as the examples do.

Copy this component's `sdkconfig.defaults` into the app (for example as `sdkconfig.iris`) and list it in the app's
`SDKCONFIG_DEFAULTS` after the board's settings and before the app's own:
`"sdkconfig.board;sdkconfig.iris;sdkconfig.defaults"`. A path into `managed_components/` fails the first configure:
ESP-IDF checks the defaults files before the component manager downloads this component. If you configured the
project before adding it, delete the build's `sdkconfig` (or run `idf.py set-target` again): defaults never change
an `sdkconfig` that already exists. The build stops with a message if a setting of the board's contract is off.
(`examples/esp32/games`, "Your own game", has the whole of it.)

In `app_main`:

```cpp
#include "lampwork_board_esp_mosaico.h"
#include "lampwork_esp32.h"
#include "lampwork_mosaico_iris.h"

namespace iris = lampwork::esp32::mosaico_iris;

extern "C" void app_main(void)
{
    iris::start();                                   // 1. first: a build that fails further on stays reachable
    lampwork::esp32::Board board;
    lampwork::esp32::esp_mosaico::init(&board);      // 2. the board
    lampwork::esp32::start_audio(board, 30);         // 3. the speaker, while internal RAM is free
    iris::join_wifi();                               // 4. Vibe Mode's network (none named: over USB only)
    static MyGame game;
    game.reset(1, false);
    lampwork::esp32::Config config;
    ESP_ERROR_CHECK(lampwork::esp32::start(game, board, config));  // 5. the game
    iris::confirm();                                 // 6. the install accepted once the game is drawing
}
```

Call `iris::leave()` from the app's own "back to Vibe Mode" control, from any task. The examples
(`examples/esp32/games` and `bench`) show all of this behind a Kconfig option (`LAMPWORK_EXAMPLE_MOSAICO_IRIS`), off
unless an overlay turns it on.

## What the installer needs from the project

`mosaico.py iris app-update --project <dir>` reads the project's build and checks it before it installs anything:

- **`<dir>/build`**, the default build directory, with the app's `.bin`, `.elf` and `.map`, `project_description.json`
  and `config/sdkconfig.json`. Build in the project with `idf.py build` (not `-B` elsewhere), then install with
  `--skip-build`. Without `--skip-build` the installer runs `idf.py build` there itself.
- **The board's partition table**, byte for byte: `build/partition_table/partition-table.bin` must hash to what the
  board has. Use `boards/lampwork_board_esp_mosaico/partitions.csv`, which is the board's own table. The app goes
  into `main_app`.
- **The contract in `sdkconfig.json`**: `ESP_IRIS_FIRMWARE_ROLE` 1, `ESP_IRIS_PRODUCT_CONTRACT` `esp-mosaico/v2`,
  `ESP_IRIS_BOARD_ID` `esp-mosaico`, `ESP_IRIS_LAYOUT_ID` `mosaico-retained-test-2m-v2`, `ESP_IRIS_RECOVERY_ABI` 2,
  `ESP_IRIS_OTA_DEFAULT_VIA_RECOVERY` on, `ESP_IRIS_OTA` off, `ESP_IRIS_SYSTEM_INVENTORY` on, QIO flash, target
  `esp32s31`. This component's `sdkconfig.defaults` sets all of them, and its `CMakeLists.txt` checks them.
- **The ELF's SHA-256 in the image** (`CONFIG_APP_RETRIEVE_LEN_ELF_SHA=64`): after the install the installer checks
  that the board runs the image it sent.

It needs nothing else: no project file of the board's workspace, no product id. A `mosaico-ideas.json` is only for
publishing an app to the board's Ideas store, which is not covered here. The installer keeps its own state in
`<dir>/.gateway/`, which ignores itself in git.

The installer recognises the board on USB by "ESP-Iris" in its product name (`CONFIG_ESP_IRIS_USB_PRODUCT`). This
component sets "ESP-Iris Mosaico Lampwork", and the examples put their own name in its place, still after
"ESP-Iris". Over Wi-Fi the installer reaches the board at an address it has seen before (or one given with
`--endpoint`). ESP-Iris on the network takes only a paired installer: pair once over USB (`mosaico.py iris pair`).

Before it installs, the installer asks the running app to go back to Vibe Mode (ESP-Iris's enter-recovery call,
which this component answers: "Back to Vibe Mode" below) and checks the board's partition table from there. The app's
part is that call, and accepting the new build once it runs.

## When the install is accepted

A newly installed build runs on trial until it accepts the install. The installer waits up to 45 s for that
(ESP-Iris's health timeout) and reports the install as failed without it, and a restart before the acceptance rolls
the install back (the bootloader's app rollback). The rules are Ridgeback's, the board's own game:

- **Only once the game has drawn.** A frame has gone to the panel (`lampwork::esp32::frames_shown()`), or to nowhere on
  a null board. A build that never draws is never accepted.
- **With a network** (`join_wifi()` found one): when the network has been up for 1.5 s, so that the installer can
  reach the new build over Wi-Fi too. If it isn't up 21.5 s after `confirm()`, the install is accepted anyway.
- **Without one:** 1.5 s after the first frame.
- **At once when leaving for Vibe Mode**, by `leave()` or the installer's call, if the game has drawn. Otherwise the
  restart would roll the install back.

`Options` changes the 1.5 s (`settle_ms`) and the 21.5 s (`at_most_ms`). The log says when and why the install was
accepted (`lw_iris: install accepted (...)`), with the free internal RAM, and how much of the worker's stack was left.
The same rules run at every boot, because ESP-Iris reports each boot's health to an installer that is listening.

## Back to Vibe Mode

- **`leave()`**, from the app. Saves asked for before it are written first. Then the worker accepts the install (if the
  game has drawn), checks Vibe Mode's image, records the boot intent in the board's `sysmeta` partition and has
  ESP-Iris restart the board in 0.5 s. If a step fails, the game goes on and the log says why.
- **The installer's call**: `mosaico.py iris test enter-recovery`, and before each install. The same steps, on
  ESP-Iris's own task.
- **A crash loop**: three crashes in a row, each within 30 s of start (ESP-Iris's defaults). ESP-Iris's boot probe in
  `start()` then restarts into Vibe Mode.
- **By hand**: hold the board's AI button while switching it on.

Vibe Mode can start the app again with `mosaico.py iris run-app`.

## Wi-Fi

`join_wifi()` reads `wifi_ssid` and `wifi_password` from Vibe Mode's shared settings (Settings > Shared information,
in the board's `sysmeta` partition). It reads them, never writes or logs them, and wipes its copies once Wi-Fi has
them. Wi-Fi keeps them in RAM only. The station runs with power save off, because the ESP32-S31 drops connections
with it on, and joins again 2 s after each drop. With `clock` set, the clock comes from `pool.ntp.org` once the
board is on the network. Without a network named there, `join_wifi()` returns `ESP_ERR_NOT_FOUND` and ESP-Iris is
reachable over USB only.

Wi-Fi's driver logs only its warnings and errors (`join_wifi()` sets the `wifi` tag to `ESP_LOG_WARN`, as Ridgeback
does): the few dozen lines it says as it starts and joins would crowd ESP-Iris's log ring before the installer reads
it. An app that wants them sets the tag's level again after `join_wifi()`.

Call it after `start_audio()`, because Wi-Fi takes a lot of internal RAM, and before `lampwork::esp32::start()`, so
that Wi-Fi has its internal RAM before the runtime looks for room for its internal frame. An app that brings up its own Wi-Fi doesn't need
it: ESP-Iris listens on any network interface the app creates. The install then doesn't wait for that network.

## The log

ESP-Iris keeps the app's log lines in its ring (16 KB, in PSRAM) until a console link reads them: USB, or its
control link over Wi-Fi, never its data link. When the ring is full it drops the oldest lines and says how many:
`ESP-Iris: log buffer overflow; N bytes lost`. When a console link over Wi-Fi ends, the lines still waiting are
thrown away, uncounted; over USB they are kept for the next. A line the host must get, such as a result, is best
printed again from time to time (the bench prints its lines again every 30 s).

## The screen

`start()` registers the display with ESP-Iris, so that the installer's screenshots and its screen mirror (the
Gateway's screen view) show the game. They read the frame the game showed last, 240 x 240 RGB565, as the game drew it
with the default HUD over it (`lampwork::esp32::copy_shown_frame()`, the runtime's README): not doubled to the
panel's 480 x 480, and without what the runtime adds on the way to the panel (the dimmed rows, an app's `row_shade`
and `row_hook`). A screenshot copies the frame once; a mirror copies each frame it sends again, as it starts
reading it. The copy is 115,200 bytes of PSRAM, held only while a screenshot or a mirror is open, and made on
ESP-Iris's own task: the game never waits for it, though a mirror's copies share PSRAM's bandwidth with the game.
Before the game's first frame a screenshot fails (`ESP_ERR_INVALID_STATE`). If ESP-Iris can't take the display,
`start()` logs `no screenshots for the installer: ...` and the rest goes on.

## Threads and memory

| What | Runs on | Stack |
|---|---|---|
| `start()`, `join_wifi()` | `app_main`. `start()` may wait up to 1.5 s for a console host on USB (ESP-Iris's `CONFIG_ESP_IRIS_USB_CONSOLE_HOST_WAIT_MS`) | its own (internal) |
| the acceptance and `leave()`'s steps | `lw_iris`, started by `confirm()`, on either core at priority 2 (under the game task's 3) | 4 KB, internal |
| the installer's calls and its inventory | ESP-Iris's service task | 4 KB, internal (this component's settings) |
| the screenshot's and the mirror's copies of the frame | ESP-Iris's own task (`esp_iris`), between its link's reads and writes | its own (3.3 KB, internal) |
| the crash-loop recovery | `app_main`, in `start()` | its own |
| Wi-Fi's events, the rejoin | the default event loop, the esp_timer task | theirs |

Every flash write (the board's NVS records, the otadata write that accepts the install) is made on one of these
internal stacks, never on the game task or the input reader, whose stacks are in PSRAM. NVS is never erased: a
damaged or newer NVS is logged and saves then fail, but ESP-Iris still starts so that a build that copes can be
installed.

ESP-Iris takes internal RAM for its three tasks (3.3 KB, 2 KB for USB, 4 KB for the service worker) and its USB
endpoint buffers. Its wire frames, log ring (16 KB, as in Ridgeback), service state and media buffers go to PSRAM
with this component's settings. Wi-Fi takes more internal RAM once it is up. This component's own state is a few
dozen bytes. The inventory reads flash through a 1 KB internal buffer, only while the installer asks for it.

Built into the games example (`examples/esp32/games`), ESP-Iris, TinyUSB, Wi-Fi and this component add 48,252 bytes
of static internal RAM (DIRAM) and 781,504 bytes of image. Most of that internal RAM is Wi-Fi's: libpp about 16 KB,
libphy and libnet80211 about 4 KB each, much of it code that ESP-IDF keeps in IRAM for speed (`ESP_WIFI_IRAM_OPT`
and `ESP_WIFI_RX_IRAM_OPT`, on by default and in Ridgeback). TinyUSB and ESP-Iris take about 3 KB each.

Every setting here that takes internal RAM is as in Ridgeback: Wi-Fi's static receive buffers, block-ack window and
IRAM options, and ESP-Iris's buffers in PSRAM. Ridgeback's built configuration differs in the `WIFI_RMT_` options
(`WIFI_RMT_IRAM_OPT` and `WIFI_RMT_RX_IRAM_OPT` off, fewer `WIFI_RMT_` receive buffers): those configure a Wi-Fi chip
on the far side of a link (`esp_wifi_remote`) and change nothing on the S31's own radio, so they aren't copied. Both
turn the chip's USB Serial/JTAG peripheral off (`USJ_ENABLE_USB_SERIAL_JTAG`), which ESP-IDF leaves on once ESP-Iris
brings its driver into the build; the first board run had it on.

On the board, with this component in the games example and the bench, internal RAM's largest free block after
`start()` was 143,360 and 139,264 bytes: short of the internal frame and the runtime's default reserve (115,200 +
32,768 = 147,968 bytes), so both drew into PSRAM. (Ridgeback asks for its internal frame as its panel starts, after
Wi-Fi as here, and leaves no reserve.) `Config::internal_reserve` (Kconfig `LAMPWORK_ESP32_INTERNAL_FRAME_RESERVE`)
is the app's to lower; the log's `lw_present: drawn in ...` line says where the frame went.

## Not covered

- mDNS discovery: the installer finds a Wi-Fi board at an address it has seen before.
- Publishing to the board's Ideas store: the `mosaico-ideas.json` package, system-update bundles and the project
  identity record the board's own templates embed.
- ESP-Iris's OTA state and accept calls (service 0x1200), which the installer doesn't use with Recovery ABI 2.

## Licence

This component is Apache-2.0, as the rest of Lampwork. ESP-Iris and its dependencies come under their own licences
(see above).
