// SPDX-License-Identifier: Apache-2.0
// Helpers the engine and its games share: RGB565 colour maths, a small random
// number generator, value noise and a flat polygon and line rasterizer.
#pragma once

#include <math.h>
#include <stdint.h>
#include <string.h>

#include <algorithm>

#include "lampwork.h"

// Per-frame draw counters (lampwork::stats, below): on by default in a desktop build (the CMake option LAMPWORK_STATS),
// off by default on ESP-IDF (menuconfig: Lampwork 3D Engine), where the fillers then compile as if they weren't there.
#ifndef LAMPWORK_STATS
#ifdef ESP_PLATFORM
#define LAMPWORK_STATS 0
#else
#define LAMPWORK_STATS 1
#endif
#endif
// A counter's update, in the engine's code: nothing at all without LAMPWORK_STATS.
#if LAMPWORK_STATS
#define LAMPWORK_COUNT(what) ((void)(what))
#else
#define LAMPWORK_COUNT(what) ((void)0)
#endif

// A function never inlined, such as a rare path called from a hot loop. MSVC spells it its own way.
#if defined(_MSC_VER) && !defined(__clang__)
#define LAMPWORK_NOINLINE __declspec(noinline)
#else
#define LAMPWORK_NOINLINE __attribute__((noinline))
#endif
// A small function always inlined, such as a helper in a game's loop over its land's cells: on a board running code
// from flash or PSRAM a call can cost more than the work.
#if defined(_MSC_VER) && !defined(__clang__)
#define LAMPWORK_INLINE __forceinline
#else
#define LAMPWORK_INLINE inline __attribute__((always_inline))
#endif

namespace lampwork {

constexpr float PI = 3.14159265358979f, TAU = 2 * PI;

inline float clampf(float v, float a, float b)
{
    return v < a ? a : v > b ? b : v;
}
// Not a NaN or an infinity, judged by its bits. The engine builds with -ffast-math, under which isfinite() and a
// comparison may let a NaN through (and the ESP32's fminf and fmaxf make one 1), so a desktop and a board would differ.
// The bits pass through an empty asm, which the compiler can't see into: under -ffast-math it would take the test for
// true. For values from outside (a game's Hud, a host's settings) before they become integers, indexes or pixels.
inline bool is_finite(float v)
{
    uint32_t b;
    memcpy(&b, &v, sizeof b);
#if defined(__GNUC__)
    __asm__("" : "+r"(b));
#endif
    return (b & 0x7F800000u) != 0x7F800000u;
}
inline float mixf(float a, float b, float k)
{
    return a + (b - a) * k;
}
// x to a whole power by squaring (powf is slow on the ESP32-S31).
inline float ipow(float x, int n)
{
    float r = 1;
    while (n > 0) {
        if (n & 1) {
            r *= x;
        }
        x *= x;
        n >>= 1;
    }
    return r;
}
// 1/sqrt(x) for x > 0 to about 0.2 %, with multiplies only (on the ESP32-S31 a divide and a root are slow: one each
// costs about as much as filling 30 pixels).
inline float rsqrt_fast(float x)
{
    uint32_t u;
    memcpy(&u, &x, 4);
    u = 0x5F3759DFu - (u >> 1);
    float y;
    memcpy(&y, &u, 4);
    return y * (1.5f - 0.5f * x * y * y);
}
inline float smoothstep(float e0, float e1, float x)
{
    const float t = clampf((x - e0) / (e1 - e0), 0, 1);
    return t * t * (3 - 2 * t);
}
// The shortest signed turn from angle a to angle b.
inline float angle_diff(float a, float b)
{
    float d = fmodf(b - a + PI, TAU);
    if (d < 0) {
        d += TAU;
    }
    return d - PI;
}

// ---- colour -----------------------------------------------------------------------------------
inline uint16_t rgb(int r, int g, int b)
{
    r = std::clamp(r, 0, 255), g = std::clamp(g, 0, 255), b = std::clamp(b, 0, 255);
    return uint16_t(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}
inline uint16_t hex(uint32_t c)
{
    return rgb(int(c >> 16) & 255, int(c >> 8) & 255, int(c) & 255);
}
// 0xRRGGBB scaled by k (0..1+) and mixed towards fog by f (0..1).
inline uint16_t shade(uint32_t c, float k, uint32_t fog = 0, float f = 0)
{
    const float r = float((c >> 16) & 255) * k, g = float((c >> 8) & 255) * k, b = float(c & 255) * k;
    const float fr = float((fog >> 16) & 255), fg = float((fog >> 8) & 255), fb = float(fog & 255);
    return rgb(int(mixf(r, fr, f)), int(mixf(g, fg, f)), int(mixf(b, fb, f)));
}
// RGB565 spread over 32 bits (G in the top half) so the three channels can be
// scaled and summed in one integer.
inline uint32_t spread(uint16_t c)
{
    return (c | (uint32_t(c) << 16)) & 0x07E0F81Fu;
}
inline uint16_t unspread(uint32_t x)
{
    x &= 0x07E0F81Fu;
    return uint16_t(x | (x >> 16));
}
// Half of a 1/32 step in each spread channel: blends round instead of
// truncating (truncated, many faint blends on one pixel creep towards green:
// its 6 bits survive the truncation that the 5-bit red and blue do not).
constexpr uint32_t ROUND565 = 0x02008010u;
// a towards b by k (0..32), rounded.
inline uint16_t mix565(uint16_t a, uint16_t b, int k)
{
    return unspread((spread(a) * uint32_t(32 - k) + spread(b) * uint32_t(k) + ROUND565) >> 5);
}
// A 4x4 ordered dither threshold, 0..1, for patterns of whole pixels.
inline float bayer(int x, int y)
{
    static const uint8_t B[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    return (float(B[y & 3][x & 3]) + 0.5f) / 16;
}
// c scaled by k (0..32).
inline uint16_t scale565(uint16_t c, int k)
{
    return unspread((spread(c) * uint32_t(k)) >> 5);
}
// a + b, each channel saturating (light added: glows).
inline uint16_t add565(uint16_t a, uint16_t b)
{
    int r = (a >> 11) + (b >> 11), g = ((a >> 5) & 63) + ((b >> 5) & 63), bl = (a & 31) + (b & 31);
    r = r > 31 ? 31 : r, g = g > 63 ? 63 : g, bl = bl > 31 ? 31 : bl;
    return uint16_t((r << 11) | (g << 5) | bl);
}

// ---- randomness -------------------------------------------------------------------------------
struct Rng {
    uint32_t s = 1;
    explicit Rng(uint32_t seed = 1) : s(seed ? seed : 0x9E3779B9u) {}
    uint32_t next()
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
    float f()  // 0..1
    {
        return float(next() >> 8) / 16777216.0f;
    }
    float range(float a, float b)
    {
        return a + (b - a) * f();
    }
    int below(int n)
    {
        return n > 0 ? int(next() % uint32_t(n)) : 0;
    }
};

// A hash of a lattice point, 0..1.
inline float hash2(int x, int y, uint32_t seed)
{
    uint32_t h = uint32_t(x) * 374761393u + uint32_t(y) * 668265263u + seed * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return float((h ^ (h >> 16)) & 0xFFFFFF) / 16777215.0f;
}
// Smooth value noise on a grid of cell pixels, wrapping every period cells.
float value_noise(float x, float y, int period, uint32_t seed);

// ---- profiling (where drawing time goes) ------------------------------------------------------
// Sections are timed from one mark to the next; report() gives milliseconds
// per frame and starts over. Nothing happens without lampwork::clock_us.
struct Profile {
    static constexpr int N = 6;
    const char *names[N] = {};
    int64_t sum[N] = {}, last = 0;
    int frames = 0;
    void start()
    {
        if (clock_us) {
            last = clock_us();
            ++frames;
        }
    }
    void mark(int i)
    {
        if (clock_us) {
            const int64_t t = clock_us();
            sum[i] += t - last;
            last = t;
        }
    }
    void report(char *out, int capacity);
};

// ---- raster ---------------------------------------------------------------------------------
// A frame is row-major (pixel x, y at y * W + x), or transposed (x * H + y)
// for the games that draw column by column: their writes then run along
// memory, which matters when the frame is in slower external RAM (PSRAM on
// the ESP32-S31).
inline int at(int x, int y, bool transposed)
{
    return transposed ? x * H + y : y * W + x;
}
struct P2 {
    float x, y;
};
// A convex polygon (screen pixels), filled flat; clipped to the frame.
void fill_poly(uint16_t *fb, const P2 *pts, int n, uint16_t color, bool transposed = false);
// The same, and the same pixels set (0xFFFF) in mask (a model's outline mask: one pass, not two).
void fill_poly_mask(uint16_t *fb, uint16_t *mask, const P2 *pts, int n, uint16_t color, bool transposed = false);
// The same, see-through: what is under it mixed towards color by k (0..32):
// shadows (towards black), glass and panels.
void tint_poly(uint16_t *fb, const P2 *pts, int n, uint16_t color, int k, bool transposed = false);
// A line, clipped to the frame.
void line(uint16_t *fb, float x0, float y0, float x1, float y1, uint16_t color, bool transposed = false);
// A glowing dot: colour added with a soft falloff over radius r, solid core.
void glow(uint16_t *fb, float cx, float cy, float r, uint16_t color, float core = 0.35f, bool transposed = false);

// ---- draw counters ----------------------------------------------------------------------------
// What was drawn, by how, since the counters were last cleared (lampwork::stats = {}): the cheap measures that predict
// a frame's time on a board, where per-call and per-row costs weigh as much as pixels. The runner (tools/runner)
// clears them before each render(), reports each counter's p50, p95 and max and estimates from them a board's
// milliseconds a frame, which lampwork check's board_budget holds to 33 ms. That estimate is fitted to Ridgeback's
// frames as a board drew them, a guide only; examples/esp32/bench measures a chip. Counted with LAMPWORK_STATS only
// (the top of this file).
struct Stats {
    uint32_t polys = 0, poly_px = 0;  // filled polygons (fill_poly, fill_poly_mask: Camera::poly_world, meshes, models)
    uint32_t tints = 0, tint_px = 0;  // see-through ones (tint_poly: shadows, glass, water)
    uint32_t rows = 0;                // the rows those two scanned (a row costs a setup of its own)
    uint32_t glows = 0, glow_px = 0;  // glowing dots (glow: lamps, sparks; the pixels looked at)
    uint32_t lines = 0, line_px = 0;  // lines
    uint32_t dots = 0, dot_px = 0;    // single dots: snow motes, the effects' drops and grit (the pixels written)
    uint32_t puffs = 0, puff_px = 0;  // the effects' puffs (dust, smoke, spray, the sky's clouds: the pixels on their rows)
    uint32_t sky_px = 0;              // the sky's gradient and ridges (Sky::draw, in 2 x 2 blocks)
    uint32_t outline_px = 0;          // the pixels a model's outline looked at (draw_model with a mask)
    uint32_t meshes = 0;              // shapes drawn whole (draw_mesh, draw_faces, draw_box, draw_model)
    uint32_t verts = 0;               // corners moved into the camera's space (poly_world, tint_world, draw_mesh, ...)
    uint32_t views = 0;               // in_view() tests (the cells and things a game looked at)
    uint32_t items = 0;               // things put in order to be drawn (Scene::sort)
};
#if LAMPWORK_STATS
extern Stats stats;
#endif

}  // namespace lampwork
