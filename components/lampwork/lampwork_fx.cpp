// SPDX-License-Identifier: Apache-2.0
// Effects for 3D scenes (lampwork_fx.h).
#include "lampwork_fx.h"

namespace lampwork {

namespace {
void dot_px(uint16_t *fb, float x, float y, uint16_t c, int size)
{
    LAMPWORK_COUNT((++stats.dots, stats.dot_px += uint32_t(size * size)));
    for (int dy = 0; dy < size; ++dy) {
        for (int dx = 0; dx < size; ++dx) {
            const int px = int(x) + dx, py = int(y) + dy;
            if (px >= 0 && px < W && py >= 0 && py < H) {
                fb[py * W + px] = c;
            }
        }
    }
}
uint64_t cell_key(int i, int j)
{
    return uint64_t(uint32_t(j)) << 32 | uint32_t(i);  // (shifted unsigned: a negative cell's bits as before, defined)
}
// A soft puff's reach, of a solid one's: its edge fades out to nothing, so it is drawn wider to look as big (and the
// clouds' budget counts it so)
constexpr float SOFT_REACH = 1.25f;
// A soft puff's colours by light (16 steps) and how far into the darker base (4 steps), or, against a low sun, how far
// out into the glowing rim (4 steps past half way): each made the first time it is wanted, and kept spread, ready to
// blend. (Making one is a call of its own, so that looking one up stays in line at every pixel.)
struct SoftRamp {
    C3 lit, shade, rimc;
    float rim;
    uint32_t c[8][16];  // (each set as it is made)
    uint16_t made[8] = {};
    SoftRamp(C3 l, C3 s, C3 rc, float rm) : lit(l), shade(s), rimc(rc), rim(rm) {}
    LAMPWORK_NOINLINE void make(int ti, int ui)
    {
        const C3 k = mixc(shade, lit, float(ti) / 15) * (ui < 4 ? 1 - 0.2f * float(ui) / 3 : 1.f);
        c[ui][ti] = spread(to565(ui < 4 ? k : mixc(k, rimc, rim * float(ui - 3) / 4)));
        made[ui] = uint16_t(made[ui] | 1 << ti);
    }
    uint32_t at(int ti, int ui)
    {
        if (!(made[ui] >> ti & 1)) {
            make(ti, ui);
        }
        return c[ui][ti];
    }
};
}  // namespace

P2 light_screen(const Camera &cam, V3 sun)
{
    P2 L{dot(sun, cam.right), -dot(sun, cam.up)};
    const float l = sqrtf(L.x * L.x + L.y * L.y);
    return l < 0.2f ? P2{0.f, -1.f} : P2{L.x / l, L.y / l};
}

void cloud_px(uint16_t *fb, float cx, float cy, float r, C3 lit, C3 shade, float cover, P2 L, float seed, float contrast, C3 rimc, float rim,
              float squash, bool flat_base)
{
    if (cover <= 0.02f || r < 0.4f) {
        return;
    }
    r *= sqrtf(std::min(1.f, cover));
    if (r < 0.5f) {
        return;
    }
    const float a1 = 0.13f * cosf(seed), a2 = 0.11f * sinf(seed * 1.7f), a3 = 0.07f * cosf(seed * 2.3f);
    const float R = r * 1.3f;
    const int x0 = std::max(0, int(cx - R)), x1 = std::min(W - 1, int(cx + R));
    const int y0 = std::max(0, int(cy - R * squash)), y1 = std::min(H - 1, int(cy + R * squash));
    if (x0 > x1 || y0 > y1) {
        return;
    }
    LAMPWORK_COUNT(++stats.puffs);
    const float inv = 1 / r, invs = 1 / (r * squash);
    const float edge0 = std::max(0.5f, 1 - 1.f / r);  // the outer pixel
    // inside this the outline's lobes and its ragged rim never reach: no test
    const float inner = std::min(1 - fabsf(a1) - fabsf(a2) - fabsf(a3), edge0), inner2 = inner * inner;
    const bool flat = contrast < 0.01f && rim <= 0;
    const uint16_t lit16 = to565(lit);
    // colours by light (16 steps) and how far into the darker base (4 steps), made as needed
    uint16_t ramp[4][16];
    uint16_t made[4] = {};
    auto colour = [&](float t, float under, float dn) -> uint16_t {
        if (flat) {
            return lit16;
        }
        const int ti = std::clamp(int(t * 15.99f), 0, 15), ui = std::clamp(int(under * 3.99f), 0, 3);
        if (rim > 0 && dn > 0.72f)    // the glowing rim: worked out here (only against a low sun)
        {
            C3 c = mixc(shade, lit, float(ti) / 15) * (1 - 0.2f * float(ui) / 3);
            return to565(mixc(c, rimc, rim * (dn - 0.72f) / 0.28f));
        }
        if (!(made[ui] >> ti & 1))
        {
            ramp[ui][ti] = to565(mixc(shade, lit, float(ti) / 15) * (1 - 0.2f * float(ui) / 3));
            made[ui] = uint16_t(made[ui] | 1 << ti);
        }
        return ramp[ui][ti];
    };
    const float tx = contrast * L.x * inv;  // the light's slope across a row
    // the lobes reach no further out than this (and no further in than inner): pixels past it aren't looked at
    const float outer = std::min(1.3f, 1 + fabsf(a1) + fabsf(a2) + fabsf(a3)), outer2 = outer * outer;
    // A pixel between inner and outer: in the outline or not, and the colour if it is (the outline's test: no divide
    // or root, the dearest steps on the ESP32-S31).
    auto rim_px = [&](uint16_t *row, int x, int y, float dx, float dy, float d2, float t, float under) {
        const float id = rsqrt_fast(d2), d = d2 * id;
        const float sn = dy * id, cs = dx * id, c2s2 = cs * cs - sn * sn;
        const float lobe = 1 + a1 * sn * (3 - 4 * sn * sn) + a2 * c2s2 + a3 * 4 * sn * cs * c2s2;
        if (d >= lobe || (d > edge0 * lobe && hash2(x + int(seed * 97), y, 41) < 0.25f)) {  // outside, or a gap in the ragged rim
            return;
        }
        row[x] = colour(t, under, rim > 0 ? d / lobe : 0);
    };
    for (int y = y0; y <= y1; ++y) {
        float dy = (float(y) + 0.5f - cy) * invs;
        const float under = flat_base ? clampf(dy, 0, 1) : 0;
        if (flat_base && dy > 0) {
            dy *= 1.35f;
        }
        const float dy2 = dy * dy;
        if (dy2 >= outer2) {
            continue;
        }
        uint16_t *row = fb + y * W;
        const float t0 = 0.5f + contrast * (((float(x0) + 0.5f - cx) * inv) * L.x + dy * L.y);  // (the light at x0)
        // this row's pixels within outer, and within inner (none if the row passes above or below it)
        const float wo = sqrtf(outer2 - dy2) * r;
        const int xa = std::max(x0, int(ceilf(cx - 0.5f - wo))), xb = std::min(x1, int(floorf(cx - 0.5f + wo)));
        LAMPWORK_COUNT(stats.puff_px += uint32_t(std::max(0, xb - xa + 1)));
        int ia = xb + 1, ib = xb;
        if (dy2 < inner2) {
            const float wi = sqrtf(inner2 - dy2) * r;
            ia = std::max(xa, int(ceilf(cx - 0.5f - wi + 0.01f))), ib = std::min(xb, int(floorf(cx - 0.5f + wi - 0.01f)));
        }
        for (int x = xa; x < std::min(ia, xb + 1); ++x) {  // the rim on the left (or the whole row, above and below)
            const float dx = (float(x) + 0.5f - cx) * inv;
            rim_px(row, x, y, dx, dy, dx * dx + dy2, t0 + float(x - x0) * tx, under);
        }
        // inside inner: solid, in runs of one colour (the light's steps across the row)
        for (int x = ia; x <= ib;) {
            const float t = t0 + float(x - x0) * tx;
            int run = ib - x + 1;
            if (!flat && tx != 0) {
                const int ti = std::clamp(int(t * 15.99f), 0, 15);
                if (tx > 0 ? ti < 15 : ti > 0) {  // the next step's edge, ahead
                    const float edge = float(tx > 0 ? ti + 1 : ti) / 15.99f;
                    run = std::clamp(int(ceilf((edge - t) / tx)), 1, run);
                }
            }
            const uint16_t c = colour(t, under, 0);
            for (const int end = x + run; x < end; ++x) {
                row[x] = c;
            }
        }
        for (int x = std::max(ib + 1, ia); x <= xb; ++x) {  // the rim on the right
            const float dx = (float(x) + 0.5f - cx) * inv;
            rim_px(row, x, y, dx, dy, dx * dx + dy2, t0 + float(x - x0) * tx, under);
        }
    }
}

void cloud_soft(uint16_t *fb, float cx, float cy, float r, C3 lit, C3 shade, float alpha, P2 L, float seed, float contrast, C3 rimc, float rim,
                bool flat_base)
{
    const int k0 = std::min(32, int(alpha * 32 + 0.5f));  // the middle's strength, of 32
    if (k0 <= 0 || r < 0.6f || cx + 1.4f * r < 0 || cx - 1.4f * r >= float(W)) {  // (its rows reach 1.34 r at most)
        return;
    }
    const int y0 = std::max(0, int(cy - r)), y1 = std::min(H - 1, int(cy + r));
    // its strength by d squared (d: 1 at its edge), in 32 steps: full out to a third, then easing out to nothing. Looked
    // at only as far out as it shows, and drawn in runs as far in as it is full
    uint8_t fall[32];
    int full = 0, shows = 0;
    for (int i = 0; i < 32; ++i) {
        fall[i] = uint8_t(float(k0) * (1 - smoothstep(0.33f, 1, sqrtf((float(i) + 0.5f) / 32))) + 0.5f);
        full = fall[i] == k0 ? i + 1 : full;
        shows = fall[i] > 0 ? i + 1 : shows;
    }
    const float full2 = float(full) / 32, shows2 = float(shows) / 32;
    LAMPWORK_COUNT(++stats.puffs);
    SoftRamp ramp{lit, shade, rimc, rim};
    const float inv = 1 / r, tx = contrast * L.x * inv;  // (the light's slope across a row)
    for (int y = y0; y <= y1; ++y) {
        float dy = (float(y) + 0.5f - cy) * inv;
        const int under = flat_base ? std::clamp(int(dy * 3.99f), 0, 3) : 0;
        if (flat_base && dy > 0) {
            dy *= 1.35f;
        }
        const float dy2 = dy * dy;
        if (dy2 >= shows2) {
            continue;
        }
        // the row's reach, lumpy (wider and narrower down the puff) and leaning a little, by its seed: no two alike
        const float lump = 1 + 0.14f * sinf(dy * 5.1f + seed) + 0.08f * sinf(dy * 9.3f + seed * 2.7f);
        const float mid = cx + r * 0.12f * sinf(dy * 3.7f + seed * 1.3f), half = sqrtf(shows2 - dy2) * r * lump, ix = inv / lump;
        const int xa = std::max(0, int(ceilf(mid - 0.5f - half))), xb = std::min(W - 1, int(floorf(mid - 0.5f + half)));
        LAMPWORK_COUNT(stats.puff_px += uint32_t(std::max(0, xb - xa + 1)));
        uint16_t *row = fb + y * W;
        const float t0 = 0.5f + contrast * dy * L.y + (float(xa) + 0.5f - cx) * tx;  // (the light at xa)
        // full strength in the middle (d squared under full2: its middle pixels, in runs), eased out past it
        const float core = full2 - dy2, wi = core > 0 ? sqrtf(core) / ix : -1;
        const int ia = std::max(xa, int(ceilf(mid - 0.5f - wi))), ib = std::min(xb, int(floorf(mid - 0.5f + wi)));
        // past the middle, pixel by pixel: d squared in the fall's steps as (x u + u0)^2 + e0, and the light's step as
        // x tk + tl
        const float u = ix * sqrtf(32.f), u0 = (0.5f - mid) * u, e0 = dy2 * 32;
        const float tk = tx * 15.99f, tl = (t0 - float(xa) * tx) * 15.99f;
        auto soft = [&](int xs, int xe) {
            for (int x = xs; x <= xe; ++x) {
                const float xf = float(x), q = xf * u + u0;
                const int i = int(q * q + e0);
                if (i < shows) {
                    const uint32_t c = ramp.at(std::clamp(int(xf * tk + tl), 0, 15), rim > 0 && i >= 16 ? 4 + (i - 16) / 4 : under);
                    const uint32_t k = fall[i];
                    row[x] = unspread((spread(row[x]) * (32 - k) + c * k + ROUND565) >> 5);
                }
            }
        };
        soft(xa, std::min(xb, ia - 1));  // the soft edge on the left (or the whole row, above and below)
        for (int x = ia; x <= ib;) {  // in runs of one colour (the light's steps across the row)
            const float t = t0 + float(x - xa) * tx;
            int run = ib - x + 1;
            const int ti = std::clamp(int(t * 15.99f), 0, 15);
            if (tx > 0 ? ti < 15 : tx < 0 && ti > 0) {  // the next step's edge, ahead
                const float edge = float(tx > 0 ? ti + 1 : ti) / 15.99f;
                run = std::clamp(int(ceilf((edge - t) / tx)), 1, run);
            }
            const uint32_t add = ramp.at(ti, under) * uint32_t(k0) + ROUND565, keep = uint32_t(32 - k0);
            for (const int end = x + run; x < end; ++x) {
                row[x] = unspread((spread(row[x]) * keep + add) >> 5);
            }
        }
        soft(std::max(ib + 1, std::max(xa, ia)), xb);  // the soft edge on the right
    }
}

// ---- the pool ----------------------------------------------------------------------------------
bool Fx::emit(FxKind kind, V3 p, V3 v, float size, float life, uint32_t color, float alpha, float grow)
{
    if (density < 1 && rng.f() > density) {
        return false;  // thinned out
    }
    FxBit b{p, v, life, life, size, grow, alpha, rng.range(0, TAU), 0, color, uint8_t(kind)};
    if (n_ < MAX) {
        b_[n_++] = b;
        return true;
    }
    b_[rng.below(MAX)] = b;  // full: an old one makes way
    return false;
}

void Fx::step(float dt, V3 wind, FxWorld &world)
{
    int k = 0;
    for (int i = 0; i < n_; ++i) {
        FxBit q = b_[i];
        q.life -= dt;
        if (q.life <= 0) {
            continue;
        }
        bool keep = true;
        switch (q.kind) {
        case FX_DUST:
        case FX_SMOKE:
        case FX_POWDER:
        case FX_MIST: {
            // drag towards the wind, and a climb (dust, smoke) or a settle (powder, spray)
            const float rise = q.kind == FX_DUST ? 0.75f : q.kind == FX_SMOKE ? 0.6f : q.kind == FX_POWDER ? -0.25f : -0.4f;
            const float drag = q.kind == FX_POWDER ? 1.4f : 1.9f;
            const V3 target = wind * 0.7f + V3{0, rise, 0};
            q.v = q.v + (target - q.v) * std::min(1.f, drag * dt);
            q.p = q.p + q.v * dt;
            q.size += q.grow * dt;
            const float g0 = world.ground(q.p.x, q.p.z), g = g0 + q.size * 0.4f;
            if (q.p.y < g) {
                q.p.y = g;
            }
            q.above = q.p.y - g0;
            break;
        }
        default: {
            q.v = q.v + V3{0, -9.8f, 0} * dt;
            q.v = q.v * (1 - 0.25f * dt);
            q.p = q.p + q.v * dt;
            float g = world.ground(q.p.x, q.p.z), level;
            const bool wet = world.water(q.p.x, q.p.z, &level) && level > g;
            if (wet) {
                g = level;
            }
            if (q.p.y < g && q.v.y < 0) {
                world.land(q, wet);
                keep = false;
            }
        }
        }
        if (keep) {
            b_[k++] = q;
        }
    }
    n_ = k;
}

float Fx::cloud_scale(const Camera &cam, float budget_px) const
{
    float area = 0;
    for (int i = 0; i < n_; ++i) {
        const FxBit &q = b_[i];
        if (q.kind > FX_MIST) {
            continue;
        }
        const V3 c = cam.to_cam(q.p);
        if (c.z < 0.35f) {
            continue;
        }
        const float r = clampf(q.size * cam.focal / c.z * (0.6f + fmodf(q.seed * 0.371f, 1.f)), 0.6f, 34.f);
        const P2 s = cam.project(c);
        if (s.x < -r || s.y < -r || s.x > 2 * cam.cx + r || s.y > 2 * cam.cy + r) {
            continue;  // (off the screen)
        }
        area += r * r * (q.kind == FX_DUST || q.kind == FX_POWDER ? SOFT_REACH * SOFT_REACH : 1.f);  // (a soft one: as wide as it is drawn)
    }
    area *= PI;
    return area > budget_px ? sqrtf(budget_px / area) : 1.f;
}

void Fx::draw(uint16_t *fb, const Camera &cam, const Light &light, int i, const FxView &view) const
{
    const FxBit &q = b_[i];
    const V3 c = cam.to_cam(q.p);
    if (c.z < 0.35f) {
        return;
    }
    const P2 s = cam.project(c);
    const float age = q.life / q.total, fk = light.fog(c.z);
    float r = q.size * cam.focal / c.z;
    const C3 haze = c3(light.haze);
    // how much light there is where it is: as bright as by day in the day, as dim as the land by night (a quarter),
    // brighter where the lamp (headlamps) or a glow (a lantern) catches it; and its colour, lm (as lit as lk): by night
    // the moon's and the sky's, warmer in the lamp's and the glows' light (it glowed grey), by day white
    const C3 sky = light.light_at(V3{0, 1, 0}) * 1.18f;
    const float lamp = 1.4f * light.lamp_at(q.p);
    float lk = lum(sky) + lamp;
    C3 lc = sky + light.lamp_col * lamp;
    for (int g = 0; g < light.n_glows; ++g) {
        const float k = 1.2f * light.glow_at(light.glows[g], q.p);
        lk += k, lc = lc + light.glows[g].col * k;
    }
    lk = clampf(lk, 0.08f, 1.f);
    const C3 lm = mixc(lc * (lk / std::max(0.001f, lum(lc))), C3{255, 255, 255} * lk, smoothstep(0.6f, 0.95f, lum(sky)));
    switch (q.kind) {
    case FX_DUST:
    case FX_SMOKE:
    case FX_POWDER:
    case FX_MIST: {
        float cover = smoothstep(1.2f, 4.5f, c.z);  // thin near the lens, never a wall in front of it
        if (c.z < view.avoid_depth) {               // between the camera and the player: smaller over them
            const float ex = s.x - view.avoid_x, ey = s.y - view.avoid_y, dd = sqrtf(ex * ex + ey * ey);
            cover *= 0.12f + 0.88f * smoothstep(view.avoid_r * 0.6f, view.avoid_r * 1.4f + r, dd);  // (the vehicle stays in sight)
        }
        if (q.kind == FX_SMOKE) {
            cover *= q.alpha;
        }
        r *= 0.6f + fmodf(q.seed * 0.371f, 1.f);  // puffs of different sizes
        r = std::max(0.6f, clampf(r, 0.6f, 34.f) * view.cloud_scale);
        C3 lit, shade;
        const C3 base = c3(q.color);
        switch (q.kind) {
        case FX_POWDER:
            lit = {250, 252, 255}, shade = {185, 198, 222};
            break;
        case FX_MIST:
            lit = {248, 252, 255}, shade = {200, 220, 232};
            break;
        case FX_SMOKE:
            lit = base * 1.15f, shade = base * 0.8f;
            break;
        default: {  // the ground's colour: lighter in the sun, darker in shade, darker near the ground
            lit = mixc(base * 1.25f, modulate(base * 1.25f, light.sun_col), 0.35f);
            shade = mixc(base * 0.8f, modulate(base * 0.8f, light.amb_col), 0.35f);
            const float base_k = 0.82f + 0.18f * smoothstep(0.2f, 1.6f, q.above);
            lit = lit * base_k, shade = shade * base_k;
        }
        }
        lit = mixc(modulate(lit, lm), haze, fk);
        shade = mixc(modulate(shade, lm), haze, fk);
        const float back = dot(cam.fwd, light.sun);  // looking into a low sun: the rims glow
        const float rim = light.sun.y < 0.45f && back > 0.3f ? 0.7f * (back - 0.3f) / 0.7f : 0;
        const C3 rimc = mixc(lit, light.sun_col * lk, 0.6f);
        const bool flat_base = q.kind != FX_DUST;  // dust: no underside of its own, the puffs merge
        if (q.kind == FX_DUST || q.kind == FX_POWDER) {  // soft, see-through puffs that merge into a plume, fading as they die
            const float cv = std::min(1.f, cover);
            cloud_soft(fb, s.x, s.y, r * sqrtf(cv) * SOFT_REACH, lit, shade, (q.kind == FX_DUST ? 0.7f : 0.8f) * (0.5f + 0.5f * cv) * smoothstep(0, 0.4f, age),
                       view.light, q.seed, 0.4f, rimc, rim, flat_base);
        } else if (age >= 0.4f) {
            cloud_px(fb, s.x, s.y, r, lit, shade, cover, view.light, q.seed, 0.4f, rimc, rim, 1, flat_base);
        } else {  // dying: smaller solid lobes that shrink away
            const float k = sqrtf(age / 0.4f);
            for (int l = 0; l < 3; ++l) {
                const float a = q.seed * 2.3f + float(l) * 2.1f;
                const float rr = r * (0.42f + 0.12f * float(l)) * k;
                const float off = r * 0.5f * (1.3f - k * 0.3f);
                cloud_px(fb, s.x + off * cosf(a), s.y + off * sinf(a) * 0.6f, rr, lit, shade, cover, view.light, q.seed + float(l), 0.4f, rimc, rim, 1,
                         flat_base);
            }
        }
        break;
    }
    case FX_BLADE: {  // a blade of water thrown up: white, solid
        P2 tail;
        if (!cam.screen(q.p - q.v * 0.14f, &tail)) {
            return;
        }
        const float w = clampf(r, 1.2f, 2.6f);
        float dx = s.x - tail.x, dy = s.y - tail.y;
        const float l = std::max(0.5f, sqrtf(dx * dx + dy * dy));
        dx /= l, dy /= l;
        P2 tri[3] = {{s.x - dy * w, s.y + dx * w}, {s.x + dy * w, s.y - dx * w}, tail};
        fill_poly(fb, tri, 3, to565(mixc(modulate(C3{248, 252, 255}, lm), haze, fk * 0.5f)));
        break;
    }
    default: {  // a chunk or a drop
        if (c.z < 1.6f) {  // flying past the lens: not drawn (it would be a blot)
            return;
        }
        r = clampf(r * (q.kind == FX_DROP ? 1.15f : 1.f), q.kind == FX_DROP ? 0.7f : 0.75f, q.kind == FX_MUD ? 4.f : 2.5f);
        const bool snowy = (q.color & 0xE0E0E0) == 0xE0E0E0;
        const C3 own = c3(q.color) * (q.kind == FX_GRIT ? 0.6f : 0.85f);
        const C3 warm = modulate(mixc(own, modulate(own, light.sun_col), 0.3f), lm);
        C3 lit = mixc(warm * 1.15f, haze, fk), dark = mixc(warm * 0.75f, haze, fk);
        if (q.kind == FX_DROP) {
            lit = mixc(modulate(C3{255, 255, 255}, lm), haze, fk * 0.5f), dark = mixc(modulate(c3(0xA8C8DC), lm), haze, fk * 0.5f);
        } else if (snowy) {
            lit = mixc(modulate(C3{240, 245, 255}, lm), haze, fk * 0.5f), dark = mixc(modulate(C3{185, 198, 222}, lm), haze, fk * 0.5f);
        }
        P2 tail;  // a short streak behind some, when fast: solid, 1 px, at most 4 px
        if ((q.kind != FX_GRIT || fmodf(q.seed, 1.f) < 0.3f) && length(q.v) > 3 && cam.screen(q.p - q.v * 0.025f, &tail)) {
            const float dx = tail.x - s.x, dy = tail.y - s.y, l = sqrtf(dx * dx + dy * dy);
            if (l > 2) {
                const float m = std::min(l, 4.f) / l;
                line(fb, s.x, s.y, s.x + dx * m, s.y + dy * m, to565(q.kind == FX_DROP ? mixc(dark, lit, 0.6f) : dark * 0.85f));
            }
        }
        if (q.kind == FX_DROP || r < 1.1f) {
            dot_px(fb, s.x - r * 0.5f, s.y - r * 0.5f, to565(q.kind == FX_DROP ? lit : mixc(dark, lit, 0.5f)), std::max(1, int(r + 0.5f)));
            break;
        }
        P2 pts[5];  // a matte, uneven chunk
        for (int k = 0; k < 5; ++k) {
            const float a = q.seed + float(k) * TAU / 5;
            const float rr = r * (0.7f + 0.5f * fabsf(sinf(q.seed * 3.1f + float(k) * 1.9f)));
            pts[k] = {s.x + rr * cosf(a), s.y + rr * sinf(a)};
        }
        fill_poly(fb, pts, 5, to565(mixc(dark, lit, 0.3f + 0.4f * fabsf(sinf(q.seed * 5.3f)))));
    }
    }
}

// ---- cells -------------------------------------------------------------------------------------
void CellIndex::add(float x, float z, float cell, int item)
{
    if (n_ >= MAX) {
        return;
    }
    e_[n_++] = uint64_t(cell_key(int(floorf(x / cell)), int(floorf(z / cell)))) << 16 | uint64_t(item & 0xFFFF);
}

void CellIndex::sort()
{
    std::sort(e_, e_ + n_);
}

void CellIndex::range(int i, int j, int *first, int *last) const
{
    if (n_ == 0) {
        *first = *last = 0;
        return;
    }
    const uint64_t k = uint64_t(cell_key(i, j)) << 16;
    *first = int(std::lower_bound(e_, e_ + n_, k) - e_);
    *last = int(std::lower_bound(e_, e_ + n_, k | 0xFFFF) - e_);
    if (*last < n_ && e_[*last] == (k | 0xFFFF)) {
        ++*last;
    }
}

// ---- splats and foam --------------------------------------------------------------------------
void Splats::add(const Splat &s)
{
    s_[head_] = s;
    shape_[head_].ok = false;
    head_ = (head_ + 1) % MAX;
    n_ = std::min(n_ + 1, MAX);
}

void Splats::step(float dt, float now)
{
    for (int i = 0; i < n_; ++i) {
        Splat &q = s_[i];
        if (q.foam && now - q.born < q.fade) {
            q.p = q.p + q.vel * dt;
            q.vel = q.vel * (1 - 0.8f * dt);
        }
    }
}

void Splats::index(float cell)
{
    cells_.clear();
    for (int i = 0; i < n_; ++i) {
        cells_.add(s_[i].p.x, s_[i].p.z, cell, i);
    }
    cells_.sort();
}

void Splats::draw_cell(uint16_t *fb, const Camera &cam, const Light &light, const FxWorld &world, int ci, int cj, float now, P2 L) const
{
    int a, b;
    cells_.range(ci, cj, &a, &b);
    for (int n = a; n < b; ++n) {
        const int idx = cells_.item(n);
        const Splat &q = s_[idx];
        const float age = (now - q.born) / q.fade;
        if (age >= 1 || age < 0) {
            continue;
        }
        if (q.foam) {  // opaque white, flat on the water; old foam breaks into smaller flecks
            P2 fs;
            float fd;
            if (!cam.screen(q.p, &fs, &fd)) {
                continue;
            }
            const float squash = clampf(fabsf(norm(cam.pos - q.p).y), 0.18f, 1.f);
            const C3 white = mixc(light.lit(0xF4FAFF, {0, 1, 0}, q.p, cam.pos, 0, 0.5f), c3(light.haze), light.fog(fd));
            const C3 grey = mixc(white, c3(0x9EB8CC), 0.4f);
            const float rr = q.r * (1 + age * 0.6f) * cam.focal / fd;
            if (age < 0.45f) {
                cloud_px(fb, fs.x, fs.y, rr * 1.4f, white, grey, 1, L, q.turn, 0.2f, white, 0, squash, false);
            } else {
                const float kk = 1 - (age - 0.45f) / 0.55f;
                for (int l = 0; l < 3; ++l) {
                    const float an = q.turn + float(l) * 2.1f;
                    cloud_px(fb, fs.x + rr * cosf(an), fs.y + rr * sinf(an) * squash, rr * 0.6f * kk, white, grey, 1, L, q.turn + float(l), 0.2f, white, 0,
                             squash, false);
                }
            }
            continue;
        }
        Shape &sh = shape_[idx];
        if (!sh.ok) {  // its ragged outline, laid on the ground: once
            for (int e = 0; e < 7; ++e) {
                const float an = q.turn + float(e) * TAU / 7;
                const float jr = q.r * (0.7f + 0.3f * hash2(idx, e, 91));
                const float x = q.p.x + jr * cosf(an), z = q.p.z + jr * sinf(an);
                sh.poly[e] = {x, world.ground(x, z) + 0.03f, z};
            }
            sh.ok = true;
        }
        cam.tint_world(fb, sh.poly, 7, to565(light.lit(q.col, {0, 1, 0}, q.p, cam.pos, 0.4f)), int(float(q.k) * (1 - age) + 0.5f));
    }
}

// ---- tracks ------------------------------------------------------------------------------------
void Tracks::add(const Track &t)
{
    t_[head_] = t;
    head_ = (head_ + 1) % MAX;
    n_ = std::min(n_ + 1, MAX);
}

void Tracks::index(float cell)
{
    cells_.clear();
    for (int i = 0; i < n_; ++i) {
        const V3 c = (t_[i].q[0] + t_[i].q[2]) * 0.5f;
        cells_.add(c.x, c.z, cell, i);
    }
    cells_.sort();
}

void Tracks::draw_cell(uint16_t *fb, const Camera &cam, int ci, int cj, float now) const
{
    int a, b;
    cells_.range(ci, cj, &a, &b);
    for (int n = a; n < b; ++n) {
        const Track &s = t_[cells_.item(n)];
        const float fade = 1 - clampf((now - s.born) / s.fade, 0, 1);
        const int k = int(float(s.k) * fade + 0.5f);
        if (k > 0) {
            cam.tint_world(fb, s.q, 4, to565(c3(s.col)), k);
        }
    }
}

// ---- ripples -----------------------------------------------------------------------------------
void Ripples::add(V3 p, float now)
{
    if (n_ < MAX) {
        r_[n_++] = {p, now};
    }
}

void Ripples::step(float now)
{
    int k = 0;
    for (int i = 0; i < n_; ++i) {
        if (now - r_[i].born < 1.6f) {
            r_[k++] = r_[i];
        }
    }
    n_ = k;
}

void Ripples::index(float cell)
{
    cells_.clear();
    for (int i = 0; i < n_; ++i) {
        cells_.add(r_[i].p.x, r_[i].p.z, cell, i);
    }
    cells_.sort();
}

void Ripples::draw_cell(uint16_t *fb, const Camera &cam, int ci, int cj, float now) const
{
    int a, b;
    cells_.range(ci, cj, &a, &b);
    for (int n = a; n < b; ++n) {
        const R &r = r_[cells_.item(n)];
        const float age = now - r.born, rad = 0.4f + age * 1.1f;
        const int k = int(10 * (1 - age / 1.6f));
        if (k <= 0) {
            continue;
        }
        V3 outer[12], inner[12];
        for (int e = 0; e < 12; ++e) {
            const float an = float(e) * TAU / 12;
            outer[e] = r.p + V3{rad * cosf(an), 0, rad * sinf(an)};
            inner[e] = r.p + V3{rad * 0.85f * cosf(an), 0, rad * 0.85f * sinf(an)};
        }
        for (int e = 0; e < 12; ++e) {
            const int e2 = (e + 1) % 12;
            V3 q[4] = {inner[e], outer[e], outer[e2], inner[e2]};
            cam.tint_world(fb, q, 4, to565(c3(0xE8F4FC)), k);
        }
    }
}

// ---- motes -------------------------------------------------------------------------------------
void Motes::reset(V3 eye, uint32_t seed)
{
    Rng r(seed);
    for (M &m : m_) {
        const float ph = r.range(0, TAU);
        m = {eye + V3{r.range(-14, 14), r.range(-2, 10), r.range(-4, 24)}, ph, sinf(ph), cosf(ph)};
    }
}

void Motes::step(float dt, V3 eye, float fall, V3 wind, float now, int count)
{
    const float s1 = sinf(now * 1.3f), c1 = cosf(now * 1.3f), s2 = sinf(now), c2 = cosf(now);  // the sway's clocks, once a step
    streak_ = V3{-wind.x, fall, -wind.z} * (0.42f / std::max(fall, 1.f));
    for (int i = 0; i < std::min(count, MAX); ++i) {
        M &m = m_[i];
        // sin(now 1.3 + phase) and cos(now + phase) by the angle sums
        m.p = m.p + (wind + V3{0.4f * (s1 * m.cp + c1 * m.sp), -fall, 0.3f * (c2 * m.cp - s2 * m.sp)}) * dt;
        const V3 d = m.p - eye;  // wrap round the camera
        if (d.x < -14) {
            m.p.x += 28;
        } else if (d.x > 14) {
            m.p.x -= 28;
        }
        if (d.z < -14) {
            m.p.z += 38;
        } else if (d.z > 24) {
            m.p.z -= 38;
        }
        if (d.y < -3) {
            m.p.y += 13;
        } else if (d.y > 10) {
            m.p.y -= 13;
        }
    }
}

void Motes::draw(uint16_t *fb, const Camera &cam, const Light &light, int i, MoteKind kind, float now) const
{
    const M &m = m_[i];
    const V3 c = cam.to_cam(m.p);
    if (c.z < 1.2f) {
        return;
    }
    const P2 s = cam.project(c);
    if (s.x < -4 || s.x > W + 4 || s.y < -4 || s.y > H + 4) {
        return;
    }
    const float fk = light.fog(c.z);
    switch (kind) {
    case MOTE_SNOW: {  // 3 px near, 2 px, then 1 px far; solid
        const int size = c.z < 2.5f ? 3 : c.z < 7 ? 2 : 1;
        dot_px(fb, s.x - float(size) * 0.5f, s.y - float(size) * 0.5f, to565(mixc(C3{255, 255, 255}, c3(light.haze), fk * 0.6f)), size);
        break;
    }
    case MOTE_LEAF: {  // a tumbling leaf, its face turning to and from the light
        const float a = now * 4 + m.phase, r = clampf(0.09f * cam.focal / c.z, 1.2f, 2.2f);
        const uint32_t lc = i % 3 == 0 ? 0xE6A834 : i % 3 == 1 ? 0xD0642A : 0xB8452A;
        P2 q[4] = {{s.x + r * cosf(a), s.y + r * 0.5f * sinf(a)}, {s.x - r * 0.4f * sinf(a), s.y + r * cosf(a) * 0.4f},
            {s.x - r * cosf(a), s.y - r * 0.5f * sinf(a)}, {s.x + r * 0.4f * sinf(a), s.y - r * cosf(a) * 0.4f}
        };
        fill_poly(fb, q, 4, to565(mixc(light.lit(lc, {0, 1, 0}, m.p, cam.pos, 0) * (0.75f + 0.25f * sinf(a * 1.7f)), c3(light.haze), fk)));
        break;
    }
    case MOTE_RAIN: {  // a streak along its fall (slanting in the wind), paler against the dark, dimmer by night
        const V3 tail = cam.to_cam(m.p + streak_);
        if (tail.z < 1.2f) {
            break;
        }
        const P2 t = cam.project(tail);
        const float lk = clampf(light.intensity(V3{0, 1, 0}) * 1.18f + 1.4f * light.lamp_at(m.p), 0.35f, 1.f);
        line(fb, s.x, s.y, t.x, t.y, to565(mixc(mixc(C3{205, 215, 228}, light.amb_col, 0.3f) * lk, c3(light.haze), fk * 0.7f)), cam.transposed);
        break;
    }
    case MOTE_DUST:
        cloud_px(fb, s.x, s.y, std::max(0.8f, 0.04f * cam.focal / c.z), C3{255, 230, 192}, C3{216, 184, 144}, 0.5f * (1 - fk), light_screen(cam, light.sun),
                 m.phase, 0.3f, C3{255, 230, 192}, 0);
        break;
    }
}

}  // namespace lampwork
