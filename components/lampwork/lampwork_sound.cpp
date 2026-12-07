// SPDX-License-Identifier: Apache-2.0
// See lampwork_sound.h.
#include "lampwork_sound.h"

#include <math.h>
#include <string.h>

namespace lampwork {

namespace {
// The game's events are the mixer's effects, bit for bit. Two bits aren't effects: EV_SAVE's is SND_START's (a host
// plays that one itself) and EV_CALL comes after the effects.
static_assert(EV_PICKUP == 1u << SND_PICKUP && EV_HIT == 1u << SND_HIT && EV_LEVEL == 1u << SND_LEVEL && EV_OVER == 1u << SND_OVER,
              "events are sounds");
static_assert(EV_POWER == 1u << SND_POWER && EV_WARN == 1u << SND_WARN && EV_SAVE == 1u << SND_START && EV_SPLASH == 1u << SND_SPLASH,
              "events are sounds");
static_assert(EV_CLUNK == 1u << SND_CLUNK && EV_THUD == 1u << SND_THUD && EV_DISCOVER == 1u << SND_DISCOVER, "events are sounds");
static_assert(EV_FANFARE == 1u << SND_FANFARE && EV_SHIMMER == 1u << SND_SHIMMER && EV_THUNDER == 1u << SND_THUNDER, "events are sounds");
static_assert(EV_RUMBLE == 1u << SND_RUMBLE && EV_STAR == 1u << SND_STAR && EV_RADIO == 1u << SND_RADIO && EV_WRECK == 1u << SND_WRECK,
              "events are sounds");
static_assert(EV_CRANK == 1u << SND_CRANK && EV_AHEAD == 1u << SND_AHEAD && EV_BEHIND == 1u << SND_BEHIND, "events are sounds");
static_assert(EV_CALL == 1u << SND_COUNT, "an animal's call after the effects");
static_assert(SND_COUNT < 32 && CALL_COUNT < 256, "an effect a bit, a call a byte");
static_assert((SOUND_CUES & (SOUND_CUES - 1)) == 0, "the ring's size a power of two (its ends wrap)");

// The effects by weight, the weightiest first: the mixer's own order (lampwork_audio.cpp's RANK), so the two a step
// are the two it would keep. SND_START has no event.
constexpr Sound ORDER[] = {
    SND_OVER, SND_WRECK, SND_HIT, SND_FANFARE, SND_THUD, SND_SHIMMER, SND_CRANK, SND_SPLASH, SND_CLUNK, SND_THUNDER,
    SND_DISCOVER, SND_LEVEL, SND_WARN, SND_RADIO, SND_RUMBLE, SND_STAR, SND_POWER, SND_AHEAD, SND_BEHIND, SND_PICKUP,
};
constexpr bool every_effect_once()
{
    uint32_t seen = 0;
    for (const Sound s : ORDER) {
        if (s == SND_START || (seen & (1u << s))) {
            return false;
        }
        seen |= 1u << s;
    }
    return seen == (((1u << SND_COUNT) - 1) & ~(1u << SND_START));
}
static_assert(every_effect_once(), "each effect with an event once in ORDER");

constexpr int RATE = 48000;
constexpr int32_t LAPSE = RATE * 3 / 10;  // samples without a new state before it lapses to silence
constexpr int32_t STALE_MS = 500;         // a cue older than this (game time) is dropped
constexpr int CALL_FLOOR = 18;            // a call fainter than this (of 256, ~0.07) is too far off to hear

// Not a NaN or an infinity, judged by its bits: the component builds with -ffast-math, under which a comparison may
// let a NaN through (the ESP32's fmin and fmax make one 1), and the mixer turns levels into integers. The bits pass
// through an empty asm, which clang can't see into: under -ffast-math it would take the test for true.
bool number(float v)
{
    uint32_t b;
    memcpy(&b, &v, sizeof b);
#if defined(__GNUC__)
    __asm__("" : "+r"(b));
#endif
    return (b & 0x7F800000u) != 0x7F800000u;
}

// 0..1; a NaN or an infinity as 0, on every build.
float unit(float v)
{
    return number(v) ? (v > 0 ? (v < 1 ? v : 1) : 0) : 0;
}

// Calls a game may send: not the bed's own (the hawk, the creak), which the mixer makes itself.
bool game_call(int c)
{
    return (c >= 0 && c <= CALL_PATTER) || (c >= CALL_ELK && c < CALL_COUNT);
}

bool audible(const AudioState &s)
{
    return s.engine || s.bed || s.music || s.crunch > 0 || s.wade > 0 || s.reel > 0 || s.strain > 0 || s.hiss > 0 || s.pump > 0 ||
           s.pulse > 0;
}
}  // namespace

int sound_effects(uint32_t events, Sound out[SOUND_EFFECTS_MAX])
{
    uint32_t heard = events;
    if (events & (EV_SHIMMER | EV_FANFARE | EV_DISCOVER)) {
        heard &= ~uint32_t(EV_LEVEL | EV_PICKUP);  // (the stinger in place of the plain jingle)
    }
    if (events & EV_RUMBLE) {
        heard &= ~uint32_t(EV_THUNDER);  // (thunder far off: its rumble, no crack)
    }
    if (events & (EV_STAR | EV_RADIO)) {
        heard &= ~uint32_t(EV_POWER);  // (their own, not the action's)
    }
    if (events & EV_WRECK) {
        heard &= ~uint32_t(EV_HIT);  // (the blow that wrecks it: its clank)
    }
    if (events & (EV_AHEAD | EV_BEHIND)) {
        heard &= ~uint32_t(EV_PICKUP);  // (a flag against the ghost: its chime)
    }
    int n = 0;
    for (const Sound s : ORDER) {
        if (n < SOUND_EFFECTS_MAX && (heard & (1u << s))) {
            out[n++] = s;
        }
    }
    return n;
}

int sound_level(int volume)
{
    volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
    if (volume == 0) {
        return 0;
    }
    const float at30 = 18000.f * powf(10.f, -0.75f * 0.7f);  // (about 5374)
    // (rounded: -ffast-math's powf may come out a hair under a whole number)
    return volume >= 30 ? int(18000.f * powf(10.f, -0.75f * (1 - float(volume) / 100)) + 0.5f)
           : int(at30 * powf(1800.f / at30, float(30 - volume) / 20) + 0.5f);
}

bool SoundPolicy::push(const Cue &c)
{
    const uint32_t head = head_.load(std::memory_order_relaxed);
    if (head - tail_.load(std::memory_order_acquire) >= uint32_t(SOUND_CUES)) {
        return false;  // (full: the audio thread has fallen behind or sleeps; a sound among many)
    }
    cue_[head % SOUND_CUES] = c;
    head_.store(head + 1, std::memory_order_release);
    return true;
}

bool SoundPolicy::play(Sound s)
{
    if (!settings.sound || settings.level <= 0 || s >= SND_COUNT) {
        return false;
    }
    Cue c;
    c.at = clock_ms_, c.id = uint8_t(s);
    return push(c);
}

bool SoundPolicy::call(Call c, float level)
{
    const int l = int(unit(level) * 256 + 0.5f);
    if (!settings.sound || settings.level <= 0 || !game_call(c) || l < CALL_FLOOR) {
        return false;
    }
    Cue q;
    q.at = clock_ms_, q.id = uint8_t(c), q.level = uint16_t(l), q.call = true;
    return push(q);
}

bool SoundPolicy::update(uint32_t events, const Hud &hud, const Menu *menu, float dt, SoundMode mode)
{
    dt = unit(dt);  // (seconds: a stall's long frame eases no further than a second's)
    clock_part_ += dt * 1000;
    const uint32_t ms = uint32_t(clock_part_);
    clock_ms_ += ms, clock_part_ -= float(ms);

    const bool on = settings.sound && settings.level > 0 && mode != SOUND_OFF;
    bool cued = false;
    if (on && mode == SOUND_PLAY) {
        Sound fx[SOUND_EFFECTS_MAX];
        const int n = sound_effects(events, fx);
        for (int i = 0; i < n; ++i) {
            cued = play(fx[i]) || cued;
        }
        if (events & EV_CALL) {  // an animal heard (on a voice of its own, under the effects)
            cued = call(Call(hud.call), hud.call_level) || cued;
        }
    }

    AudioState s;
    if (on) {
        const bool title = mode == SOUND_TITLE;
        const bool aside = mode == SOUND_PAUSED || (menu && menu->open) || hud.map;  // (the game set aside: it goes on, softer)
        if (!title && number(hud.engine) && hud.engine >= 0) {  // (aside, the engine settles to an idle: never cut, never jumped)
            const float k = fminf(1, dt * (aside ? 4 : 25));
            revs_ += ((aside ? fminf(unit(hud.engine), 0.12f) : unit(hud.engine)) - revs_) * k;
            load_ += ((aside ? 0 : unit(hud.engine_load)) - load_) * k;
            whine_ += ((aside ? 0 : unit(hud.engine_whine)) - whine_) * k;
            slip_ += ((aside ? 0 : unit(hud.engine_slip)) - slip_) * k;
            s.engine = true;
            s.revs = revs_, s.load = load_, s.whine = whine_, s.slip = slip_, s.miss = unit(hud.engine_miss);
            const int kind = hud.engine_kind & 7;
            s.engine_kind = uint8_t(kind < 5 ? kind : 5);         // (its voice: the low three bits)
            s.engine_tier = uint8_t((hud.engine_kind >> 3) & 3);  // (its upgrades: the next two)
        }
        const float wind = unit(hud.ambient_wind), rain = unit(hud.ambient_rain), birds = unit(hud.ambient_birds);
        const float crickets = unit(hud.ambient_crickets), falls = unit(hud.ambient_falls);
        if (wind + rain + birds + crickets + falls > 0) {  // (the land goes on under a card, softer; softer still under the title)
            const float k = title ? 0.4f : aside ? 0.6f : 1, kl = title ? 0.5f : k;
            s.bed = true;
            s.wind = wind * k, s.rain = rain * k, s.falls = falls * k, s.birds = birds * kl, s.crickets = crickets * kl;
            s.land = uint8_t(hud.ambient_land <= 2 ? hud.ambient_land : 0);
        }
        if (!title && !aside) {  // round the vehicle: only while it is driven
            s.hiss = unit(hud.hiss), s.pump = unit(hud.pump);
            s.crunch = unit(hud.crunch), s.wade = unit(hud.wade), s.reel = unit(hud.reel), s.strain = unit(hud.strain);
        }
        s.ground = uint8_t(hud.ground <= 7 ? hud.ground : 0);
        const uint8_t mood = uint8_t(hud.music <= 6 ? hud.music : 0);
        s.music = title ? uint8_t(mood ? 6 : 0) : mood;  // (the title's tunes go round the keys: key unused)
        s.key = title ? 0 : uint8_t(hud.key & 3);
        s.pulse = title || mode == SOUND_PAUSED ? 0 : unit(hud.pulse);  // (paused: the run's beat rests)
        if (!settings.music) {
            s.music = 0, s.pulse = 0;
        }
    }
    state_ = s;

    // handed over: written into the game's own slot, then swapped into the middle for the audio thread to take
    Slot &w = slot_[back_];
    w.state = s;
    w.level = settings.level < 0 ? 0 : settings.level > 20000 ? 20000 : settings.level;
    w.at = clock_ms_;
    back_ = middle_.exchange(back_ | FRESH, std::memory_order_acq_rel) & 3;
    // (cues still waiting count too: the host's own, cued since the audio thread last ran, need it awake)
    const bool waiting = head_.load(std::memory_order_relaxed) != tail_.load(std::memory_order_acquire);
    return on && (cued || waiting || audible(s));
}

void SoundPolicy::apply(Mixer &mixer, int samples)
{
    if (middle_.load(std::memory_order_relaxed) & FRESH) {  // a new state: taken, the one read last given back
        front_ = middle_.exchange(front_, std::memory_order_acq_rel) & 3;
        quiet_ = 0;
    }
    const Slot &f = slot_[front_];
    if (f.level >= 0 && f.level != level_) {
        level_ = f.level;
        mixer.set_level(level_);
    }
    applied_ = quiet_ > LAPSE ? AudioState{} : f.state;  // (the game's thread silent too long: nothing drones on)
    mixer.set(applied_);  // (before the cues: a tuned effect plays in the key the game says now)
    if (samples > 0) {
        quiet_ = samples > LAPSE - quiet_ ? LAPSE + 1 : quiet_ + samples;  // (held just past the lapse: no overflow)
    }
    uint32_t tail = tail_.load(std::memory_order_relaxed);
    const uint32_t head = head_.load(std::memory_order_acquire);
    for (; tail != head; ++tail) {
        const Cue &c = cue_[tail % SOUND_CUES];
        if (int32_t(f.at - c.at) > STALE_MS) {
            continue;  // (cued long before the newest state: the audio thread slept meanwhile)
        }
        if (c.call) {
            mixer.call(Call(c.id), c.level);
        } else {
            mixer.play(Sound(c.id));
        }
    }
    tail_.store(tail, std::memory_order_release);
}

}  // namespace lampwork
