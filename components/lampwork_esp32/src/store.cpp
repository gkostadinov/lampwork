// SPDX-License-Identifier: Apache-2.0
// Saves: NVS blobs in the app's namespace, read and written only by a worker whose stack is in internal RAM. While
// flash is written the cache is off, so a task on a PSRAM stack must never write it (the game task's stack is in
// PSRAM); on a board whose code runs from flash the cache going off is what makes this a must. A save is copied
// (PSRAM) and handed over at once; a load waits for the worker, after the saves asked for before it.
#include <string.h>

#include <algorithm>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "internal.h"
#include "nvs.h"
#include "nvs_flash.h"

namespace lampwork::esp32 {
namespace {
const char *TAG = "lw_store";
constexpr int SLOTS = 8, STACK = 4096, PRIORITY = 2;
constexpr size_t KEY = 16;  // (NVS keys and namespaces: 15 characters)

struct Slot {
    char key[KEY] = "";       // empty: free
    uint8_t *data = nullptr;  // the copy (PSRAM), cap bytes of room
    size_t len = 0, cap = 0, keep_free = 0;
    SaveDone done = nullptr;
    void *ctx = nullptr;
    bool pending = false;
};

struct Load {
    const char *key;
    void *out;
    size_t cap;
    size_t *len;
    esp_err_t result;
};

struct {
    const char *ns = nullptr;
    TaskHandle_t task = nullptr;
    SemaphoreHandle_t lock = nullptr;       // the slots
    SemaphoreHandle_t load_lock = nullptr;  // one load at a time
    SemaphoreHandle_t loaded = nullptr;     // the worker's answer to it
    SemaphoreHandle_t ready = nullptr;
    esp_err_t init = ESP_FAIL;
    Load *volatile load = nullptr;  // a load asked for (the worker serves it)
    Slot slot[SLOTS];
    uint8_t *spare = nullptr;  // the worker's buffer, traded for a slot's as it takes a save
    size_t spare_cap = 0;
    size_t said_room = SIZE_MAX;  // (the room check's warning: said again only when the room changes)
} St;

bool key_ok(const char *key)
{
    return key && key[0] && strlen(key) < KEY;
}

// NVS entries a blob of len bytes takes at most: its index, a chunk's head for each page it spans (one more than it
// fills: the first starts where a page has room) and its data, 32 bytes an entry.
size_t blob_entries(size_t len)
{
    const size_t data = (len + 31) / 32;
    return 1 + (data + 124) / 125 + 1 + data;
}

// An optional blob goes in only with room to spare: what it takes and, after it, room to rewrite keep bytes of the
// required ones (a blob's new copy is written before the old is erased), so it never takes the room the saves need.
esp_err_t room_for(const char *key, size_t len, size_t keep)
{
    nvs_stats_t stats = {};
    const size_t need = blob_entries(len) + blob_entries(keep) + 8;
    if (nvs_get_stats(nullptr, &stats) == ESP_OK && stats.available_entries >= need) {
        return ESP_OK;
    }
    if (St.said_room != stats.available_entries) {
        St.said_room = stats.available_entries;
        ESP_LOGW(TAG, "%s not written: NVS has %u entries free, %u wanted (the required saves' room kept)", key,
                 unsigned(stats.available_entries), unsigned(need));
    }
    return ESP_ERR_NVS_NOT_ENOUGH_SPACE;
}

// A blob written and committed (len 0: its key erased). One that doesn't go through is logged with how full NVS is.
esp_err_t write_blob(const char *key, const void *data, size_t len)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(St.ns, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = len ? nvs_set_blob(h, key, data, len) : nvs_erase_key(h, key);
        if (err == ESP_OK || (!len && err == ESP_ERR_NVS_NOT_FOUND)) {  // (nothing there to erase: as good)
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        nvs_stats_t stats = {};
        nvs_get_stats(nullptr, &stats);
        ESP_LOGW(TAG, "%s not written (%s): NVS %u of %u entries used, %u free", key, esp_err_to_name(err), unsigned(stats.used_entries),
                 unsigned(stats.total_entries), unsigned(stats.available_entries));
    }
    return err;
}

// The saves waiting, oldest slot first, each written from the worker's own buffer (the slot gets the old one back).
void write_waiting()
{
    for (;;) {
        char key[KEY];
        size_t len = 0, keep = 0;
        SaveDone done = nullptr;
        void *ctx = nullptr;
        xSemaphoreTake(St.lock, portMAX_DELAY);
        Slot *s = nullptr;
        for (Slot &o : St.slot) {
            if (o.pending) {
                s = &o;
                break;
            }
        }
        if (!s) {
            xSemaphoreGive(St.lock);
            return;
        }
        memcpy(key, s->key, KEY);
        len = s->len, keep = s->keep_free, done = s->done, ctx = s->ctx;
        std::swap(s->data, St.spare);
        std::swap(s->cap, St.spare_cap);
        s->key[0] = 0, s->pending = false;  // (free again: a newer save of the key may wait while this one is written)
        xSemaphoreGive(St.lock);
        esp_err_t err = St.init;
        if (err == ESP_OK && keep && len) {
            err = room_for(key, len, keep);
        }
        if (err == ESP_OK) {
            err = write_blob(key, St.spare, len);
        }
        if (done) {
            done(ctx, key, err);
        }
    }
}

void serve(Load &q)
{
    nvs_handle_t h;
    esp_err_t err = St.init != ESP_OK ? St.init : nvs_open(St.ns, NVS_READONLY, &h);
    if (err == ESP_OK) {
        size_t n = 0;
        err = nvs_get_blob(h, q.key, nullptr, &n);
        if (err == ESP_OK) {
            *q.len = n;
            if (n > q.cap) {
                err = ESP_ERR_NVS_INVALID_LENGTH;
            } else if (n > 0) {
                err = nvs_get_blob(h, q.key, q.out, &n);
            }
        }
        nvs_close(h);
    }
    q.result = err;
}

void worker(void *)
{
    // (never erased here: a full or newer NVS is the app's to erase, if it chooses; until then saves fail)
    St.init = nvs_flash_init();
    if (St.init != ESP_OK) {
        ESP_LOGE(TAG, "NVS unavailable (%s): nothing is saved or loaded", esp_err_to_name(St.init));
    }
    xSemaphoreGive(St.ready);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        write_waiting();
        if (Load *q = St.load) {
            St.load = nullptr;
            serve(*q);
            xSemaphoreGive(St.loaded);
        }
    }
}
}  // namespace

esp_err_t store_start(const char *ns)
{
    if (St.task) {
        if (ns && St.ns && strcmp(ns, St.ns) != 0) {
            ESP_LOGW(TAG, "saving in namespace %s already (not %s)", St.ns, ns);
        }
        return St.init;
    }
    if (!key_ok(ns)) {
        ESP_LOGE(TAG, "NVS namespace \"%s\": 1 to 15 characters; nothing is saved or loaded", ns ? ns : "");
        return ESP_ERR_INVALID_ARG;
    }
    St.ns = ns;
    St.lock = xSemaphoreCreateMutex();
    St.load_lock = xSemaphoreCreateMutex();
    St.loaded = xSemaphoreCreateBinary();
    St.ready = xSemaphoreCreateBinary();
    if (!St.lock || !St.load_lock || !St.loaded || !St.ready ||
            spawn(worker, "lw_store", STACK, nullptr, PRIORITY, -1, false, &St.task) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the store's worker");
        St.task = nullptr;
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreTake(St.ready, portMAX_DELAY);
    if (St.init == ESP_OK) {
        ESP_LOGI(TAG, "saves in NVS namespace %s", ns);
    }
    return St.init;
}

esp_err_t save(const char *key, const void *data, size_t len, size_t keep_free, SaveDone done, void *ctx)
{
    if (!St.task) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!key_ok(key) || (len && !data)) {
        return ESP_ERR_INVALID_ARG;
    }
    xSemaphoreTake(St.lock, portMAX_DELAY);
    Slot *s = nullptr;
    for (Slot &o : St.slot) {  // (the key's own, waiting: replaced; else a free one)
        if (o.pending && strcmp(o.key, key) == 0) {
            s = &o;
            break;
        }
        if (!s && !o.pending) {
            s = &o;
        }
    }
    if (s && s->cap < len) {
        uint8_t *bigger = static_cast<uint8_t *>(psram_alloc(len));
        if (bigger) {
            heap_caps_free(s->data);
            s->data = bigger, s->cap = len;
        }
    }
    if (!s || s->cap < len) {
        xSemaphoreGive(St.lock);
        ESP_LOGW(TAG, "%s not saved: %s", key, s ? "no memory for its copy" : "eight other saves waiting");
        return ESP_ERR_NO_MEM;
    }
    if (len) {
        memcpy(s->data, data, len);
    }
    strcpy(s->key, key);
    s->len = len, s->keep_free = keep_free, s->done = done, s->ctx = ctx, s->pending = true;
    xSemaphoreGive(St.lock);
    xTaskNotifyGive(St.task);
    return ESP_OK;
}

esp_err_t load(const char *key, void *out, size_t capacity, size_t *len)
{
    if (!St.task || xTaskGetCurrentTaskHandle() == St.task) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!key_ok(key) || !len || (capacity && !out)) {
        return ESP_ERR_INVALID_ARG;
    }
    *len = 0;
    Load q = {key, out, capacity, len, ESP_FAIL};
    xSemaphoreTake(St.load_lock, portMAX_DELAY);
    St.load = &q;
    xTaskNotifyGive(St.task);
    xSemaphoreTake(St.loaded, portMAX_DELAY);
    xSemaphoreGive(St.load_lock);
    return q.result;
}

namespace store {
bool started()
{
    return St.task != nullptr;
}

bool name_ok(const char *name)
{
    return key_ok(name);
}
}  // namespace store
}  // namespace lampwork::esp32
