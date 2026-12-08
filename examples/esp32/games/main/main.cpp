// SPDX-License-Identifier: Apache-2.0
// Lampwork's examples on a board (README.md): one of the desktop examples (examples.h: hello, model or drive, built
// from the same sources) run by the ESP32 runtime on the board the target names: the ESP-Mosaico for esp32s31, the
// ESP32-S3-BOX-3 for esp32s3 (main/idf_component.yml brings its glue). Kconfig picks the example ("Lampwork games"
// in idf.py menuconfig; drive unless changed). The runtime steers it by the board's tilt or a finger's drag, draws its
// HUD over the frame and plays its sounds, as the desktop's player (<name>_play) does.
#include "esp_err.h"
#include "esp_log.h"
#include "examples.h"
#include "lampwork_esp32.h"
#include "sdkconfig.h"
#if CONFIG_IDF_TARGET_ESP32S31
#include "lampwork_board_esp_mosaico.h"
#elif CONFIG_IDF_TARGET_ESP32S3
#include "lampwork_board_esp_box_3.h"
#else
#error "no board glue for this target: the project's CMakeLists.txt lists the boards"
#endif
#ifdef CONFIG_LAMPWORK_EXAMPLE_MOSAICO_IRIS
#include "lampwork_mosaico_iris.h"
#endif

namespace {
const char *TAG = "games";
#ifdef CONFIG_LAMPWORK_GAMES_DEMO
constexpr bool DEMO = true;
#else
constexpr bool DEMO = false;
#endif
}  // namespace

extern "C" void app_main(void)
{
#ifdef CONFIG_LAMPWORK_EXAMPLE_MOSAICO_IRIS
    // The board's installer before all else: a build that fails further on stays reachable to it. (Its failure is
    // logged; the game runs all the same.)
    namespace iris = lampwork::esp32::mosaico_iris;
    iris::start();
#endif
    // The board first, its speaker before anything else takes internal RAM, and the HUD kept off its glass's corners.
    lampwork::esp32::Board board;
    lampwork::esp32::Config config;
#if CONFIG_IDF_TARGET_ESP32S31
    lampwork::esp32::esp_mosaico::init(&board);
    config.hud_style.corner = lampwork::esp32::esp_mosaico::CORNER_RADIUS / 2;  // (in frame pixels: the frame is doubled)
#else
    lampwork::esp32::esp_box_3::init(&board);
    config.hud_style.corner = 0;  // (a square display)
#endif
    lampwork::esp32::start_audio(board, CONFIG_LAMPWORK_GAMES_VOLUME);
#ifdef CONFIG_LAMPWORK_EXAMPLE_MOSAICO_IRIS
    iris::join_wifi();  // (Vibe Mode's network, after the speaker: none named, the installer comes over USB)
#endif

    const lampwork_examples::Example *example = lampwork_examples::find(CONFIG_LAMPWORK_GAMES_EXAMPLE);
    if (!example) {
        ESP_LOGE(TAG, "no example \"%s\" (examples.h lists them)", CONFIG_LAMPWORK_GAMES_EXAMPLE);
        return;
    }
    // The game is the runtime's from start() on, for good: never freed.
    lampwork::Game *game = example->make().release();
    game->reset(1, DEMO);
    config.nvs_namespace = "lw_games";
    ESP_LOGI(TAG, "%s on %s: %s", example->name, board.name, example->about);
    ESP_ERROR_CHECK(lampwork::esp32::start(*game, board, config));
#ifdef CONFIG_LAMPWORK_EXAMPLE_MOSAICO_IRIS
    ESP_ERROR_CHECK_WITHOUT_ABORT(iris::confirm());  // the install accepted once the game is drawing and settled
#endif
}
