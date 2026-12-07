// SPDX-License-Identifier: Apache-2.0
// The deferred log: lines said on the game task or the speaker's worker are copied whole into a ring in PSRAM and
// printed by a task of the lowest priority, never by the task that said them. The console is a UART at 115,200 baud
// (86.8 us a byte), and a print spins on its 128-byte FIFO for every byte past it, holding the console until the last
// one is in: a 450-byte profile line every ten seconds held a game task 28-34 ms, a frame. Every other task's lines
// print as they are said. Lines said just before a crash may not get out.
//
// Made for Log V1 (ESP-IDF's default), which hands each line to the output as it is. Log V2 holds the console's lock
// (stdout's) across the three parts of every line, a deferred task's too: such a task still never prints, but it
// waits for the lock while another task prints, lw_log's own long lines included.
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "internal.h"
#include "sdkconfig.h"

namespace lampwork::esp32::logdefer {
namespace {
const char *TAG = "lw_log";
constexpr int TASKS = 4, STACK = 3072, PRIORITY = 1;
constexpr size_t LINE = 768;  // (the profile line at its longest: about 620 bytes)
#ifdef CONFIG_LAMPWORK_ESP32_LOG_RING
constexpr size_t RING = CONFIG_LAMPWORK_ESP32_LOG_RING;
#else
constexpr size_t RING = 4096;
#endif

struct {
    vprintf_like_t print = vprintf;  // the console's own (from start(): whatever was set before)
    TaskHandle_t from[TASKS] = {};
    char *line[TASKS] = {};   // each one's line as it is made (its own: no lock while it is formatted)
    size_t fill[TASKS] = {};  // (Log V2 says a line in three calls: what is in so far)
    char *out = nullptr;      // the printer's
    char *ring = nullptr;     // the lines waiting: each its length (two bytes), then its text
    size_t at = 0, used = 0;  // where the oldest begins, the bytes in
    unsigned lost = 0;        // lines there was no room for
    TaskHandle_t printer = nullptr;
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
} L;

void ring_in(size_t pos, const void *from, size_t n)
{
    pos %= RING;
    const size_t first = std::min(n, RING - pos);  // (up to the end, the rest from the start)
    memcpy(L.ring + pos, from, first);
    memcpy(L.ring, static_cast<const char *>(from) + first, n - first);
}

void ring_out(size_t pos, void *to, size_t n)
{
    pos %= RING;
    const size_t first = std::min(n, RING - pos);
    memcpy(to, L.ring + pos, first);
    memcpy(static_cast<char *>(to) + first, L.ring, n - first);
}

// A line put after the others, whole, or none of it (counted lost). Under the lock.
void put(const char *line, size_t n)
{
    if (L.used + 2 + n > RING) {
        ++L.lost;
        return;
    }
    const unsigned char len[2] = {static_cast<unsigned char>(n & 0xFF), static_cast<unsigned char>(n >> 8)};
    ring_in(L.at + L.used, len, 2);
    ring_in(L.at + L.used + 2, line, n);
    L.used += 2 + n;
}

// The oldest line taken out into out (cap bytes: a longer one is cut): its length; 0, none waits. Under the lock.
size_t take(char *out, size_t cap)
{
    if (L.used == 0) {
        return 0;
    }
    unsigned char len[2];
    ring_out(L.at, len, 2);
    const size_t n = size_t(len[0]) | (size_t(len[1]) << 8);
    const size_t keep = std::min(n, cap);
    ring_out(L.at + 2, out, keep);
    L.at = (L.at + 2 + n) % RING;
    L.used -= 2 + n;
    return keep;
}

// esp_log's output: a deferred task's line into the ring (whole lines: Log V2 says one in parts), anyone else's out.
int log_vprintf(const char *format, va_list args)
{
    const TaskHandle_t self = xTaskGetCurrentTaskHandle();
    int k = -1;
    for (int i = 0; i < TASKS; ++i) {
        if (L.from[i] && L.from[i] == self) {
            k = i;
            break;
        }
    }
    if (k < 0) {
        return L.print(format, args);
    }
    char *line = L.line[k];
    size_t at = L.fill[k];
    const int n = vsnprintf(line + at, LINE - at, format, args);
    if (n <= 0) {
        return n;
    }
    at = std::min(at + size_t(n), LINE - 1);
    if (line[at - 1] != '\n') {
        if (at < LINE - 1) {
            L.fill[k] = at;  // (the rest of the line is still to come)
            return n;
        }
        line[at - 1] = '\n';  // (cut to the buffer: still a line)
    }
    L.fill[k] = 0;
    taskENTER_CRITICAL(&L.lock);  // (a copy: never held while anything prints)
    put(line, at);
    taskEXIT_CRITICAL(&L.lock);
    xTaskNotifyGive(L.printer);
    return n;
}

int print_with(const char *format, ...)
{
    va_list args;
    va_start(args, format);
    const int n = L.print(format, args);
    va_end(args);
    return n;
}

void printer(void *)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            taskENTER_CRITICAL(&L.lock);
            const size_t n = take(L.out, LINE);
            const unsigned lost = n > 0 ? 0 : L.lost;
            L.lost -= lost;
            taskEXIT_CRITICAL(&L.lock);
            if (n == 0) {
                if (lost > 0) {
                    ESP_LOGW(TAG, "%u of the game's or the speaker's log lines lost: no room for them to wait", lost);
                }
                break;
            }
            L.out[n] = 0;
            print_with("%s", L.out);
        }
    }
}
}  // namespace

esp_err_t start()
{
    if (L.ring) {
        return ESP_OK;
    }
    char *mem = static_cast<char *>(psram_alloc(RING + (TASKS + 1) * LINE + 1));  // (the ring, the lines, the printer's)
    if (!mem) {
        ESP_LOGW(TAG, "no memory for the deferred log: the game and the speaker print their lines as they say them");
        return ESP_ERR_NO_MEM;
    }
    for (int i = 0; i < TASKS; ++i) {
        L.line[i] = mem + RING + size_t(i) * LINE;
    }
    L.out = mem + RING + TASKS * LINE;
    if (spawn(printer, "lw_log", STACK, nullptr, PRIORITY, -1, true, &L.printer) != pdPASS) {
        heap_caps_free(mem);
        ESP_LOGW(TAG, "no memory for the log's printer: the game and the speaker print their lines as they say them");
        return ESP_ERR_NO_MEM;
    }
    L.ring = mem;
    L.print = esp_log_set_vprintf(log_vprintf);  // (the one before: every other task's lines)
#ifdef CONFIG_LOG_VERSION_2
    ESP_LOGW(TAG, "with Log V2 the game task and the speaker still wait for the console's lock while a line prints "
             "(Log V1 doesn't take it): an occasional hitch");
#endif
    return ESP_OK;
}

void defer(TaskHandle_t task)
{
    if (!L.ring || !task) {
        return;
    }
    for (TaskHandle_t &slot : L.from) {
        if (slot == task) {
            return;
        }
        if (!slot) {
            slot = task;
            return;
        }
    }
}
}  // namespace lampwork::esp32::logdefer
