// SPDX-License-Identifier: Apache-2.0
// Spin, the smallest game on the runtime: a sky over hills and a box turning in front of it. Steering turns it
// faster or back, the action counts (a pickup's sound). Its HUD (drawn by the runtime's default HUD) has two buttons:
// Save saves the count, Menu opens a menu (the box waits behind it: the frame stands still) whose rows make the box
// turn faster or slower or count from 0, each saying so in a message. Spin's app (main.cpp) runs it on a null board;
// the board glues' on-board checks (boards/*/test_apps) run it on their boards. One translation unit of an app
// includes this (its definitions are the app's own).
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

// Its HUD's buttons and its menu's rows (Input::button, Input::choice).
enum : int { SAVE_BUTTON, MENU_BUTTON };
enum : int { FASTER_ROW, SLOWER_ROW, ZERO_ROW };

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
        t_ = 0, yaw_ = 0, speed_ = 1;
        menu_.open = false;
        sky_.set_profile(hills, nullptr);
        sky_.make_clouds(seed, 6);
    }
    void step(float dt, const lampwork::Input &in) override
    {
        if (menu_.open) {  // (the box waits behind its menu)
            if (in.choice == FASTER_ROW || in.choice == SLOWER_ROW) {
                speed_ = in.choice == FASTER_ROW ? fminf(speed_ * 1.5f, 4) : fmaxf(speed_ / 1.5f, 0.25f);
                snprintf(toast_, sizeof(toast_), "%s: %.1f x", in.choice == FASTER_ROW ? "Faster" : "Slower", double(speed_));
                ++toast_seq_;
                fill_menu();
            } else if (in.choice == ZERO_ROW) {
                score_ = 0;
                snprintf(toast_, sizeof(toast_), "Counting from 0");
                ++toast_seq_;
            } else if (in.choice == -2) {
                menu_.open = false;
            }
            return;
        }
        t_ += dt;
        yaw_ += dt * speed_ * (0.8f + 2 * in.x);  // (steering turns it faster, or back)
        if (in.action) {
            ++score_;
            events_ |= lampwork::EV_PICKUP;
        }
        if (in.button == SAVE_BUTTON) {
            events_ |= lampwork::EV_SAVE;
            snprintf(toast_, sizeof(toast_), "Saved: %d", score_);
            ++toast_seq_;
        } else if (in.button == MENU_BUTTON) {
            fill_menu();
            menu_.open = true;
        }
    }
    // The menu up, nothing behind it moves: render() would draw the frame it drew last.
    bool still() const override
    {
        return menu_.open;
    }
    const lampwork::Menu *menu() const override
    {
        return &menu_;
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
        snprintf(out->button[SAVE_BUTTON].label, sizeof(out->button[SAVE_BUTTON].label), "Save");
        snprintf(out->button[MENU_BUTTON].label, sizeof(out->button[MENU_BUTTON].label), "Menu");
        memcpy(out->toast, toast_, sizeof(out->toast));
        out->toast_seq = toast_seq_;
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
    void fill_menu()
    {
        lampwork::Menu &m = menu_;
        snprintf(m.title, sizeof(m.title), "Spin");
        snprintf(m.body, sizeof(m.body), "How fast the box turns, and its count.");
        m.rows = 3;
        snprintf(m.row[FASTER_ROW], sizeof(m.row[FASTER_ROW]), "Faster");
        snprintf(m.row[SLOWER_ROW], sizeof(m.row[SLOWER_ROW]), "Slower");
        snprintf(m.row[ZERO_ROW], sizeof(m.row[ZERO_ROW]), "Count from 0");
        snprintf(m.note[FASTER_ROW], sizeof(m.note[FASTER_ROW]), "%.1f x", double(speed_));
        for (int i = 0; i < m.rows; ++i) {
            m.enabled[i] = true;
        }
        ++m.seq;
    }

    lampwork::Sky sky_;
    lampwork::Light light_;
    lampwork::SkyStyle style_;
    lampwork::Menu menu_;
    char toast_[sizeof(lampwork::Hud::toast)] = "";  // the HUD's message, and its count (a new one shows)
    uint32_t toast_seq_ = 0;
    float t_ = 0, yaw_ = 0, speed_ = 1;
};

}  // namespace spin
