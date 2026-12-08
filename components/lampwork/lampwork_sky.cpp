// SPDX-License-Identifier: Apache-2.0
// A sky for 3D scenes (lampwork_sky.h).
#include "lampwork_sky.h"

#include <assert.h>

namespace lampwork {

namespace {
// Two pixels of one colour at p (two: the colour in both halves) as one 32-bit store; p must be 4-byte aligned.
// memcpy is within C++'s aliasing rules (a store through a uint32_t pointer into a uint16_t frame is not), and the
// alignment hint lets GCC and Clang make it one store rather than two.
inline void put2(uint16_t *p, uint32_t two)
{
#if defined(__GNUC__) || defined(__clang__)
    memcpy(__builtin_assume_aligned(p, 4), &two, sizeof two);
#else
    memcpy(p, &two, sizeof two);
#endif
}
}  // namespace

// The night sky's stars, worked out once: all over the sky, and a band of faint ones close together along a
// great circle tilted across it.
void Sky::make_stars()
{
    for (int k = 0; k < 220; ++k) {
        V3 d;
        if (k < 150) {
            const float az = hash2(k, 1, 501) * TAU, el = asinf(0.08f + 0.92f * hash2(k, 2, 502));
            d = {cosf(el) * sinf(az), sinf(el), cosf(el) * cosf(az)};
        } else {
            const float t = hash2(k, 3, 503) * TAU, off = (hash2(k, 4, 504) - 0.5f) * 0.18f;
            d = norm(V3{cosf(t), 0.55f * sinf(t) + off, 0.83f * sinf(t) - off});
        }
        const float b = k < 150 ? 0.35f + 0.65f * hash2(k, 5, 505) * hash2(k, 6, 506) : 0.22f + 0.2f * hash2(k, 7, 507);
        const float h = hash2(k, 9, 509);
        stars_[k] = {int8_t(d.x * 127), int8_t(d.y * 127), int8_t(d.z * 127), uint8_t(b * 255), uint8_t(h < 0.2f ? 1 : h > 0.85f ? 2 : 0),
                     uint8_t(20 + 60 * hash2(k, 8, 508))
                    };
    }
    stars_made_ = true;
}

// The night sky over the gradient (the land is drawn over it later): the stars by their own light, twinkling;
// the moon, a disc with darker seas and a halo.
void Sky::draw_night(uint16_t *fb, const Camera &cam, const SkyStyle &st, float time) const
{
    if (st.stars > 0.02f) {
        static const uint16_t COL[3] = {to565(C3{245, 245, 255}), to565(C3{255, 226, 190}), to565(C3{200, 215, 255})};
        const int k32 = int(st.stars * 32 * 256);
        for (int k = 0; k < 220; ++k) {
            const Star &s = stars_[k];
            if (s.y < 10) {  // (under the horizon's haze)
                continue;
            }
            // (Camera::screen's sums, the depth first: about half the stars are behind the camera)
            const V3 d = (cam.pos + V3{float(s.x), float(s.y), float(s.z)} * 8) - cam.pos;
            const float cz = dot(d, cam.fwd);
            if (cz < cam.z_near) {
                continue;
            }
            const P2 p = cam.project({dot(d, cam.right), dot(d, cam.up), cz});
            const int x = int(p.x), y = int(p.y);
            if (x < 0 || y < 0 || x >= W || y >= H || float(s.y) * (1 / 127.f) < std::max(std::max(pf_[x >> 1], pn_[x >> 1]), pl_[x >> 1]) + 0.004f) {
                continue;  // (off the frame, or behind the ridges)
            }
            // (a twinkle: a triangle wave, 0.75..1)
            const uint32_t ph = (uint32_t(time * float(s.rate) * 2.6f) + uint32_t(k) * 37u) & 255u;
            const int tw = 192 + int(ph < 128 ? ph : 255 - ph) / 2;
            const int a = (k32 >> 8) * s.b * tw >> 16;
            uint16_t &px = fb[y * W + x];
            px = mix565(px, COL[s.col], std::min(a, 32));
        }
    }
    if (st.moon > 0.02f && st.moon_dir.y > -0.02f) {
        P2 c;
        if (cam.screen(cam.pos + st.moon_dir * 1000, &c) &&
                !(c.x >= 0 && c.x < W && st.moon_dir.y < std::max(std::max(pf_[int(c.x) >> 1], pn_[int(c.x) >> 1]), pl_[int(c.x) >> 1]))) {  // (not behind the ridges)
            const float r = 0.032f * cam.focal;
            cam.glow_at(fb, cam.pos + st.moon_dir * 1000, 1000 * 0.11f, to565(C3{120, 130, 165} * st.moon), 0.2f, 26);
            const uint16_t sea_c = to565(C3{190, 192, 188}), land_c = to565(C3{240, 240, 228});
            const int k_rim = std::clamp(int(st.moon * 22), 0, 32), k_in = std::clamp(int(st.moon * 32), 0, 32);
            for (int y = std::max(0, int(c.y - r) - 1); y <= std::min(H - 1, int(c.y + r) + 1); ++y) {
                for (int x = std::max(0, int(c.x - r) - 1); x <= std::min(W - 1, int(c.x + r) + 1); ++x) {
                    const float dx = (float(x) + 0.5f - c.x) / r, dy = (float(y) + 0.5f - c.y) / r, q = dx * dx + dy * dy;
                    if (q > 1) {
                        continue;
                    }
                    const bool sea = hash2(int((dx + 2) * 3), int((dy + 2) * 3), 77) > 0.62f;  // (its darker seas)
                    uint16_t &p = fb[y * W + x];
                    p = mix565(p, sea ? sea_c : land_c, q > 0.8f ? k_rim : k_in);
                }
            }
        }
    }
}

void Sky::make_clouds(uint32_t seed, int count)
{
    Rng r(seed);
    n_clouds_ = std::min(count, 16);
    for (int k = 0; k < n_clouds_; ++k) {
        clouds_[k] = {r.range(-PI, PI), r.range(0.08f, 0.4f), r.range(0.05f, 0.11f)};
    }
}

void Sky::draw(uint16_t *fb, const Camera &cam, const Light &light, const SkyStyle &st, float time)
{
    assert(reinterpret_cast<uintptr_t>(fb) % 4 == 0);  // the frame is 4-byte aligned (lampwork.h): put2 stores 32-bit words
    const int64_t t0 = clock_us ? clock_us() : 0;
    // per block column: the ridge lines (no roll: a column is one azimuth)
    constexpr int BW = W / 2, BH = H / 2;
    const float inv_f = 1 / cam.focal;
    for (int bx = 0; bx < BW; ++bx) {
        const float a = (float(bx * 2) + 1 - cam.cx) / cam.focal;
        const V3 d = cam.right * a + cam.fwd;
        const float az = atan2f(d.x, d.z);
        if (profile4_) {
            float p[4];
            profile4_(ctx_, az, st.landmarks, p);
            pf_[bx] = p[0], pn_[bx] = p[1], pl_[bx] = p[2], psl_[bx] = p[3];
        } else {
            pf_[bx] = profile_ ? profile_(ctx_, az, 0) : 0.05f;
            pn_[bx] = profile_ ? profile_(ctx_, az, 1) : 0.02f;
            pl_[bx] = st.landmarks && profile_ ? profile_(ctx_, az, 2) : -1.f;
            psl_[bx] = pl_[bx] > -0.5f ? profile_(ctx_, az, 3) : 9.f;
        }
        top_[bx] = std::max(pn_[bx], std::max(pl_[bx], pf_[bx]));
        col_a_[bx] = (float(bx * 2) + 1 - cam.cx) * inv_f;
        if (st.dusk_k > 0.01f) {  // (toward the sun: warm; away: the sky's own blue)
            const float sl = sqrtf(light.sun.x * light.sun.x + light.sun.z * light.sun.z) + 1e-4f;
            const float dl = sqrtf(d.x * d.x + d.z * d.z) + 1e-4f, c = (d.x * light.sun.x + d.z * light.sun.z) / (sl * dl);
            warm_[bx] = st.dusk_k * (0.25f + 0.75f * smoothstep(-0.2f, 1.f, c));
        } else {
            warm_[bx] = 0;
        }
        front_[bx] = 0, front_up_[bx] = 0;
        if (st.front_k > 0.01f) {  // (a storm front: the half of the sky toward it, whole straight on; its top ragged)
            const float c = (d.x * st.front_dir.x + d.z * st.front_dir.z) / (sqrtf(d.x * d.x + d.z * d.z) + 1e-4f);
            if (c > -0.15f) {
                auto tri = [](float x) {  // (-1..1 and back each 1; x > 0)
                    return 4 * fabsf(x - float(int(x)) - 0.5f) - 1;
                };
                const float w = az * (1 / TAU) + 1;  // (0.5..1.5 round the sky)
                front_[bx] = smoothstep(-0.15f, 0.75f, c);
                front_up_[bx] = int8_t(6 * st.front_k * (0.6f * tri(w * 9) + 0.4f * tri(w * 23 + 0.3f)));  // (in table rows)
            }
        }
    }
    col_a_[BW] = (float(BW * 2) + 1 - cam.cx) * inv_f;  // (the last span's far end)
    P2 sun_px;
    const bool sun_on = cam.screen(cam.pos + light.sun * 1000, &sun_px);
    const C3 sunc = light.sun_col;
    // colour tables for this frame (lut_): the sky by elevation, the ridges by depth under their line
    uint16_t *sky = lut_, *nearc = lut_ + T_NEAR, *farc = lut_ + T_FAR, *sky_up = lut_ + T_SKY_UP;
    uint16_t *sky_warm = lut_ + T_WARM;    // (the glow's levels, SKY_N apart)
    uint16_t *landc = lut_ + T_LAND;       // (the far landmarks, by depth under their line)
    uint16_t *lands = lut_ + T_LANDS;      // (and a snowy one's)
    uint16_t *sky_front = lut_ + T_FRONT;  // (a front's levels, SKY_N apart)
    bool warm = false;
    for (int bx = 0; bx < BW && !warm; ++bx) {
        warm = warm_[bx] > 0.02f;
    }
    const int front_q = st.front_k > 0.01f ? std::max(1, int(st.front_k * 24 + 0.5f)) : 0, flash_q = front_q ? int(st.front_flash * 4 + 0.5f) : 0;
    const FrontLook front(st.front, front_q, flash_q);                       // a storm front
    const float f_over = front.top + 0.06f + 6 / ((SKY_N - 1) / (E1 - E0));  // (above its highest top: none of it)
    const TableKey key{st.haze,      st.zenith,    st.near_hills, st.far_hills, st.glow,      st.dusk_glow, st.landmark, front_q ? st.front : C3{},
                       st.face_glow, st.snow_caps, st.dusk_k,     st.landmarks, warm,         front_q,      flash_q};
    // (the colour tables: made again only when what they are made from has moved further than they would show; at dawn
    // and dusk the light changes every frame, by that much only a few times a second)
    if (!tables_set_ || !key.close_to(tables_key_)) {
        tables_key_ = key, tables_set_ = true;
        ++tables_made;
        make_tables(st, front, warm, front_q);
    }
    const float sky_k = float(SKY_N - 1) / (E1 - E0), near_k = float(RIDGE_N - 1) / NEAR_D, far_k = float(RIDGE_N - 1) / FAR_D;
    constexpr int SPAN = 4;  // the elevation is worked out every 4 blocks and drawn straight between
    // (cover_ and the camera's right.y in locals: as the compiler sees it, a store into the frame might change them,
    // and it would read them again after every block)
    const float *const cover = cover_;
    const float right_y = cam.right.y;
    const bool glow_over = st.sun_glow_over;
    for (int by = 0; by < BH; ++by) {
        const float b = (cam.cy - float(by * 2) - 1) * inv_f;
        const float yb = cam.up.y * b + cam.fwd.y, b2 = 1 + b * b;
        const bool sun_row = sun_on && fabsf(float(by * 2) - sun_px.y) < 120;
        uint16_t *row0 = fb + by * 2 * W, *row1 = fb + (by * 2 + 1) * W;
        auto elev = [&](int bx) {
            const float a = col_a_[bx];
            return (right_y * a + yb) / sqrtf(b2 + a * a);
        };
        float e_lo = elev(0), e_hi = elev(SPAN);
        bool any = false;  // (a block of this row drawn)
        for (int bx = 0; bx < BW; ++bx) {
            if (bx % SPAN == 0 && bx) {
                e_lo = e_hi;
                e_hi = elev(std::min(bx + SPAN, BW));
            }
            const float e = e_lo + (e_hi - e_lo) * float(bx % SPAN) * (1.f / SPAN);
            if (cover && e < cover[bx]) {  // the land will be drawn over this
                continue;
            }
            any = true;
            LAMPWORK_COUNT(stats.sky_px += 4);
            const float a = col_a_[bx];
            const float pn = pn_[bx], pf = pf_[bx], pl = pl_[bx];
            uint16_t px;
            if (e < top_[bx]) {  // (under a ridge line: e is under one of the three)
                if (e < pn) {
                    px = nearc[std::min(RIDGE_N - 1, int((pn - e) * near_k))];
                } else if (e < pl) {
                    px = (e > psl_[bx] ? lands : landc)[std::min(RIDGE_N - 1, int((pl - e) * near_k))];
                } else {
                    px = farc[std::min(RIDGE_N - 1, int((pf - e) * far_k))];
                }
            } else {
                const int si = std::clamp(int((e - E0) * sky_k), 0, SKY_N - 1);
                px = ((bx ^ by) & 1) ? sky_up[si] : sky[si];  // (a checker of the two: the level between them)
                if (warm && warm_[bx] > 0.02f) {  // (the low sun's glow: the nearest of its levels, dithered only to the next)
                    const float wl = warm_[bx] * WARM_LV;
                    const int lv = std::min(WARM_LV, int(wl + bayer(bx, by)));  // 0..WARM_LV: none .. all
                    if (lv > 0) {
                        px = sky_warm[(lv - 1) * SKY_N + si];
                    }
                }
                if (front_q && e < f_over && front_[bx] > 0.02f) {  // (a storm front over it: the same, its top raised or lowered a little)
                    const float f = front_[bx];
                    const int lv = f >= 1 ? FRONT_LV : std::min(FRONT_LV, int(f * FRONT_LV + bayer(bx, by)));
                    if (lv > 0) {
                        px = sky_front[(lv - 1) * SKY_N + std::clamp(si - front_up_[bx], 0, SKY_N - 1)];
                    }
                }
                if (sun_row) {  // the sun's glow, only near it
                    const float dx = float(bx * 2) - sun_px.x, dy = float(by * 2) - sun_px.y, d2 = dx * dx + dy * dy;
                    if (d2 < 120 * 120) {
                        const float s = std::max(0.f, dot(cam.right * a + cam.up * b + cam.fwd, light.sun) / sqrtf(b2 + a * a));
                        const float s4 = ipow(s, 4), s12 = s4 * s4 * s4, s90 = ipow(s12, 7) * ipow(s, 6);
                        const float glow = 0.55f * s90 + 0.22f * s12 * (0.4f + st.face_glow);
                        // (behind a storm front: hidden as far as it is)
                        const float ef = e - float(front_up_[bx]) / sky_k, veil = front_q ? front_[bx] * front.g(ef) : 0.f;
                        const bool disc = s > 0.9993f - 0.0006f * st.dusk_k && veil < 0.5f;  // (a low sun: a bigger disc)
                        if (glow_over) {  // over the sky as drawn (the front in it already), fading out over the last 30 px
                            const float fade = std::min(1.f, (120 * 120 - d2) * (1.f / (120 * 120 - 90 * 90)));
                            C3 c = C3{float((px >> 11) << 3), float(((px >> 5) & 63) << 2), float((px & 31) << 3)} +
                                   sunc * (glow * fade * (1 - veil));
                            px = to565(disc ? mixc(c, C3{255, 248, 232}, 0.9f) : c);
                        } else {
                            C3 c = mixc(st.haze, st.zenith, smoothstep(0.0f, 0.55f, e)) + sunc * glow;
                            if (disc) {
                                c = mixc(c, C3{255, 248, 232}, 0.9f);
                            }
                            px = to565(veil > 0 ? mixc(c, front.cloud(ef), veil) : c);
                        }
                    }
                }
            }
            const uint32_t two = uint32_t(px) * 0x10001u;
            put2(row0 + bx * 2, two);
            put2(row1 + bx * 2, two);
        }
        if (cover && !any) {
            break;  // the land covers this whole row, so every row under it too (down a column the elevation only falls)
        }
    }
    if (st.stars > 0.02f || st.moon > 0.02f) {
        if (!stars_made_) {
            make_stars();
        }
        draw_night(fb, cam, st, time);
    }
    const int64_t t1 = clock_us ? clock_us() : 0;
    us[0] += t1 - t0;
    // clouds: a flat, shaded base and a few billows, the biggest in the middle
    const P2 L = light_screen(cam, light.sun);
    const C3 lit0 = mixc(st.cloud, st.cloud + sunc * 0.25f, 0.6f), shadow0 = mixc(st.cloud * 0.74f, st.zenith, 0.28f + 0.2f * st.snow_caps);
    for (int ci = 0; ci < n_clouds_; ++ci) {
        const Cloud &k = clouds_[ci];
        const float az = k.az + time * 0.006f, sz = k.size * st.cloud_scale;
        // (toward a storm front, its cloud: dark, lit as it is)
        const float fk = front_q ? std::min(1.f, st.front_k * 1.3f) * smoothstep(0.f, 0.8f, sinf(az) * st.front_dir.x + cosf(az) * st.front_dir.z) : 0.f;
        const C3 dark = mixc(st.front, C3{196, 204, 236}, 0.55f * float(flash_q) / 4);
        const C3 lit = mixc(lit0, dark * 1.15f, 0.8f * fk), shadow = mixc(shadow0, dark * 0.85f, 0.8f * fk);
        auto at = [&](float da, float de, P2 * sp) {
            const float el = k.el + de;
            const V3 d{cosf(el) * sinf(az + da), sinf(el), cosf(el) * cosf(az + da)};
            return cam.screen(cam.pos + d * 1000, sp);
        };
        P2 sp;
        if (at(0, 0, &sp)) {
            cloud_px(fb, sp.x, sp.y, sz * cam.focal * 1.5f, mixc(lit, shadow, 0.55f), shadow, 0.9f, L, float(ci), 0.25f, lit, 0, 0.26f);
        }
        const int n = 3 + int(hash2(ci, 1, 7) * 2);
        for (int b = 0; b < n; ++b) {
            const int o = b < n / 2 ? b * 2 : (n - 1 - b) * 2 + 1;  // the low, outer ones first
            const float u = (float(std::min(o, n - 1)) / float(n - 1) - 0.5f) * 1.6f;
            const float rad = sz * (0.42f + 0.38f * (1 - u * u)) * (0.85f + 0.3f * hash2(ci, b, 9));
            if (at(u * sz * 1.1f, rad * 0.55f, &sp)) {
                cloud_px(fb, sp.x, sp.y, rad * cam.focal, lit, shadow, 0.94f, L, float(ci * 7 + b), 0.55f, lit, 0);
            }
        }
    }
    // birds: a loose flock, wings beating
    if (st.birds > 0.3f) {
        const uint16_t bc = to565(mixc(C3{42, 42, 48}, st.haze, 0.35f));
        for (int b = 0; b < 7; ++b) {
            const float az = -0.4f + time * 0.02f + float(b) * 0.025f + 0.01f * sinf(float(b) * 3.1f);
            const float el = 0.22f + 0.02f * sinf(float(b) * 1.7f) + 0.006f * sinf(time * 0.7f + float(b));
            const V3 d{cosf(el) * sinf(az), sinf(el), cosf(el) * cosf(az)};
            P2 s;
            if (cam.screen(cam.pos + d * 1000, &s)) {
                const float flap = sinf(time * 9 + float(b) * 1.3f) * 1.6f;
                line(fb, s.x - 3, s.y - flap, s.x, s.y, bc);
                line(fb, s.x, s.y, s.x + 3, s.y - flap, bc);
            }
        }
    }
    if (clock_us) {
        us[1] += clock_us() - t1;
    }
}

}  // namespace lampwork

namespace lampwork {
bool Sky::TableKey::close_to(const TableKey &o) const
{
    auto eq = [](C3 a, C3 b) {  // (each within 2 of its 255: half a step of the 565 green, a quarter of the red and blue)
        return fabsf(a.r - b.r) < 2 && fabsf(a.g - b.g) < 2 && fabsf(a.b - b.b) < 2;
    };
    auto eq_k = [](float a, float b) {  // (a share within a 64th)
        return fabsf(a - b) < 1.f / 64;
    };
    return eq(haze, o.haze) && eq(zenith, o.zenith) && eq(near_hills, o.near_hills) && eq(far_hills, o.far_hills) && eq(glow, o.glow) &&
           eq(dusk_glow, o.dusk_glow) && eq(landmark, o.landmark) && eq(front, o.front) && eq_k(face_glow, o.face_glow) &&
           eq_k(snow_caps, o.snow_caps) && eq_k(dusk_k, o.dusk_k) && landmarks == o.landmarks && warm == o.warm && front_q == o.front_q &&
           flash_q == o.flash_q;
}
}  // namespace lampwork
