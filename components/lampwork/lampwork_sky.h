// SPDX-License-Identifier: Apache-2.0
// A sky for 3D scenes: a gradient from the haze at the horizon to the zenith,
// two layers of ridges (the game's own outline, say mesas or jagged peaks),
// the sun's glow, a storm front coming (the sky dark toward it), clouds (lit
// billows on a flat, shaded base, drifting) and a far flock of birds. The
// gradient and ridges are worked out in 2 x 2 pixel blocks: smooth enough at
// this size, a quarter of the work.
#pragma once

#include "lampwork_fx.h"

namespace lampwork {

struct SkyStyle {
    C3 zenith{90, 143, 214}, haze{228, 220, 198}, far_hills{175, 192, 210}, near_hills{143, 166, 190}, cloud{255, 255, 255};
    float snow_caps = 0;   // the far ridge's tops white (0..1)
    float face_glow = 0;   // the near ridge's faces catch a low sun (0..1), in glow
    C3 glow{200, 106, 72};
    float birds = 0;       // a flock (0..1: shown above 0.3)
    float cloud_scale = 1;
    // A low sun's glow on the sky round it (golden hour): its colour, how strong (0..1); the sky toward the sun
    // warms near the horizon, the sun's disc swells.
    C3 dusk_glow{255, 138, 82};
    float dusk_k = 0;
    // The sun's glow is worked out only within 120 pixels of the sun on the screen. Off (as before): the sky there is
    // made afresh under the glow, without a low sun's warmth or the dither, and the glow ends at that circle, which
    // shows as an arc at golden hour and when the sun is just off the frame's edge (where the glow at 120 pixels is
    // brighter). On: the glow is added over the sky as drawn there and fades out over the circle's last 30 pixels.
    bool sun_glow_over = false;
    // The night sky: stars (0..1, a band of the faint ones across it) and the moon (0..1) the way moon_dir points.
    float stars = 0, moon = 0;
    V3 moon_dir{0, 1, 0};
    // Far landmarks on the skyline (the profile's layer 2), in front of the far hills, behind the near: in their own tone.
    bool landmarks = false;
    C3 landmark{110, 118, 130};
    // A storm front coming the way front_dir points (flat, unit): the sky dark toward it from the horizon up, ragged
    // along its top, and the clouds that way (front_k 0..1: how near: how dark, how high), lit from within by far
    // lightning (front_flash 0..1).
    C3 front{58, 64, 74};
    float front_k = 0, front_flash = 0;
    V3 front_dir{-1, 0, 0};
};

class Sky {
public:
    // The ridge line's elevation (about 0..0.3) at an azimuth (radians), for
    // layer 0 (far) and 1 (near); with SkyStyle::landmarks, layer 2 too (far
    // landmarks: below 0 where there are none) and layer 3 (the elevation
    // above which that landmark is snowy: a cap; above 1 for none).
    using Profile = float (*)(void *ctx, float azimuth, int layer);
    void set_profile(Profile p, void *ctx)
    {
        profile_ = p, ctx_ = ctx;
    }
    // The same, all four layers in one call (out: far, near, landmark or -1 without landmarks, its snowline or 9
    // where there is none): one call a column, not four. Used when set; set_profile's p stays the fallback.
    using Profile4 = void (*)(void *ctx, float azimuth, bool landmarks, float out[4]);
    void set_profile4(Profile4 p4)
    {
        profile4_ = p4;
    }
    void make_clouds(uint32_t seed, int count);
    // Where the land will surely cover the sky: per 2-pixel column (W / 2), the
    // elevation (as the sky measures it) below which nothing need be drawn.
    // nullptr: draw it all. Kept until changed.
    void set_cover(const float *cover)
    {
        cover_ = cover;
    }
    void draw(uint16_t *fb, const Camera &cam, const Light &light, const SkyStyle &style, float time);
    int64_t us[2] = {};  // with a clock: time in the gradient and ridges, and in the clouds (added up)

    int tables_made = 0;  // (how often the colour tables were made again: the style changed)

private:
    Profile profile_ = nullptr;
    Profile4 profile4_ = nullptr;
    const float *cover_ = nullptr;
    void *ctx_ = nullptr;
    struct Cloud {
        float az, el, size;
    } clouds_[16];
    int n_clouds_ = 0;
    float pf_[W / 2 + 1], pn_[W / 2 + 1], pl_[W / 2 + 1];
    float psl_[W / 2 + 1];  // the landmark's snowline in this column
    float warm_[W / 2 + 1];  // per block column: how much of the low sun's glow (0..1)
    float top_[W / 2 + 1];   // per block column: the highest of its ridge lines (sky above it)
    float col_a_[W / 2 + 1]; // per block column: its ray's slope across the view (the block loop's a)
    float front_[W / 2 + 1]; // per block column: how much of a storm front (0..1)
    int8_t front_up_[W / 2 + 1];  // and how far its top is raised there (in sky table rows)
    // what this frame's colour tables were made from: made again only when it changes
    struct TableKey {
        C3 haze, zenith, near_hills, far_hills, glow, dusk_glow, landmark, front;
        float face_glow, snow_caps, dusk_k;
        bool landmarks, warm;
        int front_q, flash_q;  // (a front's nearness in 24ths, its lightning in quarters: 0 none)
        bool close_to(const TableKey &o) const;  // (no further from o than the tables would show)
    } tables_key_{};
    bool tables_set_ = false;
    static constexpr int WARM_LV = 6;  // the low sun's glow in sixths (dithered between neighbours: no bands, no dots)
    static constexpr int FRONT_LV = 6;  // a storm front's darkness, the same
    // this frame's colours, and where each table of them starts: the sky by elevation (SKY_N rows, E0 to E1), the near
    // and far ridges by depth under their line (RIDGE_N rows, to NEAR_D and FAR_D), the sky half a step up (dither), the
    // sky in each level of the sun's glow, the far landmarks (and a snowy one's), the sky in each level of a front
    static constexpr int SKY_N = 128, RIDGE_N = 32;
    static constexpr float E0 = -0.25f, E1 = 0.75f, NEAR_D = 0.08f, FAR_D = 0.1f;
    static constexpr int T_NEAR = SKY_N, T_FAR = T_NEAR + RIDGE_N, T_SKY_UP = T_FAR + RIDGE_N, T_WARM = T_SKY_UP + SKY_N;
    static constexpr int T_LAND = T_WARM + WARM_LV * SKY_N, T_LANDS = T_LAND + RIDGE_N, T_FRONT = T_LANDS + RIDGE_N;
    uint16_t lut_[T_FRONT + FRONT_LV * SKY_N];
    // A storm front's cloud, as the tables' key has it (front_q its nearness in 24ths, flash_q its lightning in
    // quarters): darkest low down, higher and darker as it comes, lit by lightning in it.
    struct FrontLook {
        C3 col;
        float top, k, lit;  // (its top's elevation straight on, how much of it at most, how lit)
        FrontLook(C3 front, int front_q, int flash_q)
            : col(front), top(0.03f + 0.24f * (float(front_q) / 24)), k((std::min)(1.f, 1.3f * (float(front_q) / 24)) * 0.92f),
              lit(0.55f * float(flash_q) / 4)
        {
        }
        C3 cloud(float e) const  // (its colour at an elevation)
        {
            return mixc(mixc(col * 0.78f, col, smoothstep(-0.05f, top, e)), C3{196, 204, 236}, lit);
        }
        float g(float e) const  // (how much of it at an elevation, straight on)
        {
            return k * (1 - smoothstep(top - 0.1f, top + 0.05f, e));
        }
    };
    // the colour tables made again (lampwork_sky_tables.cpp: out of the internal RAM iram.lf.in places lampwork_sky.cpp
    // in, as only a change in the light makes them; the frame is drawn from them)
    void make_tables(const SkyStyle &st, const FrontLook &front, bool warm, int front_q);
    struct Star {
        int8_t x, y, z;  // its direction (x127)
        uint8_t b, col, rate;  // brightness, colour (0 white, 1 warm, 2 blue), twinkle rate
    } stars_[220];
    bool stars_made_ = false;
    void make_stars();
    void draw_night(uint16_t *fb, const Camera &cam, const SkyStyle &st, float time) const;
};

}  // namespace lampwork
