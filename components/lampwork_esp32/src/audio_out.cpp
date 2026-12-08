// SPDX-License-Identifier: Apache-2.0
// The speaker worker: the engine's mixer (lampwork_audio.h) on a task of its own, fed by the default sound policy
// every Lampwork host shares (lampwork_sound.h's SoundPolicy). The game task hands the policy each step's events and
// the game's HUD (update(): the effects and calls cued, what sounds on handed over, nothing waited for); when that
// says something is to be heard and the worker sleeps, it wakes it. The worker opens the speaker, and before each
// block of 128 samples (2.7 ms at 48 kHz) lets the policy play its cues and set the mixer (apply()), mixes, writes
// the block out (the board's DMA paces it) and closes the speaker after about 0.6 s of quiet.
//
// It runs above the panel's sender on the same core: a block's mix is short and the speaker's DMA holds tens of ms,
// but a sender making every chunk a blend (a card over the whole screen) is long enough to starve a lower task.
#include <algorithm>
#include <atomic>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "internal.h"
#include "lampwork_audio.h"
#include "lampwork_sound.h"
#include "sdkconfig.h"

namespace lampwork::esp32 {
namespace {
const char *TAG = "lw_audio";
constexpr int RATE = 48000, BLOCK = 128;
constexpr int QUIET_BLOCKS = RATE * 6 / 10 / BLOCK;  // (about 0.6 s)
constexpr int STACK = 4096;
constexpr int RETRY_MS = 1000;  // a speaker that didn't open: tried again this long after, at the soonest

struct {
    bool (*open)(void *ctx) = nullptr;
    bool (*write)(void *ctx, const int16_t *pcm, int frames) = nullptr;
    void (*close)(void *ctx) = nullptr;
    void *ctx = nullptr;
    int channels = 2;
    TaskHandle_t task = nullptr;
    std::atomic<int> volume{30};                  // 0..100 (0: silent)
    std::atomic<uint8_t> mode{SOUND_PLAY};
    // The worker opening the speaker, mixing, or waiting to try again (the game task wakes it when not).
    std::atomic<bool> live{false};
    std::atomic<uint32_t> worst_us{0};
    SoundPolicy sound;                            // (its game side the game task's, its audio side the worker's)
    int volume_set = -1;                          // (the game task's: the volume its level was last made from)
    // the worker's own
    Mixer mixer;
    int16_t mono[BLOCK];
    int16_t pcm[BLOCK * 2];
} A;

void worker(void *)
{
    bool failing = false;  // (the last open failed: said once, until one succeeds)
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);  // (the game task: something to be heard)
        if (A.volume.load(std::memory_order_relaxed) == 0) {
            continue;  // (silent: nothing opened; the policy cues nothing at level 0)
        }
        A.live = true;  // (first: the game task wakes it no more while it opens)
        if (A.open && !A.open(A.ctx)) {
            if (!failing) {
                ESP_LOGW(TAG, "the speaker didn't open: tried again each second while there is something to hear");
                failing = true;
            }
            // Still live for a second, so the game task doesn't wake it every frame; then tried at its next wake.
            vTaskDelay(pdMS_TO_TICKS(RETRY_MS));
            A.live = false;
            continue;
        }
        if (failing) {
            ESP_LOGI(TAG, "the speaker opened");
            failing = false;
        }
        bool ok = true;
        int idle = 0;
        while (ok) {
            if (A.volume.load(std::memory_order_relaxed) == 0) {
                break;  // (turned all the way down: closed at once)
            }
            const int64_t t0 = esp_timer_get_time();
            A.sound.apply(A.mixer, BLOCK);  // (the cues played, the newest state and level set)
            idle = A.mixer.busy() ? 0 : idle + 1;
            if (idle > QUIET_BLOCKS) {
                break;
            }
            A.mixer.mix(A.mono, BLOCK);
            const int16_t *out = A.mono;
            if (A.channels == 2) {
                for (int i = 0; i < BLOCK; ++i) {
                    A.pcm[2 * i] = A.pcm[2 * i + 1] = A.mono[i];
                }
                out = A.pcm;
            }
            const uint32_t took = uint32_t(esp_timer_get_time() - t0);
            uint32_t was = A.worst_us.load(std::memory_order_relaxed);
            while (took > was && !A.worst_us.compare_exchange_weak(was, took, std::memory_order_relaxed)) {
            }
            ok = A.write(A.ctx, out, BLOCK);  // (paced by the speaker's DMA)
        }
        A.live = false;
        if (A.close) {
            A.close(A.ctx);
        }
        if (!ok) {
            ESP_LOGW(TAG, "the speaker stopped taking samples: closed");
        }
    }
}
}  // namespace

esp_err_t start_audio(const Board &board, int volume)
{
    if (A.task) {
        return ESP_OK;  // (started already)
    }
    if (!board.audio_write) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    A.open = board.audio_open, A.write = board.audio_write, A.close = board.audio_close, A.ctx = board.ctx;
    A.channels = board.audio_channels == 1 ? 1 : 2;
    volume = std::clamp(volume, 0, 100);
    A.volume = volume;
    A.mixer.init(sound_level(volume));  // (from then on the policy hands it the level: set_volume()'s)
    TaskHandle_t task = nullptr;
    if (spawn(worker, "lw_audio", STACK, nullptr, CONFIG_LAMPWORK_ESP32_AUDIO_PRIORITY, CONFIG_LAMPWORK_ESP32_AUDIO_CORE, false, &task) !=
            pdPASS) {
        ESP_LOGE(TAG, "no memory for the speaker's worker");
        return ESP_ERR_NO_MEM;
    }
    A.task = task;
    ESP_LOGI(TAG, "speaker ready: %d channel%s at %d Hz, volume %d", A.channels, A.channels == 1 ? "" : "s", RATE, volume);
    return ESP_OK;
}

void set_volume(int volume)
{
    A.volume = std::clamp(volume, 0, 100);  // (the game task hands its level to the policy at its next frame)
}

SoundPolicy &sound()
{
    return A.sound;
}

void set_sound_mode(SoundMode mode)
{
    A.mode = uint8_t(mode);
}

namespace audio {
bool started()
{
    return A.task != nullptr;
}

TaskHandle_t task()
{
    return A.task;
}

void update(uint32_t events, const Hud &hud, const Menu *menu, float dt)
{
    if (!A.task) {
        return;  // (no speaker)
    }
    const int volume = A.volume.load(std::memory_order_relaxed);
    if (volume != A.volume_set) {
        A.volume_set = volume;
        A.sound.settings.level = sound_level(volume);
    }
    const bool heard = A.sound.update(events, hud, menu, dt, SoundMode(A.mode.load(std::memory_order_relaxed)));
    if (heard && volume > 0 && !A.live.load()) {
        xTaskNotifyGive(A.task);  // (it opens the speaker; a wake while it closes opens it again)
    }
}

uint32_t take_worst_us()
{
    return A.worst_us.exchange(0, std::memory_order_relaxed);
}
}  // namespace audio
}  // namespace lampwork::esp32
