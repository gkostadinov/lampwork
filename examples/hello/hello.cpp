// SPDX-License-Identifier: Apache-2.0
// Hello: the smallest complete Lampwork scene. A sky with the sun, clouds and far ridges; hills of value noise that
// fade into the haze; a camera flying over them. The input steers it (x turns, y flies ahead or back); in demo mode it
// flies slowly by itself.
#include "hello.h"

#include <stdio.h>

#include "lampwork_sky.h"
#include "lampwork_terrain.h"

namespace {
using namespace lampwork;

constexpr float CELL = 2.5f, REACH = 64;  // the land's grid (m), and how far it is drawn: the fog is thick by then

class Hello : public Game {
public:
    void reset(uint32_t seed, bool demo) override
    {
        demo_ = demo, over_ = false, score_ = 0, events_ = 0;
        seed_ = seed, time_ = 0, yaw_ = 0;
        land_.init(CELL, height, this);  // heights are worked out as they are first needed, then kept
        eye_ = {0, land_.ground(0, 0).h + 5, 0};
        sky_.set_profile(ridges, nullptr);
        sky_.make_clouds(seed, 12);
        light_.sun = norm(V3{0.75f, 0.38f, 0.55f});  // low, ahead and to the right: the hills lit from the side
        light_.haze = hexc(style_.haze);            // the fog and the sky's haze meet at the horizon
        style_.near_hills = {112, 140, 112};        // the near ridges: green hills, hazed by the sky's own rules
        light_.fog0 = 24, light_.fog1 = REACH;
        aim();
    }

    void step(float dt, const Input &in) override
    {
        time_ += dt;
        const float turn = demo_ ? 0.12f * sinf(time_ * 0.15f) : in.x, ahead = demo_ ? 0.3f : in.y;
        yaw_ += turn * 1.4f * dt;
        eye_.x += sinf(yaw_) * ahead * 12 * dt;
        eye_.z += cosf(yaw_) * ahead * 12 * dt;
        eye_.y += (land_.ground(eye_.x, eye_.z).h + 5 - eye_.y) * std::min(1.f, dt * 3);  // eased to 5 m over the land
        aim();
    }

    void render(uint16_t *fb) override
    {
        sky_.draw(fb, cam_, light_, style_, time_);  // every pixel: the land goes over it
        // The land's cells in view, far ones first: the painter's algorithm, with no depth buffer.
        scene_.clear();
        const int ci = int(floorf(eye_.x / CELL)), cj = int(floorf(eye_.z / CELL)), r = int(REACH / CELL) + 1;
        for (int j = cj - r; j <= cj + r; ++j) {
            for (int i = ci - r; i <= ci + r; ++i) {
                float depth;
                if (in_view(cam_, land_.vertex(i, j) + V3{CELL / 2, 0, CELL / 2}, CELL, REACH, &depth)) {
                    scene_.add(depth, 0, i, j);
                }
            }
        }
        scene_.sort();
        for (int k = 0; k < scene_.size(); ++k) {
            draw_cell(fb, scene_[k].a, scene_[k].b);
        }
    }

    void hud(Hud *out) const override
    {
        snprintf(out->line, sizeof out->line, "Hello, Lampwork");
    }
    const char *ending() const override
    {
        return "";
    }

private:
    uint32_t seed_ = 1;
    float time_ = 0, yaw_ = 0;
    V3 eye_{0, 0, 0};
    Camera cam_;
    Light light_;
    SkyStyle style_;
    Sky sky_;
    Heightfield land_;
    Scene scene_;

    // The land: broad hills with smaller ones on them.
    static float height(void *ctx, float x, float z)
    {
        const uint32_t s = static_cast<const Hello *>(ctx)->seed_;
        return 24 * value_noise(x / 64, z / 64, 4096, s) + 5 * value_noise(x / 16, z / 16, 4096, s + 1) + value_noise(x / 6, z / 6, 4096, s + 2) - 12;
    }
    // The far ridges round the horizon (radians up): layer 0 far, 1 near. The noise wraps at its period, so the
    // outline meets itself all the way round.
    static float ridges(void *, float azimuth, int layer)
    {
        const float u = (azimuth + PI) / TAU;
        if (layer == 0) {
            return 0.04f + 0.08f * value_noise(u * 7, 0, 7, 3) + 0.025f * value_noise(u * 31, 0, 31, 4);
        }
        return 0.012f + 0.035f * value_noise(u * 13, 0, 13, 5) + 0.01f * value_noise(u * 53, 0, 53, 6);
    }
    void aim()
    {
        cam_.look_at(eye_, eye_ + V3{sinf(yaw_), -0.2f, cosf(yaw_)});
    }
    // A cell's two triangles (split as Heightfield::ground() has them), each lit by the sun and fogged by distance.
    void draw_cell(uint16_t *fb, int i, int j)
    {
        const V3 a = land_.vertex(i, j), b = land_.vertex(i + 1, j), c = land_.vertex(i + 1, j + 1), d = land_.vertex(i, j + 1);
        const V3 tris[2][3] = {{a, b, c}, {a, c, d}};
        for (const auto &t : tris) {
            const V3 n = norm(cross(t[2] - t[0], t[1] - t[0])), mid = (t[0] + t[1] + t[2]) * (1.f / 3);
            // grass, darker in the hollows and lighter on the tops, a little different from cell to cell; rock where steep
            const float k = smoothstep(-10, 12, mid.y) * 0.8f + 0.2f * hash2(i, j, seed_);
            const uint32_t col = n.y < 0.78f ? 0x9A9282 : mixhex(0x5C8C3A, 0xA2BC5C, k);
            cam_.poly_world(fb, t, 3, light_.px(col, n, mid, cam_.pos));
        }
    }
};
}  // namespace

std::unique_ptr<lampwork::Game> make_hello()
{
    return std::make_unique<Hello>();
}
