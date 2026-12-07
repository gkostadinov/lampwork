// SPDX-License-Identifier: Apache-2.0
// The speaker worker: the engine's mixer (lampwork_audio.h) on a task of its own. The game task hands it the sounds
// as they happen (a byte each, queued) and what sounds on (the whole AudioState under a spinlock, lapsing 0.3 s after
// the game last said it); the worker opens the speaker when something is to be heard, mixes 128 samples at a time
// (2.7 ms at 48 kHz), writes them out (the board's DMA paces it) and closes the speaker after about 0.6 s of quiet.
//
// It runs above the panel's sender on the same core: a block's mix is short and the speaker's DMA holds tens of ms,
// but a sender making every chunk a blend (a card over the whole screen) is long enough to starve a lower task.
#include <math.h>

#include <algorithm>
#include <atomic>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "internal.h"
#include "lampwork_audio.h"
#include "sdkconfig.h"

namespace lampwork::esp32 {
namespace {
const char *TAG = "lw_audio";
constexpr int RATE = 48000, BLOCK = 128;
constexpr uint8_t WAKE = 0x60;  // a queued cue: something to be heard began (else an effect's index)
constexpr uint8_t CALL = 0x80;  // or an animal's call: this, the call << 3, its level 1..7
static_assert(CALL_COUNT <= 16, "a call in four bits");
static_assert(SND_COUNT < WAKE, "an effect's index under the cues");
constexpr int64_t LAPSE_US = 300000;
constexpr int QUIET_BLOCKS = RATE * 6 / 10 / BLOCK;  // (about 0.6 s)
constexpr int STACK = 4096;

// The game's events are the mixer's effects, bit for bit (EV_SAVE's bit is SND_START's, never played for it).
static_assert(EV_PICKUP == 1u << SND_PICKUP && EV_OVER == 1u << SND_OVER && EV_SPLASH == 1u << SND_SPLASH, "events are sounds");
static_assert(EV_CLUNK == 1u << SND_CLUNK && EV_THUNDER == 1u << SND_THUNDER && EV_BEHIND == 1u << SND_BEHIND, "events are sounds");
// The effects by weight, the mixer's own order (its RANK, kept in its source): two a step at most, the weightiest
// first. This and play()'s pairing rules are the runtime's documented sound policy (README, "Sound").
constexpr Sound ORDER[] = {
    SND_OVER, SND_WRECK, SND_HIT, SND_FANFARE, SND_THUD, SND_SHIMMER, SND_CRANK, SND_SPLASH, SND_CLUNK, SND_THUNDER,
    SND_DISCOVER, SND_LEVEL, SND_WARN, SND_RADIO, SND_RUMBLE, SND_STAR, SND_POWER, SND_AHEAD, SND_BEHIND, SND_PICKUP,
};

struct {
    bool (*open)(void *ctx) = nullptr;
    bool (*write)(void *ctx, const int16_t *pcm, int frames) = nullptr;
    void (*close)(void *ctx) = nullptr;
    void *ctx = nullptr;
    int channels = 2;
    QueueHandle_t queue = nullptr;
    TaskHandle_t task = nullptr;
    std::atomic<int> amp{0};  // the effects' peak, from the volume (0: silent)
    std::atomic<bool> live{false}, asked{false};
    std::atomic<uint32_t> worst_us{0};
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    AudioState state;  // what the game said last, and when (under lock)
    int64_t state_at = 0;
    // the worker's own
    Mixer mixer;
    int16_t mono[BLOCK];
    int16_t pcm[BLOCK * 2];
} A;

// The level for a volume, in even steps of loudness: 1.5 dB a tenth from 30 to full, 4.8 dB a tenth below it, to a
// quiet tenth; 0 silent.
int amp_of(int volume)
{
    volume = std::clamp(volume, 0, 100);
    if (volume == 0) {
        return 0;
    }
    const float at30 = 18000.f * powf(10.f, -0.75f * 0.7f);  // (about 5370)
    return volume >= 30 ? int(18000.f * powf(10.f, -0.75f * (1 - float(volume) / 100)))
           : int(at30 * powf(1800.f / at30, float(30 - volume) / 20));
}

void cue(uint8_t c)
{
    if (c == WAKE) {
        A.asked = false;
    } else if (c & CALL) {
        A.mixer.call(Call((c >> 3) & 15), (c & 7) * 36);
    } else if (c < SND_COUNT) {
        A.mixer.play(Sound(c));
    }
}

void send(uint8_t c)
{
    xQueueSend(A.queue, &c, 0);  // (full: dropped, a sound among many)
}

void wake()
{
    if (!A.live && !A.asked.exchange(true)) {
        const uint8_t c = WAKE;
        if (xQueueSend(A.queue, &c, 0) != pdTRUE) {
            A.asked = false;
        }
    }
}

// What sounds on now: what the game said last, unless it said nothing for a while.
AudioState now_state()
{
    const int64_t now = esp_timer_get_time();
    AudioState s;
    taskENTER_CRITICAL(&A.lock);
    if (now - A.state_at < LAPSE_US) {
        s = A.state;
    }
    taskEXIT_CRITICAL(&A.lock);
    return s;
}

void worker(void *)
{
    for (;;) {
        uint8_t c;
        if (xQueueReceive(A.queue, &c, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        int amp = A.amp;
        if (c == WAKE) {
            A.asked = false;
        }
        if (amp == 0) {
            continue;  // (silent: nothing opened, the sound dropped)
        }
        if (A.open && !A.open(A.ctx)) {
            ESP_LOGW(TAG, "the speaker didn't open");
            continue;
        }
        A.mixer.set_level(amp);
        cue(c);
        A.live = true;
        bool ok = true;
        int idle = 0;
        while (ok) {
            while (xQueueReceive(A.queue, &c, 0) == pdTRUE) {
                cue(c);
            }
            const int now_amp = A.amp;
            if (now_amp == 0) {
                break;  // (turned all the way down: closed at once)
            }
            if (now_amp != amp) {
                amp = now_amp;
                A.mixer.set_level(amp);
            }
            A.mixer.set(now_state());
            idle = A.mixer.busy() ? 0 : idle + 1;
            if (idle > QUIET_BLOCKS) {
                break;
            }
            const int64_t t0 = esp_timer_get_time();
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

float unit(float v)
{
    return std::clamp(v, 0.f, 1.f);
}
}  // namespace

esp_err_t start_audio(const Board &board, int volume)
{
    if (A.queue) {
        return ESP_OK;  // (started already)
    }
    if (!board.audio_write) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    A.open = board.audio_open, A.write = board.audio_write, A.close = board.audio_close, A.ctx = board.ctx;
    A.channels = board.audio_channels == 1 ? 1 : 2;
    A.amp = amp_of(volume);
    A.mixer.init(A.amp);
    QueueHandle_t queue = xQueueCreate(8, 1);
    if (!queue) {
        return ESP_ERR_NO_MEM;
    }
    A.queue = queue;  // (before the worker: it waits on it)
    if (spawn(worker, "lw_audio", STACK, nullptr, CONFIG_LAMPWORK_ESP32_AUDIO_PRIORITY, CONFIG_LAMPWORK_ESP32_AUDIO_CORE, false, &A.task) !=
            pdPASS) {
        A.queue = nullptr;
        vQueueDelete(queue);
        ESP_LOGE(TAG, "no memory for the speaker's worker");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "speaker ready: %d channel%s at %d Hz, volume %d", A.channels, A.channels == 1 ? "" : "s", RATE, std::clamp(volume, 0, 100));
    return ESP_OK;
}

void set_volume(int volume)
{
    A.amp = amp_of(volume);  // (the worker takes it up with its next block)
}

namespace audio {
bool started()
{
    return A.queue != nullptr;
}

TaskHandle_t task()
{
    return A.task;
}

void play(uint32_t ev, const Hud &hud)
{
    if (!A.queue || A.amp == 0 || !ev) {
        return;
    }
    // The engine raises some events with a plainer one, for apps that know only that (lampwork.h): the specific one
    // is heard, not both.
    uint32_t heard = ev;
    if (ev & (EV_SHIMMER | EV_FANFARE | EV_DISCOVER)) {
        heard &= ~(EV_LEVEL | EV_PICKUP);  // (the stinger in place of the plain jingle)
    }
    if (ev & EV_RUMBLE) {
        heard &= ~uint32_t(EV_THUNDER);  // (thunder far off: its rumble, no crack)
    }
    if (ev & (EV_STAR | EV_RADIO)) {
        heard &= ~uint32_t(EV_POWER);  // (their own, not the action's)
    }
    if (ev & EV_WRECK) {
        heard &= ~uint32_t(EV_HIT);  // (the blow that wrecks it: its clank)
    }
    if (ev & (EV_AHEAD | EV_BEHIND)) {
        heard &= ~uint32_t(EV_PICKUP);  // (a flag against the ghost)
    }
    int played = 0;
    for (const Sound s : ORDER) {
        if (played < 2 && (heard & (1u << s))) {
            send(uint8_t(s));
            ++played;
        }
    }
    const int call = hud.call;
    const bool game_call = call <= CALL_PATTER || (call >= CALL_ELK && call < CALL_COUNT);  // (not the bed's own)
    const uint32_t level = uint32_t(unit(hud.call_level) * 7 + 0.5f);
    if ((ev & EV_CALL) && game_call && level > 0) {
        send(uint8_t(CALL | (uint32_t(call & 15) << 3) | level));
    }
}

void set_state(const Hud &hud)
{
    if (!A.queue || A.amp == 0) {
        return;
    }
    AudioState s;
    if (hud.engine >= 0) {
        s.engine = true;
        s.revs = unit(hud.engine), s.load = unit(hud.engine_load), s.whine = unit(hud.engine_whine), s.slip = unit(hud.engine_slip);
        s.miss = unit(hud.engine_miss);
        s.engine_kind = uint8_t(std::min(hud.engine_kind & 7, 5));  // (its voice; the upgrade's tier in bits 3-4)
        s.engine_tier = uint8_t((hud.engine_kind >> 3) & 3);
    }
    if (hud.ambient_wind + hud.ambient_rain + hud.ambient_birds + hud.ambient_crickets + hud.ambient_falls > 0) {
        s.bed = true;
        s.wind = unit(hud.ambient_wind), s.rain = unit(hud.ambient_rain), s.birds = unit(hud.ambient_birds);
        s.crickets = unit(hud.ambient_crickets), s.falls = unit(hud.ambient_falls);
        s.land = uint8_t(std::min<int>(hud.ambient_land, 2));
    }
    s.crunch = unit(hud.crunch), s.ground = hud.ground, s.wade = unit(hud.wade), s.reel = unit(hud.reel), s.strain = unit(hud.strain);
    s.hiss = unit(hud.hiss), s.pump = unit(hud.pump);
    s.music = hud.music, s.key = hud.key, s.pulse = unit(hud.pulse);
    const bool audible = s.engine || s.bed || s.music || s.crunch > 0 || s.wade > 0 || s.reel > 0 || s.strain > 0 || s.hiss > 0 ||
                         s.pump > 0 || s.pulse > 0;
    const int64_t now = esp_timer_get_time();
    taskENTER_CRITICAL(&A.lock);
    A.state = s;
    A.state_at = now;
    taskEXIT_CRITICAL(&A.lock);
    if (audible) {
        wake();
    }
}

uint32_t take_worst_us()
{
    return A.worst_us.exchange(0, std::memory_order_relaxed);
}
}  // namespace audio
}  // namespace lampwork::esp32
