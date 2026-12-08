// SPDX-License-Identifier: Apache-2.0
// The stack probe (stack_probe.h): a POSIX thread on a stack of our own mapping, painted before each call and read
// back after it.
#include "stack_probe.h"

#include <stdint.h>

#if defined(__unix__) || defined(__APPLE__)
#define LAMPWORK_STACK_PROBE 1
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

#include <condition_variable>
#include <mutex>
#else
#define LAMPWORK_STACK_PROBE 0
#endif

// The paint is written and read past the end of the thread's live frames, which the address sanitizer would take
// for a bad access: those two loops go unchecked. (GCC and Clang; the probe is POSIX only.)
#if defined(__clang__) || defined(__GNUC__)
#define LAMPWORK_UNCHECKED __attribute__((no_sanitize_address))
#else
#define LAMPWORK_UNCHECKED
#endif

namespace lampwork {
namespace runner {

#if LAMPWORK_STACK_PROBE

namespace {

constexpr uint64_t PAINT = 0xA5A5A5A5A5A5A5A5ull;
constexpr uintptr_t KEEP = 256;  // left unpainted under paint()'s own frame (an x86-64 leaf's red zone is 128)

// Paints the free stack from bottom up to just short of this call's own frame (the deepest live one: what is under it
// is free); the words painted. (volatile: a word at a time, never a memset the sanitizer would check)
LAMPWORK_UNCHECKED __attribute__((noinline)) size_t paint(uintptr_t bottom)
{
    const uintptr_t limit = uintptr_t(__builtin_frame_address(0)) - KEEP;
    if (limit <= bottom) {
        return 0;
    }
    volatile uint64_t *p = reinterpret_cast<volatile uint64_t *>(bottom);
    const size_t words = (limit - bottom) / sizeof(uint64_t);
    for (size_t i = 0; i < words; ++i) {
        p[i] = PAINT;
    }
    return words;
}

// How many words from bottom up still hold the paint (at most words).
LAMPWORK_UNCHECKED size_t untouched(uintptr_t bottom, size_t words)
{
    const volatile uint64_t *p = reinterpret_cast<const volatile uint64_t *>(bottom);
    size_t i = 0;
    while (i < words && p[i] == PAINT) {
        ++i;
    }
    return i;
}

}  // namespace

struct StackProbe::State {
    pthread_t thread{};
    std::mutex m;
    std::condition_variable cv;
    void (*fn)(void *) = nullptr;
    void *ctx = nullptr;
    bool quit = false;
    size_t used = 0;
    uint8_t *map = nullptr;  // the mapping: a guard page, then the stack
    size_t map_size = 0, page = 0, stack = 0;

    static void *main(void *self);
    // Runs one call: paints the stack below this frame, calls, finds the deepest byte the call wrote.
    size_t measure(void (*f)(void *), void *c);
};

size_t StackProbe::State::measure(void (*f)(void *), void *c)
{
    const uintptr_t bottom = uintptr_t(map + page), top = bottom + stack;
    // (on this thread's own stack? With the address sanitizer, frames may live on a heap of its own)
    const uintptr_t here = uintptr_t(__builtin_frame_address(0));
    if (here <= bottom || here > top) {
        f(c);
        return 0;
    }
    const size_t words = paint(bottom);
    f(c);
    return top - (bottom + sizeof(uint64_t) * untouched(bottom, words));
}

void *StackProbe::State::main(void *self)
{
    State &s = *static_cast<State *>(self);
    std::unique_lock<std::mutex> lock(s.m);
    for (;;) {
        while (!s.fn && !s.quit) {
            s.cv.wait(lock);
        }
        if (s.quit) {
            return nullptr;
        }
        void (*f)(void *) = s.fn;
        void *c = s.ctx;
        lock.unlock();
        const size_t used = s.measure(f, c);
        lock.lock();
        s.used = used;
        s.fn = nullptr;
        s.cv.notify_all();
    }
}

bool StackProbe::start(size_t bytes)
{
    if (st_) {
        return true;
    }
    State *s = new State();
    s->page = size_t(sysconf(_SC_PAGESIZE));
    s->stack = (bytes + s->page - 1) / s->page * s->page;
    s->map_size = s->stack + s->page;
    void *m = mmap(nullptr, s->map_size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (m == MAP_FAILED) {
        delete s;
        return false;
    }
    s->map = static_cast<uint8_t *>(m);
    bool ok = mprotect(s->map, s->page, PROT_NONE) == 0;
    pthread_attr_t attr;
    ok = ok && pthread_attr_init(&attr) == 0;
    if (ok) {
        ok = pthread_attr_setstack(&attr, s->map + s->page, s->stack) == 0 &&
             pthread_create(&s->thread, &attr, State::main, s) == 0;
        pthread_attr_destroy(&attr);
    }
    if (!ok) {
        munmap(s->map, s->map_size);
        delete s;
        return false;
    }
    st_ = s;
    size_ = s->stack;
    return true;
}

size_t StackProbe::call(void (*fn)(void *), void *ctx)
{
    if (!st_) {
        fn(ctx);
        return 0;
    }
    State &s = *st_;
    std::unique_lock<std::mutex> lock(s.m);
    s.fn = fn, s.ctx = ctx;
    s.cv.notify_all();
    while (s.fn) {
        s.cv.wait(lock);
    }
    return s.used;
}

StackProbe::~StackProbe()
{
    if (!st_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(st_->m);
        st_->quit = true;
        st_->cv.notify_all();
    }
    pthread_join(st_->thread, nullptr);
    munmap(st_->map, st_->map_size);
    delete st_;
}

#else

struct StackProbe::State {};

bool StackProbe::start(size_t)
{
    return false;
}

size_t StackProbe::call(void (*fn)(void *), void *ctx)
{
    fn(ctx);
    return 0;
}

StackProbe::~StackProbe() = default;

#endif

}  // namespace runner
}  // namespace lampwork
