// SPDX-License-Identifier: Apache-2.0
// The default sound: how a game's step (its events, lampwork.h's EV_*) and its Hud become what the engine's Mixer
// (lampwork_audio.h) plays, so the desktop, every board and a recorded run all sound the same. Every host shares it;
// it owns no sound output and reads no clock.
//
// Two threads, as on the ESP32 (the game's task, and an audio task feeding the sound output), or one (a runner
// recording a run, mixing each step's samples after it). A host's whole frame, with the HUD (lampwork_hud.h):
//     // the game's thread, each frame (also each frame the game isn't stepped, paused: no step, no events):
//     game.step(dt, input);
//     game.render(frame);
//     game.hud(&hud);                                  // once a frame: the HUD and the sound read the same Hud
//     const uint32_t events = game.take_events();      // once a frame, after the step
//     painter.draw(frame, game.transposed(), hud, game.menu(), dt);
//     if (sound.update(events, hud, game.menu(), dt, SOUND_PLAY)) {
//         // something is to be heard: wake the audio thread if it sleeps (its output closed)
//     }
//     // (the host's own use of the events, EV_SAVE and the rest, goes on as before)
//     // the audio thread, before each block of n samples (48 kHz mono) it sends to the sound output:
//     sound.apply(mixer, n);
//     mixer.mix(block, n);
//     // (it may close its output once Mixer::busy() has been false a while: the mixer's fades are done)
// While a SoundPolicy drives a Mixer, the host calls only Mixer::init() and mix() itself: apply() sets the mixer's
// state and level each block, so the host's own effects go through play() and call(), its volume through
// SoundSettings::level.
// update() turns the step into at most two effects (the weightiest first) and an animal's call, cued for the audio
// thread, and into the AudioState of what sounds on: the engine, the land's bed, the tyres, the winch and the music.
// apply() plays the cues and hands the Mixer the newest state and the level (SoundSettings).
//
// Between the threads nothing waits and nothing is allocated. The cues go through a fixed ring (SOUND_CUES of them;
// a cue past a full ring is dropped, a sound among many). The state goes through three copies handed round by one
// atomic exchange each side (a triple buffer), so the audio thread never sees half a state and never waits, even
// when it interrupts the game's thread in the middle of an update on the same core (on the ESP32 it runs above it).
// One game thread (update, play, call, settings, state) and one audio thread (apply, applied); a host with one thread
// calls both from it. The same calls in the same order give the same samples.
//
// What a game hears:
//   - Each EV_* bit is its SND_* effect (EV_X == 1 << SND_X), at most two a step (the mixer's two voices), the
//     weightiest first (the mixer's own weights). Except:
//       - EV_SAVE is not a sound (its bit is SND_START's: a host plays SND_START itself as a run starts, with play());
//       - EV_CALL plays Hud::call at Hud::call_level, on the mixer's voice for the land's calls (CALL_HAWK and
//         CALL_CREAK are the bed's own: never cued from a game);
//       - a stinger (EV_SHIMMER, EV_FANFARE, EV_DISCOVER) plays in place of EV_LEVEL's and EV_PICKUP's jingles;
//       - EV_THUNDER with EV_RUMBLE is thunder far off: the rumble, no crack (EV_RUMBLE alone: a storm still coming);
//       - EV_STAR and EV_RADIO play their own in place of EV_POWER's;
//       - EV_WRECK plays the wreck's clank in place of EV_HIT's knock;
//       - EV_AHEAD and EV_BEHIND (a flag against a ghost) play their chime in place of EV_PICKUP's.
//   - The state follows the Hud: the engine while Hud::engine >= 0 (its revs eased a little, so they never jump;
//     Hud::engine_kind's low three bits its voice, AudioState::engine_kind, and the next two its upgrades,
//     AudioState::engine_tier), the land's bed while any of it is above 0, the tyres, the winch, the music's mood and
//     key and a run's pulse. A game that sends no events and leaves the Hud's sound fields as they start is silent.
//   - Under the game's open menu or its map (Hud::map), or with the host paused, the engine settles to an idle, the
//     land is softer, and the tyres, the water and the winch rest; the effects and calls play on under a menu or the
//     map, not while paused. SoundMode says what the host is doing.
//   - A hostile Hud (NaN, out of range) is clamped: the mixer only ever gets values it takes.
// The state lapses: when apply() has had no new one for 0.3 s of samples (the game's thread stalled or stopped), it
// gives the mixer silence, so nothing drones on. A cue that waited over 0.5 s of game time is dropped as stale (the
// audio thread was asleep).
//
// Cost: update() and apply() take about 25 ns together on a desktop (the Mixer's mix() of a 128-sample block there,
// about 3 us); about 4 KB of code on the ESP32 (the component's -O3).
#pragma once

#include <stdint.h>

#include <atomic>

#include "lampwork.h"
#include "lampwork_audio.h"

namespace lampwork {

// At most this many effects a step: the mixer's two voices (a third would wait, and a later step's may be weightier).
constexpr int SOUND_EFFECTS_MAX = 2;
// The cues the ring holds between the threads.
constexpr int SOUND_CUES = 16;

// The effects a step's events play (the rules at the top of this file), the weightiest first, into out; returns how
// many (0..SOUND_EFFECTS_MAX). EV_SAVE and EV_CALL never give one. For a host with a transport of its own.
int sound_effects(uint32_t events, Sound out[SOUND_EFFECTS_MAX]);

// The Mixer's level for a volume of 0..100, in even steps of loudness: 1.5 dB a tenth from 30 to 100 (18000), 4.8 dB
// a tenth below 30, down to 1800 at 10; 0 is silent. A host's own volume steps may use it or a curve of their own.
int sound_level(int volume);

// The player's settings, which the host keeps (its menus, its saved preferences).
struct SoundSettings {
    bool sound = true;   // off: nothing is cued, and what plays fades out
    bool music = true;   // off: the moods' tunes and a run's pulse rest (notes ringing die away); the rest plays on
    int level = 9000;    // the Mixer's level (Mixer::init's amp, 0 silent .. 20000; about sound_level(60))
};

// What the host is doing with the game, which shapes what is heard.
enum SoundMode : uint8_t {
    SOUND_PLAY,    // played: everything as the game says (under its menu or map, the engine idles and the land is softer)
    SOUND_PAUSED,  // paused (or counting in to play): as under a menu, but no effects or calls, and a run's pulse rests
    // the title, the game's demo behind it: the land soft, the title's music (mood 6) when the game has music, and no
    // effects, calls, engine, tyres or winch
    SOUND_TITLE,
    SOUND_OFF,     // nothing (the device asleep, the game closed): what plays fades out
};

// The default sound policy and its handover between the game's thread and the audio thread (the top of this file).
// Fixed size, nothing allocated; not copyable (its atomics). One per Mixer.
class SoundPolicy {
public:
    SoundSettings settings;  // (the game's thread's: a change is heard from the next update() on)

    // ---- the game's thread ----
    // A frame's sound: events (Game::take_events()) and hud as the game gave them this frame, menu (Game::menu();
    // nullptr: none), dt the seconds since the last update (it eases the engine and times the cues), mode what the
    // host is doing. Cues the step's effects and call and hands over the state. Returns whether anything is to be
    // heard (an effect or call cued, cues of the host's own still waiting, or a layer sounding on), for a host that
    // closes its output when quiet: true wakes the audio thread.
    bool update(uint32_t events, const Hud &hud, const Menu *menu, float dt, SoundMode mode = SOUND_PLAY);
    // An effect of the host's own (a run's start, a setting's tick): cued as the game's are. false: not cued (the
    // sound off, the level 0, the ring full). true needs the same wake as update()'s (or it waits for the next
    // update(), which reports it): a cue left over 0.5 s of game time is dropped as stale.
    bool play(Sound s);
    // An animal's call of the host's own, as near as level says (0..1: Hud::call_level's scale). false: not cued (as
    // play(), or a call too faint to hear or the bed's own). true needs a wake, as play()'s.
    bool call(Call c, float level);
    // The state the last update() handed over.
    const AudioState &state() const
    {
        return state_;
    }

    // ---- the audio thread ----
    // Before each block of samples it mixes: plays the cues waiting and gives the mixer the newest state and level
    // (silence once 0.3 s of samples went by without a new one). The mixer needs Mixer::init() first, at any level.
    void apply(Mixer &mixer, int samples);
    // The state the last apply() gave the mixer.
    const AudioState &applied() const
    {
        return applied_;
    }

private:
    struct Slot {  // a state handed over, its level and when (the game's clock, ms)
        AudioState state;
        int32_t level = -1;  // (-1: none yet; the mixer's own level stands)
        uint32_t at = 0;
    };
    struct Cue {
        uint32_t at = 0;     // (the game's clock when cued, ms)
        uint16_t level = 0;  // a call's (0..256)
        uint8_t id = 0;      // its Sound, or its Call
        bool call = false;
    };
    bool push(const Cue &c);
    // the game's thread's
    AudioState state_;
    float revs_ = 0, load_ = 0, whine_ = 0, slip_ = 0;  // the engine, eased
    uint32_t clock_ms_ = 0;
    float clock_part_ = 0;  // (a millisecond's part not yet counted)
    uint32_t back_ = 1;  // the slot it writes
    // the handover: the slot between the two (and FRESH while the audio thread hasn't taken it), the ring's ends
    static constexpr uint32_t FRESH = 4;
    Slot slot_[3];
    std::atomic<uint32_t> middle_{0};
    Cue cue_[SOUND_CUES];
    std::atomic<uint32_t> head_{0}, tail_{0};  // (head: the game's thread's, cues written; tail: the audio thread's, cues read)
    // the audio thread's
    uint32_t front_ = 2;  // the slot it reads
    int32_t level_ = -1;  // the level it gave the mixer last
    int32_t quiet_ = 0;   // samples since a new state
    AudioState applied_;
};

}  // namespace lampwork
