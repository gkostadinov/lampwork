// SPDX-License-Identifier: Apache-2.0
// <id>_run's main, built into each game's runner by lampwork_add_game() with the game's sources. It replaces the global
// operator new and delete (this translation unit is the executable's own, so every allocation in the program comes
// here) to count what step() and render() allocate: a board's game has fixed pools, and an allocation per frame is a
// stall or, in time, a failure.
#include <stdlib.h>
#ifdef _WIN32
#include <malloc.h>
#endif

#include <new>

#include "lampwork_game.h"
#include "runner.h"

// The CMake target's id and title (lampwork_add_game writes them into a source of their own).
extern const char lampwork_target_id[];
extern const char lampwork_target_title[];

namespace {

void *allocate(size_t n)
{
    lampwork::runner::count_alloc(n);
    return malloc(n ? n : 1);
}

void *allocate_aligned(size_t n, std::align_val_t al)
{
    lampwork::runner::count_alloc(n);
    const size_t a = static_cast<size_t>(al) < sizeof(void *) ? sizeof(void *) : static_cast<size_t>(al);
#ifdef _WIN32
    return _aligned_malloc(n ? n : 1, a);
#else
    void *p = nullptr;
    return posix_memalign(&p, a, n ? n : 1) == 0 ? p : nullptr;
#endif
}

void release_aligned(void *p) noexcept
{
#ifdef _WIN32
    _aligned_free(p);
#else
    free(p);
#endif
}

}  // namespace

void *operator new (size_t n)
{
    void *p = allocate(n);
    if (!p) {
        throw std::bad_alloc();
    }
    return p;
}
void *operator new[](size_t n)
{
    return operator new (n);
}
void *operator new (size_t n, const std::nothrow_t &) noexcept
{
    return allocate(n);
}
void *operator new[](size_t n, const std::nothrow_t &) noexcept
{
    return allocate(n);
}
void *operator new (size_t n, std::align_val_t al)
{
    void *p = allocate_aligned(n, al);
    if (!p) {
        throw std::bad_alloc();
    }
    return p;
}
void *operator new[](size_t n, std::align_val_t al)
{
    return operator new (n, al);
}
void *operator new (size_t n, std::align_val_t al, const std::nothrow_t &) noexcept
{
    return allocate_aligned(n, al);
}
void *operator new[](size_t n, std::align_val_t al, const std::nothrow_t &) noexcept
{
    return allocate_aligned(n, al);
}

void operator delete (void *p) noexcept
{
    free(p);
}
void operator delete[](void *p) noexcept
{
    free(p);
}
void operator delete (void *p, size_t) noexcept
{
    free(p);
}
void operator delete[](void *p, size_t) noexcept
{
    free(p);
}
void operator delete (void *p, const std::nothrow_t &) noexcept
{
    free(p);
}
void operator delete[](void *p, const std::nothrow_t &) noexcept
{
    free(p);
}
void operator delete (void *p, std::align_val_t) noexcept
{
    release_aligned(p);
}
void operator delete[](void *p, std::align_val_t) noexcept
{
    release_aligned(p);
}
void operator delete (void *p, size_t, std::align_val_t) noexcept
{
    release_aligned(p);
}
void operator delete[](void *p, size_t, std::align_val_t) noexcept
{
    release_aligned(p);
}
void operator delete (void *p, std::align_val_t, const std::nothrow_t &) noexcept
{
    release_aligned(p);
}
void operator delete[](void *p, std::align_val_t, const std::nothrow_t &) noexcept
{
    release_aligned(p);
}

int main(int argc, char **argv)
{
    lampwork::runner::allocs.hooked = true;
    lampwork::runner::GameInfo info;
    info.make = lampwork_new_game;
    info.id = lampwork_game_id(), info.title = lampwork_game_title();
    info.target_id = lampwork_target_id, info.target_title = lampwork_target_title;
    return lampwork::runner::run_main(argc, argv, info);
}
