// SPDX-License-Identifier: Apache-2.0
// Smoke, the ESP-Mosaico's on-board check: Spin (the runtime's build-check game, spin_game.h) on the board through
// lampwork_board_esp_mosaico. Tilting the board left or right turns the box faster or back; a tap counts, with a
// pickup's sound and a short buzz of the motor; the Save button (top centre, clear of the glass's rounded corners)
// saves the count, which the next start goes on from. The log shows the board's parts coming up, the runtime's
// start-up and self-check, and a profile line every ten seconds.
#include "esp_log.h"
#include "lampwork_board_esp_mosaico.h"
#include "lampwork_esp32.h"
#include "spin_game.h"

namespace {
const char *TAG = "smoke";
const char *SAVE_KEY = "spin";
// The Save button in frame pixels: top centre, clear of the rounded corners (esp_mosaico::CORNER_RADIUS).
constexpr int SAVE_W = 64, SAVE_H = 28, SAVE_X = (lampwork::W - SAVE_W) / 2, SAVE_Y = 6;
static_assert(SAVE_X >= lampwork::esp32::esp_mosaico::CORNER_RADIUS / 2, "the Save button clear of the top left corner");

int button_at(void *, int x, int y)
{
    return x >= SAVE_X && x < SAVE_X + SAVE_W && y >= SAVE_Y && y < SAVE_Y + SAVE_H ? 0 : -1;
}

// The tap felt, and the Save button drawn into the frame (a still frame isn't drawn again, and neither is the button).
bool on_frame(void *, lampwork::Game &, uint16_t *frame, lampwork::Hud &hud, uint32_t &events)
{
    if (events & lampwork::EV_PICKUP) {
        lampwork::esp32::esp_mosaico::buzz(60, 30);
    }
    if (frame && hud.button[0].label[0]) {
        const uint16_t face = lampwork::rgb(40, 44, 52), rim = lampwork::rgb(200, 190, 160);
        for (int y = SAVE_Y; y < SAVE_Y + SAVE_H; ++y) {
            for (int x = SAVE_X; x < SAVE_X + SAVE_W; ++x) {
                const bool edge = y == SAVE_Y || y == SAVE_Y + SAVE_H - 1 || x == SAVE_X || x == SAVE_X + SAVE_W - 1;
                frame[y * lampwork::W + x] = edge ? rim : face;
            }
        }
    }
    return false;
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
    config.button_at = button_at;
    config.on_frame = on_frame;
    const esp_err_t err = lampwork::esp32::start(*game, board, config);
    ESP_LOGI(TAG, "%s on %s: %s", saved_game ? "resumed" : "a new run", board.name, esp_err_to_name(err));
}
