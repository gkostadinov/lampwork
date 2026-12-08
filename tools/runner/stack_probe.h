// SPDX-License-Identifier: Apache-2.0
// A thread to call a game's step() and render() on, measuring how much stack each call takes. A board runs its game
// on a task with a fixed stack (24 KB on the reference board), which a deep call chain or a big local array
// overflows; this finds that on the desktop. Before each call the thread paints the free part of its stack with a
// pattern, and after it the deepest byte overwritten says how deep the call went. A desktop's 64-bit frames are
// bigger than a 32-bit board's, so the figures err on the high side. POSIX only: elsewhere start() says no.
#pragma once

#include <stddef.h>

namespace lampwork {
namespace runner {

class StackProbe {
public:
    StackProbe() = default;
    StackProbe(const StackProbe &) = delete;
    StackProbe &operator=(const StackProbe &) = delete;
    ~StackProbe();

    // Starts the thread on a stack of at least this many bytes, with a guard page under it (an overflow faults rather
    // than writing over memory). false: not on this platform, or the thread couldn't be made.
    bool start(size_t bytes);
    // Calls fn(ctx) on the thread and waits for it to return; the bytes of stack it took (0 when start() failed or
    // the thread's stack couldn't be read).
    size_t call(void (*fn)(void *), void *ctx);
    // The stack's size in bytes (0 before start()).
    size_t size() const
    {
        return size_;
    }

private:
    struct State;
    [[maybe_unused]] State *st_ = nullptr;  // (unused where there is no probe)
    size_t size_ = 0;
};

}  // namespace runner
}  // namespace lampwork
