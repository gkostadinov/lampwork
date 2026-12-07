// SPDX-License-Identifier: Apache-2.0
// The sky's colour tables (lampwork_sky.h), made again as the light changes. Apart from lampwork_sky.cpp, which the build
// for the ESP32-S31 reference board maps whole into its scarce internal RAM: the frame is drawn from the tables, and
// making them need not be there.
#include "lampwork_sky.h"

namespace lampwork {

void Sky::make_tables(const SkyStyle &st, const FrontLook &front, bool warm, int front_q)
{
    uint16_t *sky = lut_, *nearc = lut_ + T_NEAR, *farc = lut_ + T_FAR, *sky_up = lut_ + T_SKY_UP;
    uint16_t *sky_warm = lut_ + T_WARM, *landc = lut_ + T_LAND, *lands = lut_ + T_LANDS, *sky_front = lut_ + T_FRONT;
    // (the rose above the glow as bright as the glow itself: dim in the last of the dusk)
    const float glow_l = std::max(st.dusk_glow.r, std::max(st.dusk_glow.g, st.dusk_glow.b)) / 255.f;
    const C3 pink = C3{232, 128, 150} * glow_l;
    for (int i = 0; i < SKY_N; ++i) {  // (and each half a 565 step up: a 2x2-block ordered dither between them, no bands)
        const float e = E0 + (E1 - E0) * float(i) / float(SKY_N - 1);
        const C3 c = mixc(st.haze, st.zenith, smoothstep(0.0f, 0.55f, e));
        sky[i] = rgb(int(c.r), int(c.g), int(c.b));
        sky_up[i] = rgb(std::min(255, int(c.r) + 4), std::min(255, int(c.g) + 2), std::min(255, int(c.b) + 4));
        if (warm) {  // the sky in a low sun's glow: orange at the horizon, rose above it, into the blue
            const float g = 1 - smoothstep(-0.04f, 0.42f, e);
            const C3 rose = mixc(st.dusk_glow, pink, smoothstep(0.02f, 0.25f, e));
            for (int lv = 0; lv < WARM_LV; ++lv) {
                sky_warm[lv * SKY_N + i] = to565(mixc(c, rose, 0.85f * g * float(lv + 1) / WARM_LV));
            }
        }
        if (front_q) {  // a storm front (over its top: the sky as it is)
            const float g = e < front.top + 0.05f ? front.g(e) : 0.f;
            const C3 cloud = g > 0 ? front.cloud(e) : c;
            for (int lv = 0; lv < FRONT_LV; ++lv) {
                sky_front[lv * SKY_N + i] = g > 0 ? to565(mixc(c, cloud, g * float(lv + 1) / FRONT_LV)) : sky[i];
            }
        }
    }
    for (int i = 0; i < RIDGE_N; ++i) {
        const float dn = NEAR_D * float(i) / float(RIDGE_N - 1), df = FAR_D * float(i) / float(RIDGE_N - 1);  // how far under the line
        C3 c = mixc(st.near_hills, st.haze, 0.22f + 0.45f * smoothstep(0, 0.07f, dn));
        if (st.face_glow > 0) {
            c = mixc(c, st.glow, st.face_glow * 0.25f * smoothstep(0.03f, 0, dn));
        }
        nearc[i] = to565(c);
        c = mixc(st.far_hills, st.haze, 0.18f + 0.42f * smoothstep(0, 0.09f, df));
        if (st.snow_caps > 0) {
            const float lum = (st.haze.r + st.haze.g + st.haze.b) / 765;  // (snow in the dark: grey-blue, not lit white)
            const C3 snow = mixc(st.far_hills * 1.5f, C3{244, 247, 250}, clampf(lum * 1.5f, 0.2f, 1));
            c = mixc(c, snow, st.snow_caps * smoothstep(0.05f, 0.02f, df));
        }
        farc[i] = to565(c);
        if (st.landmarks) {  // (darker than the far hills, hazed less: a shape against them; lit along the top)
            const float rim = 1 + 0.14f * smoothstep(0.012f, 0, dn);
            const C3 land = mixc(st.landmark, st.haze, 0.18f + 0.3f * smoothstep(0, 0.07f, dn));
            landc[i] = to565(land * rim);
            // a snowy peak's cap (grey-blue in the dark, as the far ridge's caps), hazed a little more down it
            const float lum = (st.haze.r + st.haze.g + st.haze.b) / 765;
            C3 snow = mixc(mixc(st.landmark * 1.4f, C3{246, 248, 252}, clampf(lum * 1.7f, 0.25f, 1)), st.haze, 0.06f + 0.12f * smoothstep(0, 0.05f, dn));
            snow = mixc(snow, st.dusk_glow, 0.4f * st.dusk_k);  // (a low sun warms it, as it does the land's snow)
            lands[i] = to565(snow * (1 + 0.05f * (rim - 1) / 0.14f));
        }
    }
}

}  // namespace lampwork
