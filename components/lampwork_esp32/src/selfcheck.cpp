// SPDX-License-Identifier: Apache-2.0
// Boot checks: the frame against the panel before anything is allocated, internal RAM after each stage of start()
// (what each stage cost, and what the internal frame found), and whether the engine's hot code landed in IRAM. A
// mapping silently dropped (a renamed component, a linker fragment left out) costs drawing time without failing a
// build: the log says so here. Nothing here stops the game but a frame that doesn't fit.
#include <stdint.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_memory_utils.h"
#include "internal.h"
#include "lampwork_3d.h"
#include "sdkconfig.h"

namespace lampwork::esp32::selfcheck {
namespace {
const char *TAG = "lw_check";
}

void stage(const char *what)
{
    ESP_LOGI(TAG, "after %-7s internal RAM %u bytes free, largest block %u", what, unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             unsigned(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));
}

esp_err_t frame(const Board &board)
{
    present::Layout at;
    const esp_err_t err = present::place(board, &at);
    if (err == ESP_ERR_INVALID_SIZE) {
        ESP_LOGE(TAG, "the frame (%dx%d) doesn't fit the panel (%dx%d)", W, H, board.width, board.height);
    } else if (err != ESP_OK) {
        ESP_LOGE(TAG, "the panel's size isn't set (%dx%d)", board.width, board.height);
    } else if (board.panel && board.scale == 2 && at.scale == 1) {
        ESP_LOGW(TAG, "the frame (%dx%d) doesn't fit the panel (%dx%d) doubled: shown as it is", W, H, board.width, board.height);
    }
    return err;
}

void after_start()
{
    const uint16_t *f = present::back();
    if (reinterpret_cast<uintptr_t>(f) & 3) {
        ESP_LOGE(TAG, "the frame at %p isn't 4-byte aligned: the engine's spans expect it", static_cast<const void *>(f));
    }
    ESP_LOGI(TAG, "the frame: %dx%d RGB565, %u bytes, drawn in %s", W, H, unsigned(size_t(W) * H * 2), present::drawn_internal() ? "internal RAM" : "PSRAM");
    const void *hot = reinterpret_cast<const void *>(&lampwork::draw_mesh);
    if (esp_ptr_in_iram(hot)) {
        ESP_LOGI(TAG, "the engine's hot code is in IRAM (draw_mesh at %p)", hot);
    } else {
#ifdef CONFIG_LAMPWORK_HOT_IN_IRAM
        ESP_LOGW(TAG, "the engine's hot code isn't in IRAM though LAMPWORK_HOT_IN_IRAM is on (draw_mesh at %p): its mapping was dropped, "
                 "drawing is slower", hot);
#else
        ESP_LOGW(TAG, "the engine's hot code runs from flash or PSRAM (draw_mesh at %p): drawing is slower than from IRAM", hot);
#endif
    }
}
}  // namespace lampwork::esp32::selfcheck
