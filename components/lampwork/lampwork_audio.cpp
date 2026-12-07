// SPDX-License-Identifier: Apache-2.0
// See lampwork_audio.h. Every layer fades in and out on its own; the control
// pass every 512 samples (about 11 ms) eases the levels toward the state and
// works out each layer's gains, so the sample loop is shifts, adds and a few
// multiplies. Phase steps: Hz x 2^32 / 48000 = Hz x 89478.
#include "lampwork_audio.h"

#include <math.h>

#include <algorithm>

namespace lampwork {

namespace {
constexpr int RATE = 48000, CHUNK = 512, TUNE_LEN = 16, NTUNES = 4;
constexpr uint32_t HZ = 89478u;  // phase a sample for 1 Hz
inline int32_t lvl(float v)      // 0..1 as 0..255
{
    return int32_t(std::clamp(v, 0.f, 1.f) * 255.f);
}

// The engines, cylinder by cylinder: each firing in turn through the cycle (720 degrees, two turns of the crank) into
// its bank's pipe, which it rings. A four's and a straight six's firings come evenly into one pipe or two alike: a
// buzz, a smooth hum. A cross-plane V8's banks each fire unevenly (90, 180 and 270 degrees apart): two pipes of
// uneven beats, its burble. A V6's banks each fire like a three: its growl. A diesel's every firing knocks.
struct Layout {
    int n;
    uint16_t angle[8];  // each firing in turn, degrees into the cycle
    uint8_t bank[8];    // its bank: 0 the near pipe, 1 the far one
    uint8_t var[8];     // its strength (no engine's cylinders are quite even)
    float idle, red;    // rpm
    float res[2];       // each pipe's ring (Hz: where a small speaker gives it back, not the bass under it)
    float decay;        // a firing's ring, of the time to the next
    uint8_t far_level;  // the far pipe's level (of 256): near the near one's for one engine's two collectors
    float lope;         // the idle's wobble (a cam's lope)
    int32_t breath, clatter, turbo;
    uint8_t pops;  // pops on the overrun: a chance (of 256) at each firing
};
const Layout LAYOUTS[6] = {
    // a straight six (1-5-3-6-2-4) into two three-into-one collectors alike: even beats, smooth
    {6, {0, 120, 240, 360, 480, 600}, {0, 1, 0, 1, 0, 1}, {255, 247, 252, 249, 254, 246}, 700, 5600, {300, 312}, 0.55f, 240, 0.012f, 2600, 0, 0, 22},
    // a four (1-3-4-2), four into one: a firing every half turn, a buzz
    {4, {0, 180, 360, 540}, {0, 0, 0, 0}, {255, 238, 250, 234}, 800, 5800, {340, 340}, 0.5f, 0, 0.02f, 3200, 0, 0, 26},
    // a cross-plane V8 (1-8-4-3-6-5-7-2), the odd cylinders on the near bank: each bank's beats uneven, the burble
    {8, {0, 90, 180, 270, 360, 450, 540, 630}, {0, 1, 1, 0, 1, 0, 0, 1}, {255, 250, 245, 252, 248, 243, 253, 246}, 650, 5200, {205, 245}, 0.62f, 175, 0.045f, 2400, 0, 0, 60},
    // a turbo four: the four, its whistle, keener on the overrun
    {4, {0, 180, 360, 540}, {0, 0, 0, 0}, {255, 240, 251, 236}, 850, 6500, {380, 380}, 0.5f, 0, 0.015f, 3600, 0, 3200, 70},
    // a diesel six (1-5-3-6-2-4): slow, every firing a knock
    {6, {0, 120, 240, 360, 480, 600}, {0, 1, 0, 1, 0, 1}, {255, 246, 251, 248, 253, 245}, 600, 3600, {190, 204}, 0.45f, 230, 0.008f, 2000, 9000, 0, 0},
    // a 60-degree V6 (1-2-3-4-5-6, the odd cylinders near): each bank fires like a three, its growl
    {6, {0, 120, 240, 360, 480, 600}, {0, 1, 0, 1, 0, 1}, {255, 244, 250, 247, 252, 241}, 700, 5600, {255, 300}, 0.55f, 165, 0.025f, 2800, 0, 0, 38},
};
constexpr int NLAYOUTS = int(sizeof(LAYOUTS) / sizeof(LAYOUTS[0]));
}  // namespace

// The effects: notes (f0, f1 Hz, ms, level %, kind: 0 tone, 1 noise, 2 low noise, 3 a low tone and its harmonics,
// 4 a mid-range hit, 5 a far rumble, 6 a pure tone, 7 struck metal, 8 a rough tone). The low ones start with a hit
// and ring through their harmonics: a small speaker gives back little under 300 Hz.
#define NOTES static const Mixer::Note
NOTES FX_PICKUP[] = {{880, 1320, 55, 100, 0}, {1760, 1760, 45, 100, 0}};
NOTES FX_HIT[] = {{0, 0, 80, 100, 1}, {290, 85, 150, 100, 3}};
NOTES FX_LEVEL[] = {{523, 523, 70, 100, 0}, {659, 659, 70, 100, 0}, {784, 784, 70, 100, 0}, {1047, 1047, 160, 100, 0}};
NOTES FX_OVER[] = {{660, 640, 150, 100, 0}, {494, 480, 150, 100, 0}, {392, 380, 150, 100, 0}, {262, 200, 320, 100, 0}};
NOTES FX_POWER[] = {{260, 1300, 200, 100, 0}};
NOTES FX_WARN[] = {{440, 440, 80, 50, 0}, {440, 440, 50, 0, 0}, {440, 440, 80, 50, 0}};
NOTES FX_START[] = {{523, 523, 60, 100, 0}, {784, 784, 60, 100, 0}, {1047, 1047, 110, 100, 0}};
NOTES FX_SPLASH[] = {{0, 0, 50, 100, 1}, {0, 0, 90, 55, 1}, {0, 0, 140, 25, 1}};
NOTES FX_CLUNK[] = {{0, 0, 22, 90, 1}, {1250, 1180, 70, 55, 0}, {610, 600, 90, 28, 0}};
NOTES FX_THUD[] = {{0, 0, 16, 85, 4}, {0, 0, 30, 100, 2}, {140, 62, 190, 100, 3}};
NOTES FX_DISCOVER[] = {{587, 587, 120, 70, 0}, {740, 740, 120, 75, 0}, {880, 880, 260, 80, 0}};
NOTES FX_FANFARE[] = {{392, 392, 90, 90, 0}, {523, 523, 90, 90, 0}, {659, 659, 90, 95, 0}, {784, 784, 110, 100, 0}, {1047, 1047, 300, 100, 0}};
NOTES FX_SHIMMER[] = {{1760, 2640, 90, 70, 0}, {2093, 3136, 90, 60, 0}, {2637, 3520, 140, 50, 0}, {1319, 1319, 220, 45, 0}};
// (thunder near by: a crack, its slap off the hills, the roll; far off: only a low rumble, swelling and dying)
NOTES FX_THUNDER[] = {{0, 0, 28, 100, 1}, {0, 0, 30, 85, 4}, {0, 0, 18, 45, 1}, {0, 0, 380, 100, 2}, {0, 0, 520, 80, 2}, {0, 0, 640, 55, 2},
    {0, 0, 760, 32, 2}, {0, 0, 900, 15, 2}
};
NOTES FX_RUMBLE[] = {{0, 0, 200, 12, 5}, {0, 0, 300, 30, 5}, {0, 0, 500, 48, 5}, {0, 0, 700, 40, 5}, {0, 0, 800, 22, 5}, {0, 0, 800, 9, 5}};
// (a falling star: its whistle falling away, a breath, then far off its thump and a rumble)
NOTES FX_STAR[] = {{2700, 700, 1000, 38, 6}, {0, 0, 140, 0, 0}, {0, 0, 14, 25, 4}, {100, 55, 320, 45, 3}, {0, 0, 450, 22, 5}};
// (a radio call: the squelch opening, then its two-tone call)
NOTES FX_RADIO[] = {{0, 0, 120, 55, 4}, {0, 0, 40, 0, 0}, {1050, 1050, 110, 55, 0}, {0, 0, 30, 0, 0}, {1400, 1400, 170, 55, 0}};
// (wrecked: the crack of the blow, a clank ringing, a part falling, the engine's last thump)
NOTES FX_WRECK[] = {{0, 0, 10, 100, 1}, {0, 0, 22, 85, 4}, {640, 610, 150, 80, 7}, {0, 0, 12, 45, 1}, {1180, 1150, 90, 40, 7}, {110, 60, 260, 65, 3}};
// (the starter: its solenoid's clack, then the motor turning the engine over, slowed at each compression and picking
// up between them; the engine's catch is the engine's own, after it)
NOTES FX_CRANK[] = {{0, 0, 12, 60, 4}, {230, 175, 60, 75, 3}, {175, 230, 50, 55, 3}, {230, 175, 60, 75, 3}, {175, 230, 50, 55, 3},
    {230, 175, 60, 75, 3}, {175, 230, 50, 55, 3}, {230, 175, 60, 75, 3}, {175, 235, 50, 55, 3}, {235, 180, 60, 75, 3},
    {180, 240, 50, 60, 3}, {240, 185, 55, 75, 3}, {185, 250, 45, 60, 3}
};
// (a run's flag against the ghost: ahead, a chime rising; behind, one falling; in the music's key)
NOTES FX_AHEAD[] = {{659, 659, 70, 75, 0}, {784, 784, 70, 80, 0}, {1047, 1047, 150, 85, 0}};
NOTES FX_BEHIND[] = {{988, 988, 80, 70, 0}, {784, 784, 80, 65, 0}, {587, 587, 170, 60, 0}};
// The land's calls, as the effects' notes. Animals: a red deer's bark (a breath, then a hoarse drop), a fox's three
// yelps, a boar's grunts (low and rough, heard in their harmonics), a coyote's yips and its short howl, a goat's bleat
// wavering; one bolting: a snort, then hooves galloping off (three beats a stride, fading), a small one's quick feet.
// The land's own: a hawk's thin scream falling, far off; a tree creaking in the wind.
NOTES CALL_DEER_N[] = {{0, 0, 14, 55, 4}, {460, 330, 120, 75, 8}, {330, 300, 60, 35, 8}};
NOTES CALL_FOX_N[] = {{720, 980, 80, 65, 8}, {0, 0, 110, 0, 0}, {740, 1000, 80, 60, 8}, {0, 0, 120, 0, 0}, {700, 940, 100, 55, 8}};
NOTES CALL_BOAR_N[] = {{0, 0, 10, 40, 4}, {175, 130, 150, 85, 8}, {0, 0, 140, 0, 0}, {165, 125, 120, 70, 8}, {0, 0, 160, 0, 0}, {160, 120, 100, 55, 8}};
NOTES CALL_COYOTE_N[] = {{600, 1150, 60, 60, 0}, {0, 0, 70, 0, 0}, {650, 1200, 60, 60, 0}, {0, 0, 70, 0, 0}, {700, 1250, 60, 60, 0}, {0, 0, 90, 0, 0},
    {850, 1250, 150, 65, 0}, {1250, 1180, 250, 60, 0}, {1180, 820, 200, 50, 0}
};
NOTES CALL_GOAT_N[] = {{0, 0, 8, 30, 4}, {540, 580, 60, 70, 8}, {580, 520, 60, 70, 8}, {520, 575, 60, 68, 8}, {575, 515, 60, 64, 8}, {515, 560, 70, 58, 8},
    {560, 480, 110, 45, 8}
};
NOTES CALL_HOOVES_N[] = {{0, 0, 90, 55, 4}, {0, 0, 60, 0, 0},
    {0, 0, 14, 60, 4}, {0, 0, 60, 0, 0}, {0, 0, 14, 60, 4}, {0, 0, 50, 0, 0}, {0, 0, 22, 70, 2}, {0, 0, 160, 0, 0},
    {0, 0, 14, 48, 4}, {0, 0, 60, 0, 0}, {0, 0, 14, 48, 4}, {0, 0, 50, 0, 0}, {0, 0, 22, 56, 2}, {0, 0, 160, 0, 0},
    {0, 0, 14, 36, 4}, {0, 0, 60, 0, 0}, {0, 0, 14, 36, 4}, {0, 0, 50, 0, 0}, {0, 0, 22, 42, 2}, {0, 0, 160, 0, 0},
    {0, 0, 14, 24, 4}, {0, 0, 60, 0, 0}, {0, 0, 14, 24, 4}, {0, 0, 50, 0, 0}, {0, 0, 22, 28, 2}
};
NOTES CALL_PATTER_N[] = {{0, 0, 8, 40, 4}, {0, 0, 55, 0, 0}, {0, 0, 8, 38, 4}, {0, 0, 50, 0, 0}, {0, 0, 8, 34, 4}, {0, 0, 55, 0, 0}, {0, 0, 8, 30, 4},
    {0, 0, 50, 0, 0}, {0, 0, 8, 25, 4}, {0, 0, 55, 0, 0}, {0, 0, 8, 20, 4}, {0, 0, 50, 0, 0}, {0, 0, 8, 15, 4}
};
NOTES CALL_HAWK_N[] = {{1900, 2600, 110, 45, 0}, {2600, 2500, 120, 50, 0}, {2500, 1750, 650, 40, 0}};
NOTES CALL_CREAK_N[] = {{240, 205, 380, 55, 8}, {0, 0, 140, 0, 0}, {215, 250, 240, 40, 8}};
#undef NOTES
#define FX(notes) {notes, int(sizeof(notes) / sizeof(notes[0]))}
const Mixer::Effect Mixer::EFFECTS[SND_COUNT] = {FX(FX_PICKUP), FX(FX_HIT), FX(FX_LEVEL), FX(FX_OVER), FX(FX_POWER), FX(FX_WARN), FX(FX_START),
                                                 FX(FX_SPLASH), FX(FX_CLUNK), FX(FX_THUD), FX(FX_DISCOVER), FX(FX_FANFARE), FX(FX_SHIMMER), FX(FX_THUNDER),
                                                 FX(FX_RUMBLE), FX(FX_STAR), FX(FX_RADIO), FX(FX_WRECK), FX(FX_CRANK), FX(FX_AHEAD),
                                                 FX(FX_BEHIND)
                                                };
const Mixer::Effect Mixer::CALLS[CALL_ELK] = {FX(CALL_DEER_N), FX(CALL_FOX_N), FX(CALL_BOAR_N), FX(CALL_COYOTE_N), FX(CALL_GOAT_N), FX(CALL_HOOVES_N),
                                              FX(CALL_PATTER_N), FX(CALL_HAWK_N), FX(CALL_CREAK_N)
                                             };
#undef FX
// Each effect's weight: what tells the player most about the run comes first (the run over, damage, a big step, a
// hard landing), then what the vehicle does (a splash, the hook), then the world (thunder), then news and chimes.
// A weightier one cuts a lighter one short; a lighter one never takes a weightier one's turn.
constexpr uint8_t RANK[] = {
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
static_assert(sizeof(RANK) == SND_COUNT, "each effect its weight");
constexpr int CUT = RATE * 4 / 1000;  // (a voice cut short: its fade, samples)

void Mixer::init(int amp)
{
    for (int i = 0; i < 256; ++i) {
        sine_[i] = int16_t(lroundf(32767 * sinf(float(i) * 6.28318530718f / 256)));
    }
    amp_ = std::clamp(amp, 0, 20000);
    chunk_ = 0;
    control();
}

void Mixer::play(Sound s)
{
    if (s >= SND_COUNT || !amp_) {
        return;
    }
    for (int i = 0; i < CALL_VOICE; ++i) {
        if (!voice_[i].fx) {
            start_voice(voice_[i], s);
            return;
        }
    }
    // both busy: it waits for the first free one (in place of one waiting, unless that one is weightier)
    if (queued_ >= 0 && RANK[s] < RANK[queued_]) {
        return;
    }
    queued_ = s, queued_wait_ = 0;
    // weightier than one playing: that one is cut short (the lighter of the two; none while one is being cut already)
    Voice *light = &voice_[0];
    for (int i = 0; i < CALL_VOICE; ++i) {
        if (voice_[i].cut) {
            return;
        }
        light = RANK[voice_[i].sound] < RANK[light->sound] ? &voice_[i] : light;
    }
    if (RANK[s] > RANK[light->sound]) {
        light->cut = CUT;
    }
}

void Mixer::call(Call c, int level)
{
    if (c >= CALL_COUNT || !amp_ || level <= 0) {
        return;
    }
    const int32_t gain = std::min(level, 256) * 2 / 5;  // (under the effects: one near by about as loud as a bird's song)
    Voice &v = voice_[CALL_VOICE];
    if (!v.fx) {
        start_call(c, gain);
    } else if (gain > (v.cut ? call_next_gain_ : v.gain)) {  // a nearer one: the one playing fades, then this
        v.cut = v.cut ? v.cut : CUT, call_next_ = c, call_next_gain_ = gain;
    }
}

bool Mixer::calling(Call c) const
{
    const Voice &v = voice_[CALL_VOICE];
    return v.fx && !v.cut && v.sound == c;
}

void Mixer::start_call(int c, int32_t gain)
{
    Voice &v = voice_[CALL_VOICE];
    v = Voice{};
    v.fx = c < CALL_ELK ? &CALLS[c] : &RARE_CALLS[c - CALL_ELK], v.sound = uint8_t(c), v.gain = gain;
    v.frames = std::max<uint32_t>(1, RATE * v.fx->notes[0].ms / 1000);
}

bool Mixer::sounding(Sound s) const
{
    for (int i = 0; i < CALL_VOICE; ++i) {
        if (voice_[i].fx && !voice_[i].cut && voice_[i].sound == s) {
            return true;
        }
    }
    return queued_ == int(s);
}

void Mixer::set(const AudioState &s)
{
    if (s.music != st_.music) {  // a new mood: a camp's motif on arriving, a rising phrase at dawn, a moment's tune at once
        if (s.music == 2 || s.music == 4 || (st_.music == 3 && s.music == 1)) {
            music_wait_ = s.music == 4 ? RATE / 3 : RATE * 3 / 4, phrase_left_ = 0, tune_ = -1;
        } else if (s.music == 5 && !(phrase_slow_ && phrase_left_ > 0)) {  // a swell: its motif at once (a moment's tune under way goes on)
            music_wait_ = std::min(music_wait_, int(RATE / 3)), phrase_left_ = 0, tune_ = -1;
        } else if (s.music == 6) {  // the title: its first tune soon
            music_wait_ = RATE * 2 / 3, phrase_left_ = 0, tune_ = -1;
        }
    }
    st_ = s;
}

bool Mixer::busy() const
{
    if (voice_[0].fx || voice_[1].fx || voice_[2].fx || e_gain_ > 0 || b_gain_ > 0 || crunch_ > 0 || wade_ > 0 || reel_ > 0 || strain_ > 0 || hiss_ > 0 || pump_ > 0 || click_env_ > 0 ||
            creak_env_ > 0 || suck_env_ > 0 || drone_gain_ > 0 || pulse_gain_ > 0) {
        return true;
    }
    for (const Pluck &p : pluck_) {
        if (p.env > 256) {
            return true;
        }
    }
    return st_.engine || st_.bed || st_.music;  // (the music's quiet between phrases is part of it)
}

void Mixer::start_voice(Voice &v, int sound)
{
    v.fx = &EFFECTS[sound], v.note = 0, v.done = 0, v.lp = v.lp2 = 0, v.bright = 256, v.sound = uint8_t(sound), v.cut = 0, v.phase2 = 0;
    cranking_ = cranking_ || sound == SND_CRANK;
    // (the tuned ones, written in C (the discovery's in D), played in the music's key: G, D, and for E and A minor
    // their relative majors G and C; so a fanfare over the moment's music is in tune with it)
    static const int SHIFT[4] = {-5, 2, -5, 0};
    const int shift = sound == SND_FANFARE || sound == SND_LEVEL || sound == SND_START || sound == SND_AHEAD || sound == SND_BEHIND ? SHIFT[key_now()]
                      : sound == SND_DISCOVER ? SHIFT[key_now()] - 2 : 0;
    v.tune = uint32_t(65536.f * powf(2.f, float(shift) / 12.f));
    v.frames = std::max<uint32_t>(1, RATE * v.fx->notes[0].ms / 1000);
}

void Mixer::pluck(float hz, int level, float ring_s, int bar)
{
    Pluck *best = &pluck_[0];
    for (Pluck &p : pluck_) {  // a free one, else the quietest (one still rising counts as loud)
        if (std::max(p.env, p.attack) < std::max(best->env, best->attack)) {
            best = &p;
        }
    }
    best->phase = 0, best->step = uint32_t(hz * float(HZ));
    // (rises to level, of 1 << 20, over ~3 ms, then rings out; a string's bass note under 180 Hz: a low string)
    best->env = 0, best->attack = level, best->bar = uint8_t(bar == 0 && hz < 180 ? 2 : bar);
    best->decay = int32_t(65536.f * expf(-32.f / (ring_s * float(RATE))));
    plucks_live_ = true;
}

// Every 512 samples: the levels eased toward the state, gusts and birds, the music's next note.
void Mixer::control()
{
    const AudioState &s = st_;
    if (queued_ >= 0 && (queued_wait_ += CHUNK) > RATE * 3 / 5) {  // (an effect waiting too long is stale: dropped)
        queued_ = -1;
    }
    revs_ += (std::min<int32_t>(255, lvl(s.revs) + flare_) - revs_) / 4;
    flare_ -= (flare_ >> 4) + (flare_ > 0);  // (the catch's flare settling over half a second)
    whine_ += (lvl(s.whine) - whine_) / 3;
    const int32_t load = lvl(s.load), slip = lvl(s.slip);
    // the engine's voice: its revs (idle to redline, a wobble at idle), the cycle's pace, each pipe's ring
    const Layout &L = LAYOUTS[std::min<int>(s.engine_kind, NLAYOUTS - 1)];
    // the engine's upgrades (engine_tier) on top of its kind: ported, it breathes louder and rasps; bigger, it turns
    // lower and rings deeper; a turbo whistles (and blows off) whatever the engine
    const int tier = std::min<int>(s.engine_tier, 3);
    const float deeper = tier >= 2 ? 0.92f : 1.f;
    lope_phase_ += uint32_t(1.4f * float(CHUNK) * float(HZ));
    // (the game's revs start at 0.14, its idle: the engine's own idle there, so a V8 lopes at 650 rpm, not twice that)
    const float r01 = std::clamp((float(revs_) - 36) / (255 - 36), 0.f, 1.f), idle_k = std::max(0.f, 1 - 4 * r01);
    const float under = std::clamp(float(revs_) / 24, 0.f, 1.f);  // (under its idle: stalling, it turns slower and slower)
    const float rpm = (L.idle + (L.red - L.idle) * r01) * deeper * (1 + L.lope * idle_k * float(sine_[lope_phase_ >> 24]) / 32768) * (0.3f + 0.7f * under);
    for (int c = 0; c < L.n; ++c) {
        g_.e_at[c] = uint32_t(uint64_t(L.angle[c]) * 0x100000000ull / 720);
    }
    const float fire = rpm / 60 * float(L.n) / 2;  // firings a second
    g_.e_step = uint32_t(rpm / 120 * float(HZ));   // the cycle: once every two turns
    for (int b = 0; b < 2; ++b) {
        g_.e_res_step[b] = uint32_t(L.res[b] * deeper * (1 + 0.15f * float(revs_) / 255) * float(HZ));
    }
    // each firing rings for about half the time to the next (it overlaps the next at high revs)
    g_.e_decay = int32_t(65536.f * expf(-1.f / (L.decay / fire * float(RATE) * 0.45f)));
    g_.e_body = int32_t(0.35f * float(RATE) / fire);
    g_.e_pulse = 19000 + 13000 * load / 255;  // (idling it is still heard: under a card or the map it must not seem cut)
    g_.e_h2 = 70 + 70 * load / 255;           // (under load the pipe is brighter, on the overrun muffled)
    g_.e_h3 = 16 + 40 * load / 255 + (tier == 1 || tier == 3 ? 36 : 0);  // (a freer exhaust: a rasp)
    g_.e_far = L.far_level;
    g_.e_breath = L.breath * (100 + 25 * std::min(tier, 2)) / 100 * (60 + 195 * load / 255) / 255;
    g_.e_clatter = L.clatter * (200 + 55 * load / 255) / 255 * (255 - revs_ / 2) / 255;  // (a diesel knocks most near idle)
    // the overrun (the throttle shut at speed, the wheels turning the engine): pops in the pipe, more with a freer
    // exhaust; a turbo's blow-off
    load_was_ += (load - load_was_) / 3;
    if (load < 40 && load_was_ - load > 90 && revs_ > 100) {
        overrun_ = 255;
        if (boost_ > 80) {
            bov_ = std::max(bov_, boost_);
        }
    } else if (load < 20 && revs_ > 130) {
        overrun_ = std::max<int32_t>(overrun_, 80);  // (down a hill on a shut throttle: now and then)
    }
    overrun_ = std::max<int32_t>(0, overrun_ - 6);
    bov_ = std::max<int32_t>(0, bov_ - 12);
    g_.e_pops = L.pops ? (L.pops + (tier == 1 || tier == 3 ? 30 : 0)) * overrun_ / 255 : 0;
    const int32_t turbo = L.turbo ? L.turbo + (tier >= 3 ? 800 : 0) : tier >= 3 ? 2800 : 0;
    boost_ += ((turbo ? load * revs_ / 255 : 0) - boost_) / 12;  // (the turbo spools up and down slowly)
    g_.e_turbo = turbo * boost_ / 255;
    g_.e_bov = turbo ? 6000 * bov_ / 255 : 0;
    g_.t_step = uint32_t((2600 + 4200 * float(boost_) / 255) * float(HZ));
    g_.w_step = uint32_t(330 * 16 + 300 * 16 * whine_ / 255) * (HZ / 16);
    // (idling it sits back: the land's sounds come through; cruising under a phrase of music, or in a moment, it sits back further)
    const bool phrase = s.music && (phrase_left_ > 0 || s.music == 4);
    duck_ += ((phrase ? (s.music == 4 ? 140 : 90) * (255 - std::min<int32_t>(255, load * 3 / 2)) / 255 : 0) - duck_) / 8;
    g_.e_amp = amp_ * (290 + 250 * load / 255) / 1000 * (140 + 115 * revs_ / 255) / 255 * (255 - duck_) / 255;
    g_.e_amp = g_.e_amp * (1075 - 742 * revs_ / 255) / 256;  // (the pulses' energy is low at low revs: as loud as the old hum at each)
    g_.e_amp = g_.e_amp * (100 + 6 * tier) / 100;            // (a bigger engine: a little louder)
    g_.e_amp = g_.e_amp * int32_t(64 + 192 * under) / 256;   // (dying: quieter)
    g_.e_miss = lvl(s.miss);
    g_.grit = 1500 + 3500 * load / 255 + 9000 * slip / 255;
    // the bed
    wind_ += (lvl(s.bed ? s.wind : 0) - wind_) / 4, rain_ += (lvl(s.bed ? s.rain : 0) - rain_) / 4;
    birds_ += (lvl(s.bed ? s.birds : 0) - birds_) / 4, crickets_ += (lvl(s.bed ? s.crickets : 0) - crickets_) / 4;
    falls_ += (lvl(s.bed ? s.falls : 0) - falls_) / 4;
    if (--gust_wait_ <= 0) {  // gusts: the wind rises and falls over a few seconds, now and then to a lull
        gust_to_ = next() % 4 == 0 ? 25 + int32_t(next() % 50) : 110 + int32_t(next() % 146);
        gust_wait_ = 110 + int32_t(next() % 300);
    }
    const int32_t gd = gust_to_ - gust_;
    gust_ += gd / 28 + (gd > 0) - (gd < 0);
    g_.w_open = 20 + 52 * gust_ / 255;  // (about 600 Hz in a lull to 2.1 kHz at a gust's height: a whoosh, not a hum)
    if (s.bed && s.land == 0 && !chirps_ && birds_ && int32_t(next() % 1000) < birds_ / 5) {  // a bird: a phrase of 2-5 notes
        chirps_ = 2 + int(next() % 4), note_t_ = 0, gap_ = 0;
        note_len_ = 1700 + int(next() % 1200);
        f0_ = 2600 + next() % 1500, f1_ = 2400 + next() % 1900;
    }
    g_.wind = amp_ * wind_ / 255 * gust_ / 255;
    g_.rain = amp_ * rain_ / 255;
    g_.drops = rain_ * 1760 / 255, g_.drop = amp_ / 3;            // (up to ~80 a second, each as loud in any rain)
    g_.pour = amp_ * std::max<int32_t>(0, rain_ - 150) / 105;     // (a hiss only past 0.6: a downpour)
    g_.birds = amp_ * birds_ / 255;
    g_.crickets = amp_ * crickets_ / 255;
    g_.falls = amp_ * falls_ / 255;
    // the lands' own: the desert's insects by day (a dry buzz swelling and dying away over seconds, now and then
    // still) and a hawk far off now and then; the snow's wind sifting snow in its gusts, whistling thin, a tree creaking
    const int land = s.bed ? s.land : 0;
    if (--bugs_wait_ <= 0) {
        bugs_to_ = next() % 3 == 0 ? 0 : 90 + int32_t(next() % 166), bugs_wait_ = 190 + int32_t(next() % 380);
    }
    bugs_ += (bugs_to_ - bugs_) / 32 + (bugs_to_ > bugs_) - (bugs_to_ < bugs_);
    g_.bugs = land == 1 ? amp_ * birds_ / 255 * bugs_ / 255 : 0;
    g_.sift = land == 2 ? amp_ * wind_ / 255 * gust_ / 255 * gust_ / 255 : 0;
    g_.whistle_step = uint32_t(560 + 2 * gust_) * HZ;  // (rising with the gust)
    if (--land_wait_ <= 0) {
        if (land == 1 && birds_ > 0) {  // (every 45 s to 2 minutes)
            call(CALL_HAWK, 50 + int(next() % 40));
        } else if (land == 2 && wind_ > 0) {  // (every 8 to 25 s; louder in a gust)
            call(CALL_CREAK, 70 + int(gust_ / 2));
        }
        land_wait_ = land == 1 ? 4200 + int32_t(next() % 7000) : 750 + int32_t(next() % 1600);
    }
    // under the tyres, the water, the winch (each eased: no clicks when they start or stop)
    crunch_ += (lvl(s.crunch) - crunch_) / 3;
    slip_ += (slip - slip_) / 3;
    g_.shush = 170 + 230 * slip_ / 255;
    wade_ += (lvl(s.wade) - wade_) / 4;
    reel_ += (lvl(s.reel) - reel_) / 2;
    strain_ += (lvl(s.strain) - strain_) / 3;
    hiss_ += (lvl(s.hiss) - hiss_) / 3;
    pump_ += (lvl(s.pump) - pump_) / 3;
    g_.hiss = amp_ * hiss_ / 255;
    g_.pump = amp_ * pump_ / 255;
    g_.crunch = amp_ * crunch_ / 255;
    g_.wade = amp_ * wade_ / 255;
    g_.click = amp_ * std::min<int32_t>(255, 120 + reel_) / 255 * (reel_ > 4 ? 1 : 0);
    g_.creak = amp_ * std::max<int32_t>(0, strain_ - 140) / 115;
    g_.whine = whine_ * (256 - 77 * strain_ / 255) >> 8;  // (the motor's whine sits back a little as the cable strains: its creak heard)
    if (--slosh_wait_ <= 0) {  // water and mud wobble: a new swell every 50-200 ms
        slosh_to_ = 60 + int32_t(next() % 196), slosh_wait_ = 5 + int32_t(next() % 15);
    }
    slosh_ += (slosh_to_ - slosh_) / 4;
    // the music: phrases of plucked notes on the region's pentatonic scale, sparse (a camp's more often, night's lower and slower)
    g_.music = amp_ * 2 / 7;
    // a run's pulse: a soft beat, 66 to 144 a minute by its pace (a vehicle's speed), an octave under the music's root (eased in and out)
    {
        static const uint16_t ROOT_LOW[4] = {98, 73, 82, 110};
        const int32_t to = s.pulse > 0 ? 256 : 0;
        pulse_gain_ += (to - pulse_gain_) / 16 + (to > pulse_gain_) - (to < pulse_gain_);  // (half a second in or out, down to nothing)
        g_.pulse = g_.music * 9 / 5 * pulse_gain_ / 256;
        g_.pulse_step = uint32_t((66 + 78 * std::clamp(s.pulse, 0.f, 1.f)) / 60 * float(HZ));
        g_.pulse_hz = uint32_t(ROOT_LOW[s.key & 3]) * HZ;
    }
    if (s.music && amp_) {
        static const float ROOT[4] = {196.0f, 146.83f, 164.81f, 220.0f};  // G, D (major); E, A (minor)
        static const int MAJ[5] = {0, 2, 4, 7, 9}, MIN[5] = {0, 3, 5, 7, 10};
        const int key = key_now();
        const int *scale = key < 2 ? MAJ : MIN;
        // (music 5: a swell, a lesser moment: the region's motif at a moment's pace, no tune of the moment's spent)
        const bool night = s.music == 3, camp = s.music == 2, swell = s.music == 5, moment_now = s.music == 4, title = s.music == 6;
        const bool moment = phrase_left_ > 0 ? phrase_slow_ : moment_now || swell;  // (a phrase keeps the pace it began at)
        auto hz_of = [&](int degree, int octave) {
            const int d = std::clamp(degree, 0, 9);
            return ROOT[key] * powf(2.f, float(scale[d % 5] + 12 * (d / 5 + octave)) / 12.f);
        };
        music_wait_ -= CHUNK;
        if (phrase_left_ > 0) {
            if ((phrase_gap_ -= CHUNK) <= 0) {
                static const int STEP[6] = {-2, -1, -1, 1, 1, 2};
                static const int MOTIF[4][4] = {{2, 4, 5, 4}, {5, 4, 2, 0}, {0, 1, 3, 2}, {7, 5, 4, 2}};  // (each region's: a phrase it comes back to)
                // each region's four tunes: sixteen notes in four bars of eight steps (degrees of its scale, -1 a
                // rest; a step 240 ms, 330 at night, 380 in a moment), a bass note on each bar's first beat (an
                // octave below); the odd ones on a struck bar's tone
                struct Tune {
                    int8_t deg[TUNE_LEN];
                    uint8_t len[TUNE_LEN];
                    int8_t bass[TUNE_LEN / 4];
                };
                static const Tune TUNES[4][NTUNES] = {
                    {
                        // pine: walking songs
                        {{4, 2, 0, 2, 4, 4, 4, -1, 5, 4, 2, 4, 2, 1, 0, -1}, {2, 2, 2, 2, 2, 2, 3, 1, 2, 2, 2, 2, 2, 2, 3, 1}, {0, 3, 4, 0}},
                        {{0, 2, 4, 5, 4, 2, 1, 0, 2, 4, 5, 7, 5, 4, 2, 0}, {1, 1, 2, 4, 1, 1, 2, 4, 1, 1, 2, 4, 2, 2, 2, 2}, {0, 4, 3, 0}},
                        {{7, 5, 4, 5, 7, -1, 5, 4, 2, 4, 5, 4, 2, 0, -1, 0}, {2, 1, 1, 4, 3, 1, 2, 2, 2, 1, 1, 4, 3, 1, 2, 2}, {0, 3, 4, 0}},
                        {{2, 2, 4, 2, 1, 0, 1, 2, 4, 4, 5, 7, 5, 4, 2, -1}, {1, 1, 2, 4, 2, 2, 2, 2, 1, 1, 2, 4, 2, 2, 3, 1}, {0, 4, 3, 0}},
                    },
                    {
                        // birches: lilts, three and three and two
                        {{5, 4, 2, 4, 5, 7, 5, -1, 4, 2, 0, 2, 4, 2, 1, 0}, {3, 3, 1, 1, 3, 3, 1, 1, 3, 3, 1, 1, 3, 1, 1, 3}, {0, 3, 4, 0}},
                        {{2, 4, 5, 4, 2, 0, -1, 0, 1, 2, 4, 2, 1, 0, -1, 0}, {3, 3, 1, 1, 3, 3, 1, 1, 3, 3, 1, 1, 3, 3, 1, 1}, {0, 4, 3, 0}},
                        {{4, 5, 7, 5, 4, 2, 4, -1, 2, 4, 5, 4, 2, 1, 0, -1}, {3, 1, 2, 2, 3, 3, 1, 1, 3, 1, 2, 2, 3, 3, 1, 1}, {0, 3, 4, 0}},
                        {{7, 7, 5, 4, 5, 4, 2, -1, 4, 4, 2, 1, 2, 0, -1, 0}, {3, 3, 1, 1, 3, 3, 1, 1, 3, 3, 1, 1, 3, 3, 1, 1}, {4, 3, 0, 0}},
                    },
                    {
                        // mesas: slow calls
                        {{0, 1, 2, 1, 0, 4, 3, -1, 3, 4, 5, 4, 3, 2, 1, 0}, {3, 1, 2, 2, 2, 2, 3, 1, 2, 1, 1, 4, 2, 1, 1, 4}, {0, 3, 1, 0}},
                        {{3, 2, 1, 0, 1, 0, -1, 0, 4, 3, 2, 1, 2, 1, -1, 0}, {2, 1, 1, 4, 2, 4, 1, 1, 2, 1, 1, 4, 2, 4, 1, 1}, {0, 4, 3, 0}},
                        {{5, 4, 3, 4, 5, -1, 4, 3, 2, 3, 4, 3, 2, 1, 0, -1}, {4, 1, 1, 2, 4, 1, 1, 2, 4, 1, 1, 2, 2, 2, 3, 1}, {0, 3, 4, 0}},
                        {{0, 0, 3, 2, 1, 2, 0, -1, 4, 4, 3, 2, 1, 2, 0, -1}, {2, 2, 3, 1, 2, 2, 3, 1, 2, 2, 3, 1, 2, 2, 3, 1}, {0, 1, 3, 0}},
                    },
                    {
                        // snow: laments
                        {{7, 5, 4, 2, 4, 2, 0, -1, 2, 4, 5, 4, 2, 1, 0, -1}, {2, 2, 2, 2, 2, 1, 4, 1, 2, 1, 1, 4, 2, 1, 4, 1}, {0, 2, 3, 0}},
                        {{0, 2, 1, 0, 4, 2, -1, 0, 5, 4, 2, 4, 1, 2, -1, 0}, {2, 1, 1, 4, 2, 1, 1, 4, 2, 1, 1, 4, 2, 1, 1, 4}, {0, 4, 3, 0}},
                        {{5, 7, 5, 4, 2, 4, 2, -1, 1, 2, 4, 2, 1, 0, -1, 0}, {3, 1, 2, 2, 3, 1, 3, 1, 3, 1, 2, 2, 3, 1, 1, 3}, {0, 3, 2, 0}},
                        {{4, 4, 2, 1, 0, 1, 2, -1, 3, 3, 2, 1, 0, -1, -1, 0}, {2, 2, 2, 2, 2, 2, 3, 1, 2, 2, 2, 2, 4, 1, 1, 2}, {0, 2, 3, 0}},
                    },
                };
                int len = 0;
                if (tune_ >= 0) {  // a tune: its next note (or rest), and at each bar's start its bass
                    const Tune &t = TUNES[key][tune_];
                    if (tune_i_ % 4 == 0) {
                        pluck(hz_of(t.bass[tune_i_ / 4], night ? -1 : 0), (58 << 20) / 100, moment ? 3.f : 2.2f);
                    }
                    degree_ = t.deg[tune_i_], len = t.len[tune_i_], ++tune_i_;
                } else if (motif_ >= 0 && motif_ < 4) {
                    degree_ = MOTIF[key][motif_++];
                } else {
                    degree_ = std::clamp(degree_ + STEP[next() % 6], 0, 9);
                }
                if (degree_ >= 0) {
                    const bool bar = tune_ >= 0 && (tune_ & 1);
                    pluck(hz_of(degree_, night ? 0 : 1), ((tune_ >= 0 ? (bar ? 84 : 78) : 60 + int(next() % 41)) << 20) / 100,
                          night ? 2.6f : moment ? 2.4f : bar ? 1.1f : 1.4f + float(next() % 8) * 0.1f, bar);
                } else {
                    degree_ = 2;  // (a rest; the walk goes on from the middle)
                }
                phrase_gap_ = tune_ >= 0 ? RATE * len * (night ? 330 : moment ? 380 : 240) / 1000 : RATE * (night ? 600 + int(next() % 300) : moment ? 420 : 280 + int(next() % 240)) / 1000;
                if (--phrase_left_ == 0) {
                    tune_ = -1;
                    music_wait_ = RATE * (title ? 2 : moment ? 3 : camp ? 4 + int(next() % 6) : night ? 10 + int(next() % 11) : 6 + int(next() % 9));
                }
            }
        } else if (music_wait_ <= 0) {
            phrase_left_ = 3 + int(next() % 4);
            degree_ = int(next() % 3) * 2;  // from the root, the third or the fifth
            motif_ = next() % 2 == 0 ? 0 : -1;  // half the phrases open with the region's own motif
            tune_ = next() % 5 < 2 ? int(next() % NTUNES) : -1, tune_i_ = 0;  // two in five: one of the region's tunes, whole
            phrase_slow_ = moment_now || swell;
            if (moment_now) {  // a moment: the region's tunes in turn, slower, ringing longer
                tune_ = moment_tune_, moment_tune_ = (moment_tune_ + 1) % NTUNES;
            } else if (swell) {  // a swell: the region's motif, slow, and done
                tune_ = -1, motif_ = 0, phrase_left_ = 4;
            } else if (title) {  // the title: every region's tunes back to back, two in each key, round the four and again
                title_key_ = (title_tune_ / 2) % 4, tune_ = (title_tune_ + title_tune_ / 8 * 2) % NTUNES;
                title_tune_ = (title_tune_ + 1) % (4 * NTUNES);
            }
            if (tune_ >= 0) {
                phrase_left_ = TUNE_LEN, motif_ = -1;
            }
            phrase_gap_ = 0;
            if (camp || night || moment) {  // a low root under it, ringing long
                pluck(hz_of(0, -1), ((night ? 55 : 70) << 20) / 100, 3.2f);
                phrase_gap_ = RATE * 2 / 5;
            }
        }
    }
    plucks_live_ = false;
    for (Pluck &p : pluck_) {
        plucks_live_ = plucks_live_ || p.attack > 0 || p.env > 256;
        if (p.attack == 0 && p.env > 0) {
            p.env = int32_t((int64_t(p.env) * p.decay) >> 16);  // (once a chunk: 512 samples is 16 of its 32-sample steps)
            for (int k = 0; k < 15; ++k) {
                p.env = int32_t((int64_t(p.env) * p.decay) >> 16);
            }
        }
    }
}

int32_t Mixer::sample()
{
    int32_t out = 0;
    const int32_t n = int32_t(next() >> 16) - 32768;  // white noise
    // the engine: a firing pulse with grit, the winch's whine over it
    const int32_t e_target = st_.engine && !cranking_ && queued_ != SND_CRANK ? 4096 : 0;  // (held while the starter waits its turn too)
    if (e_gain_ > 0 || e_target > 0) {
        const Layout &L = LAYOUTS[std::min<int>(st_.engine_kind, NLAYOUTS - 1)];
        const uint32_t was = e_cycle_, step = uint32_t(int64_t(g_.e_step) + int64_t(g_.e_step >> 8) * e_jit_);
        e_cycle_ = was + step;
        w_phase_ += g_.w_step;
        const int c = std::min(e_next_, L.n - 1);
        if (uint32_t(g_.e_at[c] - was) < step) {
            // a cylinder fires: a pulse into its bank's pipe (each a little different), a diesel's knock with it, a pop
            // in the pipe now and then on the overrun
            const uint32_t r = next();
            const int b = L.bank[c];
            e_next_ = (c + 1) % L.n;
            e_jit_ = int((r >> 8) % 5) - 2;  // (the next firing a hair early or late)
            if (int32_t(r >> 24) < g_.e_miss) {  // a missed firing: no pulse (the unburnt fuel now and then a pop in the pipe)
                pop_env_ = (r & 3) == 0 ? 16000 : pop_env_;
            } else {
                e_env_[b] = g_.e_pulse * L.var[c] / 255 * int32_t(232 + (r & 31)) / 255;
                e_res_phase_[b] = 0x40000000u, e_since_[b] = 0;  // (its ring from its peak)
                e_clat_ = g_.e_clatter;
                if (g_.e_pops && int32_t(r >> 16 & 255) < g_.e_pops) {
                    pop_env_ = 26000;
                }
            }
        }
        // each pipe rung by its pulses (its 2nd and 3rd harmonics brighten it), the firing's own beat under it; the far
        // pipe a little quieter
        int32_t x = 0;
        for (int b = 0; b < 2; ++b) {
            if (e_env_[b] < 8) {
                continue;
            }
            e_env_[b] = int32_t((int64_t(e_env_[b]) * g_.e_decay) >> 16);
            const uint32_t ph = e_res_phase_[b] += g_.e_res_step[b];
            int32_t y = (int32_t(sine_[ph >> 24]) * e_env_[b] >> 15) + ((int32_t(sine_[(ph * 2) >> 24]) * e_env_[b] >> 15) * g_.e_h2 >> 8) +
                        ((int32_t(sine_[(ph * 3) >> 24]) * e_env_[b] >> 15) * g_.e_h3 >> 8);
            y += ++e_since_[b] < g_.e_body ? e_env_[b] / 3 : -e_env_[b] / 8;
            x += b ? y * g_.e_far >> 8 : y;
        }
        // breath (intake and exhaust hiss, low-passed noise), grit when the tyres spin, a diesel's clatter (bright noise, short)
        e_breath_lp_ += ((n * g_.e_breath >> 15) - e_breath_lp_) >> 3;
        x += e_breath_lp_ + ((n & 1) ? g_.grit : -g_.grit) / 3;
        if (e_clat_ > 8) {
            e_hp_ = n - e_hp_ / 2;
            x += (e_hp_ * e_clat_) >> 16;
            e_clat_ -= e_clat_ >> 7;
        }
        if (pop_env_ > 64) {  // a pop: a crack of noise on a thump, gone in a few ms
            x += ((n >> 1) * pop_env_ >> 15) + pop_env_ / 3;
            pop_env_ -= pop_env_ >> 8;
        }
        if (g_.e_turbo > 0) {  // a turbo's whistle, faint
            t_phase_ += g_.t_step;
            x += int32_t(sine_[t_phase_ >> 24]) * g_.e_turbo >> 16;
        }
        if (g_.e_bov > 0) {  // its blow-off as the throttle shuts: a hiss falling away
            bov_lp_ += (n - bov_lp_) >> 2;
            x += ((n - bov_lp_) * g_.e_bov) >> 16;
        }
        e_low_ += (x - e_low_) >> 1;
        const int32_t saw = int32_t(w_phase_ >> 16) - 32768, tri = 2 * (saw < 0 ? -saw : saw) - 32768;
        const int32_t e = ((e_low_ * g_.e_amp) >> 15) + ((tri * g_.whine) >> 8) / 2 * g_.e_amp / 32768;
        e_gain_ += e_gain_ < e_target ? 2 : e_gain_ > e_target ? -2 : 0;
        out += e * e_gain_ >> 12;
    }
    // the effects (two voices), and the land's calls (a voice of their own, under them)
    for (Voice &v : voice_) {
        if (!v.fx) {
            continue;
        }
        const Note &nt = v.fx->notes[v.note];
        if ((v.done & 31) == 0) {
            const uint32_t hz = nt.f0 + uint32_t((int32_t(nt.f1) - int32_t(nt.f0)) * int32_t(v.done) / int32_t(v.frames));
            v.step = uint32_t((uint64_t(hz) * v.tune >> 16) * HZ);
            v.bright = 256 - int32_t(128 * v.done / v.frames);
            v.amp = amp_ * nt.level / 100 * v.gain >> 8;
        }
        v.phase += v.step;
        int32_t x;
        switch (nt.kind) {
        case 1:
            x = (n & 1) ? 22000 : -22000;
            break;
        case 2:  // low noise: a thump's body (about 240 Hz down), and a little of the band over it, heard on a small speaker
            v.lp += (n - v.lp) >> 5, v.lp2 += (n - v.lp2) >> 3;
            x = v.lp * 3 + (v.lp2 - v.lp) * 3 / 4;
            break;
        case 3: {  // a low tone through its 2nd to 4th harmonics (dying away first: the low note stays)
            const uint32_t ph = v.phase;
            const int32_t h = (sine_[(ph * 2) >> 24] * 230 + sine_[(ph * 3) >> 24] * 192 + sine_[(ph * 4) >> 24] * 154) >> 8;
            x = (sine_[ph >> 24] + (h * v.bright >> 8)) / 2;
            break;
        }
        case 4:  // a mid-range hit: noise between about 500 Hz and 2 kHz
            v.lp += (n - v.lp) >> 2, v.lp2 += (v.lp - v.lp2) >> 4;
            x = (v.lp - v.lp2) * 2;
            break;
        case 5:  // a far rumble: noise twice low-passed at about 490 Hz (a third of it over 300 Hz, little over 1 kHz)
            v.lp += (n - v.lp) >> 4, v.lp2 += (v.lp - v.lp2) >> 4;
            x = v.lp2 * 5;
            break;
        case 6:  // a pure tone
            x = sine_[v.phase >> 24];
            break;
        case 7:  // struck metal: the tone, and a partial at 2.75 times it dying away first
            v.phase2 += (v.step >> 2) * 11;
            x = (sine_[v.phase >> 24] * 3 + (sine_[v.phase2 >> 24] * 2 * (v.bright - 128) >> 7)) / 5;
            break;
        case 8:  // a rough tone: a sawtooth, its pitch jittered by the noise, about its note (a grunt, a bleat, a creak)
            v.phase += uint32_t(n * 64);
            x = (int32_t(v.phase >> 16) - 32768) * 3 / 4;
            break;
        default:
            x = sine_[v.phase >> 24] + sine_[(v.phase * 3) >> 24] / 3;
        }
        const uint32_t fade = RATE * 4 / 1000, edge = std::min(v.done, v.frames - 1 - v.done);
        int32_t env = int32_t(std::min<uint32_t>(4096, edge * 4096 / fade)) * int32_t(2 * v.frames - v.done) / int32_t(2 * v.frames);
        bool over = false;
        if (v.cut > 0) {  // cut short: fading out, then the weightier one
            env = env * v.cut / CUT;
            over = --v.cut == 0;
        }
        out += ((x * v.amp) >> 15) * env >> 12;
        if (!over && ++v.done >= v.frames) {
            v.done = 0;
            if (++v.note >= v.fx->count) {
                over = true;
            } else {
                v.frames = std::max<uint32_t>(1, RATE * v.fx->notes[v.note].ms / 1000);
            }
        }
        if (over && &v == &voice_[CALL_VOICE]) {  // (a call over: a nearer one waiting, if any)
            v.fx = nullptr, v.cut = 0;
            if (call_next_ >= 0) {
                start_call(call_next_, call_next_gain_);
                call_next_ = -1;
            }
        } else if (over) {
            if (v.sound == SND_CRANK) {  // (the starter done: the engine catches, its revs flaring)
                cranking_ = false, flare_ = 110;
            }
            v.fx = nullptr, v.cut = 0;
            if (queued_ >= 0) {
                const int q = queued_;
                queued_ = -1;
                start_voice(v, q);
            }
        }
    }
    // the bed: wind (a band of noise, gusting), rain (drops), birds (gliding chirps), crickets (trills)
    const int32_t b_target = st_.bed ? 4096 : 0;
    b_gain_ += b_gain_ < b_target ? 1 : b_gain_ > b_target ? -1 : 0;  // about 85 ms in or out
    b_lp1_ += (n - b_lp1_) >> 3;    // about 1 kHz
    b_lp2_ += (b_lp1_ - b_lp2_) >> 5;  // about 240 Hz
    w_lp1_ += (n - w_lp1_) * g_.w_open >> 8;  // (the wind's top: opening as a gust rises)
    w_lp2_ += (w_lp1_ - w_lp2_) >> 5;         // (its floor, about 240 Hz)
    if (b_gain_) {
        int32_t b = 0;
        if (g_.wind) {
            b += (w_lp1_ - w_lp2_) * g_.wind >> 15;  // (as loud on the whole as the old steady band was)
        }
        if (g_.rain) {  // rain: drops (each a tick and a little ping, ~4 ms), as many as it rains; a hiss only in a downpour
            if (drop_env_ > 0) {
                drop_phase_ += drop_step_;
                b += (((sine_[drop_phase_ >> 24] >> 1) + ((n - b_lp1_) >> 2)) * g_.drop >> 15) * drop_env_ >> 12;
                drop_env_ -= (drop_env_ >> 5) + 1;
            } else if ((chunk_ & 15) == 0 && int32_t(rnd_ & 0xFFFF) < g_.drops) {  // (the next one's chance every 16 samples)
                const uint32_t r = next();
                drop_env_ = 1024 + int32_t(r & 3071), drop_step_ = (1800 + (r >> 12) % 2800) * HZ;  // (near and far, big and small)
            }
            if (g_.pour) {
                b += ((n - b_lp1_) * g_.pour >> 15) / 8;
            }
        }
        if (chirps_) {
            if (gap_ > 0) {
                --gap_;
            } else {
                const uint32_t f = f0_ + uint32_t((int32_t(f1_) - int32_t(f0_)) * note_t_ / note_len_);
                chirp_phase_ += f * HZ;
                const int32_t edge = std::min(note_t_, note_len_ - note_t_), env = std::min<int32_t>(256, edge / 2);
                b += (int32_t(sine_[chirp_phase_ >> 24]) * g_.birds >> 15) * env / 256 / 4;
                if (++note_t_ >= note_len_) {
                    note_t_ = 0, gap_ = 1200 + int(next() % 2400), --chirps_;
                    f0_ = f1_, f1_ = 2400 + next() % 1900;
                }
            }
        }
        if (g_.bugs | g_.sift) {  // (the one or the other: the land's)
            i_lp_ += (n - i_lp_) >> 1;
            const int32_t thin = n - i_lp_;  // (the hiss over ~4 kHz)
            if (g_.bugs) {  // the desert's insects: a dry buzz (the thin hiss pulsing 47 times a second)
                bug_phase_ += 47u * HZ;
                const int32_t p = sine_[bug_phase_ >> 24];
                b += p > 0 ? (thin * g_.bugs >> 15) * p >> 16 : 0;
            } else {  // the snow's: snow sifting in the gusts (the thin hiss), the cold wind's whistle under it
                whistle_phase_ += g_.whistle_step;
                b += (thin * g_.sift >> 15) / 5 + (int32_t(sine_[whistle_phase_ >> 24]) * g_.sift >> 15) / 24;
            }
        }
        if (g_.crickets) {  // three 12 ms pulses of 4.3 kHz every 0.9 s
            cricket_phase_ += 4300u * HZ;
            const uint32_t t = cricket_t_++ % 43200;
            if (t < 3456 && (t / 576) % 2 == 0) {
                b += (int32_t(sine_[cricket_phase_ >> 24]) * g_.crickets >> 15) * 2 / 7;
            }
        }
        if (g_.falls) {  // a falls: a steady roar (the noise's low middle, a little of its hiss over it), surging with the slosh
            b += (((b_lp1_ - b_lp2_) + ((n - b_lp1_) >> 3)) * g_.falls >> 15) * (200 + slosh_ / 3) >> 8;
        }
        out += b * b_gain_ >> 12;
    }
    // under the tyres: by the ground, as loud as they roll
    g_lp1_ += (n - g_lp1_) >> 2;      // about 2 kHz
    g_lp2_ += (g_lp1_ - g_lp2_) >> 4;  // about 480 Hz
    const int32_t hi = n - g_lp1_, band = g_lp1_ - g_lp2_;
    if (g_.crunch) {
        int32_t g = 0;
        // grains: little bursts (stones, the crust of snow), as many as the speed brings
        static const uint8_t RATE_K[8] = {0, 3, 1, 0, 0, 7, 2, 1};
        if (grain_env_ < 64 && int32_t(next() & 0xFFFF) < crunch_ * RATE_K[st_.ground & 7] / 2) {
            grain_env_ = 2048 + int32_t(next() & 2047);
        }
        grain_env_ -= grain_env_ >> 6;
        switch (st_.ground) {
        case 1:  // rock: a crackle of stones
            g = (hi * grain_env_ >> 12) / 2 + band / 16;
            break;
        case 2:  // dirt: a low rumble, a stone now and then
            g = g_lp2_ * 5 / 6 + (hi * grain_env_ >> 12) * 5 / 8;
            break;
        case 3:  // mud: a wet wobble, a suck as a tyre pulls free (a wet pop, then its note falling)
            g = (g_lp2_ * slosh_ >> 8) / 4 + (band * slosh_ >> 8) / 12;
            if (suck_env_ < 64 && int32_t(next() & 0x3FFFF) < crunch_) {
                suck_env_ = pop_ = 4096, suck_step_ = (100 + next() % 50) * HZ;
            }
            break;
        case 4:  // sand: a soft shush (a wobbling band, ~0.5-2 kHz, its top rolled off), swelling as the wheels spin and throw it
            sand_lp_ += (band - sand_lp_) >> 2;
            g = ((sand_lp_ * slosh_ >> 8) * g_.shush >> 8) + hi / 40;
            break;
        case 5:  // snow: a dense crunch
            g = (band * grain_env_ >> 12) * 3 / 4 + hi / 14;
            break;
        case 6:  // ice: a glassy hiss, the odd tick
            g = hi / 9 + (hi * grain_env_ >> 12) / 3;
            break;
        case 7:  // grass: a swish
            g = (band * (128 + slosh_ / 2) >> 8) * 5 / 8;
            break;
        default:
            break;
        }
        out += g * g_.crunch >> 15;
    }
    if (suck_env_ > 0) {  // (the suck's 100-150 Hz heard through its harmonics)
        suck_phase_ += suck_step_;
        suck_step_ -= suck_step_ >> 13;  // falling
        const uint32_t ph = suck_phase_;
        const int32_t s = (sine_[ph >> 24] + ((sine_[(ph * 2) >> 24] * 230 + sine_[(ph * 3) >> 24] * 192 + sine_[(ph * 4) >> 24] * 154) >> 8)) / 2;
        out += (s * (g_.crunch / 2) >> 15) * suck_env_ >> 12;
        suck_env_ -= (suck_env_ >> 12) + 1;
        if (pop_ > 0) {  // (a few ms)
            out += (band * (g_.crunch / 2) >> 15) * pop_ >> 11;
            pop_ -= (pop_ >> 7) + 1;
        }
    }
    if (g_.wade) {  // water at the wheels: a slosh
        out += ((band * slosh_ >> 8) * g_.wade >> 15) / 2 + (hi * g_.wade >> 15) / 16;
    }
    // the winch: a ratchet's clicks while it reels, a creak as the cable strains
    if (g_.click) {
        if (--click_wait_ <= 0) {
            click_env_ = 4096, click_wait_ = RATE / (9 + 22 * reel_ / 255);
        }
    }
    if (click_env_ > 0) {  // (each click ~10 ms: a pawl's clack, not a tick)
        click_phase_ += 2700u * HZ;
        out += ((int32_t(sine_[click_phase_ >> 24]) / 2 + hi / 2) * (g_.click / 4) >> 15) * click_env_ >> 12;
        click_env_ -= (click_env_ >> 7) + 1;
    }
    // the tyres' air: let out, a high hiss; pumped in, a little compressor's buzz thumping with its piston
    if (g_.hiss) {
        out += (hi * g_.hiss >> 15) / 3;
    }
    if (g_.pump) {
        pump_phase_ += 96u * HZ, pump_lfo_ += 19u * HZ;
        const int32_t buzz = int32_t(pump_phase_ >> 16) - 32768, thump = 2560 + (sine_[pump_lfo_ >> 24] >> 5);
        out += ((buzz / 2 + hi / 8) * (g_.pump / 3) >> 15) * thump >> 12;
    }
    if (g_.creak && creak_env_ <= 0 && --creak_wait_ <= 0) {  // stick and slip
        creak_env_ = 4096, creak_step_ = (450 + next() % 400) * HZ, creak_wait_ = 2500 + int32_t(next() % 9000);
    }
    if (creak_env_ > 0) {  // (a groan over the whine: higher than it, and rough)
        creak_phase_ += creak_step_ + (next() & 0xFFFFF);
        const int32_t saw = int32_t(creak_phase_ >> 16) - 32768;
        out += ((saw * (g_.creak / 2)) >> 15) * creak_env_ >> 12;
        creak_env_ -= (creak_env_ >> 12) + 1;
    }
    // the music: a soft drone under it (the key's root and fifth, swelling slowly), up to four plucks ringing
    // over it (a soft tone with a little second and third harmonic; a bass note's strong, to be heard)
    // (a moment: the drone swells; between phrases it sinks to a breath, so the music rests)
    const int32_t d_target = st_.music == 4 || st_.music == 5 || (phrase_slow_ && phrase_left_ > 0) ? 9000 : st_.music ? (phrase_left_ > 0 ? 4096 : 700) : 0;
    drone_gain_ += drone_gain_ < d_target ? 1 : drone_gain_ > d_target ? -1 : 0;  // about 85 ms in or out
    if (drone_gain_ > 0) {
        static const uint32_t ROOT_HZ[4] = {196, 147, 165, 220};
        const uint32_t root = ROOT_HZ[key_now()];
        drone_phase_[0] += root * HZ, drone_phase_[1] += root * 3 / 2 * HZ, swell_ += 1;
        const int32_t sw = 3072 + (sine_[(swell_ >> 14) & 255] >> 5);  // a swell every ~87 s, from half to full
        const int32_t d = (int32_t(sine_[drone_phase_[0] >> 24]) + int32_t(sine_[drone_phase_[1] >> 24]) / 2) * sw >> 12;
        out += (d * (g_.music / 9) >> 15) * drone_gain_ >> 12;
    }
    if (plucks_live_) {
        out += plucks();
    }
    if (g_.pulse) {  // a run's pulse: each beat a thump of the low root, heard through its 2nd to 6th harmonics on a small speaker
        const uint32_t was = pulse_phase_;
        if ((pulse_phase_ += g_.pulse_step) < was) {
            pulse_env_ = 4096, pulse_tone_ = 0;
        }
        if (pulse_env_ > 0) {
            const uint32_t ph = pulse_tone_ += g_.pulse_hz;
            const int32_t s = (sine_[ph >> 24] / 2 + ((sine_[(ph * 2) >> 24] * 230 + sine_[(ph * 3) >> 24] * 230 + sine_[(ph * 4) >> 24] * 192 +
                                                       sine_[(ph * 5) >> 24] * 154 + sine_[(ph * 6) >> 24] * 115) >> 8)) / 3;
            out += (s * g_.pulse >> 15) * pulse_env_ >> 12;
            pulse_env_ -= (pulse_env_ >> 10) + 1;  // (~35 ms)
        }
    }
    // softly limited
    const int32_t a = out < 0 ? -out : out;
    if (a > 20000) {
        const int32_t c = std::min<int32_t>(32000, 20000 + (a - 20000) / 3);
        out = out < 0 ? -c : c;
    }
    return out;
}

// The music's notes ringing out (each its tone), this sample.
int32_t Mixer::plucks()
{
    int32_t out = 0;
    for (Pluck &p : pluck_) {
        if (p.attack > 0) {  // rising
            p.env += p.attack / 144;
            if (p.env >= p.attack) {
                p.env = p.attack, p.attack = 0;
            }
        }
        if (p.env > 256) {
            p.phase += p.step;
            const uint32_t ph = p.phase;
            const int32_t v = p.bar == 1 ? sine_[ph >> 24] * 9 / 10 + sine_[(ph * 4) >> 24] * (p.env >> 12) / 1024  // (the partial dies first)
                              : p.bar == 2 ? (sine_[ph >> 24] + sine_[(ph * 2) >> 24] * 7 / 10 + sine_[(ph * 3) >> 24] / 2 + sine_[(ph * 4) >> 24] * 3 / 10) * 2 / 3
                              : sine_[ph >> 24] + sine_[(ph * 2) >> 24] * 3 / 10 + sine_[(ph * 3) >> 24] / 10;
            out += int32_t((int64_t(v) * (p.env >> 8) >> 12) * g_.music >> 15);
        }
    }
    return out;
}

void Mixer::mix(int16_t *out, int n)
{
    for (int i = 0; i < n; ++i) {
        if (chunk_ == 0) {
            control();
        }
        chunk_ = (chunk_ + 1) % CHUNK;
        out[i] = int16_t(amp_ ? sample() : 0);
    }
}

}  // namespace lampwork
