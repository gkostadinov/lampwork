// SPDX-License-Identifier: Apache-2.0
// The board's contract for an app, written against ESP-Iris's public API (esp_iris.h): the platform hooks ESP-Iris
// calls (the install accepted; the boot target of its crash-loop recovery), the system inventory the installer reads,
// the call that sends the board back to Vibe Mode, the screen the installer's screenshots and mirror read, and the
// worker that accepts the install and leaves (lampwork_mosaico_iris.h). The values below (partitions, NVS namespaces
// and keys, the boot intent, the update record) are the ESP-Mosaico's Recovery ABI 2, as the board's utilities
// define them (mosaico-tools/include/mosaico_recovery_contract.h); the installer checks the rest in the build's
// sdkconfig.
//
// The hooks are strong definitions of ESP-Iris's weak ones. They live here, with start(), so that an app calling
// start() links them in: without them ESP-Iris would accept nothing and recover into a factory partition the board
// doesn't have.
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <atomic>

#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_image_format.h"
#include "esp_iris.h"
#include "esp_iris_service_profiles.h"
#include "esp_iris_system_inventory.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "internal.h"
#include "lampwork_esp32.h"
#include "lampwork_mosaico_iris.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "psa/crypto.h"
#include "sdkconfig.h"

namespace lampwork::esp32::mosaico_iris {
namespace {
const char *TAG = "lw_iris";

// ---- The board's Recovery ABI 2 ----------------------------------------------------------------------------------
constexpr const char *SYSMETA = "sysmeta";            // the board's NVS partition (ESP-Iris keeps its records there too)
constexpr const char *VIBE_MODE = "vibe_mode";        // Vibe Mode's app partition (subtype test)
constexpr uint32_t VIBE_MODE_AT = 0x20000, VIBE_MODE_BYTES = 0x1c0000;
constexpr const char *BOOT_NS = "mosaico_boot_v2";  // the bootloader's choice of app
constexpr const char *INTENT_KEY = "intent";
constexpr uint32_t INTENT_NONE = 0, INTENT_VIBE_MODE = 0x02000001;
constexpr const char *ACCEPTED_NS = "iris_ota_demo";  // the accepted app (the name the ABI kept from the first one)
constexpr const char *UPDATE_NS = "update";  // the last system update's result, as Recovery recorded it
constexpr const char *UPDATE_KEY = "last_result";
constexpr uint32_t UPDATE_MAGIC = 0x49535953, UPDATE_VERSION = 2;
constexpr uint32_t LAYOUT_VERSION = 5;
constexpr size_t TABLE_BYTES = 0x1000;                // the partition table's sector, as the installer hashes it
struct UpdateRecord {
    uint32_t magic;
    uint32_t version;
    uint8_t operation_id[16];
    int32_t result;
    uint8_t reserved[36];
};
static_assert(sizeof(UpdateRecord) == 64 && offsetof(UpdateRecord, result) == 24, "the board's update record");
static_assert(sizeof(UpdateRecord::operation_id) == ESP_IRIS_SYSTEM_OPERATION_ID_BYTES, "ESP-Iris's operation id");

// ---- This component -----------------------------------------------------------------------------------------------
constexpr uint32_t WORKER_STACK = 4096;  // NVS and otadata writes, Vibe Mode's image check (ESP-Iris's own worker: 4 KB)
constexpr int WORKER_PRIORITY = 2;       // under the game task's 3 (and beside the store's 2): the game never waits for it
constexpr uint32_t ASK_LEAVE = 1;
constexpr uint32_t LOOK_MS = 100;        // the worker looks at the game and the network this often until it accepts
constexpr uint32_t LEAVE_IN_MS = 500;    // the restart into Vibe Mode, after the reply to the installer has gone

struct {
    bool started = false;
    SemaphoreHandle_t lock = nullptr;  // accepting and leaving: the worker and ESP-Iris's service task (the installer)
    TaskHandle_t worker = nullptr;
    Options options;
    std::atomic<bool> accepted{false};
    bool leaving = false;  // the restart into Vibe Mode scheduled (under lock)
    // The installer's screenshot or mirror open (ESP-Iris's service task): the frame copied in PSRAM, and whether the
    // copy begin made is still to be read (a mirror's later frames are copied as their first bytes are read).
    uint16_t *shot = nullptr;
    bool shot_unread = false;
} S;

bool is_ota(const esp_partition_t *p)
{
    return p && p->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN && p->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX;
}

const esp_partition_t *vibe_mode()
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_TEST, VIBE_MODE);
    return p && p->address == VIBE_MODE_AT && p->size == VIBE_MODE_BYTES ? p : nullptr;
}

// The bootloader's next app: written only when it changes (absent reads as none), to spare the flash.
esp_err_t write_intent(uint32_t intent)
{
    esp_err_t err = nvs_flash_init_partition(SYSMETA);
    nvs_handle_t h;
    if (err == ESP_OK) {
        err = nvs_open_from_partition(SYSMETA, BOOT_NS, NVS_READWRITE, &h);
    }
    if (err != ESP_OK) {
        return err;
    }
    uint32_t now = INTENT_NONE;
    err = nvs_get_u32(h, INTENT_KEY, &now);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        now = INTENT_NONE, err = ESP_OK;
    }
    if (err == ESP_OK && now != intent) {
        err = nvs_set_u32(h, INTENT_KEY, intent);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
    }
    nvs_close(h);
    return err;
}

// Vibe Mode next, once its image checks out (a damaged one would leave the board with nothing to boot).
esp_err_t boot_vibe_mode()
{
    const esp_partition_t *p = vibe_mode();
    if (!p) {
        return ESP_ERR_NOT_FOUND;
    }
    const esp_partition_pos_t at = {p->address, p->size};
    esp_image_metadata_t meta = {};
    esp_err_t err = esp_image_verify(ESP_IMAGE_VERIFY, &at, &meta);
    if (err == ESP_OK) {
        err = write_intent(INTENT_VIBE_MODE);
    }
    return err;
}

// The app at address next: Vibe Mode's partition, or an app slot (then no intent: the bootloader takes otadata's).
esp_err_t boot(uint32_t address)
{
    if (const esp_partition_t *v = vibe_mode(); !v) {
        return ESP_ERR_NOT_FOUND;
    } else if (address == v->address) {
        return boot_vibe_mode();
    }
    esp_err_t err = ESP_ERR_NOT_FOUND;
    esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
    for (; it; it = esp_partition_next(it)) {
        const esp_partition_t *p = esp_partition_get(it);
        if (p->address == address) {
            if (is_ota(p)) {
                err = esp_ota_set_boot_partition(p);
                if (err == ESP_OK) {
                    err = write_intent(INTENT_NONE);
                }
            }
            break;
        }
    }
    esp_partition_iterator_release(it);
    return err;
}

// SHA-256 of a range of flash, read 1 KB at a time into internal RAM (on ESP-Iris's service task).
esp_err_t hash_flash(uint32_t address, size_t size, uint8_t out[ESP_IRIS_SYSTEM_SHA256_BYTES])
{
    constexpr size_t CHUNK = 1024;
    uint8_t *buf = static_cast<uint8_t *>(heap_caps_malloc(CHUNK, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    psa_hash_operation_t op = PSA_HASH_OPERATION_INIT;
    esp_err_t err = psa_crypto_init() == PSA_SUCCESS && psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS ? ESP_OK : ESP_FAIL;
    for (size_t at = 0; err == ESP_OK && at < size; at += CHUNK) {
        const size_t n = size - at < CHUNK ? size - at : CHUNK;
        err = esp_flash_read(nullptr, buf, address + at, n);
        if (err == ESP_OK && psa_hash_update(&op, buf, n) != PSA_SUCCESS) {
            err = ESP_FAIL;
        }
    }
    size_t len = 0;
    if (err == ESP_OK && (psa_hash_finish(&op, out, ESP_IRIS_SYSTEM_SHA256_BYTES, &len) != PSA_SUCCESS ||
                          len != ESP_IRIS_SYSTEM_SHA256_BYTES)) {
        err = ESP_FAIL;
    }
    if (err != ESP_OK) {
        psa_hash_abort(&op);
    }
    free(buf);
    return err;
}

// What the installer reads before it installs: whether the board's own parts are as it expects.
esp_err_t inventory(esp_iris_system_inventory_t *out, void *)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    out->layout_version = LAYOUT_VERSION;
    constexpr uint32_t loader = CONFIG_BOOTLOADER_OFFSET_IN_FLASH, table = CONFIG_PARTITION_TABLE_OFFSET;
    static_assert(table > loader, "the bootloader sits before the partition table");
    esp_err_t err = hash_flash(loader, table - loader, out->bootloader_sha256);
    if (err != ESP_OK) {
        return err;
    }
    out->flags |= ESP_IRIS_SYSTEM_INVENTORY_BOOTLOADER_SHA256;
    err = hash_flash(table, TABLE_BYTES, out->partition_table_sha256);
    if (err != ESP_OK) {
        return err;
    }
    out->flags |= ESP_IRIS_SYSTEM_INVENTORY_PARTITION_TABLE_SHA256;
    nvs_handle_t h;
    if (nvs_open_from_partition(SYSMETA, UPDATE_NS, NVS_READONLY, &h) == ESP_OK) {  // (none yet: not reported)
        UpdateRecord r;
        size_t n = sizeof r;
        const esp_err_t got = nvs_get_blob(h, UPDATE_KEY, &r, &n);
        nvs_close(h);
        if (got == ESP_OK && n == sizeof r && r.magic == UPDATE_MAGIC && r.version == UPDATE_VERSION) {
            memcpy(out->last_operation_id, r.operation_id, sizeof out->last_operation_id);
            out->last_result = r.result;
            out->flags |= ESP_IRIS_SYSTEM_INVENTORY_LAST_OPERATION;
        }
    }
    return ESP_OK;
}

// Accepts the install (ESP-Iris then tells the installer, and calls esp_iris_platform_mark_healthy() below). Under
// S.lock, on an internal stack.
void accept(const char *why)
{
    if (S.accepted) {
        return;
    }
    const esp_err_t err = esp_iris_mark_healthy();
    S.accepted = err == ESP_OK;
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "the install wasn't accepted (%s): the board rolls it back at its next restart", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "install accepted (%s; network %s); internal RAM free %u (least %u)", why,
             !wifi_joined() ? "none" : wifi_up() ? "up" : "down", unsigned(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             unsigned(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
}

// To Vibe Mode, as the board's own apps go: the install accepted first if the game has drawn (a restart before that
// would roll it back), a planned restart recorded (not a crash), Vibe Mode's image checked and the boot intent
// written, then ESP-Iris's restart. Its scheduling failing turns the boot back to this app. Under S.lock, on an
// internal stack; once scheduled, again: ESP_OK.
esp_err_t to_vibe_mode(const char *who)
{
    if (S.leaving) {
        return ESP_OK;
    }
    const esp_partition_t *running = esp_ota_get_running_partition();
    const esp_partition_t *v = vibe_mode();
    if (!running || !v || running->address == v->address) {
        return ESP_ERR_INVALID_STATE;
    }
    if (lampwork::esp32::frames_shown() > 0) {
        accept(who);
    }
    esp_err_t err = esp_iris_mark_planned_restart();
    if (err == ESP_OK) {
        err = boot_vibe_mode();
    }
    if (err == ESP_OK) {
        err = esp_iris_schedule_restart(LEAVE_IN_MS);
        if (err != ESP_OK) {
            boot(running->address);
        }
    }
    S.leaving = err == ESP_OK;
    if (S.leaving) {
        ESP_LOGI(TAG, "to Vibe Mode (%s)", who);
    } else {
        ESP_LOGW(TAG, "Vibe Mode wasn't entered (%s, %s): the game goes on", who, esp_err_to_name(err));
    }
    return err;
}

// The installer's call (ESP-Iris's service task: an internal stack).
esp_err_t on_enter_vibe_mode(const esp_iris_rpc_request_t *request, uint8_t *, size_t, size_t *response_size, void *)
{
    if (request->payload_size != 0) {
        return ESP_ERR_INVALID_SIZE;
    }
    *response_size = 0;
    xSemaphoreTake(S.lock, portMAX_DELAY);
    const esp_err_t err = to_vibe_mode("the installer");
    xSemaphoreGive(S.lock);
    return err;
}

// ---- The installer's screenshots and screen mirror: the frame shown last, as the game drew it (240 x 240) ----------
// ESP-Iris's own task (esp_iris) calls these: begin as a screenshot or a mirror opens, read for its bytes in order
// (a mirror reads frame after frame, each from offset 0, at the rate the installer asked for), end as it closes. Only
// while one is open is there a copy (115,200 bytes of PSRAM); the game never waits for it (copy_shown_frame()).
constexpr size_t SHOT_BYTES = size_t(lampwork::W) * lampwork::H * sizeof(uint16_t);

esp_err_t shot_begin(const esp_iris_media_desc_t *, esp_iris_media_desc_t *actual, uint32_t *total, void *)
{
    if (!actual || !total) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!S.shot) {
        S.shot = static_cast<uint16_t *>(heap_caps_malloc(SHOT_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!S.shot) {
            return ESP_ERR_NO_MEM;
        }
    }
    const esp_err_t err = lampwork::esp32::copy_shown_frame(S.shot);
    if (err != ESP_OK && err != ESP_ERR_TIMEOUT) {  // (timed out: rows of two frames, taken all the same)
        heap_caps_free(S.shot);
        S.shot = nullptr;
        return err;  // (nothing drawn yet, or nothing kept to copy)
    }
    S.shot_unread = true;
    *actual = {};
    actual->width = uint16_t(lampwork::W);
    actual->height = uint16_t(lampwork::H);
    actual->stride = uint32_t(lampwork::W) * sizeof(uint16_t);
    actual->format = ESP_IRIS_PIXEL_FORMAT_RGB565;
    *total = uint32_t(SHOT_BYTES);
    return ESP_OK;
}

esp_err_t shot_read(uint32_t offset, uint8_t *out, size_t capacity, size_t *out_size, void *)
{
    if (!out || !out_size || capacity == 0 || !S.shot || offset >= SHOT_BYTES) {
        return ESP_ERR_INVALID_STATE;
    }
    if (offset == 0 && !S.shot_unread) {
        lampwork::esp32::copy_shown_frame(S.shot);  // (a mirror's next frame; timed out: rows of two frames)
    }
    S.shot_unread = false;
    const size_t size = std::min<size_t>(capacity, SHOT_BYTES - offset);
    memcpy(out, reinterpret_cast<const uint8_t *>(S.shot) + offset, size);
    *out_size = size;
    return ESP_OK;
}

void shot_end(void *)
{
    heap_caps_free(S.shot);
    S.shot = nullptr;
    S.shot_unread = false;
}

void worker(void *)
{
    const Options o = S.options;
    const int64_t begun = esp_timer_get_time();
    int64_t drawn_at = 0, up_at = 0;
    bool tried = false;  // (accepting is tried once: a failure is logged, and the board rolls the install back)
    for (;;) {
        uint32_t asks = 0;
        xTaskNotifyWait(0, UINT32_MAX, &asks, tried ? portMAX_DELAY : pdMS_TO_TICKS(LOOK_MS));
        if (asks & ASK_LEAVE) {
            // (the saves asked for before: written first, as a load waits for them)
            size_t len = 0;
            lampwork::esp32::load("lw_iris_wait", nullptr, 0, &len);
            xSemaphoreTake(S.lock, portMAX_DELAY);
            to_vibe_mode("the app");
            tried = tried || S.accepted || S.leaving;  // (leaving: nothing more to look at)
            xSemaphoreGive(S.lock);
            continue;
        }
        if (tried) {
            continue;
        }
        const int64_t now = esp_timer_get_time();
        if (!drawn_at && lampwork::esp32::frames_shown() > 0) {
            drawn_at = now;
        }
        if (!up_at && wifi_up()) {
            up_at = now;
        }
        const int64_t settle = int64_t(o.settle_ms) * 1000, most = int64_t(o.at_most_ms) * 1000;
        const char *why = nullptr;  // (null: not yet)
        if (drawn_at && !wifi_joined()) {
            why = now - drawn_at >= settle ? "the game drawing" : nullptr;
        } else if (drawn_at && up_at && now - up_at >= settle) {
            why = "the game drawing, the network up";
        } else if (drawn_at && now - begun >= most) {
            why = "the game drawing; the network not up in time";
        }
        if (why) {
            xSemaphoreTake(S.lock, portMAX_DELAY);
            accept(why);
            xSemaphoreGive(S.lock);
            tried = true;
            ESP_LOGI(TAG, "worker stack left: %u bytes", unsigned(uxTaskGetStackHighWaterMark(nullptr)));
        }
    }
}
}  // namespace

esp_err_t start()
{
    if (S.started) {
        return ESP_ERR_INVALID_STATE;
    }
    S.started = true;
    // First: a crash loop goes back to Vibe Mode from here (through the hooks below), before anything else can crash.
    // (ESP-Iris's start runs the probe again if this one failed.)
    esp_err_t err = esp_iris_boot_probe();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ESP-Iris's boot probe: %s", esp_err_to_name(err));
    }
    // NVS, never erased: the app's saves are in nvs, the board's records in sysmeta. A damaged or newer one is the
    // board's to deal with (Vibe Mode); ESP-Iris starts all the same, so that a build that copes can be installed.
    err = nvs_flash_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable (%s): not erased; saves fail", esp_err_to_name(err));
    }
    err = nvs_flash_init_partition(SYSMETA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "the board's sysmeta NVS unavailable (%s): not erased", esp_err_to_name(err));
    }
    S.lock = xSemaphoreCreateMutex();
    if (!S.lock) {
        return ESP_ERR_NO_MEM;
    }
    const esp_iris_system_inventory_provider_t provider = {inventory, nullptr};
    err = esp_iris_system_inventory_register(&provider);
    if (err == ESP_OK) {
        err = esp_iris_rpc_register(ESP_IRIS_RECOVERY_SERVICE_ID, ESP_IRIS_ENTER_RECOVERY_METHOD_ID, on_enter_vibe_mode, nullptr);
    }
    if (err == ESP_OK) {  // (none: the installer's screenshots fail, the rest works)
        const esp_iris_screen_backend_t screen = {shot_begin, shot_read, shot_end, nullptr};
        const esp_err_t shots = esp_iris_screen_register(&screen);
        if (shots != ESP_OK) {
            ESP_LOGW(TAG, "no screenshots for the installer: %s", esp_err_to_name(shots));
        }
    }
    if (err == ESP_OK) {
        err = esp_iris_start();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ESP-Iris didn't start (%s): no install over it; hold the AI button at power-on for Vibe Mode",
                 esp_err_to_name(err));
        return err;
    }
    const esp_partition_t *running = esp_ota_get_running_partition();
    ESP_LOGI(TAG, "ESP-Iris up: %s %s in %s", esp_app_get_description()->project_name, esp_app_get_description()->version,
             running ? running->label : "?");
    return ESP_OK;
}

esp_err_t confirm(const Options &options)
{
    if (!S.started || !S.lock || !esp_iris_is_started() || S.worker) {
        return ESP_ERR_INVALID_STATE;
    }
    S.options = options;
    // Internal RAM asked for by name: the worker writes flash, and with PSRAM stacks allowed a plain create might not
    // give it internal RAM.
    if (xTaskCreatePinnedToCoreWithCaps(worker, "lw_iris", WORKER_STACK, nullptr, WORKER_PRIORITY, &S.worker, tskNO_AFFINITY,
                                        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
        S.worker = nullptr;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

bool confirmed()
{
    return S.accepted;
}

esp_err_t leave()
{
    if (!S.worker) {
        return ESP_ERR_INVALID_STATE;
    }
    xTaskNotify(S.worker, ASK_LEAVE, eSetBits);
    return ESP_OK;
}

}  // namespace lampwork::esp32::mosaico_iris

// ---- ESP-Iris's platform hooks (its weak defaults are for a board with a factory partition) ------------------------
namespace iris = lampwork::esp32::mosaico_iris;

// The install accepted: the image kept (no rollback), and recorded as the board's last good app for Recovery.
esp_err_t esp_iris_platform_mark_healthy(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (!iris::is_ota(running)) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
    nvs_handle_t h;
    if (err == ESP_OK) {
        err = nvs_open_from_partition(iris::SYSMETA, iris::ACCEPTED_NS, NVS_READWRITE, &h);
        if (err == ESP_OK) {
            err = nvs_set_u32(h, "last_good", running->address);
            if (err == ESP_OK) {
                err = nvs_set_u32(h, "target", 0);
            }
            if (err == ESP_OK) {
                err = nvs_commit(h);
            }
            nvs_close(h);
        }
    }
    return err;
}

// A crash loop's way out: Vibe Mode.
esp_err_t esp_iris_platform_select_recovery_target(uint32_t *address)
{
    if (!address) {
        return ESP_ERR_INVALID_ARG;
    }
    const esp_partition_t *v = iris::vibe_mode();
    if (!v) {
        return ESP_ERR_NOT_FOUND;
    }
    *address = v->address;
    return ESP_OK;
}

esp_err_t esp_iris_platform_set_boot_target(uint32_t address)
{
    return iris::boot(address);
}
