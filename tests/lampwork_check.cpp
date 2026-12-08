// SPDX-License-Identifier: Apache-2.0
// Lampwork's own checks. Each example is run headless at a fixed step of 1/30 s, with the clock (lampwork::clock_us)
// unset, and checked for:
// - determinism: two runs from the same seed draw byte-identical frames, and so does a game reset and run again;
// - a picture: a frame has a few dozen colours or more, and no one colour covers half of it;
// - the input: a scripted input draws other frames than no input;
// - the demo: a demo run moves by itself;
// - no allocation: step() and render() call no operator new once the first few frames are done;
// - the frame's bounds: render() writes nothing outside the W x H frame (guard pixels round it stay as they were).
// Then the mixer: the drive example's events, engine and tyres each make sound on their own, the same every time.
// Then the shapes: the ball is a closed sphere of outward faces drawn as a disc of the right size (none behind the
// camera or off the screen, nothing allocated, no smaller as it switches to its 20 faces), a turned box's hull has six
// faces and none crossed, motes move as many as step() is given and snow counts as dots, draw_land() draws what the
// loop it replaced in the examples drew, and a scene too small for the cells in view keeps the nearest.
// It prints a line a check and a summary; the exit status is 0 only when all pass. CTest runs it built as it is
// (240 x 240) and built again with a 320 x 240 frame, and the LAMPWORK_SANITIZE build runs both under ASan and UBSan.
#include <math.h>
#if !defined(__wasi__)  // (WASI has no signals)
#include <signal.h>
#endif
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <cstdlib>
#include <new>
#include <vector>

#include "examples.h"
#include "lampwork_audio.h"
#include "lampwork_ball.h"
#include "lampwork_fx.h"
#include "lampwork_model.h"
#include "lampwork_terrain.h"

// ---- counting allocations ----------------------------------------------------------------------
// Every operator new goes through these while a step or a render is watched (the aligned forms are left to the library:
// nothing in the engine is over-aligned).
namespace {
bool g_watch = false;
long g_news = 0;
void *allocate(std::size_t n)
{
    if (g_watch) {
        ++g_news;
    }
    return malloc(n ? n : 1);
}
// Out of line for GCC: inlined into the library's containers, the delete operators' free() looked to it like the wrong
// partner for operator new (-Wmismatched-new-delete, an error in this build), though these operators are the pair.
#if defined(__GNUC__) && !defined(__clang__)
__attribute__((noinline))
#endif
void release(void *p) noexcept
{
    free(p);
}
}  // namespace

void *operator new (std::size_t n)
{
    if (void *p = allocate(n)) {
        return p;
    }
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    throw std::bad_alloc();
#else
    std::abort();  // (built without exceptions)
#endif
}
void *operator new[](std::size_t n)
{
    return operator new (n);
}
void *operator new (std::size_t n, const std::nothrow_t &) noexcept
{
    return allocate(n);
}
void *operator new[](std::size_t n, const std::nothrow_t &) noexcept
{
    return allocate(n);
}
void operator delete (void *p) noexcept
{
    release(p);
}
void operator delete[](void *p) noexcept
{
    release(p);
}
void operator delete (void *p, std::size_t) noexcept
{
    release(p);
}
void operator delete[](void *p, std::size_t) noexcept
{
    release(p);
}
void operator delete (void *p, const std::nothrow_t &) noexcept
{
    release(p);
}
void operator delete[](void *p, const std::nothrow_t &) noexcept
{
    release(p);
}

namespace {
using lampwork::H;
using lampwork::W;
using lampwork_examples::Example;

constexpr int FRAMES = 90, WARMUP = 5;  // a run's frames (3 s), and those before allocations are counted
constexpr float DT = 1.f / 30;

int g_checks = 0, g_failed = 0;

void check(bool ok, const char *fmt, ...)
{
    ++g_checks;
    g_failed += ok ? 0 : 1;
    printf("%s ", ok ? "ok  " : "FAIL");
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    printf("\n");
}

// A frame with guard pixels on both sides: what render() writes outside W x H shows there.
struct Frame {
    static constexpr int GUARD = 256;  // pixels each side (an even count: the frame stays 4-byte aligned)
    static constexpr uint16_t MARK = 0xA5C3;
    std::vector<uint16_t> buf = std::vector<uint16_t>(size_t(W) * H + 2 * GUARD, MARK);
    uint16_t *px()
    {
        return buf.data() + GUARD;
    }
    bool guards_ok() const
    {
        for (size_t i = 0; i < GUARD; ++i) {
            if (buf[i] != MARK || buf[buf.size() - 1 - i] != MARK) {
                return false;
            }
        }
        return true;
    }
};

uint64_t fnv(const uint16_t *p, size_t n)
{
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) {
        h = (h ^ p[i]) * 1099511628211ull;
    }
    return h;
}

// The inputs a run is given: none, or a script (steering from side to side, ahead, the action now and then).
lampwork::Input no_input(int)
{
    return {};
}
lampwork::Input scripted(int frame)
{
    lampwork::Input in;
    in.x = sinf(float(frame) * DT * 1.3f), in.y = 1, in.action = frame % 60 == 30;
    return in;
}

struct Run {
    std::vector<uint64_t> hashes;  // each frame's
    std::vector<uint16_t> last;    // the last frame
    uint32_t events = 0;
    long news = 0;  // operator new calls in step() and render() after the warm-up
    bool guards = true;
    lampwork::Hud hud;
};

Run run(lampwork::Game &game, uint32_t seed, bool demo, lampwork::Input(*input)(int))
{
    Run r;
    r.hashes.reserve(FRAMES);
    game.reset(seed, demo);
    Frame f;
    for (int n = 0; n < FRAMES; ++n) {
        const lampwork::Input in = input(n);
        g_news = 0;
        g_watch = n >= WARMUP;
        game.step(DT, in);
        game.render(f.px());
        g_watch = false;
        r.news += g_news;
        r.events |= game.take_events();
        r.guards = r.guards && f.guards_ok();
        r.hashes.push_back(fnv(f.px(), size_t(W) * H));
    }
    r.last.assign(f.px(), f.px() + size_t(W) * H);
    game.hud(&r.hud);
    return r;
}

// How much of two frames differs, 0..1.
float differ(const std::vector<uint16_t> &a, const std::vector<uint16_t> &b)
{
    size_t n = 0;
    for (size_t i = 0; i < a.size(); ++i) {
        n += a[i] != b[i];
    }
    return float(n) / float(a.size());
}

void check_example(const Example &ex)
{
    auto game = ex.make(), other = ex.make();
    const Run a = run(*game, 7, false, scripted), b = run(*other, 7, false, scripted);
    check(a.hashes == b.hashes, "%s: deterministic: %d frames byte-identical in two runs from seed 7", ex.name, FRAMES);
    run(*game, 99, true, no_input);  // (another run first: reset() must start afresh)
    const Run again = run(*game, 7, false, scripted);
    check(again.hashes == a.hashes, "%s: reset: a game reset and run again draws the same frames as a new one", ex.name);

    std::vector<bool> seen(65536);
    std::vector<int> count(65536);
    int colours = 0, most = 0;
    for (const uint16_t c : a.last) {
        colours += seen[c] ? 0 : 1, seen[c] = true;
        most = std::max(most, ++count[c]);
    }
    const float share = float(most) / float(a.last.size());
    check(colours >= 32 && share < 0.5f, "%s: a picture: %d colours, the commonest on %.0f%% of the frame", ex.name, colours, double(share) * 100);

    const Run still = run(*game, 7, false, no_input);
    const float d = differ(still.last, a.last);
    check(d > 0.05f, "%s: the input matters: %.0f%% of the last frame differs with the scripted input", ex.name, double(d) * 100);

    auto demo_game = ex.make();
    demo_game->reset(7, true);
    Frame f;
    demo_game->step(DT, {});
    demo_game->render(f.px());
    const std::vector<uint16_t> first(f.px(), f.px() + size_t(W) * H);
    for (int n = 1; n < FRAMES; ++n) {
        demo_game->step(DT, {});
    }
    demo_game->render(f.px());
    const float moved = differ(first, std::vector<uint16_t>(f.px(), f.px() + size_t(W) * H));
    check(moved > 0.05f, "%s: the demo moves by itself: %.0f%% of the frame differs after 3 s", ex.name, double(moved) * 100);

    check(a.news == 0 && still.news == 0, "%s: no allocation in step() and render() after %d frames (%ld calls)", ex.name, WARMUP,
          a.news + still.news);
    check(a.guards && still.guards, "%s: render() writes only inside its %dx%d frame", ex.name, W, H);
}

// A step's events as the mixer's effects: lampwork.h's EV_* bits are in lampwork_audio.h's SND_* order, but for
// EV_SAVE (bit 6, where SND_START is: a save makes no sound) and EV_CALL (an animal: Mixer::call, by the HUD).
void cue(lampwork::Mixer &m, uint32_t events)
{
    for (int bit = 0; bit < lampwork::SND_COUNT; ++bit) {
        if ((events >> bit & 1) && bit != 6) {
            m.play(lampwork::Sound(bit));
        }
    }
}

// One second of a mixer's sound with what sounds now (s), after cueing events.
std::vector<int16_t> sound(const lampwork::AudioState &s, uint32_t events)
{
    lampwork::Mixer m;
    m.init(12000);
    m.set(s);
    cue(m, events);
    std::vector<int16_t> out(48000);
    for (size_t at = 0; at < out.size(); at += 480) {
        m.mix(out.data() + at, 480);
    }
    return out;
}

int peak(const std::vector<int16_t> &v)
{
    int p = 0;
    for (const int16_t s : v) {
        p = std::max(p, std::abs(int(s)));
    }
    return p;
}

void check_mixer()
{
    const Example *drive = lampwork_examples::find("drive");
    if (!drive) {
        check(false, "mixer: the drive example is there");
        return;
    }
    auto game = drive->make();
    const Run r = run(*game, 7, false, scripted);
    check((r.events & lampwork::EV_CRANK) && r.hud.speed > 3, "drive: the engine starts (EV_CRANK) and the vehicle drives (%.0f km/h)",
          double(r.hud.speed) * 3.6);
    // Each layer heard alone, against silence: the events with nothing else sounding, the engine as the HUD has it
    // with nothing cued, and the tyres on the ground the HUD names.
    const lampwork::AudioState none;
    lampwork::AudioState engine, tyres;
    engine.engine = r.hud.engine >= 0;
    engine.revs = r.hud.engine, engine.load = r.hud.engine_load, engine.slip = r.hud.engine_slip;
    tyres.crunch = r.hud.crunch, tyres.ground = r.hud.ground;
    check(peak(sound(none, 0)) == 0, "mixer: silent with nothing cued, no engine and nothing under the tyres");
    const std::vector<int16_t> a = sound(none, r.events), b = sound(none, r.events);
    check(peak(a) > 1000 && a == b, "mixer: the drive example's events make sound (peak %d of 32767), the same in two runs", peak(a));
    const std::vector<int16_t> e = sound(engine, 0), e2 = sound(engine, 0);
    check(engine.engine && peak(e) > 1000 && e == e2, "mixer: the drive example's engine makes sound (peak %d), the same in two runs",
          peak(e));
    const std::vector<int16_t> t = sound(tyres, 0);
    check(r.hud.crunch > 0 && peak(t) > 300, "mixer: the drive example's tyres make sound on its ground (peak %d)", peak(t));
}
// The icosphere's faces (the fine or the icosahedron's own): whether each lies on its plane, faces outwards, and they
// close the sphere with every edge between two faces wound opposite ways; the edges' count.
int sphere_edges(const lampwork::Icosphere::Face *faces, int n, bool *ok)
{
    using namespace lampwork;
    const Icosphere &s = icosphere();
    static int uses[Icosphere::VERTS][Icosphere::VERTS];
    memset(uses, 0, sizeof uses);
    for (int f = 0; f < n; ++f) {
        const V3 a = s.v[faces[f].v[0]], b = s.v[faces[f].v[1]], c = s.v[faces[f].v[2]];
        *ok = *ok && dot(cross(b - a, c - a), a + b + c) > 0 && fabsf(dot(faces[f].n, b) - faces[f].d) < 1e-5f;
        for (int k = 0; k < 3; ++k) {
            ++uses[faces[f].v[k]][faces[f].v[(k + 1) % 3]];
        }
    }
    int edges = 0;
    for (int a = 0; a < Icosphere::VERTS; ++a) {
        for (int b = a + 1; b < Icosphere::VERTS; ++b) {
            *ok = *ok && uses[a][b] == uses[b][a] && uses[a][b] <= 1;
            edges += uses[a][b];
        }
    }
    return edges;
}

// Pixels a drawing changed in a frame cleared to 0.
int drawn(const std::vector<uint16_t> &frame)
{
    return int(std::count_if(frame.begin(), frame.end(), [](uint16_t p) {
        return p != 0;
    }));
}

void check_ball()
{
    using namespace lampwork;
    const Icosphere &s = icosphere();
    float off = 0;
    for (const V3 &v : s.v) {
        off = std::max(off, fabsf(length(v) - 1));
    }
    bool ok = off < 1e-5f;
    const int fine = sphere_edges(s.face, Icosphere::FACES, &ok), base = sphere_edges(s.base, Icosphere::BASE_FACES, &ok);
    check(ok && Icosphere::VERTS - fine + Icosphere::FACES == 2 && 12 - base + Icosphere::BASE_FACES == 2,
          "ball: the icosphere's %d corners on the unit sphere, its %d faces (and the icosahedron's %d) outwards, closed",
          Icosphere::VERTS, Icosphere::FACES, Icosphere::BASE_FACES);

    // 10 m away, a ball of 1 m covers a disc of focal / sqrt(10 * 10 - 1) pixels' radius (its outline's cone)
    Camera cam;
    cam.look_at({0, 0, -10}, {0, 0, 0});
    const Light light;
    std::vector<uint16_t> frame(size_t(W) * H, 0);
    g_news = 0, g_watch = true;
    draw_ball(frame.data(), cam, light, {0, 0, 0}, 1, 0xFFFFFF);
    g_watch = false;
    const float r = cam.focal / sqrtf(99), share = float(drawn(frame)) / (PI * r * r);
    check(share > 0.85f && share < 1.02f && g_news == 0, "ball: drawn as a disc of %.0f%% of a sphere's on the screen, nothing allocated",
          double(share) * 100);
#if LAMPWORK_STATS
    int polys[2];
    for (int k = 0; k < 2; ++k) {
        stats = Stats();
        draw_ball(frame.data(), cam, light, {0, 0, k == 0 ? 0.f : 30.f}, 1, 0xFFFFFF);
        polys[k] = int(stats.polys);
    }
    check(polys[0] > 30 && polys[0] < 50 && polys[1] > 5 && polys[1] < 15,
          "ball: %d faces seen up close, %d when small on the screen", polys[0], polys[1]);
#endif
    std::fill(frame.begin(), frame.end(), uint16_t(0));
    draw_ball(frame.data(), cam, light, {0, 0, -20}, 1, 0xFFFFFF);  // behind the camera
    draw_ball(frame.data(), cam, light, {40, 0, 0}, 1, 0xFFFFFF);   // off to the right
    const int none = drawn(frame);
    draw_ball(frame.data(), cam, light, {0, -0.1f, -9.5f}, 0.2f, 0xFFFFFF);  // half a metre in front
    check(none == 0 && drawn(frame) > 8000, "ball: none drawn behind the camera or off the screen, a near one big (%d pixels)",
          drawn(frame));

    // just over and just under detail_px across: 80 faces, then 20, covering about as much (each a little turned)
    int covered[2];
    for (int k = 0; k < 2; ++k) {
        std::fill(frame.begin(), frame.end(), uint16_t(0));
        const float z = 2 * cam.focal / (k == 0 ? 24.05f : 23.95f);
        draw_ball(frame.data(), cam, light, {0.3f, 0.2f, z - 10}, 1, 0xFFFFFF);
        covered[k] = drawn(frame);
    }
    const float kept = float(covered[1]) / float(covered[0]);
    check(kept > 0.95f && kept < 1.05f, "ball: as big with 20 faces as with 80 at the switch (%d pixels, then %d)", covered[0],
          covered[1]);
}

// Whether two edges of a face, a-b and c-d (in the face's own plane, along x and y), cross where neither ends.
bool edges_cross(lampwork::P2 a, lampwork::P2 b, lampwork::P2 c, lampwork::P2 d)
{
    const auto side = [](lampwork::P2 p, lampwork::P2 q, lampwork::P2 r) {
        return (q.x - p.x) * (r.y - p.y) - (q.y - p.y) * (r.x - p.x);
    };
    return side(a, b, c) * side(a, b, d) < 0 && side(c, d, a) * side(c, d, b) < 0;
}

uint32_t hull_colour(void *, lampwork::V3, float *gloss)
{
    *gloss = 0;
    return 0xFFFFFF;
}

// Model::hull: a box's corners, turned about y by many angles, make six faces of four corners each, and no face's
// outline crosses itself. (Its sort once worked each corner's angle out again in every comparison: under -ffast-math
// the corner opposite the first could be at +pi one time and -pi the next, and the face came out crossed, as a bow-tie.
// Built with Apple Clang 21 at -O3, three in four of these hulls had such a face. 0.0898 rad is where it was first
// seen.)
void check_hull()
{
    using namespace lampwork;
    const V3 halves[] = {{1, 1, 1}, {0.9f, 0.5f, 2.1f}, {1.3f, 0.4f, 0.7f}};
    int hulls = 0, bad = 0;
    float bad_yaw = 0;
    for (const V3 &h : halves) {
        for (int k = 0; k <= 64; ++k) {
            const float yaw = k == 64 ? 0.0898f : float(k) * (PI / 2) / 64, cy = cosf(yaw), sy = sinf(yaw);
            V3 p[8];
            for (int c = 0; c < 8; ++c) {
                const V3 d{(c & 1) ? h.x : -h.x, (c & 2) ? h.y : -h.y, (c & 4) ? h.z : -h.z};
                p[c] = {d.x * cy + d.z * sy, d.y, d.z * cy - d.x * sy};
            }
            Model m;
            m.hull(p, 8, hull_colour, nullptr);
            bool ok = m.faces.size() == 6;
            for (const MFace &f : m.faces) {
                if (f.count != 4) {
                    ok = false;
                    break;
                }
                const V3 u = norm(m.verts[size_t(f.first)] - m.verts[size_t(f.first + 1)]), v = cross(f.n, u);
                P2 q[4];
                for (int i = 0; i < 4; ++i) {
                    const V3 at = m.verts[size_t(f.first + i)];
                    q[i] = {dot(at, u), dot(at, v)};
                }
                // a four-cornered outline crosses itself only where one edge crosses the one opposite it
                ok = ok && !edges_cross(q[0], q[1], q[2], q[3]) && !edges_cross(q[1], q[2], q[3], q[0]);
            }
            ++hulls;
            if (!ok && bad++ == 0) {
                bad_yaw = yaw;
            }
        }
    }
    char first[48] = "";
    if (bad) {
        snprintf(first, sizeof first, ", the first turned %.4f rad", double(bad_yaw));
    }
    check(bad == 0, "hull: a turned box has six faces of four corners, none crossed (%d of %d hulls wrong%s)", bad, hulls,
          first);
}

// Motes: step() moves as many as it is given, not count() (the room for them), and snow is counted as dots.
void check_motes()
{
    using namespace lampwork;
    static Motes air;  // (kept off the stack)
    air.reset({0, 0, 0}, 7);
    const V3 last = air.pos(Motes::MAX - 1);
    air.step(0.1f, {0, 0, 0}, 1, {0.5f, 0, 0}, 1, 110);
    bool ok = air.count() == Motes::MAX && length(air.pos(Motes::MAX - 1) - last) == 0 && length(air.pos(0) - last) > 0;
    unsigned dots = 0;
#if LAMPWORK_STATS
    Camera cam;
    cam.look_at({0, 1, 0}, {0, 1, 10});
    const Light light;
    std::vector<uint16_t> frame(size_t(W) * H, 0);
    stats = Stats();
    for (int i = 0; i < 110; ++i) {
        air.draw(frame.data(), cam, light, i, MOTE_SNOW, 1);
    }
    dots = stats.dots;
    ok = ok && stats.dots > 20 && stats.dot_px >= stats.dots && stats.polys == 0;
#endif
    check(ok, "motes: step() moves the 110 it is given (count() is the room for %d), snow drawn as %u dots", Motes::MAX, dots);
}

// examples/hello's land as it drew it before draw_land(): its loop, written out.
float hills(void *, float x, float z)
{
    return 6 * sinf(x * 0.11f) * cosf(z * 0.07f) + 2 * sinf(x * 0.37f + z * 0.23f);
}

void check_land()
{
    using namespace lampwork;
    constexpr float CELL = 2.5f, REACH = 64;
    static Heightfield land;
    static Scene scene;
    land.init(CELL, hills, nullptr);
    Camera cam;
    cam.look_at({3, 9, -4}, {12, 0, 30});
    Light light;
    LandColours colours;
    colours.seed = 5;
    std::vector<uint16_t> before(size_t(W) * H, 0), now = before;
    scene.clear();
    const int ci = int(floorf(cam.pos.x / CELL)), cj = int(floorf(cam.pos.z / CELL)), r = int(REACH / CELL) + 1;
    for (int j = cj - r; j <= cj + r; ++j) {
        for (int i = ci - r; i <= ci + r; ++i) {
            float depth;
            if (in_view(cam, land.vertex(i, j) + V3{CELL / 2, 0, CELL / 2}, CELL, REACH, &depth)) {
                scene.add(depth, 0, i, j);
            }
        }
    }
    scene.sort();
    for (int k = 0; k < scene.size(); ++k) {
        const int i = scene[k].a, j = scene[k].b;
        const V3 a = land.vertex(i, j), b = land.vertex(i + 1, j), c = land.vertex(i + 1, j + 1), d = land.vertex(i, j + 1);
        const V3 tris[2][3] = {{a, b, c}, {a, c, d}};
        for (const auto &t : tris) {
            const V3 n = norm(cross(t[2] - t[0], t[1] - t[0])), mid = (t[0] + t[1] + t[2]) * (1.f / 3);
            const float h = smoothstep(-10, 12, mid.y) * 0.8f + 0.2f * hash2(i, j, 5);
            const uint32_t col = n.y < 0.78f ? 0x9A9282 : mixhex(0x5C8C3A, 0xA2BC5C, h);
            cam.poly_world(before.data(), t, 3, light.px(col, n, mid, cam.pos));
        }
    }
    const int cells = draw_land(now.data(), cam, land, scene, REACH, [&](int i, int j, int, const V3 & n, const V3 & mid) {
        return light.px(colours.at(i, j, n, mid), n, mid, cam.pos);
    });
    check(cells > 200 && now == before && drawn(now) > W * H / 3,
          "land: draw_land() draws what the loop it replaced drew (%d cells, %d pixels)", cells, drawn(now));

    // More cells in view than the scene holds (150 m of 1 m cells): whichever way the camera looks, the nearest are
    // kept and the frame's foot is land; a thing added first is never the one left out.
    static Heightfield fine;
    fine.init(1, hills, nullptr);
    const V3 ways[] = {{0, 0, 1}, {0, 0, -1}, {1, 0, 0}, {-1, 0, 0}};
    int bare = 0;
    float farthest_nearest = 0;
    bool kept_first = true, full = true;
    for (const V3 &way : ways) {
        Camera c;
        const V3 eye{0, fine.ground(0, 0).h + 8, 0};
        c.look_at(eye, eye + way * 10 + V3{0, -2, 0});
        scene.clear();
        kept_first = kept_first && scene.add(1, 1, 0);
        full = full && add_cells(scene, fine, c, 150) == Scene::MAX - 1;
        float nearest = 1e9f;
        for (int k = 1; k < scene.size(); ++k) {
            nearest = std::min(nearest, scene[k].depth);
        }
        kept_first = kept_first && scene[0].kind == 1;
        farthest_nearest = std::max(farthest_nearest, nearest);
        std::fill(now.begin(), now.end(), uint16_t(0));
        draw_land(now.data(), c, fine, scene, 150, [&](int, int, int, V3, V3) {
            return uint16_t(0xFFFF);
        });
        for (int y = H * 3 / 4; y < H; ++y) {
            for (int x = 0; x < W; ++x) {
                bare += now[size_t(y) * W + size_t(x)] == 0;
            }
        }
    }
    check(full && kept_first && farthest_nearest < 2 && bare == 0,
          "land: a full scene keeps the nearest cells, looking any way (the nearest at most %.1f m off, %d bare pixels "
          "at the frame's foot)", double(farthest_nearest), bare);
}

}  // namespace

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--misaligned") == 0) {
        // The frame must be 4-byte aligned (lampwork.h). Drawn 2 bytes off, the sky's assert stops the run (the
        // LAMPWORK_SANITIZE build keeps asserts on in every build type): CTest runs this in that build and looks for
        // the report. (Stopped, it exits rather than aborts: CTest counts an abort as a failure whatever was said.)
#if defined(SIGABRT)
        signal(SIGABRT, [](int) {
            std::_Exit(1);
        });
#endif
        auto game = lampwork_examples::EXAMPLES[0].make();
        game->reset(1, true);
        game->step(DT, {});
        std::vector<uint16_t> buf(size_t(W) * H + 2);
        game->render(buf.data() + 1);
        printf("drawn into a misaligned frame: not caught\n");
        return 0;
    }
    printf("lampwork_check: %d examples, a %dx%d frame\n", lampwork_examples::EXAMPLE_COUNT, W, H);
    for (int i = 0; i < lampwork_examples::EXAMPLE_COUNT; ++i) {
        check_example(lampwork_examples::EXAMPLES[i]);
    }
    check_mixer();
    check_ball();
    check_hull();
    check_motes();
    check_land();
    if (g_failed) {
        printf("%d of %d checks failed\n", g_failed, g_checks);
        return 1;
    }
    printf("all %d checks passed\n", g_checks);
    return 0;
}
