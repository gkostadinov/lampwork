// SPDX-License-Identifier: Apache-2.0
// Spin, the build check for lampwork_esp32: the smallest game (spin_game.h: a sky over hills and a box turning in
// front of it, a Save and a Menu button, a menu) on a null board (no panel, speaker or IMU: frames are drawn, not
// sent) with a scripted finger. It sets the app's hooks and calls the rest of the API once, so all of it builds; on
// any board it runs as it is, logging what the finger pressed and its profile line every ten seconds.
//
// The finger taps what the runtime's default HUD draws: Spin's Menu button, then the menu's Faster row twice and its
// close button, every twelve seconds, so the runtime's hit tests, its menu and a still frame's HUD drawn again (the
// rows' messages) all run on any chip. Where those are comes from the HUD itself: before start(), a painter of the
// app's own with the runtime's style draws Spin's HUD and its menu into a scratch frame, and its hit tests find them.
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lampwork_esp32.h"
#include "lampwork_hud.h"
#include "spin_game.h"

namespace {
const char *TAG = "spin";
const char *SAVE_KEY = "spin";

// ---- The scripted finger (on the input task) ------------------------------------------------------------------
constexpr int TAPS = 4, CYCLE_MS = 12000, FIRST_MS = 3000, EVERY_MS = 1200, DOWN_MS = 80;
struct Tap {
    int16_t x = -1, y = -1;  // frame pixels, which are the null board's panel pixels (-1: not found, not tapped)
    const char *what = "";
};
Tap taps[TAPS];
int64_t script_at = 0;

esp_err_t read_touch(void *, lampwork::esp32::Touch *out)
{
    *out = lampwork::esp32::Touch{};
    const int64_t ms = (esp_timer_get_time() - script_at) / 1000 % CYCLE_MS - FIRST_MS;
    const int i = ms >= 0 ? int(ms / EVERY_MS) : -1;
    if (i >= 0 && i < TAPS && ms % EVERY_MS < DOWN_MS && taps[i].x >= 0) {
        out->n = 1, out->x[0] = taps[i].x, out->y[0] = taps[i].y;
    }
    return ESP_OK;
}

// The middle of where the painter's last draw put target (a button; with menu, a menu's row, -2 its close button),
// looked for every other pixel of the frame by its hit tests; false: nowhere.
bool find(Tap *tap, const char *what, const lampwork::HudPainter &painter, bool menu, int target)
{
    int x0 = lampwork::W, y0 = lampwork::H, x1 = -1, y1 = -1;
    for (int y = 0; y < lampwork::H; y += 2) {
        for (int x = 0; x < lampwork::W; x += 2) {
            if ((menu ? painter.menu_row_at(x, y) : painter.button_at(x, y)) == target) {
                x0 = x < x0 ? x : x0, x1 = x > x1 ? x : x1, y0 = y < y0 ? y : y0, y1 = y > y1 ? y : y1;
            }
        }
    }
    tap->what = what;
    if (x1 < 0) {
        ESP_LOGW(TAG, "the default HUD shows no %s: the finger won't tap it", what);
        return false;
    }
    tap->x = int16_t((x0 + x1) / 2), tap->y = int16_t((y0 + y1) / 2);
    return true;
}

// Where the default HUD draws what the finger taps: Spin's HUD, then its menu (opened and closed again for that,
// at no time passed), drawn into a scratch frame (freed before start()) by a painter with the runtime's style.
void plan_taps(spin::Spin &game, const lampwork::HudStyle &style)
{
    auto *scratch = static_cast<uint16_t *>(heap_caps_calloc(size_t(lampwork::W) * lampwork::H, sizeof(uint16_t), MALLOC_CAP_8BIT));
    if (!scratch) {
        ESP_LOGW(TAG, "no memory to find the HUD's buttons: the finger stays off");
        return;
    }
    lampwork::HudPainter painter(style);
    lampwork::Hud hud;
    game.hud(&hud);
    painter.draw(scratch, false, hud, nullptr, 0);
    find(&taps[0], "Menu button", painter, false, spin::MENU_BUTTON);
    lampwork::Input open;
    open.button = spin::MENU_BUTTON;
    game.step(0, open);
    hud = lampwork::Hud();
    game.hud(&hud);
    painter.draw(scratch, false, hud, game.menu(), 0);
    if (find(&taps[1], "Faster row", painter, true, spin::FASTER_ROW)) {
        taps[2] = taps[1];
    }
    find(&taps[3], "close button", painter, true, -2);
    lampwork::Input shut;
    shut.choice = -2;
    game.step(0, shut);
    heap_caps_free(scratch);
}

// ---- The app's hooks (on the game task) -------------------------------------------------------------------------
void saved(void *, const char *key, esp_err_t result)
{
    ESP_LOGI(TAG, "%s saved: %s", key, esp_err_to_name(result));
}

void on_input(void *, lampwork::Input &in)
{
    if (in.button >= 0 || in.choice != -1) {  // (the scripted finger's, on a null board: each tap should land)
        ESP_LOGI(TAG, "pressed: %s %d", in.button >= 0 ? "button" : "menu row", in.button >= 0 ? in.button : in.choice);
    }
    if (in.button == spin::SAVE_BUTTON) {  // (the Save button: a save asked for here too, to show the hand-made kind)
        lampwork::esp32::save("spin_hand", &in.button, sizeof(in.button), 0, saved, nullptr);
    }
}

void on_events(void *, lampwork::Game &, uint32_t &events, lampwork::Hud &)
{
    if (events & lampwork::EV_SAVE) {
        ESP_LOGI(TAG, "saving the count");
    }
}

// The app's own mark, drawn into each frame the game renders (a still frame keeps it, with the frame's copy).
bool on_frame(void *, lampwork::Game &, uint16_t *frame, const lampwork::Hud &)
{
    if (frame) {
        for (int y = lampwork::H / 2 - 2; y < lampwork::H / 2 + 2; ++y) {
            for (int x = 2; x < 6; ++x) {
                frame[y * lampwork::W + x] = lampwork::rgb(244, 183, 64);
            }
        }
    }
    return false;
}
}  // namespace

extern "C" void app_main(void)
{
    lampwork::esp32::Board board;  // a null board: nothing to send to, hear or tilt; a scripted finger
    board.read_touch = read_touch;
    lampwork::esp32::start_audio(board, 30);  // (as on a board, first: a null board has none, ESP_ERR_NOT_SUPPORTED)
    auto *game = new spin::Spin;
    // The store first, so the game goes on from its last save.
    uint8_t blob[16];
    size_t len = 0;
    const bool saved_game = lampwork::esp32::store_start(TAG) == ESP_OK &&
                            lampwork::esp32::load(SAVE_KEY, blob, sizeof(blob), &len) == ESP_OK && game->resume(1, blob, int(len));
    if (!saved_game) {
        game->reset(1, false);
    }
    lampwork::esp32::Config config;
    config.nvs_namespace = TAG;
    config.save_key = SAVE_KEY;
    config.save_capacity = sizeof(blob);
    config.on_input = on_input;
    config.on_events = on_events;
    config.on_frame = on_frame;
    plan_taps(*game, config.hud_style);
    lampwork::esp32::sound().play(lampwork::SND_START);  // (a run starts: before start(), the game task isn't running yet)
    script_at = esp_timer_get_time();
    const esp_err_t err = lampwork::esp32::start(*game, board, config);
    ESP_LOGI(TAG, "%s: %s; the finger taps the %s, the %s twice and the %s every %d s", saved_game ? "resumed" : "a new run",
             esp_err_to_name(err), taps[0].what, taps[1].what, taps[3].what, CYCLE_MS / 1000);
    if (err == ESP_OK) {  // the rest of the API, harmless on a null board: no speaker, panel or IMU to change
        lampwork::esp32::set_volume(30);
        lampwork::esp32::set_sound_mode(lampwork::SOUND_PLAY);
        lampwork::esp32::brightness(80);
        lampwork::esp32::level_tilt();
        char line[64];
        ESP_LOGI(TAG, "profile line so far: %u bytes", unsigned(lampwork::esp32::profile_line(line, sizeof(line))));
    }
}
