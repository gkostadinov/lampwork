// SPDX-License-Identifier: Apache-2.0
// Lampwork: a software 3D game engine for the ESP32, in plain C++17 with standard headers only, so it also builds and
// runs on a desktop. A game (the Game interface below) draws each frame into a W x H RGB565 buffer; the host shows the
// frame, draws the HUD and cards the game describes, and supplies input, sound output, save storage and a clock.
#pragma once

#include <stdint.h>

#include <memory>

namespace lampwork {

// The frame's size in pixels, fixed when the engine is built: 240 x 240 unless the build defines LAMPWORK_FRAME_W
// and LAMPWORK_FRAME_H (16 to 1024 each, the width even). The engine, the game and the host must all be built with the
// same values. The reference board, an ESP-Mosaico, shows the 240 x 240 frame doubled on its 480 x 480 panel.
#ifndef LAMPWORK_FRAME_W
#define LAMPWORK_FRAME_W 240
#endif
#ifndef LAMPWORK_FRAME_H
#define LAMPWORK_FRAME_H 240
#endif
constexpr int W = LAMPWORK_FRAME_W, H = LAMPWORK_FRAME_H;
static_assert(W >= 16 && W <= 1024 && H >= 16 && H <= 1024, "LAMPWORK_FRAME_W and LAMPWORK_FRAME_H: 16 to 1024 pixels");
static_assert(W % 2 == 0, "the frame's width (LAMPWORK_FRAME_W) must be even: the sky stores two pixels at a time");

// What happened during a step, for sounds and haptics (take_events()). Each sounds as its SND_X says (lampwork_audio.h).
// For a game's own moments: a checkpoint, a gate or a small goal EV_PICKUP (a bright blip); a level, a lap or a big
// goal EV_LEVEL (four notes rising); a penalty, a miss or damage EV_HIT (a knock); the game's own action, something
// lit or switched on, a refill EV_POWER (a long rising sweep); running low EV_WARN (two beeps).
enum : uint32_t {
    EV_PICKUP = 1u << 0,  // something picked up: a shard, an orb, a ring
    EV_HIT = 1u << 1,     // damage
    EV_LEVEL = 1u << 2,   // a level or a lap done
    EV_OVER = 1u << 3,    // the game ended
    EV_POWER = 1u << 4,   // the game's action (a flare), a refill
    EV_WARN = 1u << 5,    // running low (oil, time, height)
    // Progress worth keeping now: the host saves the game's blob (save()). The one event that is not a sound: every
    // other EV_X is 1 << SND_X (lampwork_audio.h), and bit 6 is SND_START, which a host plays itself as a run starts.
    EV_SAVE = 1u << 6,
    EV_SPLASH = 1u << 7,  // into water
    EV_CLUNK = 1u << 8,   // metal on metal: a hook on, a winch let go, a stake driven
    EV_THUD = 1u << 9,    // a hard landing
    EV_DISCOVER = 1u << 10,  // a place found (with EV_LEVEL or EV_PICKUP for hosts that know only those)
    EV_FANFARE = 1u << 11,   // a big step: a course run, a place opened up, a new vehicle (with EV_LEVEL)
    EV_SHIMMER = 1u << 12,   // a treasure found (with EV_LEVEL)
    EV_THUNDER = 1u << 13,   // thunder: a storm's lightning heard
    EV_RUMBLE = 1u << 14,    // the thunder far off (with EV_THUNDER): a low rumble, not a crack (alone: a storm still coming)
    EV_STAR = 1u << 15,      // a falling star came down (with EV_POWER for hosts that know only that)
    EV_RADIO = 1u << 16,     // a radio call (with EV_POWER)
    EV_WRECK = 1u << 17,     // the vehicle wrecked: its engine dies (a clank)
    EV_CRANK = 1u << 18,     // the engine started again (the starter, then its catch): fuel back after running dry, a repair
    EV_AHEAD = 1u << 19,     // a run's flag passed ahead of the ghost raced (with EV_PICKUP)
    EV_BEHIND = 1u << 20,    // a run's flag passed behind the ghost (with EV_PICKUP)
    EV_CALL = 1u << 21,      // an animal heard: its call, or one bolting (Hud::call, Hud::call_level)
};

// The player's input for a step, which the host fills from what it has
// (touch, a tilt sensor, keys, a game controller). Steering in -1..1 (x right,
// y forward or up the screen) from a finger, a stick or a tilt (the device's
// top tilted back towards the player is up, in every game), a turn of the
// device itself (a gyroscope: radians this step, + right) and the game's one
// action (a tap, a shake, a button) for this step.
// absolute: x and y come from a position the player holds (a tilt: level is
// the middle), rather than a drag's push. left, right: held down (a finger on
// that half of the screen, or an add-on's button: flippers); shake: the device
// was shaken (a nudge).
// button: one of the game's own HUD buttons was tapped (its index, else -1);
// choice: a row of the game's menu was tapped (its index; -2: closed).
// module: an add-on with two buttons is fitted (on the reference board, its
// Interaction module); module_left, module_right: its buttons held (a game
// that asks for WANT_PEDALS gets no action from them).
// look: a finger is dragged while the tilt steers, look_x, look_y from where
// it went down (-1..1, x right, y up), for a game that asks for
// WANT_DRAG_LOOK (it looks around; x and y stay the tilt's).
struct Input {
    float x = 0, y = 0, turn = 0;
    bool action = false, absolute = false, left = false, right = false, shake = false;
    int button = -1, choice = -1;
    bool module = false, module_left = false, module_right = false;
    bool look = false;
    float look_x = 0, look_y = 0;
    int tap_x = -1, tap_y = -1;  // a quick tap anywhere (even one that isn't the action, with two thumbs): where it was, in the frame's pixels (-1: none)
    bool pad = false;            // a game controller is connected (its R1 is the action: prompts say so)
    bool camera = false;         // the host has a camera to take a colour from (Hud::scan asks for one)
    bool show_speed = false;     // the player wants the speed shown (a setting, off at first): a game with one draws it
    uint8_t level = 1;           // the player's level, in a game that has them: 0 easy, 1 normal, 2 hard
    uint32_t day = 0;            // today, as days since 1970 (UTC); 0 while the host doesn't know the date
};

// What a game asks of the controls (Game::wants()).
enum : uint32_t {
    WANT_PEDALS = 1u << 0,     // the module's buttons (Input::module) are its pedals: held, never the action
    WANT_DRAG_LOOK = 1u << 1,  // with the tilt steering, a drag looks around (Input::look)
    WANT_TWO_THUMBS = 1u << 2, // by touch: a thumb on the left half steers (x), one on the right is the pedal (y)
    WANT_NO_SHAKE = 1u << 3,   // a shake is never the action (bumps would be)
};

// Small pictures a host may draw beside a card's rows and on the HUD's buttons (its own pixel art, by these names).
// The default HUD (lampwork_hud.h) draws none of them yet.
enum Icon : uint8_t {
    ICON_NONE, ICON_ENGINE, ICON_TYRE, ICON_SPRING, ICON_LOCK, ICON_HOOK, ICON_WATER, ICON_CAN, ICON_LAMP, ICON_SHIELD, ICON_CRATE,
    ICON_PAINT, ICON_TRUCK, ICON_JOB, ICON_WRENCH, ICON_SIGN, ICON_MOON, ICON_BOOK, ICON_CAMERA, ICON_PAW, ICON_FLAG, ICON_PEAK,
    ICON_PIN, ICON_COIN, ICON_CLOSE, ICON_BACK, ICON_NEXT, ICON_COG, ICON_ZOOM_IN, ICON_ZOOM_OUT, ICON_TENT, ICON_STAKE, ICON_TREE, ICON_HOUSE, ICON_ARCH, ICON_COUNT
};

// A game's own buttons, in a row along the bottom (toggles light up when on).
constexpr int HUD_BUTTONS = 4;
struct HudButton {
    // Empty: not shown. Up to 11 bytes, but the row is the frame's width: with the default HUD about 6 small
    // characters fit on each of four buttons on a 240-pixel frame, 9 on each of three (a longer label is cut short
    // with an ellipsis).
    char label[12] = "";
    bool on = false;
    uint8_t icon = ICON_NONE;  // (not drawn by the default HUD yet: Icon)
};

// A card the host shows over the frame while it is open (a garage, a job
// board): a title, a line or two, up to six rows (each its words and a
// note on the right; a row not enabled is shown but can't be tapped) and a
// way out. The game changes seq whenever its words change. A row may also have
// a picture, a second line saying what it is for, a paint chip (swatch: 0xRRGGBB
// with the top byte set) and pips (tiers: low nibble how many, high how many there are).
// A toast (Hud::toast) shown while the card is open takes the body's place for its
// moment (the title's, when there is no body), so the rows never move under a finger.
constexpr int MENU_ROWS = 6;
struct Menu {
    uint32_t seq = 0;
    bool open = false;
    char title[32] = "", body[160] = "";
    int rows = 0;
    char row[MENU_ROWS][40] = {}, note[MENU_ROWS][20] = {};
    bool enabled[MENU_ROWS] = {};
    char close[16] = "Close";
    uint8_t icon[MENU_ROWS] = {};  // (not drawn by the default HUD yet: Icon)
    char sub[MENU_ROWS][48] = {};
    uint32_t swatch[MENU_ROWS] = {};
    uint8_t pips[MENU_ROWS] = {};
    uint8_t title_icon = ICON_NONE;
    bool plain[MENU_ROWS] = {};  // a row that tells, not a button: drawn flat at full strength, never pressed
};

// A mark on the map, drawn by the host over the game's map (sharp, its picture in a badge, its name beside it).
struct MapMark {
    int16_t x = 0, y = 0;                    // panel pixels: twice the frame's (0..2W, 0..2H), as the reference board shows it
    uint8_t icon = ICON_NONE, tone = 0;      // tone: 0 known, 1 done, 2 the job's, 3 the pin, 4 not yet visited, 5 a camp, 6 a base
    // (one opened again), 7 a run's start, not yet run
    char name[24] = "";                      // empty: no label
};
constexpr int MAP_MARKS = 40;

// Hud::ground: what the tyres (or feet) are on, for their crunch.
enum : uint8_t { GROUND_NONE, GROUND_ROCK, GROUND_DIRT, GROUND_MUD, GROUND_SAND, GROUND_SNOW, GROUND_ICE, GROUND_GRASS };
// Hud::music: the music's mood. MUSIC_MOMENT: a summit's view, a goal reached; MUSIC_SWELL: a lesser moment on the
// way; MUSIC_TITLE: the title's, its tunes round the keys (a host's own, for its title screen).
enum : uint8_t { MUSIC_NONE, MUSIC_LAND, MUSIC_CAMP, MUSIC_NIGHT, MUSIC_MOMENT, MUSIC_SWELL, MUSIC_TITLE };
// Hud::ambient_land: whose sound bed: the woods' birds, the desert's insects (and a hawk), the snow's cold wind.
enum : uint8_t { BED_WOODS, BED_DESERT, BED_SNOW };

// The game's HUD, which the host draws over the frame.
struct Hud {
    int score = 0;
    int lifetime = 0;              // a game that never ends: all it has earned (its Best, as spending lowers the score); else 0
    bool no_score = false;         // the game keeps no score: the default HUD shows neither it nor its Best
    float meter = 1;               // 0..1
    uint32_t meter_color = 0xFFFFFF;
    // "Oil", "Shield", "Time"; empty or null: no meter. A pointer, not a copy: the host may draw the Hud after the
    // next step, from another thread, so point at text that stays (a string literal, a game's own constant).
    const char *meter_name = "";
    // A second meter under the first, shown when named.
    float meter2 = 1;
    uint32_t meter2_color = 0xFFFFFF;
    const char *meter2_name = "";  // (as meter_name)
    int stage = 0;                 // how far into its difficulty a run is (0: the game has no stages)
    char line[64] = "";            // a short status: "Depth 2 · 3 of 6 shards"
    HudButton button[HUD_BUTTONS];  // the game's own buttons (Input::button)
    char toast[96] = "";            // a short message shown for a moment when toast_seq changes (two lines at most)
    float night = 0;                // 0 day .. 1 night: the HUD's light parts dimmed so they don't glare
    float hiss = 0, pump = 0;       // the tyres' air: being let out, being pumped in (0..1, their sounds)
    bool quiet = false;             // the HUD stands back (a reveal): only a message over the view
    bool scan = false;              // the game wants a colour from the host's camera: the host shows its view, then calls scanned()
    float cargo = -1;               // a load carried: its worth 0..1 (-1: none), for a host's own gauge; the default HUD draws none
    MapMark map_mark[MAP_MARKS];    // the map's marks (with map), map_marks of them
    int map_marks = 0;
    int16_t map_truck_x = -1, map_truck_y = 0;  // the player's vehicle on the map (MapMark's panel pixels; -1: off it), and its heading
    float map_truck_yaw = 0;                    // (0: up the map, radians clockwise)
    uint32_t toast_seq = 0;
    // A running engine (a vehicle's): its revs and load, 0..1, which the host
    // sounds through its Mixer while the game is played (-1: none); with a
    // winch motor's whine and the grit of spinning tyres, 0..1.
    float engine = -1, engine_load = 0, engine_whine = 0, engine_slip = 0;
    // Its firings missed, 0..1: the fuel all but gone (a stumble), the engine coughing as it stalls (below its idle,
    // engine falling to 0 before it is -1).
    float engine_miss = 0;
    // Which engine the vehicle has, packed: bits 0-2 its voice (lampwork_audio.h's AudioState::engine_kind, 0..5;
    // 6 and 7 sound as 5), bits 3-4 its upgrades (AudioState::engine_tier, 0..3): kind | tier << 3.
    uint8_t engine_kind = 0;
    // How near the vehicle is to rolling over, 0..1 (say, its worst lean, roll or pitch from 24 degrees to 38, or its
    // weight shifting off one side's wheels before they lift), for the host's warning lights; 0 for a game without one.
    float tip = 0;
    bool reversing = false;  // the vehicle driven backwards (its reversing lamps lit)
    float speed = 0;         // how fast it goes, m/s (0: stopped, or no vehicle): a host may pause a game set down with its vehicle stopped
    float jolt = 0;          // the vehicle shaken (rough ground, a knock, a landing), 0..1, for the host's rumble
    float thud = 0;          // this step's landing (EV_THUD), how hard, 0..1 (by its air time or its blow): a rumble motor's strength
    // The world's sound bed while the game is played, 0..1 each: wind (with its
    // gusts), rain, birds (the day's small life: the woods' birds, the desert's
    // insects), crickets (night); and whose bed (BED_WOODS, BED_DESERT, BED_SNOW:
    // lampwork_audio.h's AudioState::land); a falls roaring, by how near it is.
    float ambient_wind = 0, ambient_rain = 0, ambient_birds = 0, ambient_crickets = 0;
    uint8_t ambient_land = 0;
    float ambient_falls = 0;
    // An animal heard this step (EV_CALL): its call or its bolting (lampwork_audio.h's Call) and how near, 0..1 (1 within
    // 18 m, about 0.18 at 100 m).
    uint8_t call = 0;
    float call_level = 0;
    // Round the vehicle, 0..1: its tyres rolling (crunch) and on what (ground: GROUND_ROCK ... GROUND_GRASS),
    // water at the wheels, a winch reeling and its cable's strain; the music's mood (MUSIC_NONE, MUSIC_LAND the
    // open land, MUSIC_CAMP, MUSIC_NIGHT, MUSIC_MOMENT, MUSIC_SWELL, MUSIC_TITLE) and key (whose tunes, 0..3).
    float crunch = 0, wade = 0, reel = 0, strain = 0;
    uint8_t ground = 0, music = 0, key = 0;
    // A run under way (a timed course, say): the music's soft bass pulse, its pace by the vehicle's speed (0 none;
    // else 0.01 stopped .. 1 at its top speed).
    float pulse = 0;
    // A view the game wants seen bare (a summit's, say), 0..1: past 0.5 the host hides its words, meters and
    // buttons (a tap anywhere is then the game's tap), and shows title large across the lower frame with
    // subtitle under it, when given.
    float cinematic = 0;
    char title[32] = "", subtitle[48] = "";
    // A full-screen map is up: every finger drags it (Input::look, even with two thumbs), the buttons are its own.
    bool map = false;
};

// A game, as a host drives it: reset() (or resume()) starts a run; then each frame step() and render(), with hud(),
// menu() and take_events() saying what to show and play.
class Game {
public:
    virtual ~Game() = default;
    // A new run; demo: it plays itself, for the title screen (and never ends).
    virtual void reset(uint32_t seed, bool demo) = 0;
    virtual void step(float dt, const Input &in) = 0;  // dt in seconds
    // Draws the frame: W x H pixels, RGB565 in native byte order. The frame must be 4-byte aligned, and W must be
    // even (the sky stores two pixels at a time, as one 32-bit word).
    virtual void render(uint16_t *frame) = 0;
    // The HUD for this frame. The host may pass the same Hud every frame, as the last call left it: a game sets every
    // field it uses, and reads none it has not set in this call.
    virtual void hud(Hud *out) const = 0;
    // Why the game ended, for the game-over card.
    virtual const char *ending() const = 0;
    // A developer's shortcut, which the host offers its own way (a key on a desktop, a remote call to a device): op
    // and arg are the game's own; true when it did something.
    virtual bool debug(int op, int arg)
    {
        (void)op, (void)arg;
        return false;
    }
    // The frame is drawn column-major (x * H + y): see lampwork_common.h.
    virtual bool transposed() const
    {
        return false;
    }
    // What the game asks of the controls (WANT_*).
    virtual uint32_t wants() const
    {
        return 0;
    }
    // A card to show over the frame (nullptr or not open: none).
    virtual const Menu *menu() const
    {
        return nullptr;
    }
    // Asked after step(): render() would draw the frame it drew last (a card or a map up, nothing behind it
    // moving), so the host may keep that one.
    virtual bool still() const
    {
        return false;
    }
    // Progress kept between runs: the game's blob (at most capacity bytes;
    // returns its size, 0: nothing to keep), and back (after reset(), for a
    // played run; false: not taken, the run starts afresh).
    virtual int save(uint8_t *, int) const
    {
        return 0;
    }
    virtual bool load(const uint8_t *, int)
    {
        return false;
    }
    // A played run going on from a save: as reset(seed, false) then load(), but a game may set up only what the
    // save asks for (say, only the land the save is in, made once, not the first land on the way). false: the save
    // not taken, a new run.
    virtual bool resume(uint32_t seed, const uint8_t *save, int size)
    {
        reset(seed, false);
        return load(save, size);
    }
    // How much of the game is done, per mille (-1: the game doesn't keep count).
    virtual int progress() const
    {
        return -1;
    }
    // The colour the host's camera took for Hud::scan (0xRRGGBB), or -1: none (put away, no camera).
    virtual void scanned(int32_t) {}
    // Where drawing time went since the last call, when a clock is set (tuning).
    virtual void profile(char *out, int capacity)
    {
        if (capacity > 0) {
            out[0] = 0;
        }
    }
    // A developer's readout of state the HUD doesn't show, for tools: space-separated key=value pairs, each value a
    // number or a word, e.g. "x=12.5 z=-3.0 speed=4.1 stars=2 mode=climb" (at most capacity bytes with its end). The
    // runner records it with each capture and at the end of a run, prints it under the contact sheet's tiles, and a
    // scenario's expectations can test it ({"inspect": "speed", "op": ">", "value": 3, "at": "2s"}). Called between
    // frames; a host need not call it. The runner gives it 256 bytes and cuts a longer readout there, and the sheet
    // shows about three lines of it (some 160 characters): put the keys that matter most first.
    virtual void inspect(char *out, int capacity) const
    {
        if (capacity > 0) {
            out[0] = 0;
        }
    }
    bool over() const
    {
        return over_;
    }
    int score() const
    {
        return score_;
    }
    uint32_t take_events()
    {
        const uint32_t e = events_;
        events_ = 0;
        return e;
    }
    // Tests and tuning: the title screen's pilot plays a real run, one that
    // ends as a played run does (a demo never ends). Call before reset(). A
    // game without such a pilot ignores it.
    void set_bot(bool on)
    {
        bot_ = on;
    }

protected:
    bool over_ = false, demo_ = false, bot_ = false;
    int score_ = 0;
    uint32_t events_ = 0;
};

// A size x size thumbnail: the frame's centre (2 * size square) box-filtered 2:1.
void thumbnail(const uint16_t *frame, bool transposed, uint16_t *out, int size);
// A microsecond clock for profile() (the host sets it; none: no profiling).
extern int64_t (*clock_us)();

}  // namespace lampwork
