// SPDX-License-Identifier: Apache-2.0
// The headless runner (runner.h): plays a script (script.cpp) at a fixed dt of 1/30 s, every frame stepped, rendered
// and its HUD drawn as a board would, with no clock, so the same build and script give the same frames. Into the
// output directory it writes:
//   - report.json: the game, the script's settings, how the run went (frames, over() and when, ending(), score), HUD
//     samples at each capture and at the end, events (and their tallies), taps and calls, step and render times,
//     allocations in step() and render() (and where the first one after the first second came from), each capture's
//     colours, what render() drew (the engine's draw counters) and from it an estimate of a board's time, and
//     warnings;
//   - frame-<f>.png (the frame as drawn) and panel-<f>.png (doubled, with the HUD) per capture, as the script's view
//     asks;
//   - sheet.png: the captures side by side, each labelled with its time in the engine's own font;
//   - frames.txt: a 64-bit FNV-1a hash of each frame as drawn (before the HUD), one a line, in frame order;
//   - save-<f>.bin for each save the script asks for.
// A crash (a fault, an abort) is reported on stderr as "crash: SIGSEGV in step() at frame 61" before the process
// dies as it would have, so the command line can say where without a debugger.
#include "runner.h"

#include <ctype.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__unix__) || defined(__APPLE__)
#define LAMPWORK_POSIX 1
#include <unistd.h>
#else
#define LAMPWORK_POSIX 0
#endif
#if defined(__has_include)
#if __has_include(<execinfo.h>) && __has_include(<dlfcn.h>)
#define LAMPWORK_CALL_STACK 1
#include <dlfcn.h>
#include <execinfo.h>
#endif
#endif
#ifndef LAMPWORK_CALL_STACK
#define LAMPWORK_CALL_STACK 0
#endif
// Under AddressSanitizer a function's locals may live in its fake stack, not the thread's: dead_stack() asks it whether
// an address is poisoned too.
#if defined(__SANITIZE_ADDRESS__)
#define LAMPWORK_ASAN 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
#define LAMPWORK_ASAN 1
#endif
#endif
#ifndef LAMPWORK_ASAN
#define LAMPWORK_ASAN 0
#endif
#if LAMPWORK_ASAN
#include <sanitizer/asan_interface.h>
#endif
// The frame of the function it is written in (GCC, Clang), for dead_stack(); else none, and no such check.
#if defined(__GNUC__) || defined(__clang__)
#define LAMPWORK_FRAME() __builtin_frame_address(0)
#else
#define LAMPWORK_FRAME() static_cast<void *>(nullptr)
#endif

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "json.h"
#include "lampwork_common.h"
#include "lampwork_hud.h"
#include "png.h"
#include "script.h"
#include "stack_probe.h"

namespace lampwork {
namespace runner {

AllocCounter allocs;

int call_stack(void **frames, int capacity)
{
#if LAMPWORK_CALL_STACK
    return backtrace(frames, capacity);
#else
    (void)frames, (void)capacity;
    return 0;
#endif
}

namespace {

constexpr float DT = 1.0f / FPS;
constexpr size_t PROBE_STACK = 256 * 1024;  // the stack step() and render() get when it is measured
constexpr int SAVE_CAPACITY = 64 * 1024;  // the most a save() may write
constexpr size_t FIRST_FRAMES = 5;        // frames listed for each allocation
constexpr size_t EVENT_FRAMES = 1000;     // frames listed for each event (its first ones: half a minute's, every frame)
constexpr int HASH_FLUSH = 30;            // frames.txt is flushed this often (a crash loses at most this many)
constexpr int SHEET_TILES = 24;           // the most captures on the contact sheet
constexpr int SHEET_LABEL = 13;           // the height of a line of words on it
constexpr int SHEET_INSPECT = 3;          // the most lines of a game's inspect() under a tile
constexpr uint16_t SHEET_BG = 0x18E4;     // its background
constexpr int INSPECT_CAP = 256;          // the capacity Game::inspect() is given
constexpr uintptr_t DEAD_STACK = 64 * 1024;  // how far below its caller a returned call's frame is looked for

const char *const EVENT_NAMES[] = {
    "EV_PICKUP", "EV_HIT", "EV_LEVEL", "EV_OVER", "EV_POWER", "EV_WARN", "EV_SAVE", "EV_SPLASH",
    "EV_CLUNK", "EV_THUD", "EV_DISCOVER", "EV_FANFARE", "EV_SHIMMER", "EV_THUNDER", "EV_RUMBLE", "EV_STAR",
    "EV_RADIO", "EV_WRECK", "EV_CRANK", "EV_AHEAD", "EV_BEHIND", "EV_CALL",
};
static_assert(sizeof(EVENT_NAMES) / sizeof(EVENT_NAMES[0]) == 22 && EV_CALL == 1u << 21, "one name per EV_* bit");

std::string event_name(int bit)
{
    return bit < 22 ? EVENT_NAMES[bit] : "EV_BIT" + std::to_string(bit);
}

const char *const WANT_NAMES[] = {"WANT_PEDALS", "WANT_DRAG_LOOK", "WANT_TWO_THUMBS", "WANT_NO_SHAKE"};

// Whether p points at memory a call that has returned had: the stack just under caller's frame (a buffer local to
// hud(), once it has returned to caller), or, under AddressSanitizer, anything it has poisoned (such a buffer in its
// fake stack).
bool dead_stack(const void *p, const void *caller)
{
    const uintptr_t a = reinterpret_cast<uintptr_t>(p), top = reinterpret_cast<uintptr_t>(caller);
    if (caller && a < top && top - a < DEAD_STACK) {
        return true;
    }
#if LAMPWORK_ASAN
    return __asan_region_is_poisoned(const_cast<void *>(p), 1) != nullptr;
#else
    return false;
#endif
}

// Hud's names that point at a returned call's stack (dead_stack()) made "?", before anything reads them: which were
// (bit 0 meter_name, bit 1 meter2_name).
int dead_names(Hud *h, const void *caller)
{
    int dead = 0;
    const char **names[2] = {&h->meter_name, &h->meter2_name};
    for (int i = 0; i < 2; ++i) {
        if (*names[i] && dead_stack(*names[i], caller)) {
            *names[i] = "?", dead |= 1 << i;
        }
    }
    return dead;
}

#if LAMPWORK_STATS
// The board estimate: a frame's milliseconds on an ESP32-S31 board guessed from what render() drew (lampwork::stats),
// BOARD_US_PER_DRAW for each polygon, line, glow and puff and BOARD_US_PER_PIXEL for each pixel they, the sky and the
// dots wrote (a dot's own call is not weighed: no board measurement prices it yet). Fitted by least squares through
// zero (no weight below zero) to five of Ridgeback 0.4.0's scenes: rough board times from its notes (22.5 to 38 ms,
// the highest peaks) against the desktop's counts. 5.6 ms RMS on those five, but about 8.7 ms on a scene left out of
// the fit, no closer than their mean (7.5 ms), and it puts Ridgeback's 38 ms summit views at 25 to 30 ms. A draw
// weighs as much as 450 pixels because the board runs a game's code from PSRAM, where every call is slow. A rough
// guide to what a frame costs, not a measurement, until it is fitted again to times measured on a chip:
// examples/esp32/bench measures one.
constexpr double BOARD_US_PER_DRAW = 18.3, BOARD_US_PER_PIXEL = 0.041, BOARD_BUDGET_MS = 33;
constexpr size_t BOARD_RANGES = 10;  // the most runs of frames over the budget listed

struct DrawKind {
    const char *name;                 // what drew them
    const char *counters;             // the counters it adds to
    uint32_t Stats::*draws, Stats::*pixels;  // (draws: nullptr where only pixels are counted)
};
const DrawKind DRAW_KINDS[] = {
    {"fill_poly", "polys, poly_px", &Stats::polys, &Stats::poly_px},
    {"tint_poly", "tints, tint_px", &Stats::tints, &Stats::tint_px},
    {"line", "lines, line_px", &Stats::lines, &Stats::line_px},
    {"glow", "glows, glow_px", &Stats::glows, &Stats::glow_px},
    {"dot", "dot_px", nullptr, &Stats::dot_px},
    {"puffs", "puffs, puff_px", &Stats::puffs, &Stats::puff_px},
    {"sky", "sky_px", nullptr, &Stats::sky_px},
    {"outline", "outline_px", nullptr, &Stats::outline_px},
};
constexpr int DRAW_KIND_COUNT = int(sizeof(DRAW_KINDS) / sizeof(DRAW_KINDS[0]));

struct Counter {
    const char *name;
    uint32_t Stats::*field;
};
const Counter COUNTERS[] = {
    {"polys", &Stats::polys}, {"poly_px", &Stats::poly_px}, {"tints", &Stats::tints},
    {"tint_px", &Stats::tint_px}, {"rows", &Stats::rows}, {"glows", &Stats::glows},
    {"glow_px", &Stats::glow_px}, {"lines", &Stats::lines}, {"line_px", &Stats::line_px},
    {"dots", &Stats::dots}, {"dot_px", &Stats::dot_px},
    {"puffs", &Stats::puffs}, {"puff_px", &Stats::puff_px}, {"sky_px", &Stats::sky_px},
    {"outline_px", &Stats::outline_px}, {"meshes", &Stats::meshes}, {"verts", &Stats::verts},
    {"views", &Stats::views}, {"items", &Stats::items},
};
static_assert(sizeof(COUNTERS) / sizeof(COUNTERS[0]) * sizeof(uint32_t) == sizeof(Stats), "every counter reported");

double kind_ms(const Stats &s, const DrawKind &k)
{
    const double draws = k.draws ? double(s.*k.draws) : 0;
    return (draws * BOARD_US_PER_DRAW + double(s.*k.pixels) * BOARD_US_PER_PIXEL) * 1e-3;
}

double board_ms(const Stats &s)
{
    double ms = 0;
    for (const DrawKind &k : DRAW_KINDS) {
        ms += kind_ms(s, k);
    }
    return ms;
}
#endif

// Hud's numbers kept within a range: 0..1 (or -1 for none, where the field allows it).
struct Range {
    const char *name;
    float Hud::*field;
    bool none_ok;  // -1 means none
};
const Range RANGES[] = {
    {"night", &Hud::night, false},
    {"hiss", &Hud::hiss, false},
    {"pump", &Hud::pump, false},
    {"cargo", &Hud::cargo, true},
    {"engine", &Hud::engine, true},
    {"engine_load", &Hud::engine_load, false},
    {"engine_whine", &Hud::engine_whine, false},
    {"engine_slip", &Hud::engine_slip, false},
    {"engine_miss", &Hud::engine_miss, false},
    {"tip", &Hud::tip, false},
    {"jolt", &Hud::jolt, false},
    {"thud", &Hud::thud, false},
    {"ambient_wind", &Hud::ambient_wind, false},
    {"ambient_rain", &Hud::ambient_rain, false},
    {"ambient_birds", &Hud::ambient_birds, false},
    {"ambient_crickets", &Hud::ambient_crickets, false},
    {"ambient_falls", &Hud::ambient_falls, false},
    {"call_level", &Hud::call_level, false},
    {"crunch", &Hud::crunch, false},
    {"wade", &Hud::wade, false},
    {"reel", &Hud::reel, false},
    {"strain", &Hud::strain, false},
    {"pulse", &Hud::pulse, false},
    {"cinematic", &Hud::cinematic, false},
};

uint64_t fnv1a(const void *data, size_t n)
{
    const uint8_t *p = static_cast<const uint8_t *>(data);
    uint64_t h = 0xCBF29CE484222325ull;
    for (size_t i = 0; i < n; ++i) {
        h = (h ^ p[i]) * 0x100000001B3ull;
    }
    return h;
}

// A game's fixed-size words, up to their NUL or the array's end.
template <size_t N>
std::string words(const char (&s)[N])
{
    size_t n = 0;
    while (n < N && s[n]) {
        ++n;
    }
    return std::string(s, n);
}

template <size_t N>
bool ended(const char (&s)[N])
{
    return memchr(s, 0, N) != nullptr;
}

std::string hex_color(uint32_t c)
{
    char b[12];
    snprintf(b, sizeof b, "#%06X", unsigned(c & 0xFFFFFF));
    return b;
}

std::string hex565(uint16_t c)
{
    uint8_t p[3];
    rgb888(c, p);
    return hex_color(uint32_t(p[0]) << 16 | uint32_t(p[1]) << 8 | p[2]);
}

std::string fmt(const char *f, double v)
{
    char b[48];
    snprintf(b, sizeof b, f, v);
    return b;
}

// What the game was doing, for a crash's message: set before each of its calls, read by the signal handler.
enum Phase : int { PHASE_RUNNER, PHASE_RESET, PHASE_STEP, PHASE_RENDER, PHASE_HUD, PHASE_SAVE, PHASE_RESUME, PHASE_OTHER };
const char *const PHASE_NAMES[] = {"the runner", "reset()", "step()", "render()", "hud()", "save()", "resume()",
                                   "the game"
                                  };
volatile sig_atomic_t crash_phase = PHASE_RUNNER;
volatile sig_atomic_t crash_frame = -1;
volatile sig_atomic_t crash_demo = 0;  // in the title demo played before the run

void doing(Phase p, int frame)
{
    crash_phase = p, crash_frame = frame;
}

const int CRASH_SIGNALS[] = {SIGSEGV, SIGFPE, SIGILL, SIGABRT,
#ifdef SIGBUS
                             SIGBUS,
#endif
                            };
const char *signal_name(int sig)
{
    switch (sig) {
    case SIGSEGV:
        return "SIGSEGV";
    case SIGFPE:
        return "SIGFPE";
    case SIGILL:
        return "SIGILL";
    case SIGABRT:
        return "SIGABRT";
#ifdef SIGBUS
    case SIGBUS:
        return "SIGBUS";
#endif
    default:
        return "a signal";
    }
}

// Appends s to a message being built in a signal handler (no allocation, no stdio).
void append(char *buf, size_t cap, size_t *n, const char *s)
{
    while (*s && *n + 1 < cap) {
        buf[(*n)++] = *s++;
    }
}

void append_int(char *buf, size_t cap, size_t *n, long v)
{
    char digits[24];
    int k = 0;
    const bool negative = v < 0;
    unsigned long u = negative ? 0ul - static_cast<unsigned long>(v) : static_cast<unsigned long>(v);
    do {
        digits[k++] = char('0' + u % 10);
        u /= 10;
    } while (u && k < 23);
    if (negative) {
        digits[k++] = '-';
    }
    while (k > 0 && *n + 1 < cap) {
        buf[(*n)++] = digits[--k];
    }
}

void crash_message(int sig)
{
    char buf[160];
    size_t n = 0;
    append(buf, sizeof buf, &n, "crash: ");
    append(buf, sizeof buf, &n, signal_name(sig));
    append(buf, sizeof buf, &n, " in ");
    const int phase = crash_phase;
    append(buf, sizeof buf, &n, PHASE_NAMES[phase >= 0 && phase <= PHASE_OTHER ? phase : PHASE_OTHER]);
    if (crash_frame >= 0) {
        append(buf, sizeof buf, &n, " at frame ");
        append_int(buf, sizeof buf, &n, long(crash_frame));
        if (crash_demo) {
            append(buf, sizeof buf, &n, " of the title demo");
        }
    }
    append(buf, sizeof buf, &n, "\n");
#if LAMPWORK_POSIX
    ssize_t written = write(2, buf, n);
    (void)written;
#else
    fwrite(buf, 1, n, stderr);
#endif
}

#if LAMPWORK_POSIX
struct sigaction crash_old[64];

// Says where the game was, then hands the signal to whoever had it before (the default, or a sanitizer that then
// prints its own report): a fault runs its instruction again on return and faults into the old handler; a signal
// that was sent (abort()) is sent again.
void on_crash(int sig, siginfo_t *info, void *)
{
    crash_message(sig);
    sigaction(sig, &crash_old[sig], nullptr);
    if (sig == SIGABRT || !info || info->si_code == SI_USER || info->si_code == SI_QUEUE || info->si_code <= 0) {
        raise(sig);
    }
}

void catch_crashes()
{
    static char alt[64 * 1024];  // (a stack for the handler, unless one is set up: say, by a sanitizer)
    stack_t old;
    if (sigaltstack(nullptr, &old) == 0 && (old.ss_flags & SS_DISABLE)) {
        stack_t ss{};
        ss.ss_sp = alt, ss.ss_size = sizeof alt;
        sigaltstack(&ss, nullptr);
    }
    for (int sig : CRASH_SIGNALS) {
        if (sig <= 0 || sig >= 64) {
            continue;
        }
        struct sigaction sa = {};
        sa.sa_sigaction = on_crash;
        sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        sigaction(sig, &sa, &crash_old[sig]);
    }
}
#else
void on_crash(int sig)
{
    crash_message(sig);
    signal(sig, SIG_DFL);
    raise(sig);
}

void catch_crashes()
{
    for (int sig : CRASH_SIGNALS) {
        signal(sig, on_crash);
    }
}
#endif

// An allocation's call stack, as the report gives it: each return address, with the module it is in and where that
// module was loaded (the command line turns them into functions and lines with atos or addr2line).
struct Where {
    uintptr_t address = 0, base = 0;
    std::string module, symbol;
};

std::vector<Where> resolve_stack(void *const *frames, int n)
{
    std::vector<Where> out;
    for (int i = 0; i < n; ++i) {
        Where w;
        w.address = reinterpret_cast<uintptr_t>(frames[i]);
#if LAMPWORK_CALL_STACK
        Dl_info dl = {};
        if (dladdr(frames[i], &dl)) {
            w.base = reinterpret_cast<uintptr_t>(dl.dli_fbase);
            w.module = dl.dli_fname ? dl.dli_fname : "";
            w.symbol = dl.dli_sname ? dl.dli_sname : "";
        }
#endif
        out.push_back(w);
    }
    return out;
}

std::string hex_address(uintptr_t a)
{
    char b[24];
    snprintf(b, sizeof b, "0x%llx", static_cast<unsigned long long>(a));
    return b;
}

using Clock = std::chrono::steady_clock;
float micros(Clock::time_point a, Clock::time_point b)
{
    return std::chrono::duration<float, std::micro>(b - a).count();
}

// What a host shows of a frame's HUD, kept for the report (the names copied: the game's pointers may not last).
struct Sample {
    int frame = 0;
    bool over = false, end = false;
    Hud hud;
    std::string names[2];
    bool name_null[2] = {false, false};
    bool has_menu = false, toast_shown = false;
    Menu menu;
    std::string inspect;  // Game::inspect()'s readout
    bool inspect_cut = false;  // it filled INSPECT_CAP: what came after was cut off
};

struct Capture : Sample {
    std::string file_frame, file_panel;
    int distinct = 0;
    uint16_t top = 0;
    double top_share = 0;
    std::vector<uint16_t> tile;  // the sheet's picture of it
};

struct Tap {
    int frame, x, y;
    const char *as;  // choice, button, game or nothing
    int index;
};

struct Call {  // debug() and scanned()
    int frame, a, b;
    bool debug, done;
};

struct SaveMade {
    int frame, size;
    std::string file;
};

struct Roundtrip {
    int frame = 0, size = 0, resave_size = 0;
    bool taken = false, resave_same = false, next_checked = false, next_same = false;
};

struct AllocPhase {
    uint64_t count = 0, bytes = 0;
    std::vector<int> frames;
    int last = -1;  // the last frame that allocated
    std::vector<Where> where;  // the first allocation's call stack
    void add(uint64_t c, uint64_t b, int f)
    {
        if (c) {
            count += c, bytes += b, last = f;
            if (frames.size() < FIRST_FRAMES) {
                frames.push_back(f);
            }
        }
    }
};

// A frame's dt: 1/30 s, the script's own, or (jitter) one of a board's uneven frame times: quick and slow frames, a
// stall such as a save to flash makes, and a step of no time, in an order fixed by the frame number.
const float JITTER[] = {
    1.0f / 30, 1.0f / 60, 1.0f / 20, 1.0f / 120, 1.0f / 12, 0.25f, 1.0f / 45, 0.0f, 1.0f / 15, 1.0f / 24, 1.0f / 30, 0.1f,
};
float dt_for(const Script &s, int f)
{
    if (s.dt_jitter) {
        uint32_t h = uint32_t(f) * 2654435761u;
        h ^= h >> 15;
        return JITTER[h % (sizeof(JITTER) / sizeof(JITTER[0]))];
    }
    return s.dt > 0 ? s.dt : DT;
}

// The game's calls, as the stack probe makes them (a function and its arguments).
struct StepCall {
    Game *game;
    float dt;
    const Input *in;
};
void call_step(void *p)
{
    const StepCall &c = *static_cast<const StepCall *>(p);
    c.game->step(c.dt, *c.in);
}
struct RenderCall {
    Game *game;
    uint16_t *frame;
};
void call_render(void *p)
{
    const RenderCall &c = *static_cast<const RenderCall *>(p);
    c.game->render(c.frame);
}

struct Warning {
    std::string kind, detail;
    int first = 0, count = 0;
};

bool earlier(const Warning *a, const Warning *b)
{
    return a->first < b->first;
}

class Run {
public:
    Run(const Script &s, const GameInfo &info, const std::string &dir) : s_(s), info_(info), dir_(dir) {}
    bool play();  // false: a file couldn't be read or written (error())
    bool write_report();
    const std::string &error() const
    {
        return error_;
    }
    void summary(FILE *out) const;

private:
    Input input_for(int f);
    void tap(Input &in, const Once &o);
    void calls_before(Game &g, int f);
    bool after_frame(Game &g, int f);
    void step_fresh(const Input &in, float dt, uint64_t hash);
    void traced(AllocPhase &a);
    void check_hud(int f, const void *caller);
    void check_menu(const Menu *m, int f);
    void sample(Game &g, int f, Sample *out) const;
    bool capture(Game &g, int f, bool end);
    bool write_sheet();
    void words_at(std::vector<uint16_t> *sheet, int sw, int x, int y, const std::string &text, uint16_t color,
                  int lines = 1);
    bool write_file(const std::string &name, const void *data, size_t n);
    void warn(const std::string &key, const char *kind, int f, const std::string &detail);
    bool warned(const std::string &key);
    void probed(int call, size_t used, int f)  // a call's stack use (0 step, 1 render)
    {
        if (used > stack_[call]) {
            stack_[call] = used, stack_frame_[call] = f;
        }
    }
    void write_sample(Json &j, const Sample &s) const;
    std::string path(const std::string &name) const
    {
        return (std::filesystem::path(dir_) / name).string();
    }

    const Script &s_;
    const GameInfo &info_;
    std::string dir_, error_;
    bool transposed_ = false;
    uint32_t wants_ = 0;
    Input base_;
    std::vector<uint16_t> frame_ = std::vector<uint16_t>(size_t(W) * H), painted_ = frame_, scratch_ = frame_;
    Hud hud_;
    HudPainter painter_;
    bool menu_open_ = false;  // at the last draw (taps then hit its rows)
    std::vector<uint8_t> rgb_;
    std::vector<uint32_t> counts_ = std::vector<uint32_t>(65536);

    int frames_run_ = 0, over_frame_ = -1, score_ = 0, progress_ = -1;
    std::string ending_;
    bool load_taken_ = false;
    int load_size_ = 0;
    std::vector<Capture> captures_;
    Sample end_;
    int events_[32] = {};
    std::vector<int> event_first_[32];
    std::map<int, std::vector<int>> tallied_;  // a tally's frame: the events counted up to it
    std::vector<Tap> taps_;
    std::vector<Call> calls_;
    std::vector<SaveMade> saves_;
    std::vector<Roundtrip> roundtrips_;
    std::unique_ptr<Game> fresh_;  // a roundtrip's game, a frame behind its check
    std::vector<float> step_us_, render_us_, hud_us_;
#if LAMPWORK_STATS
    std::vector<Stats> drawn_;  // each frame's draw counters
#endif
    AllocPhase alloc_[2][2];  // [step, render][first second, the rest]
    std::map<std::string, Warning> warnings_;
    StackProbe probe_;
    bool probed_ = false;  // step() and render() called on the probe's thread
    size_t stack_[2] = {0, 0};  // the most stack step() and render() took
    int stack_frame_[2] = {-1, -1};  // and when
    const char *name_ptr_[2] = {nullptr, nullptr};
    std::string name_text_[2];
};

Input Run::input_for(int f)
{
    Input in = base_;
    for (const Hold &h : s_.holds) {
        if (f < h.from || (h.to != END && f >= h.to)) {
            continue;
        }
        if (h.fields & HOLD_X) {
            in.x = h.x;
        }
        if (h.fields & HOLD_WEAVE) {
            const float t = float(f) * DT;  // (worked out as the bench's scenes work it out: the same x)
            in.x = sinf(t * h.weave);
        }
        if (h.fields & HOLD_Y) {
            in.y = h.y;
        }
        if (h.fields & HOLD_TURN) {
            in.turn = h.turn;
        }
        if (h.fields & HOLD_ABSOLUTE) {
            in.absolute = h.absolute;
        }
        if (h.fields & HOLD_LEFT) {
            in.left = h.left;
        }
        if (h.fields & HOLD_RIGHT) {
            in.right = h.right;
        }
        if (h.fields & HOLD_MODULE_LEFT) {
            in.module_left = h.module_left;
        }
        if (h.fields & HOLD_MODULE_RIGHT) {
            in.module_right = h.module_right;
        }
        if (h.fields & HOLD_LOOK) {
            in.look = true, in.look_x = h.look_x, in.look_y = h.look_y;
        }
    }
    for (const Once &o : s_.once) {
        if (o.frame != f) {
            continue;
        }
        switch (o.cue) {
        case Cue::TAP:
            tap(in, o);
            break;
        case Cue::ACTION:
            in.action = true;
            break;
        case Cue::SHAKE:
            in.shake = true;
            in.action = in.action || !(wants_ & WANT_NO_SHAKE);
            break;
        case Cue::BUTTON:
            in.button = o.a;
            break;
        case Cue::CHOICE:
            in.choice = o.a;
            break;
        default:
            break;
        }
    }
    return in;
}

// A tap, as a board's host takes it (lampwork_hud.h): the menu's rows while one is open, else the HUD's buttons, else
// the game's: where it was and the action (with two thumbs, only above the steering band, as the board has it).
void Run::tap(Input &in, const Once &o)
{
    Tap t{o.frame, o.a, o.b, "nothing", -1};
    if (menu_open_) {
        const int r = painter_.menu_row_at(o.a, o.b);
        if (r != -1) {
            in.choice = r, t.as = "choice", t.index = r;
        }
    } else {
        const int b = painter_.button_at(o.a, o.b);
        if (b >= 0) {
            in.button = b, t.as = "button", t.index = b;
        } else {
            in.tap_x = o.a, in.tap_y = o.b, t.as = "game";
            if (!(wants_ & WANT_TWO_THUMBS) || o.b < H * 130 / 480) {
                in.action = true;
            }
        }
    }
    taps_.push_back(t);
}

void Run::calls_before(Game &g, int f)
{
    for (const Once &o : s_.once) {
        if (o.frame != f) {
            continue;
        }
        if (o.cue == Cue::SCANNED) {
            g.scanned(o.a);
            calls_.push_back(Call{f, o.a, 0, false, true});
        } else if (o.cue == Cue::DEBUG) {
            const bool done = g.debug(o.a, o.b);
            calls_.push_back(Call{f, o.a, o.b, true, done});
        }
    }
}

// Saves and roundtrips asked for after frame f.
bool Run::after_frame(Game &g, int f)
{
    for (const Once &o : s_.once) {
        if (o.frame != f || (o.cue != Cue::SAVE && o.cue != Cue::ROUNDTRIP)) {
            continue;
        }
        std::vector<uint8_t> blob(SAVE_CAPACITY);
        doing(PHASE_SAVE, f);
        const int n = std::clamp(g.save(blob.data(), SAVE_CAPACITY), 0, SAVE_CAPACITY);
        doing(PHASE_RUNNER, f);
        if (o.cue == Cue::SAVE) {
            char name[32];
            snprintf(name, sizeof name, "save-%05d.bin", f);
            if (!write_file(name, blob.data(), size_t(n))) {
                return false;
            }
            saves_.push_back(SaveMade{f, n, name});
            continue;
        }
        Roundtrip r;
        r.frame = f, r.size = n;
        fresh_.reset(info_.make());
        if (s_.mode == Mode::BOT) {
            fresh_->set_bot(true);
        }
        doing(PHASE_RESUME, f);
        r.taken = fresh_->resume(s_.seed, blob.data(), n);
        std::vector<uint8_t> again(SAVE_CAPACITY);
        doing(PHASE_SAVE, f);
        r.resave_size = std::clamp(fresh_->save(again.data(), SAVE_CAPACITY), 0, SAVE_CAPACITY);
        doing(PHASE_RUNNER, f);
        r.resave_same = r.resave_size == n && memcmp(blob.data(), again.data(), size_t(n)) == 0;
        roundtrips_.push_back(r);
    }
    return true;
}

// The roundtrip's fresh game steps with the same input and dt as the run's and draws: the same frame as the run's?
void Run::step_fresh(const Input &in, float dt, uint64_t hash)
{
    fresh_->step(dt, in);
    fresh_->take_events();
    fresh_->render(scratch_.data());
    Roundtrip &r = roundtrips_.back();
    r.next_checked = true;
    r.next_same = fnv1a(scratch_.data(), scratch_.size() * 2) == hash;
    fresh_.reset();
}

// Whether the warning is out already (then counted once more).
bool Run::warned(const std::string &key)
{
    auto it = warnings_.find(key);
    if (it == warnings_.end()) {
        return false;
    }
    ++it->second.count;
    return true;
}

void Run::warn(const std::string &key, const char *kind, int f, const std::string &detail)
{
    if (!warned(key)) {
        Warning w;
        w.kind = kind, w.detail = detail, w.first = f, w.count = 1;
        warnings_[key] = w;
    }
}

void Run::check_hud(int f, const void *caller)
{
    const int dead = dead_names(&hud_, caller);
    const Hud &h = hud_;
    // the meters, when shown (named), and the other numbers in 0..1
    const char *names[2] = {h.meter_name, h.meter2_name};
    const float meters[2] = {h.meter, h.meter2};
    static const char *const meter_fields[2] = {"meter", "meter2"};
    for (int i = 0; i < 2; ++i) {
        const std::string field = meter_fields[i];
        if (!isfinite(meters[i])) {
            if (!warned("nan." + field)) {
                warn("nan." + field, "hud_nan", f, "Hud::" + field + " is not a finite number");
            }
        } else if (names[i] && names[i][0] && (meters[i] < 0 || meters[i] > 1) && !warned("range." + field)) {
            warn("range." + field, "hud_range", f, "Hud::" + field + " is " + fmt("%g", double(meters[i])) +
                 ", outside 0..1 (the bar shows it clamped)");
        }
    }
    for (const Range &r : RANGES) {
        const float v = h.*(r.field);
        if (!isfinite(v)) {
            if (!warned(std::string("nan.") + r.name)) {
                warn(std::string("nan.") + r.name, "hud_nan", f, std::string("Hud::") + r.name + " is not a finite number");
            }
        } else if ((v < 0 || v > 1) && !(r.none_ok && v == -1) && !warned(std::string("range.") + r.name)) {
            warn(std::string("range.") + r.name, "hud_range", f, std::string("Hud::") + r.name + " is " +
                 fmt("%g", double(v)) + ", outside 0..1" + (r.none_ok ? " (or -1: none)" : ""));
        }
    }
    const float finite[2] = {h.speed, h.map_truck_yaw};
    static const char *const finite_names[2] = {"speed", "map_truck_yaw"};
    for (int i = 0; i < 2; ++i) {
        if (!isfinite(finite[i]) && !warned(std::string("nan.") + finite_names[i])) {
            warn(std::string("nan.") + finite_names[i], "hud_nan", f, std::string("Hud::") + finite_names[i] +
                 " is not a finite number");
        }
    }
    if ((h.map_marks < 0 || h.map_marks > MAP_MARKS) && !warned("range.map_marks")) {
        warn("range.map_marks", "hud_range", f, "Hud::map_marks is " + std::to_string(h.map_marks) + ", outside 0.." +
             std::to_string(MAP_MARKS));
    }
    // the meters' names: static text, the same pointer frame after frame
    static const char *const name_fields[2] = {"meter_name", "meter2_name"};
    for (int i = 0; i < 2; ++i) {
        const char *p = names[i];
        const std::string field = name_fields[i];
        if (dead >> i & 1) {
            if (!warned("dead." + field)) {
                warn("dead." + field, "hud_name_dangling", f, "Hud::" + field + " points at hud()'s own stack (a "
                     "local buffer), which is gone once hud() returns: a host draws whatever is there by then "
                     "(shown here as \"?\")");
            }
            continue;
        }
        if (!p) {
            if (!warned("null." + field)) {
                warn("null." + field, "hud_name_null", f, "Hud::" + field + " is nullptr: \"\" when there is none");
            }
            continue;
        }
        if (p != name_ptr_[i]) {
            if (name_ptr_[i] && name_text_[i] == p && !warned("unstable." + field)) {
                warn("unstable." + field, "meter_name_unstable", f, "Hud::" + field + " (\"" + name_text_[i] +
                     "\") moved to another address with the same words: it must point at static text, not a buffer "
                     "made each frame");
            }
            name_ptr_[i] = p, name_text_[i] = p;
        }
    }
    // words that fill their whole array, with no NUL to end them
    struct Text {
        const char *name;
        bool ok;
    };
    const Text texts[] = {
        {"line", ended(h.line)},
        {"toast", ended(h.toast)},
        {"title", ended(h.title)},
        {"subtitle", ended(h.subtitle)},
        {"button[0].label", ended(h.button[0].label)},
        {"button[1].label", ended(h.button[1].label)},
        {"button[2].label", ended(h.button[2].label)},
        {"button[3].label", ended(h.button[3].label)},
    };
    for (const Text &t : texts) {
        if (!t.ok && !warned(std::string("text.") + t.name)) {
            warn(std::string("text.") + t.name, "hud_text_unended", f, std::string("Hud::") + t.name +
                 " fills its array with no NUL: hosts may show it cut or read past it");
        }
    }
}

void Run::check_menu(const Menu *m, int f)
{
    if (m && m->open && (m->rows < 0 || m->rows > MENU_ROWS) && !warned("range.menu_rows")) {
        warn("range.menu_rows", "menu_range", f, "Menu::rows is " + std::to_string(m->rows) + ", outside 0.." +
             std::to_string(MENU_ROWS));
    }
}

void Run::sample(Game &g, int f, Sample *out) const
{
    out->frame = f;
    out->over = g.over();
    out->hud = hud_;
    const char *names[2] = {hud_.meter_name, hud_.meter2_name};
    for (int i = 0; i < 2; ++i) {
        out->name_null[i] = names[i] == nullptr;
        out->names[i] = names[i] ? names[i] : "";
    }
    out->hud.meter_name = out->hud.meter2_name = "";  // (the copies above are what the report uses)
    const Menu *m = g.menu();
    out->has_menu = m != nullptr;
    if (m) {
        out->menu = *m;
    }
    out->toast_shown = painter_.toast_shown();
    char text[INSPECT_CAP];
    text[0] = 0;
    g.inspect(text, INSPECT_CAP);
    text[INSPECT_CAP - 1] = 0;  // (one that left no end is cut there)
    out->inspect = text;
    out->inspect_cut = out->inspect.size() >= size_t(INSPECT_CAP - 1);
}

bool Run::write_file(const std::string &name, const void *data, size_t n)
{
    const std::string p = path(name);
    FILE *f = fopen(p.c_str(), "wb");
    const bool ok = f && fwrite(data, 1, n, f) == n;
    if (!f || fclose(f) != 0 || !ok) {
        error_ = "can't write " + p;
        return false;
    }
    return true;
}

bool Run::capture(Game &g, int f, bool end)
{
    Capture c;
    sample(g, f, &c);
    c.end = end;
    char name[32];
    if (s_.view_frame) {
        snprintf(name, sizeof name, "frame-%05d.png", f);
        frame_rgb(frame_.data(), transposed_, 1, 32, &rgb_);
        if (!png_write(path(name), rgb_.data(), W, H, &error_)) {
            return false;
        }
        c.file_frame = name;
    }
    if (s_.view_panel) {
        snprintf(name, sizeof name, "panel-%05d.png", f);
        frame_rgb(painted_.data(), transposed_, 2, s_.dim, &rgb_);
        if (!png_write(path(name), rgb_.data(), 2 * W, 2 * H, &error_)) {
            return false;
        }
        c.file_panel = name;
    }
    // the frame's colours (the game's own pixels, before the HUD)
    std::fill(counts_.begin(), counts_.end(), 0);
    uint32_t most = 0;
    for (uint16_t px : frame_) {
        const uint32_t n = ++counts_[px];
        c.distinct += n == 1;
        if (n > most) {
            most = n, c.top = px;
        }
    }
    c.top_share = double(most) / double(frame_.size());
    c.tile = s_.view_panel ? painted_ : frame_;
    captures_.push_back(std::move(c));
    return true;
}

bool Run::play()
{
    std::unique_ptr<Game> game(info_.make());
    transposed_ = game->transposed();
    wants_ = game->wants();
    base_.level = uint8_t(s_.level);
    base_.pad = s_.pad, base_.camera = s_.camera, base_.show_speed = s_.show_speed, base_.module = s_.module;
    base_.day = s_.day;

    // the title demo first, on the same object, as a board plays it before a run
    if (s_.after_demo > 0) {
        crash_demo = 1;
        doing(PHASE_RESET, 0);
        game->reset(s_.seed, true);
        for (int f = 0; f < s_.after_demo; ++f) {
            doing(PHASE_STEP, f);
            game->step(DT, base_);
            game->take_events();
            doing(PHASE_RENDER, f);
            game->render(frame_.data());
            hud_ = Hud();
            doing(PHASE_HUD, f);
            game->hud(&hud_);
            dead_names(&hud_, LAMPWORK_FRAME());  // (check_hud() says so in the run itself)
            painted_ = frame_;
            painter_.draw(painted_.data(), transposed_, hud_, game->menu(), DT);
        }
        painter_.reset();
        crash_demo = 0;
    }
    if (s_.mode == Mode::BOT) {
        game->set_bot(true);
    }
    if (!s_.load.empty()) {
        FILE *f = fopen(s_.load.c_str(), "rb");
        if (!f) {
            error_ = "can't read the save " + s_.load;
            return false;
        }
        std::vector<uint8_t> blob(SAVE_CAPACITY);
        load_size_ = int(fread(blob.data(), 1, blob.size(), f));
        fclose(f);
        doing(PHASE_RESUME, 0);
        load_taken_ = game->resume(s_.seed, blob.data(), load_size_);
    } else {
        doing(PHASE_RESET, 0);
        game->reset(s_.seed, s_.mode == Mode::DEMO);
    }

    const std::string hashes_path = path("frames.txt");
    FILE *hashes = fopen(hashes_path.c_str(), "w");
    if (!hashes) {
        error_ = "can't write " + hashes_path;
        return false;
    }
    std::vector<char> capture_at(size_t(s_.frames), 0), tally_at(size_t(s_.frames), 0);
    for (int t : s_.tallies) {
        if (t >= 0 && t < s_.frames) {
            tally_at[size_t(t)] = 1;
        }
    }
    bool capture_end = false;
    for (int c : capture_frames(s_)) {
        if (c == END) {
            capture_end = true;
        } else {
            capture_at[size_t(c)] = 1;
        }
    }
    step_us_.reserve(size_t(s_.frames)), render_us_.reserve(size_t(s_.frames)), hud_us_.reserve(size_t(s_.frames));
#if LAMPWORK_STATS
    drawn_.reserve(size_t(s_.frames));
#endif
    probed_ = s_.measure_stack && probe_.start(PROBE_STACK);
    uint64_t last_hash = 0;
    bool ok = true;
    int f = 0;
    while (f < s_.frames) {
        const Input in = input_for(f);
        calls_before(*game, f);
        const int second = f < FPS ? 0 : 1;
        const float dt = dt_for(s_, f);

        uint64_t c0 = allocs.count.load(), b0 = allocs.bytes.load();
        allocs.trace = alloc_[0][second].where.empty();
        allocs.on = true;
        doing(PHASE_STEP, f);
        const Clock::time_point t0 = Clock::now();
        if (probed_) {
            StepCall call{game.get(), dt, &in};
            probed(0, probe_.call(call_step, &call), f);
        } else {
            game->step(dt, in);
        }
        const Clock::time_point t1 = Clock::now();
        allocs.on = false;
        doing(PHASE_RUNNER, f);
        alloc_[0][second].add(allocs.count.load() - c0, allocs.bytes.load() - b0, f);
        traced(alloc_[0][second]);

        const uint32_t ev = game->take_events();
        for (int b = 0; b < 32; ++b) {
            if (ev >> b & 1) {
                ++events_[b];
                if (event_first_[b].size() < EVENT_FRAMES) {
                    event_first_[b].push_back(f);
                }
            }
        }
        if (tally_at[size_t(f)]) {
            tallied_[f] = std::vector<int>(events_, events_ + 32);
        }
        doing(PHASE_OTHER, f);
        const bool still = game->still();

        c0 = allocs.count.load(), b0 = allocs.bytes.load();
        allocs.trace = alloc_[1][second].where.empty();
        allocs.on = true;
        doing(PHASE_RENDER, f);
#if LAMPWORK_STATS
        lampwork::stats = Stats();
#endif
        const Clock::time_point t2 = Clock::now();
        if (probed_) {
            RenderCall call{game.get(), frame_.data()};
            probed(1, probe_.call(call_render, &call), f);
        } else {
            game->render(frame_.data());
        }
        const Clock::time_point t3 = Clock::now();
        allocs.on = false;
#if LAMPWORK_STATS
        drawn_.push_back(lampwork::stats);
#endif
        doing(PHASE_RUNNER, f);
        alloc_[1][second].add(allocs.count.load() - c0, allocs.bytes.load() - b0, f);
        traced(alloc_[1][second]);

        const uint64_t hash = fnv1a(frame_.data(), frame_.size() * 2);
        fprintf(hashes, "%016llx\n", static_cast<unsigned long long>(hash));
        if (f % HASH_FLUSH == HASH_FLUSH - 1) {
            fflush(hashes);
        }
        if (still && f > 0 && hash != last_hash && !warned("still")) {
            warn("still", "still_differs", f, "still() said the frame would be the last one again, but render() drew "
                 "a different one (a host keeping its last frame would show the wrong picture)");
        }
        last_hash = hash;

        hud_ = Hud();
        doing(PHASE_HUD, f);
        game->hud(&hud_);
        check_hud(f, LAMPWORK_FRAME());
        doing(PHASE_OTHER, f);
        const Menu *menu = game->menu();
        doing(PHASE_RUNNER, f);
        check_menu(menu, f);
        painted_ = frame_;
        const Clock::time_point t4 = Clock::now();
        painter_.draw(painted_.data(), transposed_, hud_, menu, dt);
        const Clock::time_point t5 = Clock::now();
        menu_open_ = menu && menu->open;
        step_us_.push_back(micros(t0, t1)), render_us_.push_back(micros(t2, t3)), hud_us_.push_back(micros(t4, t5));

        if (fresh_) {
            doing(PHASE_OTHER, f);
            step_fresh(in, dt, hash);
            doing(PHASE_RUNNER, f);
        }
        if (!after_frame(*game, f)) {
            ok = false;
            break;
        }
        doing(PHASE_OTHER, f);
        const bool over = game->over();
        doing(PHASE_RUNNER, f);
        if (over && over_frame_ < 0) {
            over_frame_ = f;
        }
        if (capture_at[size_t(f)] && !capture(*game, f, false)) {
            ok = false;
            break;
        }
        ++f;
        if (over && s_.stop_on_over) {
            break;
        }
    }
    fclose(hashes);
    frames_run_ = f;
    if (!ok) {
        return false;
    }
    for (int t : s_.tallies) {  // (asked for after the run ended: all there were)
        if (!tallied_.count(t)) {
            tallied_[t] = std::vector<int>(events_, events_ + 32);
        }
    }
    const int last = f - 1;
    if (capture_end) {
        if (!captures_.empty() && captures_.back().frame == last) {
            captures_.back().end = true;
        } else if (!capture(*game, last, true)) {
            return false;
        }
    }
    doing(PHASE_OTHER, last);
    sample(*game, last, &end_);
    end_.end = true;
    score_ = game->score();
    progress_ = game->progress();
    const char *ending = game->ending();
    ending_ = ending ? ending : "";
    doing(PHASE_RUNNER, -1);
    return write_sheet();
}

// Keeps the call stack of a section's first allocation, when this call made it.
void Run::traced(AllocPhase &a)
{
    allocs.trace = false;
    if (allocs.where_n > 0) {
        if (a.where.empty()) {
            a.where = resolve_stack(allocs.where, allocs.where_n);
        }
        allocs.where_n = 0;
    }
}

// Words on the sheet (sw pixels wide), their top left at x, y, in the engine's font, wrapped onto at most lines
// lines: drawn into the scratch frame's top rows, then copied over (at most W wide).
void Run::words_at(std::vector<uint16_t> *sheet, int sw, int x, int y, const std::string &text, uint16_t color,
                   int lines)
{
    std::fill(scratch_.begin(), scratch_.end(), SHEET_BG);
    TextInk ink;
    ink.color = color, ink.edge = TEXT_PLAIN;
    if (lines > 1) {
        draw_text_box(Canvas(scratch_.data(), false), TEXT_SMALL, 1, 2, W - 2, lines, TEXT_LEFT, text.c_str(), ink);
    } else {
        draw_text_fit(Canvas(scratch_.data(), false), TEXT_SMALL, 1, 2, W - 2, TEXT_LEFT, text.c_str(), ink);
    }
    const int sh = int(sheet->size()) / sw, width = std::min(W, sw - x);
    const int rows = SHEET_LABEL + (lines - 1) * text_pitch(TEXT_SMALL);
    for (int r = 0; r < rows && r < H && y + r < sh; ++r) {
        memcpy(&(*sheet)[size_t(y + r) * size_t(sw) + size_t(x)], &scratch_[size_t(r) * W], size_t(width) * 2);
    }
}

// The captures side by side (at most SHEET_TILES, spread over the run), each with its time under it and the game's
// inspect() readout under that (wrapped, as many lines as the longest needs, up to SHEET_INSPECT), and a line saying
// what was run on top. Words are drawn in the engine's font into a frame-sized scratch canvas and copied over.
bool Run::write_sheet()
{
    std::vector<const Capture *> tiles;
    const int n = int(captures_.size());
    const int shown = std::min(n, SHEET_TILES);
    for (int i = 0; i < shown; ++i) {
        tiles.push_back(&captures_[size_t(shown > 1 ? i * (n - 1) / (shown - 1) : 0)]);
    }
    constexpr int GAP = 4, HEAD = 14 + 10;  // (the head: two lines, wrapped)
    constexpr uint16_t INK = 0xE71C, FAINT = 0x9CD3, INSPECT_INK = 0x96FF;
    int lines = 0;  // (the readout's lines under every tile)
    for (const Capture *c : tiles) {
        if (!c->inspect.empty()) {
            lines = std::max(lines, text_lines(TEXT_SMALL, c->inspect.c_str(), W - 2, SHEET_INSPECT));
        }
    }
    const int under = SHEET_LABEL + (lines ? SHEET_LABEL + (lines - 1) * text_pitch(TEXT_SMALL) : 0);
    const int cols = std::max(1, std::min(shown, int(ceil(sqrt(double(std::max(shown, 1)))))));
    const int rows = std::max(1, (shown + cols - 1) / cols);
    const int sw = GAP + cols * (W + GAP), sh = GAP + HEAD + rows * (H + under + GAP);
    std::vector<uint16_t> sheet(size_t(sw) * size_t(sh), SHEET_BG);

    std::string head = std::string(info_.shown_title()) + " \xC2\xB7 seed " + std::to_string(s_.seed) + " \xC2\xB7 " +
                       mode_name(s_.mode) + " \xC2\xB7 " + std::to_string(frames_run_) + " frames";
    if (over_frame_ >= 0) {
        head += " \xC2\xB7 over at " + fmt("%.2fs", double(over_frame_) / FPS);
    }
    words_at(&sheet, sw, GAP, GAP, head, INK, 2);
    for (int i = 0; i < shown; ++i) {
        const Capture &c = *tiles[size_t(i)];
        const int x = GAP + (i % cols) * (W + GAP), y = GAP + HEAD + (i / cols) * (H + under + GAP);
        for (int py = 0; py < H; ++py) {
            uint16_t *row = &sheet[size_t(y + py) * size_t(sw) + size_t(x)];
            for (int px = 0; px < W; ++px) {
                row[px] = c.tile[size_t(at(px, py, transposed_))];
            }
        }
        std::string label = fmt("%.2fs", double(c.frame) / FPS) + " \xC2\xB7 frame " + std::to_string(c.frame);
        if (c.end) {
            label += " \xC2\xB7 end";
        }
        if (c.over) {
            label += " \xC2\xB7 over";
        }
        words_at(&sheet, sw, x, y + H, label, c.over ? FAINT : INK);
        if (lines && !c.inspect.empty()) {
            words_at(&sheet, sw, x, y + H + SHEET_LABEL, c.inspect, INSPECT_INK, lines);
        }
    }
    std::vector<uint8_t> rgb(size_t(sw) * size_t(sh) * 3);
    for (size_t i = 0; i < sheet.size(); ++i) {
        rgb888(sheet[i], &rgb[i * 3]);
    }
    return png_write(path("sheet.png"), rgb.data(), sw, sh, &error_);
}

// Game::inspect()'s readout as key=value pairs, in its order (a key given again: the last value, in the first's place;
// words without "=" are left out). cut: the readout filled its capacity, so its last word, which runs to the end, may
// have been cut short: it is left out too.
std::vector<std::pair<std::string, std::string>> inspected(const std::string &text, bool cut)
{
    std::vector<std::pair<std::string, std::string>> out;
    size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && isspace(static_cast<unsigned char>(text[i]))) {
            ++i;
        }
        size_t end = i;
        while (end < text.size() && !isspace(static_cast<unsigned char>(text[end]))) {
            ++end;
        }
        const size_t eq = text.find('=', i);
        if (eq != std::string::npos && eq > i && eq < end && !(cut && end == text.size())) {
            std::string key = text.substr(i, eq - i), value = text.substr(eq + 1, end - eq - 1);
            auto same = std::find_if(out.begin(), out.end(), [&](const auto & kv) {
                return kv.first == key;
            });
            if (same != out.end()) {
                same->second = std::move(value);
            } else {
                out.emplace_back(std::move(key), std::move(value));
            }
        }
        i = end;
    }
    return out;
}

// A readout's value: a number when it is one written in decimal ("4.1", "-3", "2e3"), else its words.
void inspect_value(Json &j, const std::string &key, const std::string &v)
{
    char *end = nullptr;
    const double d = v.empty() ? 0 : strtod(v.c_str(), &end);
    const bool decimal = !v.empty() && end == v.c_str() + v.size() && isfinite(d) &&
                         v.find_first_not_of("+-.0123456789eE") == std::string::npos;
    if (decimal) {
        j.key(key.c_str());
        j.number(d, 10);
    } else {
        j.field(key.c_str(), v);
    }
}

// A meter's name: its words, or null when the game gave nullptr.
void name_field(Json &j, const char *key, const Sample &s, int i)
{
    j.key(key);
    if (s.name_null[i]) {
        j.null();
    } else {
        j.string(s.names[i]);
    }
}

void Run::write_sample(Json &j, const Sample &s) const
{
    const Hud &h = s.hud;
    j.field("frame", s.frame);
    j.field("seconds", double(s.frame) / FPS);
    j.field("over", s.over);
    j.begin_object("hud");
    j.field("score", h.score);
    j.field("lifetime", h.lifetime);
    j.field("no_score", h.no_score);
    j.field("meter", h.meter);
    j.field("meter_color", hex_color(h.meter_color));
    name_field(j, "meter_name", s, 0);
    j.field("meter2", h.meter2);
    j.field("meter2_color", hex_color(h.meter2_color));
    name_field(j, "meter2_name", s, 1);
    j.field("stage", h.stage);
    j.field("line", words(h.line));
    j.field("toast", words(h.toast));
    j.field("toast_seq", h.toast_seq);
    j.begin_array("buttons");
    for (int i = 0; i < HUD_BUTTONS; ++i) {
        if (h.button[i].label[0]) {
            j.begin_object();
            j.field("index", i);
            j.field("label", words(h.button[i].label));
            j.field("on", h.button[i].on);
            j.field("icon", int(h.button[i].icon));
            j.end_object();
        }
    }
    j.end_array();
    j.field("night", h.night);
    j.field("hiss", h.hiss);
    j.field("pump", h.pump);
    j.field("quiet", h.quiet);
    j.field("scan", h.scan);
    j.field("cargo", h.cargo);
    j.field("map", h.map);
    j.field("map_marks", h.map_marks);
    if (h.map_marks > 0) {
        j.begin_array("marks");
        for (int i = 0; i < std::min(h.map_marks, MAP_MARKS); ++i) {
            const MapMark &m = h.map_mark[i];
            j.begin_object();
            j.field("x", int(m.x)), j.field("y", int(m.y)), j.field("icon", int(m.icon)), j.field("tone", int(m.tone));
            j.field("name", words(m.name));
            j.end_object();
        }
        j.end_array();
    }
    j.field("map_truck_x", int(h.map_truck_x));
    j.field("map_truck_y", int(h.map_truck_y));
    j.field("map_truck_yaw", h.map_truck_yaw);
    j.field("engine", h.engine);
    j.field("engine_load", h.engine_load);
    j.field("engine_whine", h.engine_whine);
    j.field("engine_slip", h.engine_slip);
    j.field("engine_miss", h.engine_miss);
    j.field("engine_kind", int(h.engine_kind));
    j.field("tip", h.tip);
    j.field("reversing", h.reversing);
    j.field("speed", h.speed);
    j.field("jolt", h.jolt);
    j.field("thud", h.thud);
    j.field("ambient_wind", h.ambient_wind);
    j.field("ambient_rain", h.ambient_rain);
    j.field("ambient_birds", h.ambient_birds);
    j.field("ambient_crickets", h.ambient_crickets);
    j.field("ambient_land", int(h.ambient_land));
    j.field("ambient_falls", h.ambient_falls);
    j.field("call", int(h.call));
    j.field("call_level", h.call_level);
    j.field("crunch", h.crunch);
    j.field("wade", h.wade);
    j.field("reel", h.reel);
    j.field("strain", h.strain);
    j.field("ground", int(h.ground));
    j.field("music", int(h.music));
    j.field("key", int(h.key));
    j.field("pulse", h.pulse);
    j.field("cinematic", h.cinematic);
    j.field("title", words(h.title));
    j.field("subtitle", words(h.subtitle));
    j.end_object();
    j.field("toast_shown", s.toast_shown);
    j.field("inspect_text", s.inspect);
    j.field("inspect_cut", s.inspect_cut);
    j.begin_object("inspect");
    for (const auto &kv : inspected(s.inspect, s.inspect_cut)) {
        inspect_value(j, kv.first, kv.second);
    }
    j.end_object();
    if (s.has_menu) {
        const Menu &m = s.menu;
        j.begin_object("menu");
        j.field("open", m.open);
        j.field("seq", m.seq);
        j.field("title", words(m.title));
        j.field("body", words(m.body));
        j.begin_array("rows");
        for (int i = 0; i < std::clamp(m.rows, 0, MENU_ROWS); ++i) {
            j.begin_object();
            j.field("row", words(m.row[i]));
            j.field("note", words(m.note[i]));
            j.field("enabled", m.enabled[i]);
            j.field("plain", m.plain[i]);
            if (m.sub[i][0]) {
                j.field("sub", words(m.sub[i]));
            }
            j.end_object();
        }
        j.end_array();
        j.field("close", words(m.close));
        j.end_object();
    }
}

// p50, p95, max and mean, each with this many significant digits.
void write_times(Json &j, const char *key, std::vector<float> v, int digits = 10)
{
    j.begin_object(key);
    if (v.empty()) {
        j.end_object();
        return;
    }
    std::sort(v.begin(), v.end());
    double sum = 0;
    for (float x : v) {
        sum += double(x);
    }
    const size_t n = v.size();
    j.key("p50"), j.number(double(v[n / 2]), digits);
    j.key("p95"), j.number(double(v[std::min(n - 1, size_t(ceil(0.95 * double(n))) - 1)]), digits);
    j.key("max"), j.number(double(v.back()), digits);
    j.key("mean"), j.number(sum / double(n), digits);
    j.end_object();
}

#if LAMPWORK_STATS
// A counter's p50, p95 and max over the frames (as write_times picks them).
void write_counts(Json &j, const char *key, std::vector<uint32_t> v)
{
    j.begin_object(key);
    if (!v.empty()) {
        std::sort(v.begin(), v.end());
        const size_t n = v.size();
        j.field("p50", v[n / 2]);
        j.field("p95", v[std::min(n - 1, size_t(ceil(0.95 * double(n))) - 1)]);
        j.field("max", v.back());
    }
    j.end_object();
}

// The board estimate's verdict: the frames over the budget, the slowest, and what weighs most in the slowest 5%.
void write_board(Json &j, const std::vector<Stats> &drawn, const std::vector<float> &ms)
{
    j.begin_object("board");
    j.field("budget_ms", BOARD_BUDGET_MS);
    j.field("us_per_draw", BOARD_US_PER_DRAW), j.field("us_per_pixel", BOARD_US_PER_PIXEL);
    j.field("note", "an estimate of each frame's time on an ESP32-S31 board from the counters: a draw (polygon, line, "
            "glow, puff) 18.3 us, a pixel 0.041 us, fitted to five of Ridgeback's scenes against rough board times. "
            "A rough guide, not a measurement: about 9 ms off on a scene left out of the fit, and it puts Ridgeback's "
            "slowest (38 ms) at 25 to 30 ms; examples/esp32/bench measures a chip");
    std::vector<std::pair<int, int>> ranges;
    int over = 0, worst = -1;
    for (size_t f = 0; f < ms.size(); ++f) {
        if (worst < 0 || ms[f] > ms[size_t(worst)]) {
            worst = int(f);
        }
        if (double(ms[f]) <= BOARD_BUDGET_MS) {
            continue;
        }
        ++over;
        if (!ranges.empty() && ranges.back().second == int(f) - 1) {
            ranges.back().second = int(f);
        } else if (ranges.size() < BOARD_RANGES) {
            ranges.emplace_back(int(f), int(f));
        }
    }
    j.field("over", over);
    j.begin_array("over_ranges");  // (the first runs of frames over it, [first, last])
    for (const auto &r : ranges) {
        j.begin_array();
        j.integer(r.first), j.integer(r.second);
        j.end_array();
    }
    j.end_array();
    if (worst >= 0) {
        j.field("worst_frame", worst);
        std::vector<float> sorted = ms;
        std::sort(sorted.begin(), sorted.end());
        const size_t n = sorted.size();
        const float slow = sorted[std::min(n - 1, size_t(ceil(0.95 * double(n))) - 1)];
        double by_kind[DRAW_KIND_COUNT] = {}, all = 0;
        int frames = 0;
        for (size_t f = 0; f < ms.size(); ++f) {
            if (ms[f] < slow) {
                continue;
            }
            ++frames;
            for (int k = 0; k < DRAW_KIND_COUNT; ++k) {
                by_kind[k] += kind_ms(drawn[f], DRAW_KINDS[k]);
            }
        }
        int top = 0;
        for (int k = 0; k < DRAW_KIND_COUNT; ++k) {
            all += by_kind[k];
            top = by_kind[k] > by_kind[top] ? k : top;
        }
        j.begin_object("dominant");  // (over the slowest 5% of frames: at or over the p95)
        j.field("kind", DRAW_KINDS[top].name), j.field("counters", DRAW_KINDS[top].counters);
        j.key("ms"), j.number(by_kind[top] / double(frames), 4);
        j.key("share"), j.number(all > 0 ? by_kind[top] / all : 0.0, 3);
        j.end_object();
    }
    j.end_object();
}
#endif

bool Run::write_report()
{
    Json j;
    j.begin_object();
    j.field("report", "lampwork-run");
    j.field("version", 1);

    j.begin_object("game");
    j.field("id", info_.id);
    j.field("title", info_.shown_title());
    j.field("target", info_.target_id);
    j.field("frame_w", W);
    j.field("frame_h", H);
    j.field("fps", FPS);
    j.field("transposed", transposed_);
    j.begin_array("wants");
    for (int b = 0; b < 4; ++b) {
        if (wants_ >> b & 1) {
            j.string(WANT_NAMES[b]);
        }
    }
    j.end_array();
    j.end_object();

    j.begin_object("script");
    j.field("seed", s_.seed);
    j.field("mode", mode_name(s_.mode));
    j.field("level", s_.level);
    j.field("frames", s_.frames);
    j.field("after_demo", s_.after_demo);
    j.field("stop", s_.stop_on_over ? "over" : "never");
    if (s_.dt_jitter) {
        j.field("dt", "jitter");
    } else {
        j.field("dt", double(s_.dt > 0 ? s_.dt : DT));
    }
    j.field("view", s_.view_frame && s_.view_panel ? "both" : s_.view_frame ? "frame" : "panel");
    j.field("dim", s_.dim);
    j.begin_object("input");
    j.field("pad", s_.pad), j.field("camera", s_.camera), j.field("show_speed", s_.show_speed);
    j.field("module", s_.module), j.field("day", s_.day);
    j.end_object();
    j.field("holds", int(s_.holds.size()));
    j.field("cues", int(s_.once.size()));
    if (!s_.load.empty()) {
        j.begin_object("load");
        j.field("file", s_.load), j.field("size", load_size_), j.field("taken", load_taken_);
        j.end_object();
    }
    j.end_object();

    j.field("frames_run", frames_run_);
    j.field("seconds_run", double(frames_run_) / FPS);
    j.begin_object("over");
    j.field("over", over_frame_ >= 0);
    if (over_frame_ >= 0) {
        j.field("frame", over_frame_);
        j.field("seconds", double(over_frame_) / FPS);
    } else {
        j.key("frame"), j.null();
        j.key("seconds"), j.null();
    }
    j.end_object();
    j.field("ending", ending_);
    j.field("score", score_);
    j.field("progress", progress_);

    j.begin_object("end");
    write_sample(j, end_);
    j.end_object();

    j.begin_array("captures");
    for (const Capture &c : captures_) {
        j.begin_object();
        write_sample(j, c);
        j.field("end", c.end);
        j.begin_object("files");
        if (!c.file_frame.empty()) {
            j.field("frame", c.file_frame);
        }
        if (!c.file_panel.empty()) {
            j.field("panel", c.file_panel);
        }
        j.end_object();
        j.begin_object("colors");
        j.field("distinct", c.distinct);
        j.field("top", hex565(c.top));
        j.field("top_share", c.top_share);
        j.end_object();
        j.end_object();
    }
    j.end_array();
    j.field("sheet", "sheet.png");
    j.field("frames_file", "frames.txt");

    j.begin_object("events");
    for (int b = 0; b < 32; ++b) {
        if (events_[b]) {
            j.begin_object(event_name(b).c_str());
            j.field("count", events_[b]);
            j.begin_array("first");
            for (int f : event_first_[b]) {
                j.integer(f);
            }
            j.end_array();
            if (!tallied_.empty()) {
                j.begin_object("by");
                for (const auto &t : tallied_) {
                    j.field(std::to_string(t.first).c_str(), t.second[size_t(b)]);
                }
                j.end_object();
            }
            j.end_object();
        }
    }
    j.end_object();

    j.begin_array("taps");
    for (const Tap &t : taps_) {
        j.begin_object();
        j.field("frame", t.frame), j.field("x", t.x), j.field("y", t.y), j.field("as", t.as);
        if (t.index != -1) {
            j.field("index", t.index);
        }
        j.end_object();
    }
    j.end_array();
    j.begin_array("calls");
    for (const Call &c : calls_) {
        j.begin_object();
        j.field("frame", c.frame);
        if (c.debug) {
            j.field("debug", true), j.field("op", c.a), j.field("arg", c.b), j.field("done", c.done);
        } else {
            j.field("scanned", c.a);
        }
        j.end_object();
    }
    j.end_array();
    j.begin_array("saves");
    for (const SaveMade &s : saves_) {
        j.begin_object();
        j.field("frame", s.frame), j.field("size", s.size), j.field("file", s.file);
        j.end_object();
    }
    j.end_array();
    j.begin_array("roundtrips");
    for (const Roundtrip &r : roundtrips_) {
        j.begin_object();
        j.field("frame", r.frame), j.field("size", r.size), j.field("taken", r.taken);
        j.field("resave_size", r.resave_size), j.field("resave_same", r.resave_same);
        j.field("next_checked", r.next_checked), j.field("next_same", r.next_same);
        j.end_object();
    }
    j.end_array();

    j.begin_object("timing");
    j.field("note", "microseconds a frame on this desktop: compare runs and games with them, not with a board, "
            "which is many times slower (a board frame has 33 ms in all)");
    write_times(j, "step_us", step_us_);
    write_times(j, "render_us", render_us_);
    write_times(j, "hud_us", hud_us_);
    j.end_object();

    j.begin_object("draw");
#if LAMPWORK_STATS
    j.field("counted", true);
    j.field("note", "what render() drew each frame, as the engine counted it (lampwork::Stats, lampwork_common.h): "
            "each counter's p50, p95 and max over the frames, and from them an estimate of a board's milliseconds");
    j.begin_object("counters");
    std::vector<uint32_t> values(drawn_.size());
    for (const Counter &c : COUNTERS) {
        for (size_t f = 0; f < drawn_.size(); ++f) {
            values[f] = drawn_[f].*c.field;
        }
        write_counts(j, c.name, values);
    }
    j.end_object();
    std::vector<float> ms(drawn_.size());
    for (size_t f = 0; f < drawn_.size(); ++f) {
        ms[f] = float(board_ms(drawn_[f]));
    }
    write_times(j, "board_ms", ms, 4);
    write_board(j, drawn_, ms);
#else
    j.field("counted", false);
    j.field("note", "not counted: the engine was built without its draw counters (the CMake option LAMPWORK_STATS)");
#endif
    j.end_object();

    j.begin_object("allocations");
    j.field("counted", allocs.hooked);
    j.field("note", "operator new calls during step() and render(), in the first second and after it; a board's "
            "game allocates nothing once running");
    static const char *const phases[2] = {"step", "render"};
    for (int p = 0; p < 2; ++p) {
        j.begin_object(phases[p]);
        static const char *const parts[2] = {"first_second", "rest"};
        for (int k = 0; k < 2; ++k) {
            const AllocPhase &a = alloc_[p][k];
            j.begin_object(parts[k]);
            j.field("count", a.count), j.field("bytes", a.bytes);
            if (a.last >= 0) {
                j.field("last", a.last);
            } else {
                j.key("last"), j.null();
            }
            j.begin_array("frames");
            for (int f : a.frames) {
                j.integer(f);
            }
            j.end_array();
            if (!a.where.empty()) {
                j.begin_array("where");  // (the first allocation's call stack, innermost first)
                for (const Where &w : a.where) {
                    j.begin_object();
                    j.field("address", hex_address(w.address)), j.field("base", hex_address(w.base));
                    j.field("module", w.module);
                    if (!w.symbol.empty()) {
                        j.field("symbol", w.symbol);
                    }
                    j.end_object();
                }
                j.end_array();
            }
            j.end_object();
        }
        j.end_object();
    }
    j.end_object();

    j.begin_object("stack");
    j.field("measured", probed_);
    if (probed_) {
        j.field("note", "the most stack step() and render() took, in bytes, on this desktop; a board's 32-bit frames "
                "are smaller, its game task's stack fixed (24 KB on the reference board)");
        j.field("size", uint64_t(probe_.size()));
        static const char *const calls[2] = {"step", "render"};
        for (int c = 0; c < 2; ++c) {
            j.begin_object(calls[c]);
            j.field("peak", uint64_t(stack_[c]));
            j.field("frame", stack_frame_[c]);
            j.end_object();
        }
    } else {
        j.field("note", s_.measure_stack ? "not measured: no stack probe on this platform"
                : "not measured (the script's \"stack measure\" asks for it)");
    }
    j.end_object();

    std::vector<const Warning *> warnings;
    for (const auto &w : warnings_) {
        warnings.push_back(&w.second);
    }
    std::stable_sort(warnings.begin(), warnings.end(), earlier);
    Warning id;
    if (info_.target_id[0] && strcmp(info_.target_id, info_.id) != 0) {
        id.kind = "id_mismatch", id.count = 1;
        id.detail = std::string("LAMPWORK_GAME names the game \"") + info_.id + "\" but lampwork_add_game made it as \"" +
                    info_.target_id + "\": use one id for both";
        warnings.insert(warnings.begin(), &id);
    }
    j.begin_array("warnings");
    for (const Warning *w : warnings) {
        j.begin_object();
        j.field("kind", w->kind), j.field("frame", w->first), j.field("count", w->count), j.field("detail", w->detail);
        j.end_object();
    }
    j.end_array();
    j.end_object();
    return write_file("report.json", j.text().data(), j.text().size());
}

void Run::summary(FILE *out) const
{
    fprintf(out, "%s: %d frames (%.2f s), score %d, ", info_.id, frames_run_, double(frames_run_) / FPS, score_);
    if (over_frame_ >= 0) {
        fprintf(out, "over at frame %d (%s), ", over_frame_, ending_.c_str());
    } else {
        fprintf(out, "not over, ");
    }
    size_t n = warnings_.size() + (info_.target_id[0] && strcmp(info_.target_id, info_.id) != 0 ? 1 : 0);
    fprintf(out, "%zu warning%s; ", n, n == 1 ? "" : "s");
#if LAMPWORK_STATS
    if (!drawn_.empty()) {
        std::vector<float> ms(drawn_.size());
        for (size_t f = 0; f < drawn_.size(); ++f) {
            ms[f] = float(board_ms(drawn_[f]));
        }
        std::sort(ms.begin(), ms.end());
        const double p95 = double(ms[std::min(ms.size() - 1, size_t(ceil(0.95 * double(ms.size()))) - 1)]);
        fprintf(out, "board estimate p95 %.1f ms of %.0f; ", p95, BOARD_BUDGET_MS);
    }
#endif
    fprintf(out, "%s\n", path("report.json").c_str());
}

const char *const USAGE =
    "usage: %s <script> [--out <dir>] [--quiet]\n"
    "       %s --info\n"
    "Plays the game headless as the script says (\"-\": read it from stdin) and writes report.json, the captures'\n"
    "PNGs, sheet.png and frames.txt into the output directory. The script's format is described at the top of\n"
    "tools/runner/script.cpp. Exit status: 0 played, 1 a file couldn't be read or written, 2 bad usage or script.\n";

}  // namespace

int run_main(int argc, char **argv, const GameInfo &info)
{
    const char *me = argc > 0 ? argv[0] : "run";
    const char *script_path = nullptr;
    std::string out;
    bool quiet = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if ((a == "--out" || a == "-o") && i + 1 < argc) {
            out = argv[++i];
        } else if (a == "--quiet" || a == "-q") {
            quiet = true;
        } else if (a == "--info") {
            Json j;
            j.begin_object();
            j.field("id", info.id), j.field("title", info.shown_title()), j.field("target", info.target_id);
            j.field("frame_w", W), j.field("frame_h", H), j.field("fps", FPS), j.field("report_version", 1);
            j.end_object();
            fputs(j.text().c_str(), stdout);
            return 0;
        } else if (a == "--help" || a == "-h") {
            printf(USAGE, me, me);
            return 0;
        } else if (!script_path && (a == "-" || a[0] != '-')) {
            script_path = argv[i];
        } else {
            fprintf(stderr, USAGE, me, me);
            return 2;
        }
    }
    if (!script_path) {
        fprintf(stderr, USAGE, me, me);
        return 2;
    }
    std::string text;
    FILE *f = strcmp(script_path, "-") == 0 ? stdin : fopen(script_path, "rb");
    if (!f) {
        fprintf(stderr, "%s: can't read %s\n", me, script_path);
        return 1;
    }
    char buf[4096];
    for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0;) {
        text.append(buf, n);
    }
    if (f != stdin) {
        fclose(f);
    }
    Script s;
    std::string error;
    if (!parse_script(text, &s, &error)) {
        fprintf(stderr, "%s: %s\n", script_path, error.c_str());
        return 2;
    }
    if (!out.empty()) {
        s.out = out;
    }
    std::error_code ec;
    std::filesystem::create_directories(s.out, ec);
    if (!std::filesystem::is_directory(s.out, ec)) {
        fprintf(stderr, "%s: can't make the output directory %s\n", me, s.out.c_str());
        return 1;
    }
    catch_crashes();
    Run run(s, info, s.out);
    if (!run.play() || !run.write_report()) {
        fprintf(stderr, "%s: %s\n", me, run.error().c_str());
        return 1;
    }
    if (!quiet) {
        run.summary(stdout);
    }
    return 0;
}

}  // namespace runner
}  // namespace lampwork
