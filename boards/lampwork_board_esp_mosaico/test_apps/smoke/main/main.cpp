// SPDX-License-Identifier: Apache-2.0
// Smoke, the ESP-Mosaico's on-board check: Spin (the runtime's build-check game, spin_game.h) on the board through
// lampwork_board_esp_mosaico, with the runtime's default HUD and sound. Tilting the board left or right turns the box
// faster or back; a tap counts, with a pickup's sound and a short buzz of the motor. Along the bottom, clear of the
// glass's rounded corners: Save saves the count, which the next start goes on from; Menu opens Spin's menu (the box
// waits behind it), whose rows make the box turn faster or slower or count from 0. The log shows the board's parts
// coming up, the runtime's start-up and self-check, and a profile line every ten seconds.
#include "esp_log.h"
#include "lampwork_board_esp_mosaico.h"
#include "lampwork_esp32.h"
#include "spin_game.h"

namespace {
const char *TAG = "smoke";
const char *SAVE_KEY = "spin";

// The tap felt: each step's events, on the game task, before they are heard.
void on_events(void *, lampwork::Game &, uint32_t &events, lampwork::Hud &)
{
    if (events & lampwork::EV_PICKUP) {
        lampwork::esp32::esp_mosaico::buzz(60, 30);
    }
}
}  // namespace

extern "C" void app_main(void)
{
    lampwork::esp32::Board board;
    lampwork::esp32::esp_mosaico::init(&board);  // the board, its speaker first
    lampwork::esp32::start_audio(board, 30);     // the speaker's worker, before anything else takes internal RAM
    auto *game = new spin::Spin;
    // The store, so the game goes on from its last save.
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
    // The HUD clear of the glass's rounded corners (their radius in the panel's pixels; the frame is drawn at 2x).
    config.hud_style.corner = lampwork::esp32::esp_mosaico::CORNER_RADIUS / 2;
    config.on_events = on_events;
    const esp_err_t err = lampwork::esp32::start(*game, board, config);
    ESP_LOGI(TAG, "%s on %s: %s", saved_game ? "resumed" : "a new run", board.name, esp_err_to_name(err));
}
