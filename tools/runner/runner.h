// SPDX-License-Identifier: Apache-2.0
// The desktop runner and player, as each game's executables call them: <id>_run (run_main.cpp: headless, a script
// in, a report and pictures out) and <id>_play (play_main.cpp: an SDL2 window, when SDL2 is found). Both are made by
// lampwork_add_game() (cmake/LampworkGame.cmake).
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <atomic>

#include "lampwork.h"

namespace lampwork {
namespace runner {

// The game an executable was built for: LAMPWORK_GAME's factory, id and title, and the CMake target's id and title
// (lampwork_add_game's; its TITLE, when given, is shown in place of the source's).
struct GameInfo {
    Game *(*make)() = nullptr;
    const char *id = "", *title = "";
    const char *target_id = "", *target_title = "";
    const char *shown_title() const
    {
        return target_title && target_title[0] ? target_title : title;
    }
};

// <id>_run: plays a script (script.cpp) and writes the report and pictures. Exit status: 0 the run was played and
// its files written (whatever happened in the game); 1 a file couldn't be read or written; 2 bad usage or script.
int run_main(int argc, char **argv, const GameInfo &info);

// <id>_play: an SDL2 window (player.cpp). 0 on a normal quit, 1 when no window could be opened, 2 bad usage.
int play_main(int argc, char **argv, const GameInfo &info);

// Allocations made through operator new while counting is on. run_main.cpp replaces the global operator new and
// delete to count here (and sets hooked); other executables count nothing. The runner counts during step() and
// render() only. (malloc() called directly isn't seen.) With trace on, the next counted allocation keeps its call
// stack in where (so the report can say which of the game's functions allocated).
struct AllocCounter {
    std::atomic<bool> on{false}, trace{false};
    std::atomic<uint64_t> count{0}, bytes{0};
    bool hooked = false;
    void *where[24] = {};
    int where_n = 0;
};
extern AllocCounter allocs;
// The return addresses of the calls under this one, innermost first, at most capacity; 0 where the platform has
// no backtrace() (execinfo.h).
int call_stack(void **frames, int capacity);
inline void count_alloc(size_t n)
{
    if (allocs.on.load(std::memory_order_relaxed)) {
        allocs.count.fetch_add(1, std::memory_order_relaxed);
        allocs.bytes.fetch_add(n, std::memory_order_relaxed);
        if (allocs.trace.load(std::memory_order_relaxed) && allocs.trace.exchange(false)) {
            allocs.where_n = call_stack(allocs.where, 24);
        }
    }
}

}  // namespace runner
}  // namespace lampwork
