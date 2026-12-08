// SPDX-License-Identifier: Apache-2.0
// The Lampwork ESP32 runtime: runs one lampwork::Game on an ESP32 at a steady frame rate. A board glue component
// describes the hardware (lampwork_esp32_board.h); start() brings everything up in the order internal RAM wants and
// starts the game task, which from then on reads the input, steps and draws the game, sends its frame to the panel
// and its sound to the speaker, saves its progress and logs a profile line. The sound (lampwork_sound.h's
// SoundPolicy) is the one every Lampwork host shares, so a game sounds on a board as it does on the desktop.
//
// Tasks (cores and priorities from Kconfig, "Lampwork ESP32 runtime"):
// - the game task (lw_game: core 1, priority 3, 24 KB stack in PSRAM): Game::step(), render() and the app's hooks;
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
// block after everything else has started (claimed last), else straight into the PSRAM ones. The DMA chunks, the
// mixer, the sound policy and the internal stacks above come out of internal RAM, the rest out of PSRAM. On targets
// without PSRAM everything is internal. Set CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=0 so the game's own allocations go
// to PSRAM. The stacks "in PSRAM" need CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM (on by default but on the classic
// ESP32): without it they take internal RAM (about 31 KB), and the log says so.
//
// Start order: call your board's speaker set-up and start_audio() first (its DMA buffers and task need internal
// RAM, which Wi-Fi, Bluetooth and the internal frame take a lot of), then start the radios, then start().
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "lampwork.h"
#include "lampwork_esp32_board.h"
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

struct Config {
    // ---- Pace ----------------------------------------------------------------------------------------------------
    int fps = CONFIG_LAMPWORK_ESP32_FPS;  // at most this many frames a second (esp_timer pacing, not RTOS ticks)
    // Ease off when hot: warm (70 C) at 20 frames a second, hot (73 C) at 15, back a step 4 C under each (marks in
    // Kconfig). Needs the chip's temperature sensor (SOC_TEMP_SENSOR_SUPPORTED) or Board::battery_c.
    bool heat = defaults::HEAT;
    // While Game::still() says the frame wouldn't change, it isn't drawn again and the task rests this long a turn
    // instead (input is still read, and a still frame is still sent when on_frame says the HUD changed).
    int still_rest_ms = CONFIG_LAMPWORK_ESP32_STILL_REST_MS;

    // ---- The game task -------------------------------------------------------------------------------------------
    int core = CONFIG_LAMPWORK_ESP32_GAME_CORE;
    int priority = CONFIG_LAMPWORK_ESP32_GAME_PRIORITY;
    int stack = CONFIG_LAMPWORK_ESP32_GAME_STACK;  // bytes, in PSRAM (the game task never touches flash)

    // ---- The presenter -------------------------------------------------------------------------------------------
    // A doubled frame's odd panel rows at dim_rows/32 (32: as drawn; Ridgeback's ribbed look is 26).
    int dim_rows = 32;
    RowShade row_shade = nullptr;  // (null: the game as drawn)
    RowHook row_hook = nullptr;    // (null: no HUD over the frame)
    bool internal_frame = defaults::INTERNAL_FRAME;  // draw into internal RAM when there is room (see the top)
    size_t internal_reserve = CONFIG_LAMPWORK_ESP32_INTERNAL_FRAME_RESERVE;  // internal RAM left over (bytes)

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
    // button_at, on_input and on_frame run on the game task, inside its frame time: keep them short. Its stack is in
    // PSRAM, so never write flash from them (NVS, esp_partition, a file system: save() hands a copy to the store
    // worker instead) and never hand a buffer on the stack to DMA.
    void *ctx = nullptr;  // handed to every hook (row_shade and row_hook too)
    // Where the app drew the game's HUD buttons (Hud::button): the button at frame pixel (x, y), else -1. On the game
    // task, as a finger goes down and as it lifts. A finger that goes down on a button presses it (Input::button on
    // the lift, still on it; at once while the tilt steers) and never steers or taps.
    int (*button_at)(void *ctx, int x, int y) = nullptr;
    // On the game task before each Game::step(): the input the runtime made, for the app to change. Menus are the
    // app's: with Game::menu() open it hit-tests Input::tap_x and tap_y (a quick tap, in the frame's pixels, given
    // once as the finger lifts) against the rows it drew, sets Input::choice (-2: closed) and clears Input::action
    // (lampwork_esp32 README). The app also sets what only it knows: Input::level, pad, camera, show_speed, module.
    void (*on_input)(void *ctx, Input &in) = nullptr;
    // On the game task after each Game::render(): the frame drawn (W x H, native RGB565; null on a still frame not
    // drawn again), the game's HUD and this step's events, before they are heard, saved and sent. The app may draw
    // into the frame, change the HUD (a field zeroed is not heard) and the events (EV_SAVE cleared: not saved; which
    // events and fields are heard: the README's "Sound"). Returns true when the app's own HUD changed, so that a
    // still frame is sent again.
    bool (*on_frame)(void *ctx, Game &game, uint16_t *frame, Hud &hud, uint32_t &events) = nullptr;
};

// The speaker worker and its mixer (lampwork::Mixer), started ahead of everything else so its DMA buffers and its
// 4 KB stack come out of internal RAM before the radios take it. The board's speaker callbacks must be set; the rest
// of the board may come later (start() keeps the speaker as started here). volume 0..100. Once, from app_main.
// Memory: ~2 KB static internal RAM for the mixer and its blocks and ~0.7 KB for the sound policy, the 4 KB stack.
// ESP_ERR_NOT_SUPPORTED: no speaker.
esp_err_t start_audio(const Board &board, int volume);

// Brings the runtime up and starts the game task: the deferred log, the speaker (unless started), the store, the
// panel and its sender, the input reader, the chip's temperature sensor, the internal frame (last) and the
// self-check, logging free internal RAM after each. game must outlive the runtime; set it up (reset() or resume())
// first. Once, from app_main.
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

// The latest profile line (Kconfig's period, 10 s unless changed): frame rate, the game's own sections, per-core
// idle and the busiest tasks, the panel's send and wait, the mixer's worst block, the least free internal RAM and
// PSRAM, the chip's temperature. Copied into out (NUL-terminated); returns its length (0: none yet). Any task.
size_t profile_line(char *out, size_t capacity);

}  // namespace lampwork::esp32
