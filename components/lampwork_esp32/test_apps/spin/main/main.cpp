// SPDX-License-Identifier: Apache-2.0
// Spin, the build check for lampwork_esp32: the smallest game (a sky over hills and a box turning in front of it)
// on a null board (no panel, speaker or input: frames are drawn, not sent). It sets the app's hooks so the whole API
// builds; on any board it runs as it is, logging its profile line every ten seconds.
#include <stdio.h>
#include <string.h>

#include <math.h>

#include "esp_log.h"
#include "lampwork_3d.h"
#include "lampwork_esp32.h"
#include "lampwork_light.h"
#include "lampwork_sky.h"

namespace {
const char *TAG = "spin";
const char *SAVE_KEY = "spin";

const lampwork::V3 CUBE[8] = {{-1, -1, -1}, {1, -1, -1}, {1, 1, -1}, {-1, 1, -1}, {-1, -1, 1}, {1, -1, 1}, {1, 1, 1}, {-1, 1, 1}};
const uint8_t FACES[6][4] = {{0, 1, 2, 3}, {4, 5, 6, 7}, {0, 1, 5, 4}, {2, 3, 7, 6}, {0, 3, 7, 4}, {1, 2, 6, 5}};
constexpr int SAVE_X = lampwork::W - 48, SAVE_H = 28;  // the app's one HUD button, top right: Save

// The skyline: far hills and nearer ones (radians of elevation by azimuth).
float hills(void *, float azimuth, int layer)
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

// The app's HUD: where it draws its Save button, and the button itself (drawn into the frame: a still frame isn't
// drawn again, and neither is the button then).
int button_at(void *, int x, int y)
{
    return x >= SAVE_X && y < SAVE_H ? 0 : -1;
}

bool on_frame(void *, lampwork::Game &, uint16_t *frame, lampwork::Hud &hud, uint32_t &)
{
    if (frame && hud.button[0].label[0]) {
        for (int y = 4; y < SAVE_H - 4; ++y) {
            for (int x = SAVE_X + 4; x < lampwork::W - 4; ++x) {
                frame[y * lampwork::W + x] = lampwork::rgb(40, 44, 52);
            }
        }
    }
    return false;
}

void saved(void *, const char *key, esp_err_t result)
{
    ESP_LOGI(TAG, "%s saved: %s", key, esp_err_to_name(result));
}

void on_input(void *, lampwork::Input &in)
{
    if (in.button == 0) {  // (the Save button: a save asked for here too, to show the hand-made kind)
        lampwork::esp32::save("spin_hand", &in.button, sizeof(in.button), 0, saved, nullptr);
    }
}
}  // namespace

extern "C" void app_main(void)
{
    auto *game = new Spin;
    // The store first, so the game goes on from its last save.
    uint8_t blob[16];
    size_t len = 0;
    const bool saved_game = lampwork::esp32::store_start(TAG) == ESP_OK &&
                            lampwork::esp32::load(SAVE_KEY, blob, sizeof(blob), &len) == ESP_OK && game->resume(1, blob, int(len));
    if (!saved_game) {
        game->reset(1, false);
    }
    const lampwork::esp32::Board board;  // a null board: nothing to send to, hear or read
    lampwork::esp32::Config config;
    config.nvs_namespace = TAG;
    config.save_key = SAVE_KEY;
    config.save_capacity = sizeof(blob);
    config.button_at = button_at;
    config.on_input = on_input;
    config.on_frame = on_frame;
    const esp_err_t err = lampwork::esp32::start(*game, board, config);
    ESP_LOGI(TAG, "%s: %s", saved_game ? "resumed" : "a new run", esp_err_to_name(err));
}
