// SPDX-License-Identifier: Apache-2.0
// Spin, the smallest game on the runtime: a sky over hills and a box turning in front of it. Steering turns it
// faster or back, the action counts (a pickup's sound), HUD button 0 saves the count. Spin's app (main.cpp) runs it
// on a null board; the board glues' on-board checks (boards/*/test_apps) run it on their boards. One translation
// unit of an app includes this (its definitions are the app's own).
#pragma once

#include <stdio.h>
#include <string.h>

#include <math.h>

#include "lampwork.h"
#include "lampwork_3d.h"
#include "lampwork_light.h"
#include "lampwork_sky.h"

namespace spin {

const lampwork::V3 CUBE[8] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}};
const uint8_t FACES[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 3, 7, 4}, {1, 2, 6, 5}};

// The skyline: far hills and nearer ones (radians of elevation by azimuth).
inline float hills(void *, float azimuth, int layer)
{
    return layer == 0 ? 0.07f + 0.03f * sinf(azimuth * 3) : 0.03f + 0.02f * sinf(azimuth * 5 + 1);
}

class Spin : public lampwork::Game {
public:
    void reset(uint32_t seed, bool demo) override
    {
        over_ = false, demo_ = demo, score_ = 0;
        t_ = 0, yaw_ = 0;
        sky_.set_profile(hills, nullptr);
        sky_.make_clouds(seed, 6);
    }
    void step(float dt, const lampwork::Input &in) override
    {
        t_ += dt;
        yaw_ += dt * (0.8f + 2 * in.x);  // (steering turns it faster, or back)
        if (in.action) {
            ++score_;
            events_ |= lampwork::EV_PICKUP;
        }
        if (in.button == 0) {
            events_ |= lampwork::EV_SAVE;
        }
    }
    void render(uint16_t *frame) override
    {
        lampwork::Camera cam;
        cam.look_at({0, 1.5f, -5}, {0, 0.6f, 0});
        sky_.draw(frame, cam, light_, style_, t_);
        lampwork::Pose pose;
        pose.pos = {0, 0.8f, 0}, pose.yaw = yaw_, pose.pitch = 0.3f, pose.scale = 0.8f;
        lampwork::FaceStyle look;
        look.fill = 0xC8783C, look.ambient = 0.45f, look.edge = lampwork::rgb(255, 230, 190);
        lampwork::draw_faces(frame, cam, lampwork::FaceMesh{CUBE, 8, FACES, 6}, pose, look);
    }
    void hud(lampwork::Hud *out) const override
    {
        out->score = score_;
        snprintf(out->line, sizeof(out->line), "Turned %d times", int(yaw_ / lampwork::TAU));
        snprintf(out->button[0].label, sizeof(out->button[0].label), "Save");
    }
    const char *ending() const override
    {
        return "";
    }
    int save(uint8_t *out, int capacity) const override
    {
        if (capacity < int(sizeof(score_))) {
            return 0;
        }
        memcpy(out, &score_, sizeof(score_));
        return int(sizeof(score_));
    }
    bool load(const uint8_t *in, int size) override
    {
        if (size != int(sizeof(score_))) {
            return false;
        }
        memcpy(&score_, in, sizeof(score_));
        return true;
    }

private:
    lampwork::Sky sky_;
    lampwork::Light light_;
    lampwork::SkyStyle style_;
    float t_ = 0, yaw_ = 0;
};

}  // namespace spin
