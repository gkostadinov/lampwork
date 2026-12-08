// SPDX-License-Identifier: Apache-2.0
// The profile line, every Kconfig period on the game task (and so through the deferred log): the frame rate, the
// game's own sections (Game::profile), where the cores' time went, the panel's send and wait, the default HUD's draw,
// the mixer's worst block, the free memory's low-water marks and the chip's heat. The cores' share needs FreeRTOS's
// trace facility and run-time stats (CONFIG_FREERTOS_USE_TRACE_FACILITY, CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS);
// without them it is left out. The latest line is kept for profile_line().
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "internal.h"
#include "sdkconfig.h"

namespace lampwork::esp32 {
namespace {
const char *TAG = "lampwork";
constexpr size_t LINE = 768, GAME = 384, CPU = 128;

struct {
    char *line = nullptr;    // being made (PSRAM: the line, the game's part, the cores' part, the latest line)
    char *game = nullptr;
    char *cpu = nullptr;
    char *latest = nullptr;
    size_t latest_len = 0;
    SemaphoreHandle_t lock = nullptr;  // (the latest line)
    int64_t next = 0, last = 0;
} F;

#if configGENERATE_RUN_TIME_STATS && configUSE_TRACE_FACILITY
// Where the cores' time went since the last call: each core's idle share, then the three busiest tasks (per cent of
// one core). The board's heat follows it: a core that never idles keeps the chip warm whatever the game draws.
void cpu_line(char *out, size_t cap)
{
    constexpr int MAX = 64;
    struct Was {
        TaskHandle_t h;
        configRUN_TIME_COUNTER_TYPE t;
    };
    static TaskStatus_t *now_s = nullptr;
    static Was *was = nullptr;
    static int n_was = 0;
    static configRUN_TIME_COUNTER_TYPE total_was = 0;
    out[0] = 0;
    if (!now_s) {
        now_s = static_cast<TaskStatus_t *>(psram_alloc(sizeof(TaskStatus_t) * MAX));
        was = static_cast<Was *>(psram_alloc(sizeof(Was) * MAX));
        if (!now_s || !was) {
            return;
        }
    }
    configRUN_TIME_COUNTER_TYPE total = 0;
    const int n = int(uxTaskGetSystemState(now_s, MAX, &total));
    const float span = float(total - total_was);
    if (n_was > 0 && span > 0) {
        int idle[2] = {-1, -1};
        int top[3] = {-1, -1, -1};
        float top_k[3] = {0, 0, 0};
        for (int i = 0; i < n; ++i) {
            configRUN_TIME_COUNTER_TYPE before = now_s[i].ulRunTimeCounter;  // (a task new since: all of its time)
            for (int j = 0; j < n_was; ++j) {
                if (was[j].h == now_s[i].xHandle) {
                    before = was[j].t;
                    break;
                }
            }
            const float k = 100.f * float(now_s[i].ulRunTimeCounter - before) / span;
            const char *name = now_s[i].pcTaskName;
            if (strncmp(name, "IDLE", 4) == 0) {
                idle[name[4] == '1' ? 1 : 0] = int(lroundf(k));
                continue;
            }
            for (int t = 0; t < 3; ++t) {
                if (k > top_k[t]) {
                    for (int u = 2; u > t; --u) {
                        top[u] = top[u - 1], top_k[u] = top_k[u - 1];
                    }
                    top[t] = i, top_k[t] = k;
                    break;
                }
            }
        }
        int len = portNUM_PROCESSORS > 1 ? snprintf(out, cap, "cpu idle %d/%d%%", idle[0], idle[1]) : snprintf(out, cap, "cpu idle %d%%", idle[0]);
        for (int t = 0; t < 3 && top[t] >= 0 && len > 0 && size_t(len) < cap; ++t) {
            len += snprintf(out + len, cap - size_t(len), ", %s %.0f%%", now_s[top[t]].pcTaskName, double(top_k[t]));
        }
    }
    n_was = n, total_was = total;
    for (int i = 0; i < n; ++i) {
        was[i] = {now_s[i].xHandle, now_s[i].ulRunTimeCounter};
    }
}
#else
void cpu_line(char *out, size_t cap)
{
    snprintf(out, cap, "cpu (no run-time stats)");
}
#endif

unsigned kb(size_t bytes)
{
    return unsigned((bytes + 512) / 1024);
}
}  // namespace

namespace prof {
bool tick(Game &game, const Turn &turn)
{
    constexpr int64_t PERIOD_US = int64_t(CONFIG_LAMPWORK_ESP32_PROFILE_S) * 1000000;
    if (PERIOD_US <= 0) {
        return false;
    }
    if (!F.next) {  // (the first turn: the count starts)
        F.last = turn.now, F.next = turn.now + PERIOD_US;
        return false;
    }
    if (turn.now < F.next) {
        return false;
    }
    if (!F.line) {
        char *mem = static_cast<char *>(psram_alloc(2 * LINE + GAME + CPU));
        SemaphoreHandle_t lock = mem ? xSemaphoreCreateMutex() : nullptr;
        if (!lock) {
            heap_caps_free(mem);
            F.next = INT64_MAX;  // (no memory for it: no line)
            ESP_LOGW(TAG, "no memory for the profile line");
            return false;
        }
        F.line = mem, F.latest = mem + LINE, F.game = mem + 2 * LINE, F.cpu = mem + 2 * LINE + GAME;
        F.latest[0] = 0;
        F.lock = lock;  // (last: profile_line() reads the latest line once it is set)
    }
    const float secs = std::max(1e-3f, float(turn.now - F.last) * 1e-6f);
    F.last = turn.now, F.next = turn.now + PERIOD_US;
    present::Stats ps = {};
    present::take_stats(&ps);
    F.game[0] = 0;
    game.profile(F.game, int(GAME));
    cpu_line(F.cpu, CPU);
    const char *eased = turn.heat == 2 ? " hot" : turn.heat == 1 ? " warm" : "";
    char cap[16] = "no cap";
    if (turn.fps_cap > 0) {
        snprintf(cap, sizeof cap, "cap %d", turn.fps_cap);
    }
    int len = snprintf(F.line, LINE, "%.1f fps (%s%s), %.1f sent: send %.1f ms (worst %.1f), wait %.1f ms", double(float(turn.frames) / secs), cap,
                       eased, double(float(ps.frames) / secs), double(ps.send_avg_us) / 1000, double(ps.send_worst_us) / 1000,
                       double(ps.wait_avg_us) / 1000);
    if (ps.refresh_us && len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), ", refresh %.1f ms", double(ps.refresh_us) / 1000);
    }
    if (turn.hud_us && len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), "; hud %u us", unsigned(turn.hud_us));
    }
    if (audio::started() && len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), "; mix worst %u us", unsigned(audio::take_worst_us()));
    }
    if (len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), "; internal %u KB free (least %u)", kb(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
                        kb(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL)));
    }
    if (heap_caps_get_total_size(MALLOC_CAP_SPIRAM) > 0 && len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), ", PSRAM %u KB (least %u)", kb(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
                        kb(heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM)));
    }
    if (turn.chip_c > -100 && len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), "; chip %.0f C", double(turn.chip_c));
    }
    if (turn.battery_c > -100 && len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), ", battery %.0f C", double(turn.battery_c));
    }
    const uint32_t late = input::take_skipped();
    if (late && len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), "; touch late %u", unsigned(late));
    }
    if (len > 0 && size_t(len) < LINE) {
        len += snprintf(F.line + len, LINE - size_t(len), "; %s%s%s", F.cpu, F.game[0] ? "; " : "", F.game);
    }
    const size_t n = len > 0 ? std::min(size_t(len), LINE - 1) : 0;
    ESP_LOGI(TAG, "%s", F.line);
    xSemaphoreTake(F.lock, portMAX_DELAY);
    memcpy(F.latest, F.line, n);
    F.latest[n] = 0;
    F.latest_len = n;
    xSemaphoreGive(F.lock);
    return true;
}
}  // namespace prof

size_t profile_line(char *out, size_t capacity)
{
    if (!out || capacity == 0) {
        return 0;
    }
    out[0] = 0;
    if (!F.lock) {
        return 0;
    }
    xSemaphoreTake(F.lock, portMAX_DELAY);
    const size_t n = std::min(F.latest_len, capacity - 1);
    memcpy(out, F.latest, n);
    out[n] = 0;
    xSemaphoreGive(F.lock);
    return n;
}
}  // namespace lampwork::esp32
