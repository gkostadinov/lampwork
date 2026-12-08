// SPDX-License-Identifier: Apache-2.0
// The runner's script: what to play, for how long, with which input and what to capture. A small line-based format,
// internal to the tools (the CLI writes it from a JSON scenario); script.cpp's top comment describes it.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

namespace lampwork {
namespace runner {

constexpr int FPS = 30;              // steps a second: dt is 1/30 s
constexpr int MAX_FRAMES = 54000;    // 30 minutes
constexpr int MAX_CAPTURES = 120;
constexpr int END = -1;              // "end": the last frame run

enum class Mode { PLAY, DEMO, BOT };

// What a hold line sets (a bit each in Hold::fields).
enum : uint32_t {
    HOLD_X = 1u << 0,
    HOLD_Y = 1u << 1,
    HOLD_TURN = 1u << 2,
    HOLD_ABSOLUTE = 1u << 3,
    HOLD_LEFT = 1u << 4,
    HOLD_RIGHT = 1u << 5,
    HOLD_MODULE_LEFT = 1u << 6,
    HOLD_MODULE_RIGHT = 1u << 7,
    HOLD_LOOK = 1u << 8,
    HOLD_WEAVE = 1u << 9,
};

// Input held over frames from up to, not including, to (END: to the run's end).
struct Hold {
    int from = 0, to = END;
    uint32_t fields = 0;
    float x = 0, y = 0, turn = 0, look_x = 0, look_y = 0;
    float weave = 0;  // x steering from side to side: sin(weave * t), t the frame's time in seconds
    bool absolute = false, left = false, right = false, module_left = false, module_right = false;
    int line = 0;  // (the script's line, for messages)
};

// Something done on one frame.
enum class Cue { TAP, ACTION, SHAKE, BUTTON, CHOICE, SCANNED, DEBUG, SAVE, ROUNDTRIP };
struct Once {
    Cue cue = Cue::ACTION;
    int frame = 0;
    int a = 0, b = 0;  // tap: x, y; button, choice: the index; scanned: the colour; debug: op, arg
    int line = 0;      // (the script's line, for messages)
};

struct Script {
    uint32_t seed = 1;
    Mode mode = Mode::PLAY;
    int level = 1;
    int frames = 300;
    int after_demo = 0;
    bool stop_on_over = true;
    float dt = 0;             // each step's dt in seconds (0: 1/30)
    bool dt_jitter = false;   // or a board's uneven frame times, in a fixed order
    bool measure_stack = false;  // step() and render() on a thread whose stack use is measured (stack_probe.h)
    bool view_frame = false, view_panel = true;
    int dim = 32;
    std::string out = "lampwork-run";
    std::vector<int> captures;  // frames (END: the last frame run), as given
    int capture_every = 0;      // and every so many frames from 0 (0: not)
    bool captures_given = false;
    // Input the same every frame.
    bool pad = false, camera = false, show_speed = false, module = false;
    uint32_t day = 0;
    std::vector<Hold> holds;
    std::vector<Once> once;
    std::string load;  // a save to start from (resume())
    std::vector<int> tallies;  // frames after which the events counted so far are kept for the report
};

// Parses a script; false with *error ("line N: ...") when it isn't one.
bool parse_script(const std::string &text, Script *out, std::string *error);

// The script's frames to capture, sorted, without repeats, END last when asked for (the defaults when none were
// given: frame 0, a quarter, a half and three quarters of the run, and its end).
std::vector<int> capture_frames(const Script &s);

const char *mode_name(Mode m);

}  // namespace runner
}  // namespace lampwork
