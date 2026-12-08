// SPDX-License-Identifier: Apache-2.0
// A game's sound, made sample by sample (48 kHz mono, 16-bit): its effects
// (short tunes of gliding notes and noise, two at once), a running engine
// (revs, load, a winch's whine, the tyres' slip), what is under the tyres (a
// crunch by surface, a slosh in water), a winch's ratchet and creak, the
// world's bed (wind, rain's drops, birds, crickets, a falls roaring near; the
// desert's insects and a hawk far off, the snow's sifting and creaks), animals heard about (on a
// voice of their own) and a sparse music of plucked notes, all summed and
// softly limited. Integer maths in the sample loop.
//
// Plain C++17 (no RTOS calls): the host's audio thread owns a Mixer, gives it
// the state a few times a second or more (set), cues effects (play) and calls
// mix() for each block it sends to the sound output. Not thread-safe by
// itself: the host passes the game's state across (atomics) to the thread
// that mixes.
#pragma once

#include <stdint.h>

namespace lampwork {

enum Sound : uint8_t {
    // (lampwork::EV_* order, EV_X == 1 << SND_X, but for index 6: EV_SAVE is not a sound, and SND_START is the host's
    // own, played as a run starts: lampwork_sound.h)
    SND_PICKUP,  // something picked up: two bright notes, rising
    SND_HIT,     // damage: a burst of noise, then a low tone falling (a knock)
    SND_LEVEL,   // a level or a lap done: four notes rising (in the music's key)
    SND_OVER,    // the run over: four notes falling, the last sagging
    SND_POWER,   // the game's action, a refill: one long sweep up
    SND_WARN,    // running low: two short beeps
    SND_START,   // a run starting (the host's own): three notes rising (in the music's key)
    SND_SPLASH,  // into water: a burst of noise dying away in three steps
    SND_CLUNK,  // metal on metal: a hook on, a winch let go, a stake driven
    SND_THUD,   // a hard landing
    SND_DISCOVER,  // a place found: three soft rising notes
    SND_FANFARE,   // a big step (a course run, a place opened up): a bright arpeggio
    SND_SHIMMER,   // a treasure found: a quick sparkle
    SND_THUNDER,   // a storm's thunder near by: a crack, then a long low roll dying away
    SND_RUMBLE,    // thunder far off: a low rumble swelling and dying away
    SND_STAR,      // a falling star: a whistle falling away, a far thump
    SND_RADIO,     // a radio call: a squelch, a two-tone beep
    SND_WRECK,     // the vehicle wrecked: a clank of metal, a part falling, the engine's last thump
    SND_CRANK,     // the starter turning the engine over (a running engine held till it ends, then its catch)
    SND_AHEAD,     // a run's flag ahead of the ghost: a chime rising
    SND_BEHIND,    // behind it: a chime falling
    SND_COUNT
};

// The land's calls (Mixer::call()), on a voice of their own under the effects: an animal heard, near or far off; one
// bolting. A game sends the first seven and the rarer animals' (CALL_ELK on); the bed makes the hawk and the creak.
enum Call : uint8_t {
    CALL_DEER,    // a red deer's bark: short and hoarse
    CALL_FOX,     // a fox's yelps: three, high and rough
    CALL_BOAR,    // a wild boar's grunts
    CALL_COYOTE,  // a coyote's yips, then a short howl
    CALL_GOAT,    // a goat's bleat, wavering
    CALL_HOOVES,  // one bolting: a snort, then hooves galloping off
    CALL_PATTER,  // a small one bolting: quick light feet
    CALL_HAWK,    // the desert's by day: a hawk far off, a thin scream falling
    CALL_CREAK,   // the snow's: a tree creaking in the cold wind
    CALL_ELK,     // an elk's bugle: a low grunt rising to a long whistle, then grunts
    CALL_LYNX,    // a lynx's yowl, rising and wavering, by night
    CALL_SHELL,   // a tortoise clambering: its shell knocking on stone
    CALL_HISS,    // a tortoise drawing into its shell: a hiss
    CALL_COUNT
};

// What sounds now, 0..1 unless said.
struct AudioState {
    bool engine = false;
    float revs = 0, load = 0, whine = 0, slip = 0;  // (revs under the idle's 0.14: dying, slower and quieter)
    float miss = 0;           // its firings missed (the fuel all but gone; a cough as it stalls)
    // its voice (Hud::engine_kind's bits 0-2): 0 a straight six, 1 a four, 2 a V8, 3 a turbo four, 4 a diesel six, 5 a V6
    uint8_t engine_kind = 0;
    // its upgrades (Hud::engine_kind's bits 3-4): 1 ported (it breathes louder), 2 bigger (deeper, stronger), 3 a turbo
    // (its whistle)
    uint8_t engine_tier = 0;
    bool bed = false;
    float wind = 0, rain = 0, birds = 0, crickets = 0;  // (birds: the day's small life, by the land)
    // whose bed (lampwork.h's BED_*): 0 the woods (birds singing by day), 1 the desert (its dry insects by day, a hawk
    // far off now and then), 2 the snow (a cold wind: snow sifting in its gusts, a whistle, a tree creaking now and then)
    uint8_t land = 0;
    float falls = 0;     // a falls roaring (by how near it is)
    float crunch = 0;    // the tyres rolling (by speed)
    uint8_t ground = 0;  // on what (lampwork.h's GROUND_*): 0 nothing, 1 rock, 2 dirt, 3 mud, 4 sand, 5 snow, 6 ice, 7 grass
    float wade = 0;      // water at the wheels while moving
    float reel = 0;      // a winch reeling in (its pace)
    float strain = 0;    // the cable's tension (of the winch's pull)
    float hiss = 0;      // air let out of the tyres
    float pump = 0;      // the compressor pumping them up
    uint8_t music = 0;   // the mood (lampwork.h's MUSIC_*): 0 none, 1 the open land, 2 at a camp, 3 night, 4 a moment (a summit's view, a goal reached), 5 a swell,
    // 6 the title (the regions' tunes back to back, round their keys: key is not used)
    uint8_t key = 0;     // whose tunes: 0..3 (a region's scale)
    float pulse = 0;     // a run under way: a soft bass pulse in the key, its pace (0 none; else 0.01 slow .. 1 fast)
};

class Mixer {
public:
    // Samples a second: mix() makes 16-bit mono at this rate, so the host's sound output runs at it.
    static constexpr int RATE = 48000;
    // Each effect's weight (by Sound) when two meet: what tells the player most about the run comes first (the run
    // over, damage, a big step, a hard landing), then what the vehicle does (a splash, the hook), then the world
    // (thunder), then news and chimes. A weightier one cuts a lighter one short; a lighter one never takes a weightier
    // one's turn (play()).
    static constexpr uint8_t RANK[] = {
        2,   // pickup
        13,  // hit
        7,   // level
        15,  // over
        3,   // power
        6,   // warn
        4,   // start
        9,   // splash
        9,   // clunk
        11,  // thud
        7,   // discover
        12,  // fanfare
        10,  // shimmer
        8,   // thunder
        5,   // rumble
        5,   // star
        6,   // radio
        14,  // wreck
        10,  // crank
        3,   // ahead
        3,   // behind
    };

    // amp: the effects' peak (0 silent .. 20000); the rest sits under it.
    void init(int amp);
    // The level (as init()'s amp, 0..20000) changed while it plays: the next block on is at it.
    void set_level(int amp)
    {
        amp_ = amp < 0 ? 0 : amp > 20000 ? 20000 : amp;
    }
    // An effect: two at once, a third waits its turn (a lighter one never in place of a weightier one waiting, and
    // stale after 0.6 s); a weightier one than a playing one cuts that one short (a 4 ms fade). The weights: RANK.
    void play(Sound s);
    bool sounding(Sound s) const;  // playing (not being cut short) or waiting its turn
    // An animal's call (or one bolting) at a level (0..256: how near), on a voice of its own under the effects: one at
    // a time, a nearer one in place of the one playing (a 4 ms fade). The bed's own (a hawk, a creak) come by themselves.
    void call(Call c, int level);
    bool calling(Call c) const;  // that call playing now
    void set(const AudioState &s);
    // Anything still sounding or fading out (the host may close its sound output when not).
    bool busy() const;
    void mix(int16_t *out, int n);  // n samples

    // (public for the effect tables)
    struct Note {
        uint16_t f0, f1, ms;  // a glide from f0 to f1 Hz over ms (both 0 with noise: plain noise)
        uint8_t level;        // % of the effects' level (0: a rest)
        // 0 tone, 1 noise, 2 low noise (a thump's body), 3 a low tone heard through its 2nd to 4th harmonics (a small
        // speaker gives back little under 300 Hz: the ear hears the low note in them), 4 a mid-range hit (a short band
        // of noise, ~500 Hz to 2 kHz, at a low sound's start), 5 a far rumble (noise under ~500 Hz, dull: no crack, no
        // hiss), 6 a pure tone (a whistle), 7 struck metal (the tone and a partial at 2.75 times it, dying first), 8 a rough
        // tone (a sawtooth, its pitch jittered: a grunt, a bleat, a creak)
        uint8_t kind;
    };
    struct Effect {
        const Note *notes;
        int count;
    };

private:
    static const Effect EFFECTS[SND_COUNT];
    static const Effect CALLS[CALL_ELK];
    static const Effect RARE_CALLS[CALL_COUNT - CALL_ELK];  // (lampwork_calls.cpp: out of the mixer's internal RAM, read a note at a time)
    struct Gains {  // each layer's gains for this chunk (worked out in control(), used per sample)
        uint32_t e_step, w_step, e_res_step[2], t_step;
        int32_t e_amp, grit, wind, rain, birds, crickets, crunch, wade, click, creak, music, hiss, pump;
        int32_t drops, drop, pour;  // rain: a drop's chance every 16 samples (of 65536), its level, the hiss under them (a downpour's)
        int32_t shush;        // sand: its shush (of 256), swelling as the wheels spin
        int32_t whine;        // the winch motor's whine (0..255), ducked as the cable strains
        int32_t bugs, sift;   // the desert's insects; the snow's sifting (and its wind's whistle, a part of it)
        int32_t falls;        // a falls' roar
        uint32_t whistle_step;
        int32_t pulse;        // a run's pulse: its level
        uint32_t pulse_step, pulse_hz;  // (its beat's phase step, of 2^32 a beat; its tone's)
        int32_t w_open;  // how far the wind's band opens (its filter's step, of 256), with the gust
        // the engine's voice this chunk: each firing's ring and strength, its body's length (samples), the exhaust's
        // 2nd and 3rd harmonics (of 256), the far bank's level (of 256), pops on the overrun (a chance of 256 a firing)
        int32_t e_decay, e_pulse, e_body, e_h2, e_h3, e_far, e_pops, e_breath, e_clatter, e_turbo, e_bov;
        int32_t e_miss;  // a firing's chance of missing (of 256)
        uint32_t e_at[8];  // each firing's point in the cycle (of 2^32), for this chunk's engine
    };
    Gains g_{};
    struct Voice {
        const Effect *fx = nullptr;
        int note = 0;
        uint32_t done = 0, frames = 0, phase = 0, step = 0, phase2 = 0;  // (phase2: a struck metal's partial)
        uint32_t tune = 65536;  // its pitch, times this / 65536 (a tune in the music's key)
        int32_t lp = 0, lp2 = 0;
        int32_t bright = 256;  // a low tone's harmonics (of 256): they die away first, the low note under them
        uint8_t sound = 0;
        int32_t cut = 0;     // cut short for a weightier one: its fade's samples left
        int32_t gain = 256;  // (of 256: a call's, by how near)
        int32_t amp = 0;     // (its note's level now, by the effects' level and its gain: worked out every 32 samples)
    };
    struct Pluck {  // a music note ringing out
        uint32_t phase = 0, step = 0;
        int32_t env = 0, decay = 0;  // env 0..1<<20; decay: multiplier << 16 every 32 samples
        int32_t attack = 0;
        // its tone: 0 a soft string, 1 a struck bar (a marimba's: the fundamental and its 4th partial), 2 a low string
        // (a bass note: its 2nd to 4th harmonics strong, so a small speaker gives it back)
        uint8_t bar = 0;
    };
    int amp_ = 0;
    AudioState st_;
    int16_t sine_[256];
    uint32_t rnd_ = 0x9E3779B9u;
    static constexpr int CALL_VOICE = 2;
    Voice voice_[3];  // two for the effects; the third the land's calls (sound: its Call)
    int call_next_ = -1, call_next_gain_ = 0;  // (a nearer call, waiting for the one playing to fade)
    int queued_ = -1, queued_wait_ = 0;  // (the one waiting, and how long it has: samples)
    // the engine: its cylinders firing in their order through the cycle (two turns of the crank), each firing a pulse
    // into its bank's pipe (a V's two banks, each its own ring); breath, a diesel's clatter, a turbo's whistle and its
    // blow-off, pops on the overrun
    uint32_t e_cycle_ = 0, w_phase_ = 0, t_phase_ = 0, e_res_phase_[2] = {0, 0}, lope_phase_ = 0;
    int32_t e_env_[2] = {0, 0}, e_since_[2] = {0, 0};
    int e_next_ = 0, e_jit_ = 0;
    int32_t e_low_ = 0, revs_ = 0, whine_ = 0, e_gain_ = 0, e_clat_ = 0, e_breath_lp_ = 0, e_hp_ = 0, boost_ = 0;
    int32_t load_was_ = 0, overrun_ = 0, pop_env_ = 0, bov_ = 0, bov_lp_ = 0;
    bool cranking_ = false;  // the starter turning it over: a running engine held silent till it ends
    int32_t flare_ = 0;      // the engine catching: its revs flaring up a moment (added to them, of 255)
    // the bed
    int32_t w_lp1_ = 0, w_lp2_ = 0;  // the wind's own band
    int32_t b_lp1_ = 0, b_lp2_ = 0, b_gain_ = 0, wind_ = 0, rain_ = 0, birds_ = 0, crickets_ = 0, gust_ = 128, gust_to_ = 128, gust_wait_ = 0;
    int32_t falls_ = 0;  // (a falls' roar, eased)
    int chirps_ = 0, note_len_ = 0, note_t_ = 0, gap_ = 0;
    int32_t drop_env_ = 0;  // a raindrop's tick
    uint32_t drop_phase_ = 0, drop_step_ = 0;
    uint32_t chirp_phase_ = 0, f0_ = 0, f1_ = 0, cricket_t_ = 0, cricket_phase_ = 0;
    int32_t i_lp_ = 0, bugs_ = 0, bugs_to_ = 0, bugs_wait_ = 0, land_wait_ = 2000;  // (the lands' own: their next call, in chunks)
    uint32_t bug_phase_ = 0, whistle_phase_ = 0;
    // the tyres, the water, the winch
    int32_t crunch_ = 0, wade_ = 0, reel_ = 0, strain_ = 0, hiss_ = 0, pump_ = 0, slip_ = 0;
    uint32_t pump_phase_ = 0, pump_lfo_ = 0;
    int32_t g_lp1_ = 0, g_lp2_ = 0, grain_env_ = 0, slosh_ = 0, slosh_to_ = 0, slosh_wait_ = 0, sand_lp_ = 0;
    int32_t suck_env_ = 0, pop_ = 0;  // (a tyre pulling free of mud: a wet pop, then the suck)
    uint32_t suck_phase_ = 0, suck_step_ = 0;
    int32_t click_wait_ = 0, click_env_ = 0, creak_env_ = 0, creak_wait_ = 0;
    uint32_t click_phase_ = 0, creak_phase_ = 0, creak_step_ = 0;
    // the music
    uint32_t drone_phase_[2] = {0, 0}, swell_ = 0;
    int32_t drone_gain_ = 0;
    uint32_t pulse_phase_ = 0, pulse_tone_ = 0;  // a run's pulse: the beat, its note
    int32_t pulse_env_ = 0, pulse_gain_ = 0;
    static constexpr int PLUCKS = 4;
    Pluck pluck_[PLUCKS];
    bool plucks_live_ = false;
    int music_wait_ = 48000 * 6, phrase_left_ = 0, phrase_gap_ = 0, degree_ = 0, motif_ = -1, tune_ = -1, tune_i_ = 0, moment_tune_ = 0;
    bool phrase_slow_ = false;  // the phrase began in a moment or a swell: its pace and ring kept to the end
    int title_tune_ = 0, title_key_ = 0;  // the title's music: the tune next, and the key of the one playing
    int key_now() const  // whose scale the music is in now (the title's own round of them, else the region's)
    {
        return st_.music == 6 ? title_key_ : st_.key & 3;
    }
    int32_t duck_ = 0;  // the engine sitting back while a phrase plays (0..255)
    int chunk_ = 0;  // samples into the current 512-sample control chunk

    uint32_t next()
    {
        rnd_ ^= rnd_ << 13, rnd_ ^= rnd_ >> 17, rnd_ ^= rnd_ << 5;
        return rnd_;
    }
    void control();  // every 512 samples: levels eased, gusts, birds, music phrases
    void start_voice(Voice &v, int sound);
    void start_call(int c, int32_t gain);
    void pluck(float hz, int level, float ring_s, int bar = 0);
    int32_t sample();
    int32_t plucks();  // the music's notes ringing (while any is: plucks_live_)
};
static_assert(sizeof(Mixer::RANK) == SND_COUNT, "each effect its weight");

}  // namespace lampwork
