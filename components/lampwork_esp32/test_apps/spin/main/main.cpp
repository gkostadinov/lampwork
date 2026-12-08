// SPDX-License-Identifier: Apache-2.0
// Spin, the build check for lampwork_esp32: the smallest game (spin_game.h: a sky over hills and a box turning in
// front of it) on a null board (no panel, speaker or input: frames are drawn, not sent). It sets the app's hooks and
// calls the rest of the API once, so all of it builds; on any board it runs as it is, logging its profile line every
// ten seconds.
#include "esp_log.h"
#include "lampwork_esp32.h"
#include "spin_game.h"

namespace {
const char *TAG = "spin";
const char *SAVE_KEY = "spin";
constexpr int SAVE_X = lampwork::W - 48, SAVE_H = 28;  // the app's one HUD button, top right: Save

// The app's HUD: where it draws its Save button, and the button itself (drawn into the frame: a still frame isn't
// drawn again, and neither is the button then).
int button_at(void *, int x, int y)
{
    return x >= SAVE_X && y < SAVE_H ? 0 : -1;
}

bool on_frame(void *, lampwork::Game &, uint16_t *frame, lampwork::Hud &hud, uint32_t &)
{
    if (frame && hud.button[0].label[0]) {
        for (int y = 4; y < SAVE_H - 4; ++y) {
            for (int x = SAVE_X + 4; x < lampwork::W - 4; ++x) {
                frame[y * lampwork::W + x] = lampwork::rgb(40, 44, 52);
            }
        }
    }
    return false;
}

void saved(void *, const char *key, esp_err_t result)
{
    ESP_LOGI(TAG, "%s saved: %s", key, esp_err_to_name(result));
}

void on_input(void *, lampwork::Input &in)
{
    if (in.button == 0) {  // (the Save button: a save asked for here too, to show the hand-made kind)
        lampwork::esp32::save("spin_hand", &in.button, sizeof(in.button), 0, saved, nullptr);
    }
}
}  // namespace

extern "C" void app_main(void)
{
    const lampwork::esp32::Board board;  // a null board: nothing to send to, hear or read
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
    config.button_at = button_at;
    config.on_input = on_input;
    config.on_frame = on_frame;
    lampwork::esp32::sound().play(lampwork::SND_START);  // (a run starts: before start(), the game task isn't running yet)
    const esp_err_t err = lampwork::esp32::start(*game, board, config);
    ESP_LOGI(TAG, "%s: %s", saved_game ? "resumed" : "a new run", esp_err_to_name(err));
    if (err == ESP_OK) {  // the rest of the API, harmless on a null board: no speaker, panel or IMU to change
        lampwork::esp32::set_volume(30);
        lampwork::esp32::set_sound_mode(lampwork::SOUND_PLAY);
        lampwork::esp32::brightness(80);
        lampwork::esp32::level_tilt();
        char line[64];
        ESP_LOGI(TAG, "profile line so far: %u bytes", unsigned(lampwork::esp32::profile_line(line, sizeof(line))));
    }
}
