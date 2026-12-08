// SPDX-License-Identifier: Apache-2.0
// The Lampwork ESP32 runtime: runs one lampwork::Game on an ESP32 at a steady frame rate. A board glue component
// describes the hardware (lampwork_esp32_board.h); start() brings everything up in the order internal RAM wants and
// starts the game task, which from then on reads the input, steps and draws the game, draws its HUD over the frame,
// sends the frame to the panel and its sound to the speaker, saves its progress and logs a profile line. The HUD
// (lampwork_hud.h's HudPainter) and the sound (lampwork_sound.h's SoundPolicy) are the ones every Lampwork host
// shares, so a game looks, plays and sounds on a board as it does on the desktop.
//
// Tasks (cores and priorities from Kconfig, "Lampwork ESP32 runtime"):
// - the game task (lw_game: core 1, priority 3, 24 KB stack in PSRAM): Game::step(), render(), the HUD, the taps'
//   hit tests, the sound policy's game side and the app's hooks;
// - the panel's sender (lw_send: core 0, priority 8, 4 KB internal stack): the frame out in DMA chunks;
// - the speaker worker (lw_audio: core 0, priority 9, 4 KB internal stack): the sound policy's audio side and the
//   engine's mixer, 128 samples a block;
// - the input reader (lw_input: core 0, priority 6, 4 KB stack in PSRAM): touch and IMU, 100 times a second;
// - the store worker (lw_store: priority 2, 4 KB internal stack): every NVS read and write (flash may be written
//   only from a task whose stack is in internal RAM);
// - the log printer (lw_log: priority 1): the game's and the speaker's log lines, printed after the fact (a line
//   printed by the game task itself held it for the console's UART: a 28-34 ms hitch every 10 s).
//
// Memory: the frame is lampwork::W x lampwork::H RGB565 (115,200 bytes at 240 x 240). Two of them are in PSRAM;
// the game draws into a third in internal RAM when the frame plus Config::internal_reserve is free there as one
// block after everything else has started (claimed last), else straight into the PSRAM ones. With the HUD on (or
// Config::on_frame set) one more copy in PSRAM keeps a still frame as the game drew it, so its HUD can be drawn
// again alone. The DMA chunks, the mixer, the sound policy and the internal stacks above come out of internal RAM,
// the rest out of PSRAM. On targets without PSRAM everything is internal (the still frame's copy only when the frame
// plus Config::internal_reserve is free as one block). Set CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0 so the game's own
// allocations go to PSRAM. The stacks "in PSRAM" need CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM (on by default but
// on the classic ESP32): without it they take internal RAM (about 31 KB), and the log says so.
//
// Start order: call your board's speaker set-up and start_audio() first (its DMA buffers and task need internal
// RAM, which Wi-Fi, Bluetooth and the internal frame take a lot of), then start the radios, then start().
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "lampwork.h"
#include "lampwork_esp32_board.h"
#include "lampwork_hud.h"
#include "lampwork_sound.h"
#include "sdkconfig.h"

namespace lampwork::esp32 {

namespace defaults {
#ifdef CONFIG_LAMPWORK_ESP32_HEAT
constexpr bool HEAT = true;
#else
constexpr bool HEAT = false;
#endif
#ifdef CONFIG_LAMPWORK_ESP32_INTERNAL_FRAME
constexpr bool INTERNAL_FRAME = true;
#else
constexpr bool INTERNAL_FRAME = false;
#endif
}  // namespace defaults

// The HUD's part of the frame as it goes to the panel, for an app that draws its HUD at the panel's resolution.
// Both run on the sender task (core 0) for every panel row the frame covers, top to bottom, while the frame is
// sent: keep them short (the panel waits) and put them in IRAM (IRAM_ATTR). y counts panel rows from the frame's
// top (0 .. scale x lampwork::H - 1); the HUD's x runs the same way over the row's width (scale x lampwork::W).
// The app double-buffers its HUD: these read the copy the game task finished last (lampwork_esp32 README).
//
// RowShade: how bright the game shows on row y, 0..32 (32: as drawn): a card dims the game behind it. Applied with
// the dimmed rows as the row is made, at no extra cost.
using RowShade = int (*)(void *ctx, int y);
// RowHook: the HUD drawn over row y, the panel's pixels as they will be sent (in the panel's byte order when the
// board swaps bytes: swap565() each pixel read or written).
using RowHook = void (*)(void *ctx, int y, uint16_t *row, int width);

// RGB565 to and from the byte order of a panel that takes the high byte first (Board::swap_bytes).
inline uint16_t swap565(uint16_t c)
{
    return uint16_t(c << 8 | c >> 8);
}

// What one turn of the game task took, in microseconds (esp_timer), for Config::on_turn: a bench, or the app's own
// profiling. Each part is timed on the game task as it happens; the frame's send is the sender's, timed on its task.
struct TurnTimes {
    int64_t start_us = 0;    // when the turn began (esp_timer_get_time())
    uint32_t step_us = 0;    // Game::step()
    uint32_t render_us = 0;  // Game::render() (0: a still turn, not rendered)
    uint32_t hud_us = 0;     // the default HUD's draw (0: not drawn)
    // Handing the frame to the sender: held up while the frame before was still going out (0: none handed over).
    uint32_t wait_us = 0;
    // The frame before's send to the panel, from its first chunk, just behind the panel's scan, to its last out: the
    // wait for the scan (the TE edge, up to a refresh) isn't in it (0: none: no panel, no frame sent before, or one
    // given up on a stalled link). Known once it is out, so reported a turn late.
    uint32_t send_us = 0;
    // The whole turn: the input, the hooks before this one, the step, the render, the sound, the save, the HUD, the
    // frame handed over, the heat read and the profile line; not the rest that paces it.
    uint32_t turn_us = 0;
    bool sent = false;       // a frame was handed over (false: a still turn with nothing new)
    float chip_c = -1000;    // the chip's temperature as last read, every 2 s (-1000: no sensor)
};

struct Config {
    // ---- Pace ----------------------------------------------------------------------------------------------------
    // At most this many frames a second (esp_timer pacing, not RTOS ticks). 0: no cap, every turn straight after the
    // last (a bench). A turn that runs over its time still rests 1 ms every 100 ms, so the core's lower tasks run.
    int fps = CONFIG_LAMPWORK_ESP32_FPS;
    // Ease off when hot: warm (70 C) at 20 frames a second, hot (73 C) at 15, back a step 4 C under each (marks in
    // Kconfig). Needs the chip's temperature sensor (SOC_TEMP_SENSOR_SUPPORTED) or Board::battery_c.
    bool heat = defaults::HEAT;
    // While Game::still() says the frame wouldn't change, it isn't rendered again and the task rests this long a
    // turn instead. Input is still read, and the frame is sent again when its HUD changes: drawn over a copy of the
    // frame as the game drew it (a message fading in or out, a new score, the menu's words, on_frame's say).
    int still_rest_ms = CONFIG_LAMPWORK_ESP32_STILL_REST_MS;

    // ---- The game task -------------------------------------------------------------------------------------------
    int core = CONFIG_LAMPWORK_ESP32_GAME_CORE;
    int priority = CONFIG_LAMPWORK_ESP32_GAME_PRIORITY;
    int stack = CONFIG_LAMPWORK_ESP32_GAME_STACK;  // bytes, in PSRAM (the game task never touches flash)

    // ---- The presenter -------------------------------------------------------------------------------------------
    // A doubled frame's odd panel rows at dim_rows/32 (32: as drawn; Ridgeback's ribbed look is 26).
    int dim_rows = 32;
    RowShade row_shade = nullptr;  // (null: the game as drawn)
    RowHook row_hook = nullptr;    // (null: nothing over the frame's rows)
    bool internal_frame = defaults::INTERNAL_FRAME;  // draw into internal RAM when there is room (see the top)
    size_t internal_reserve = CONFIG_LAMPWORK_ESP32_INTERNAL_FRAME_RESERVE;  // internal RAM left over (bytes)

    // ---- The HUD -------------------------------------------------------------------------------------------------
    // The game's Hud and its open Menu drawn into the frame on the game task after render() (and after on_frame), by
    // the default HUD every Lampwork host shares (lampwork::HudPainter), and taps on its buttons and the menu's rows
    // made into Input::button and Input::choice (the README's "The HUD"). Off: the app draws its own, into the frame
    // in on_frame or at the panel's resolution with row_hook, and hit-tests it (button_at, on_input).
    bool hud = true;
    // Its look. corner: the display's rounded corners in frame pixels, which the HUD keeps clear of (40 by default,
    // the ESP-Mosaico's; 0 for a square display).
    HudStyle hud_style;

    // ---- Input ---------------------------------------------------------------------------------------------------
    bool tilt = true;        // with an IMU, tilting steers (Input::absolute); else a finger's drag does
    bool tilt_flip = false;  // the board's top tilted away from the player is forward, not back towards them

    // ---- Sound and saves -----------------------------------------------------------------------------------------
    // The sound is the default every Lampwork host shares (lampwork::SoundPolicy, lampwork_sound.h): each step's
    // events and the game's HUD as the mixer's effects, calls and state (the README's "Sound"); sound() and
    // set_sound_mode() for the player's settings, the app's own effects and pauses.
    int volume = 30;  // 0..100 (0: silent), if start() starts the speaker; set_volume() later
    const char *nvs_namespace = "lampwork";  // the app's NVS namespace (at most 15 characters; kept, not copied)
    // On EV_SAVE the game's blob (Game::save(), up to save_capacity bytes) is saved under this key (null: the app
    // saves; at most 15 characters; kept, not copied).
    const char *save_key = nullptr;
    size_t save_capacity = 8192;  // (a PSRAM buffer of this size, with save_key set)

    // ---- The app's hooks (null: none) -----------------------------------------------------------------------------
    // All run on the game task, inside its frame time, in this order each turn: button_at (while input is made),
    // on_input, Game::step(), Game::render() (unless the frame is still), on_events, on_frame, then the sound, the
    // save, the HUD and the frame sent, and last on_turn. Keep them short. Its stack is in PSRAM, so never write flash
    // from them (NVS, esp_partition, a file system: save() hands a copy to the store worker instead) and never hand a
    // buffer on the stack to DMA.
    void *ctx = nullptr;  // handed to every hook (row_shade and row_hook too)
    // Where the app drew its own HUD buttons: the button at frame pixel (x, y), else -1 (null: the default HUD's, as
    // it last drew them). As a finger goes down and as it lifts. A finger that goes down on a button presses it
    // (Input::button on the lift, still on it; at once while the tilt steers) and never steers or taps. While the
    // default HUD shows a menu it takes every finger, and this isn't asked.
    int (*button_at)(void *ctx, int x, int y) = nullptr;
    // Before each Game::step(): the input the runtime made, for the app to change. The app sets what only it knows:
    // Input::level, pad, camera, show_speed, module. With the default HUD off, menus are the app's too: with
    // Game::menu() open it hit-tests Input::tap_x and tap_y (a quick tap, in the frame's pixels, given once as the
    // finger lifts) against the rows it drew, sets Input::choice (-2: closed) and clears Input::action.
    void (*on_input)(void *ctx, Input &in) = nullptr;
    // After each step: its events (Game::take_events()) and the game's HUD, before they are heard, saved and drawn.
    // For haptics (a motor's buzz on EV_PICKUP, a rumble by Hud::jolt), lights and the app's own reactions. The app
    // may change both: an event cleared is not heard (EV_SAVE cleared: not saved), a HUD field changed is heard and
    // drawn as changed (which events and fields are heard: the README's "Sound").
    void (*on_events)(void *ctx, Game &game, uint32_t &events, Hud &hud) = nullptr;
    // After on_events: the frame just rendered (W x H, native RGB565) for the app to draw into, before the default
    // HUD goes over it; null on a still turn (Game::still(): not rendered again; what the app drew into the last one
    // stays, kept with it). Returns true when the app's own HUD (row_hook's) changed, so that a still frame is sent
    // again.
    bool (*on_frame)(void *ctx, Game &game, uint16_t *frame, const Hud &hud) = nullptr;
    // At the end of each turn, once its frame is handed to the sender: what the turn took (TurnTimes). Setting it
    // also has the chip's temperature read every 2 s with heat easing and the profile line off. Its own time counts
    // against the frame's, not in turn_us.
    void (*on_turn)(void *ctx, Game &game, const TurnTimes &times) = nullptr;
};

// The speaker worker and its mixer (lampwork::Mixer), started ahead of everything else so its DMA buffers and its
// 4 KB stack come out of internal RAM before the radios take it. The board's speaker callbacks must be set; the rest
// of the board may come later (start() keeps the speaker as started here). volume 0..100. Once, from app_main.
// Memory: ~2 KB static internal RAM for the mixer and its blocks and ~0.7 KB for the sound policy, the 4 KB stack.
// ESP_ERR_NOT_SUPPORTED: no speaker.
esp_err_t start_audio(const Board &board, int volume);

// Brings the runtime up and starts the game task: the deferred log, the speaker (unless started), the store, the
// panel and its sender, the input reader, the chip's temperature sensor, the internal frame (last), the still
// frame's copy (PSRAM) and the self-check, logging free internal RAM after each. game must outlive the runtime; set
// it up (reset() or resume()) first. Once, from app_main.
// Checked before anything starts (nothing then is): ESP_ERR_INVALID_SIZE, the frame doesn't fit the panel;
// ESP_ERR_INVALID_ARG, the panel's size isn't set, or Config::save_key or (with no store started)
// Config::nvs_namespace isn't 1 to 15 characters.
// A failure after that (ESP_ERR_NO_MEM, or the panel's or the input's driver error) is final: what had started stays
// up, idle, and start() returns ESP_ERR_INVALID_STATE from then on. Treat it as fatal (ESP_ERROR_CHECK) or restart
// the chip. The store and the speaker failing are not failures: the game then runs unsaved or silent (logged).
esp_err_t start(Game &game, const Board &board, const Config &config);

// The speaker's volume, 0..100 (0: silent, the speaker closed at once), in even steps of loudness
// (lampwork::sound_level()), from the next frame. Any task.
void set_volume(int volume);
// The game's sound policy, the game task's side (lampwork_sound.h): the player's settings (SoundSettings::sound and
// music; its level is set_volume()'s), the app's own effects and calls (play(): SND_START as a run starts; call())
// and state(). On the game task only (the app's hooks), or before start(); never apply(): the speaker worker's.
SoundPolicy &sound();
// What the app is doing with the game, which shapes what is heard (SOUND_PLAY at first; SOUND_PAUSED, SOUND_TITLE,
// SOUND_OFF: lampwork_sound.h), from the next frame. Any task.
void set_sound_mode(SoundMode mode);
// The panel's brightness, 0..100, through Board::set_brightness once the frame going out has been sent (waits up to
// 250 ms, else skipped). After start() (before it, set it through the board's glue, as its Options::brightness: a
// call here is ignored, with a warning). Any task but the sender.
void brightness(int percent);
// The tilt's level (where the board's tilt reads zero) taken anew from how the board is held now, at the next
// frame: when a run starts or resumes. It is taken at the first frame too. Any task.
void level_tilt();

// ---- Saves: NVS blobs in the app's namespace, all on the store worker -------------------------------------------
// The store worker for namespace ns (at most 15 characters; kept, not copied): initialises NVS if the app hasn't
// (never erasing it: a damaged or newer NVS is reported, saves then fail) and waits for that. start() calls it with
// Config::nvs_namespace; call it first to load() before start(). Memory: 4 KB internal stack. Any task, once.
esp_err_t store_start(const char *ns);
// The result of a save, on the store worker (keep it short: the next write waits).
using SaveDone = void (*)(void *ctx, const char *key, esp_err_t result);
// Saves a copy of len bytes under key (at most 15 characters) and returns at once: ESP_OK once copied (to PSRAM) and
// handed to the worker; ESP_ERR_NO_MEM (no memory for the copy, or eight saves already waiting);
// ESP_ERR_INVALID_ARG; ESP_ERR_INVALID_STATE: no store. len 0 erases the key (data may then be null). A newer save
// of the same key not yet written replaces the older one. The write's own result goes to done (may be null).
// keep_free: an optional blob, written only if NVS would still have room to rewrite keep_free bytes of the app's
// required blobs after it (a blob's new copy is written before its old one is erased; else
// ESP_ERR_NVS_NOT_ENOUGH_SPACE); 0 for a required one. Memory: the copy, kept for the next save. Any task.
esp_err_t save(const char *key, const void *data, size_t len, size_t keep_free = 0, SaveDone done = nullptr, void *ctx = nullptr);
// Reads key's blob into out (capacity bytes), waiting for the worker (writes asked for earlier go first). *len: its
// size. ESP_ERR_NVS_NOT_FOUND: none; ESP_ERR_NVS_INVALID_LENGTH: longer than capacity (*len says how long). Any task
// but the store worker's own callbacks.
esp_err_t load(const char *key, void *out, size_t capacity, size_t *len);

// How many frames the game task has handed to the panel's sender since start() (with the null board too: they are
// sent nowhere). 0 until the first is drawn; a still frame kept on the panel isn't counted again. For whatever waits
// on the game having drawn (an installer's health check). Any task.
uint32_t frames_shown();

// The frame shown last (handed to the panel's sender; with the null board, the last one drawn) as the game drew it,
// the default HUD over it: lampwork::W x lampwork::H native RGB565 pixels, row by row (a transposed frame turned
// back), copied into out, in any memory. For a screenshot or a mirror of the display, as the board's installer's
// screen view takes it (lampwork_mosaico_iris). Not in it: what the sender adds on the way out, the doubling,
// row_shade and the dimmed rows, and row_hook's HUD.
// The game never waits for it: a frame is drawn over only once the next one is shown, and a copy that a newer frame
// overtook meanwhile is made again, three times at most. The game task's part is a store and a memory fence a frame;
// the copy (115,200 bytes out of PSRAM at 240 x 240, strided when transposed) is the caller's.
// ESP_OK; ESP_ERR_TIMEOUT: each copy was overtaken (out holds the last, which may mix two frames' rows);
// ESP_ERR_INVALID_STATE: no frame shown yet, or no runtime; ESP_ERR_NOT_SUPPORTED: no panel and the game drawing into
// the runtime's internal frame (Config::internal_frame claimed it), which is then never copied out (with no PSRAM,
// the frames themselves are in internal RAM and are copied as usual); ESP_ERR_INVALID_ARG: out is null. Any task.
esp_err_t copy_shown_frame(uint16_t *out);

// The latest profile line (Kconfig's period, 10 s unless changed): frame rate, the game's own sections, per-core
// idle and the busiest tasks, the panel's send and wait, the mixer's worst block, the least free internal RAM and
// PSRAM, the chip's temperature. Copied into out (NUL-terminated); returns its length (0: none yet). Any task.
size_t profile_line(char *out, size_t capacity);

}  // namespace lampwork::esp32
