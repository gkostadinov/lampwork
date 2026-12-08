// SPDX-License-Identifier: Apache-2.0
// The runner's script. One instruction a line, its words separated by spaces; a word starting with '#' starts a
// comment (a '#' inside a word, as in a path, is kept); blank lines and the order of lines don't matter. The CLI writes scripts from JSON scenarios, but they are plain enough to write by
// hand:
//
//     seed 7
//     frames 12s
//     hold 0 4s y=1
//     tap 5s 120 200
//     capture every 2s
//
// Times (<t>) are frame numbers counted from 0 (frame f is the f-th step; it starts f/30 s into the run) or seconds
// with an "s" ("2.5s" is frame 75). Where "end" is allowed it means the last frame run.
//
//   seed <n>                 reset()'s seed (default 1)
//   mode play|demo|bot       play: reset(seed, false); demo: reset(seed, true), the title demo; bot: set_bot(true),
//                            then reset(seed, false): the game's own pilot plays a real run (default play)
//   level <0..2>             Input::level: easy, normal, hard (default 1)
//   frames <t>               how long the run is, 1 frame to 30 minutes (default 300: 10 s); "seconds <s>" too
//   after_demo <t>           first the title demo for this long, on the same object, as a board plays it before a run
//   stop over|never          end the run on the frame over() turns true (default), or play every frame anyway
//   dt <seconds>|jitter      each step's dt (default 1/30: frames and times stay counted at 30 a second): a fixed
//                            one ("0.0667"), or jitter: a board's uneven frame times, fast and slow frames, a stall
//                            of a quarter second and a step of no time, in a fixed order
//   stack measure            step() and render() called on a thread whose stack is painted, and the most each took
//                            reported (report.json's stack; a board's game task has a fixed stack)
//   view frame|panel|both    the captures' pictures: frame, W x H as drawn; panel, doubled with the HUD drawn over it
//                            as a board shows it (default panel)
//   dim <0..32>              the panel's odd rows at dim/32 brightness, a board's dimmed rows (default 32: none)
//   out <dir>                where the run's files go (default lampwork-run; the command line's --out wins)
//   capture <t> [<t> ...]    capture these frames ("end" too)
//   capture every <t>        capture every so often from frame 0 (with no capture lines: frame 0, a quarter, a
//                            half and three quarters of the run, and its end)
//   input <name>=<v> ...     the same every frame: pad, camera, show_speed, module (0 or 1), day (days since 1970)
//   hold <from> <to> <name>=<v> ...
//                            held from frame <from> up to, not including, <to> ("end": to the run's end): x, y (-1..1),
//                            turn (radians a step), absolute, left, right, module_left, module_right (0 or 1),
//                            look=<lx>,<ly> (-1..1 each), or weave=<w> in place of x: steering from side to side,
//                            x = sin(w t), t the frame's time in seconds (frame / 30) and w in radians a second
//                            (-10..10; the bench's scenes weave at 1.2). Where holds overlap, the later line's fields
//                            win.
//   tap <t> <x> <y>          a quick tap at frame pixel x, y, through the HUD as last drawn, as a board takes it: a
//                            menu's row or close button (Input::choice), else a HUD button (Input::button), else the
//                            game's (Input::tap_x, tap_y and the action); with a menu open a tap elsewhere is nothing
//   action <t>               the action, for that frame
//   shake <t>                a shake (the action too, unless the game wants WANT_NO_SHAKE)
//   button <t> <i>           the game's HUD button i (0..3) tapped
//   choice <t> <i>           the menu's row i (0..5) tapped, or -2: closed
//   scanned <t> <colour>     Game::scanned() before that step: 0xRRGGBB, or -1 for none
//   debug <t> <op> <arg>     Game::debug(op, arg) before that step (the report says what it returned)
//   save <t>                 after that frame, save() into save-<frame>.bin in the output directory
//   load <file>              start from a save: resume(seed, blob) instead of reset() (play or bot)
//   roundtrip <t>            after that frame, save(); a fresh game resume()s from it and save()s again (the same
//                            bytes?); then both step and draw the next frame (the same pixels?)
//   tally <t> [<t> ...]      the events counted from the start up to and including these frames (report.json's
//                            events.<name>.by; a run that ends sooner counts what it had)
#include "script.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>

#include <algorithm>
#include <sstream>

#include "lampwork.h"

namespace lampwork {
namespace runner {

namespace {

// A whole number in lo..hi. long long, not long: long is 32 bits on Windows, too few for a seed.
bool parse_int(const std::string &s, long long lo, long long hi, long long *out)
{
    if (s.empty()) {
        return false;
    }
    char *end = nullptr;
    errno = 0;
    const long long v = strtoll(s.c_str(), &end, 0);  // (0x... allowed: colours)
    if (*end || errno == ERANGE || v < lo || v > hi) {
        return false;
    }
    *out = v;
    return true;
}

bool parse_float(const std::string &s, float lo, float hi, float *out)
{
    if (s.empty()) {
        return false;
    }
    char *end = nullptr;
    const double v = strtod(s.c_str(), &end);
    if (*end || !isfinite(v) || v < double(lo) || v > double(hi)) {
        return false;
    }
    *out = float(v);
    return true;
}

bool parse_flag(const std::string &s, bool *out)
{
    if (s == "1" || s == "true" || s == "on") {
        *out = true;
        return true;
    }
    if (s == "0" || s == "false" || s == "off") {
        *out = false;
        return true;
    }
    return false;
}

// A time: a frame number, seconds with an "s", or (allow_end) "end".
bool parse_time(const std::string &s, bool allow_end, int *out)
{
    if (s == "end") {
        *out = END;
        return allow_end;
    }
    if (!s.empty() && s.back() == 's') {
        float sec;
        if (!parse_float(s.substr(0, s.size() - 1), 0, float(MAX_FRAMES) / FPS, &sec)) {
            return false;
        }
        *out = int(lround(double(sec) * FPS));
        return true;
    }
    long long f;
    if (!parse_int(s, 0, MAX_FRAMES, &f)) {
        return false;
    }
    *out = int(f);
    return true;
}

// A hold's name=value.
bool parse_hold_field(const std::string &name, const std::string &v, Hold *h)
{
    if (name == "x" || name == "y") {
        float f;
        if (!parse_float(v, -1, 1, &f)) {
            return false;
        }
        (name == "x" ? h->x : h->y) = f;
        h->fields |= name == "x" ? HOLD_X : HOLD_Y;
        return true;
    }
    if (name == "turn") {
        h->fields |= HOLD_TURN;
        return parse_float(v, -10, 10, &h->turn);
    }
    if (name == "weave") {
        h->fields |= HOLD_WEAVE;
        return parse_float(v, -10, 10, &h->weave);
    }
    if (name == "look") {
        const size_t comma = v.find(',');
        h->fields |= HOLD_LOOK;
        return comma != std::string::npos && parse_float(v.substr(0, comma), -1, 1, &h->look_x) &&
               parse_float(v.substr(comma + 1), -1, 1, &h->look_y);
    }
    struct Flag {
        const char *name;
        uint32_t bit;
        bool Hold::*member;
    };
    static const Flag flags[] = {
        {"absolute", HOLD_ABSOLUTE, &Hold::absolute},
        {"left", HOLD_LEFT, &Hold::left},
        {"right", HOLD_RIGHT, &Hold::right},
        {"module_left", HOLD_MODULE_LEFT, &Hold::module_left},
        {"module_right", HOLD_MODULE_RIGHT, &Hold::module_right},
    };
    for (const Flag &f : flags) {
        if (name == f.name) {
            h->fields |= f.bit;
            return parse_flag(v, &(h->*f.member));
        }
    }
    return false;
}

// An input line's name=value.
bool parse_input_field(const std::string &name, const std::string &v, Script *s)
{
    if (name == "day") {
        long long d;
        if (!parse_int(v, 0, 1000000, &d)) {
            return false;
        }
        s->day = uint32_t(d);
        return true;
    }
    if (name == "pad") {
        return parse_flag(v, &s->pad);
    }
    if (name == "camera") {
        return parse_flag(v, &s->camera);
    }
    if (name == "show_speed") {
        return parse_flag(v, &s->show_speed);
    }
    if (name == "module") {
        return parse_flag(v, &s->module);
    }
    return false;
}

// Sets *error to what went wrong on a line; false, for the parser to return.
bool fail(std::string *error, int line, const std::string &what)
{
    *error = "line " + std::to_string(line) + ": " + what;
    return false;
}

const char *const INSTRUCTIONS = "seed, mode, level, frames, seconds, after_demo, stop, dt, stack, view, dim, out, "
                                 "capture, input, hold, tap, action, shake, button, choice, scanned, debug, save, load, "
                                 "roundtrip, tally";

}  // namespace

const char *mode_name(Mode m)
{
    return m == Mode::DEMO ? "demo" : m == Mode::BOT ? "bot" : "play";
}

bool parse_script(const std::string &text, Script *out, std::string *error)
{
    Script s;
    std::istringstream lines(text);
    std::string raw;
    int n = 0;
    while (std::getline(lines, raw)) {
        ++n;
        // a comment: '#' at the start of a word, so a path such as "saves#1/a.bin" keeps its '#'
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '#' && (i == 0 || raw[i - 1] == ' ' || raw[i - 1] == '\t')) {
                raw.resize(i);
                break;
            }
        }
        std::istringstream words(raw);
        std::vector<std::string> w;
        for (std::string word; words >> word;) {
            w.push_back(word);
        }
        if (w.empty()) {
            continue;
        }
        const std::string &op = w[0];
        const size_t args = w.size() - 1;
        long long v;
        int t;
        if (op == "seed") {
            if (args != 1 || !parse_int(w[1], 0, 0xFFFFFFFFLL, &v)) {
                return fail(error, n, "seed takes a whole number, 0 to 4294967295");
            }
            s.seed = uint32_t(v);
        } else if (op == "mode") {
            if (args != 1 || (w[1] != "play" && w[1] != "demo" && w[1] != "bot")) {
                return fail(error, n, "mode is play, demo or bot");
            }
            s.mode = w[1] == "demo" ? Mode::DEMO : w[1] == "bot" ? Mode::BOT : Mode::PLAY;
        } else if (op == "level") {
            if (args != 1 || !parse_int(w[1], 0, 2, &v)) {
                return fail(error, n, "level is 0, 1 or 2");
            }
            s.level = int(v);
        } else if (op == "frames" || op == "seconds") {
            std::string time = args == 1 ? w[1] : "";
            if (op == "seconds" && !time.empty() && time.back() != 's') {
                time += 's';
            }
            if (args != 1 || !parse_time(time, false, &t) || t < 1) {
                return fail(error, n, op + " takes a time: 1 frame to 30 minutes (\"600\" frames or \"20s\")");
            }
            s.frames = t;
        } else if (op == "after_demo") {
            if (args != 1 || !parse_time(w[1], false, &t)) {
                return fail(error, n, "after_demo takes a time (\"90\" frames or \"3s\")");
            }
            s.after_demo = t;
        } else if (op == "stop") {
            if (args != 1 || (w[1] != "over" && w[1] != "never")) {
                return fail(error, n, "stop is over or never");
            }
            s.stop_on_over = w[1] == "over";
        } else if (op == "dt") {
            float dt = 0;
            if (args == 1 && w[1] == "jitter") {
                s.dt_jitter = true, s.dt = 0;
            } else if (args == 1 && parse_float(w[1], 0, 1, &dt) && dt > 0) {
                s.dt = dt, s.dt_jitter = false;
            } else {
                return fail(error, n, "dt takes seconds, more than 0 and at most 1 (\"0.0667\"), or jitter");
            }
        } else if (op == "stack") {
            if (args != 1 || w[1] != "measure") {
                return fail(error, n, "stack takes measure");
            }
            s.measure_stack = true;
        } else if (op == "view") {
            if (args != 1 || (w[1] != "frame" && w[1] != "panel" && w[1] != "both")) {
                return fail(error, n, "view is frame, panel or both");
            }
            s.view_frame = w[1] != "panel", s.view_panel = w[1] != "frame";
        } else if (op == "dim") {
            if (args != 1 || !parse_int(w[1], 0, 32, &v)) {
                return fail(error, n, "dim is 0 to 32 (32: rows as drawn)");
            }
            s.dim = int(v);
        } else if (op == "out") {
            if (args < 1) {
                return fail(error, n, "out takes a directory");
            }
            const size_t at = raw.find("out") + 3;  // (the rest of the line, spaces and all)
            s.out = raw.substr(raw.find_first_not_of(" \t", at));
            s.out.erase(s.out.find_last_not_of(" \t\r") + 1);
        } else if (op == "capture") {
            if (args == 2 && w[1] == "every") {
                if (!parse_time(w[2], false, &t) || t < 1) {
                    return fail(error, n, "capture every takes a time of at least one frame (\"60\" or \"2s\")");
                }
                s.capture_every = t;
            } else if (args >= 1) {
                for (size_t i = 1; i <= args; ++i) {
                    if (!parse_time(w[i], true, &t)) {
                        return fail(error, n, "capture takes times: frames, seconds (\"2s\") or end; not \"" + w[i] + "\"");
                    }
                    s.captures.push_back(t);
                }
            } else {
                return fail(error, n, "capture takes times, or every <time>");
            }
            s.captures_given = true;
        } else if (op == "tally") {
            if (args < 1) {
                return fail(error, n, "tally takes times: frames or seconds (\"8s\")");
            }
            for (size_t i = 1; i <= args; ++i) {
                if (!parse_time(w[i], false, &t)) {
                    return fail(error, n, "tally takes times: frames or seconds (\"8s\"); not \"" + w[i] + "\"");
                }
                s.tallies.push_back(t);
            }
        } else if (op == "input") {
            if (args < 1) {
                return fail(error, n, "input takes name=value pairs: pad, camera, show_speed, module (0 or 1), day");
            }
            for (size_t i = 1; i <= args; ++i) {
                const size_t eq = w[i].find('=');
                if (eq == std::string::npos || !parse_input_field(w[i].substr(0, eq), w[i].substr(eq + 1), &s)) {
                    return fail(error, n, "input: \"" + w[i] + "\" isn't one of pad, camera, show_speed, module (=0 or 1), day=<n>");
                }
            }
        } else if (op == "hold") {
            Hold h;
            h.line = n;
            if (args < 3 || !parse_time(w[1], false, &h.from) || !parse_time(w[2], true, &h.to)) {
                return fail(error, n, "hold takes <from> <to> name=value ... (to may be end)");
            }
            if (h.to != END && h.to <= h.from) {
                return fail(error, n, "hold: <to> must come after <from>");
            }
            for (size_t i = 3; i <= args; ++i) {
                const size_t eq = w[i].find('=');
                if (eq == std::string::npos || !parse_hold_field(w[i].substr(0, eq), w[i].substr(eq + 1), &h)) {
                    return fail(error, n, "hold: \"" + w[i] + "\" isn't x, y (-1..1), turn, absolute, left, right, module_left, "
                                "module_right (=0 or 1), look=<lx>,<ly> or weave=<w> (-10..10)");
                }
            }
            if ((h.fields & HOLD_X) && (h.fields & HOLD_WEAVE)) {
                return fail(error, n, "hold: x and weave both set x: give one");
            }
            s.holds.push_back(h);
        } else {
            struct Kind {
                const char *name;
                Cue cue;
                size_t args;
                const char *usage;
            };
            static const Kind kinds[] = {
                {"tap", Cue::TAP, 3, "tap <t> <x> <y> (frame pixels)"},
                {"action", Cue::ACTION, 1, "action <t>"},
                {"shake", Cue::SHAKE, 1, "shake <t>"},
                {"button", Cue::BUTTON, 2, "button <t> <0..3>"},
                {"choice", Cue::CHOICE, 2, "choice <t> <0..5, or -2: closed>"},
                {"scanned", Cue::SCANNED, 2, "scanned <t> <0xRRGGBB or -1>"},
                {"debug", Cue::DEBUG, 3, "debug <t> <op> <arg>"},
                {"save", Cue::SAVE, 1, "save <t>"},
                {"roundtrip", Cue::ROUNDTRIP, 1, "roundtrip <t>"},
            };
            const Kind *kind = nullptr;
            for (const Kind &k : kinds) {
                if (op == k.name) {
                    kind = &k;
                }
            }
            if (op == "load") {
                if (args < 1) {
                    return fail(error, n, "load takes a file: a save to resume() from");
                }
                s.load = raw.substr(raw.find_first_not_of(" \t", raw.find("load") + 4));
                s.load.erase(s.load.find_last_not_of(" \t\r") + 1);
                continue;
            }
            if (!kind) {
                return fail(error, n, "unknown instruction \"" + op + "\" (known: " + INSTRUCTIONS + ")");
            }
            Once o;
            o.cue = kind->cue, o.line = n;
            if (args != kind->args || !parse_time(w[1], false, &o.frame)) {
                return fail(error, n, std::string("expected ") + kind->usage);
            }
            long long a = 0, b = 0;
            bool ok = true;
            switch (kind->cue) {
            case Cue::TAP:
                ok = parse_int(w[2], 0, W - 1, &a) && parse_int(w[3], 0, H - 1, &b);
                break;
            case Cue::BUTTON:
                ok = parse_int(w[2], 0, HUD_BUTTONS - 1, &a);
                break;
            case Cue::CHOICE:
                ok = parse_int(w[2], -2, MENU_ROWS - 1, &a) && a != -1;
                break;
            case Cue::SCANNED:
                ok = parse_int(w[2], -1, 0xFFFFFF, &a);
                break;
            case Cue::DEBUG:
                ok = parse_int(w[2], -2147483647LL, 2147483647LL, &a) && parse_int(w[3], -2147483647LL, 2147483647LL, &b);
                break;
            default:
                break;
            }
            if (!ok) {
                std::string what = std::string("expected ") + kind->usage;
                if (kind->cue == Cue::TAP) {
                    what += ", within the " + std::to_string(W) + " x " + std::to_string(H) + " frame";
                }
                return fail(error, n, what);
            }
            o.a = int(a), o.b = int(b);
            s.once.push_back(o);
        }
    }

    // what depends on the run's length, once every line is read
    for (const Hold &h : s.holds) {
        if (h.from >= s.frames) {
            return fail(error, h.line, "hold starts at frame " + std::to_string(h.from) + ", after the run's " +
                        std::to_string(s.frames) + " frames");
        }
    }
    for (const Once &o : s.once) {
        if (o.frame >= s.frames) {
            return fail(error, o.line, "frame " + std::to_string(o.frame) + " is after the run's " + std::to_string(s.frames) +
                        " frames (the last is " + std::to_string(s.frames - 1) + ")");
        }
    }
    for (int c : s.captures) {
        if (c >= s.frames) {
            *error = "capture at frame " + std::to_string(c) + " is after the run's " + std::to_string(s.frames) +
                     " frames (the last is " + std::to_string(s.frames - 1) + "; \"end\" is the last frame run)";
            return false;
        }
    }
    if (!s.load.empty() && s.mode == Mode::DEMO) {
        *error = "load starts a played run: mode play or bot, not demo";
        return false;
    }
    if (capture_frames(s).size() > size_t(MAX_CAPTURES)) {
        *error = "too many captures: at most " + std::to_string(MAX_CAPTURES) + " a run";
        return false;
    }
    *out = s;
    return true;
}

std::vector<int> capture_frames(const Script &s)
{
    std::vector<int> f;
    bool end = false;
    if (!s.captures_given) {
        f = {0, s.frames / 4, s.frames / 2, s.frames * 3 / 4};
        end = true;
    }
    for (int c : s.captures) {
        if (c == END) {
            end = true;
        } else {
            f.push_back(c);
        }
    }
    if (s.capture_every > 0) {
        for (int c = 0; c < s.frames && f.size() <= size_t(MAX_CAPTURES); c += s.capture_every) {
            f.push_back(c);
        }
    }
    std::sort(f.begin(), f.end());
    f.erase(std::unique(f.begin(), f.end()), f.end());
    if (end) {
        f.push_back(END);  // (the runner skips it when the last frame run was captured already)
    }
    return f;
}

}  // namespace runner
}  // namespace lampwork
