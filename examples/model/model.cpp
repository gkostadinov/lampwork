// SPDX-License-Identifier: Apache-2.0
// Model: a cottage built from the model module's parts, turning in the sun. It is made once, in the model's own space
// (metres; x right, y up, z out of the front door), of convex parts: boxes (a stone plinth, the walls, the chimney, a
// mailbox), a prism (the roof: a triangle swept along x), a hull of points (a bush) and a part the game draws itself
// (an aerial, in lines). Decals are printed on the faces: a door, framed windows, a round gable window. Each frame a
// shader lights every face by the sun, and a dark line goes round the silhouette so the model reads against the
// ground. The input turns it by hand (x) and raises or lowers the camera (y); in demo mode it turns by itself.
#include "model.h"

#include <stdio.h>

#include <algorithm>

#include "lampwork_model.h"
#include "lampwork_sky.h"

namespace {
using namespace lampwork;

constexpr uint32_t WALL = 0xF2DEB8, STONE = 0x9C968C, PAVING = 0xB4AEA2, ROOF = 0xB4513A, EAVE = 0x5E2E22, BRICK = 0x9E5A44;
constexpr uint32_t WOOD = 0x7A4E30, FRAME = 0xF6F2EA, GLASS = 0x3A587A, LEAF = 0x4E7A34, POST = 0x5A4636, RED = 0xC23A2E;
constexpr uint32_t GRASS = 0x6E9A48, MOWN = 0x7CA652;
constexpr int AERIAL = 1;  // the id of the part the game draws (Model::special)

// A shader colours each face: here, the face's own colour lit by the sun and the sky (Light::lit), glossy where the
// part is (glass). The drawer fogs it.
class Sunlit : public ModelShader {
public:
    const Light *light = nullptr;
    C3 shade(const ShadeIn &in, const Camera &cam) const override
    {
        return light->lit(in.color, in.n, in.c, cam.pos, in.gloss, in.emissive);
    }
};

// A rectangle printed on a flat face: on a front or back face (z = at) or a side (x = at); u across it, v up.
void print(Model &m, int face, bool side, float at, float u0, float v0, float u1, float v1, uint32_t color, float gloss = 0)
{
    const float us[4] = {u0, u1, u1, u0}, vs[4] = {v0, v0, v1, v1};
    V3 q[4];
    for (int k = 0; k < 4; ++k) {
        q[k] = side ? V3{at, vs[k], us[k]} : V3{us[k], vs[k], at};
    }
    m.decal(face, q, 4, color, gloss);
}

// A window: a white frame, the glass in it, and a cross of glazing bars.
void window(Model &m, int face, bool side, float at, float u, float v, float w, float h)
{
    print(m, face, side, at, u - w / 2 - 0.07f, v - h / 2 - 0.07f, u + w / 2 + 0.07f, v + h / 2 + 0.07f, FRAME);
    print(m, face, side, at, u - w / 2, v - h / 2, u + w / 2, v + h / 2, GLASS, 0.9f);
    print(m, face, side, at, u - 0.025f, v - h / 2, u + 0.025f, v + h / 2, FRAME);
    print(m, face, side, at, u - w / 2, v - 0.025f, u + w / 2, v + 0.025f, FRAME);
}

// The bush's colours by which way a face looks: lighter on top, darker below.
uint32_t leaf_color(void *, V3 n, float *gloss)
{
    *gloss = 0.1f;
    return n.y > 0.4f ? mixhex(LEAF, 0xFFFFFF, 0.12f) : n.y < -0.2f ? mixhex(LEAF, 0x000000, 0.3f) : LEAF;
}

class Cottage : public Game {
public:
    Cottage()
    {
        build();  // once: the model's lists grow here, and never while drawing
    }

    void reset(uint32_t seed, bool demo) override
    {
        demo_ = demo, over_ = false, score_ = 0, events_ = 0;
        time_ = 0, yaw_ = 0.5f, height_ = 3.6f;
        sky_.set_profile(ridges, nullptr);
        sky_.make_clouds(seed, 7);
        light_.sun = norm(V3{-0.6f, 0.62f, 0.5f});  // from the front left, high in the afternoon
        light_.haze = hexc(style_.haze);
        light_.fog0 = 30, light_.fog1 = 150;
        light_.sun_k = 0.7f, light_.amb_k = 0.62f;  // a bright afternoon
        shader_.light = &light_;
        // A new run starts afresh: the drawer's kept order (made again when the eye moves), and the outline's
        // scratch (the drawer clears it only round the model).
        frame_.order.n = 0;
        std::fill_n(mask_, W * H, uint16_t(0));
    }

    void step(float dt, const Input &in) override
    {
        time_ += dt;
        yaw_ += (0.35f + (demo_ ? 0 : 1.6f * in.x)) * dt;           // it turns; the input turns it faster or back
        height_ = clampf(height_ + (demo_ ? 0 : 4 * in.y * dt), 0.6f, 7);  // the camera's height (m)
    }

    void render(uint16_t *fb) override
    {
        const V3 eye{2.4f, height_, 7.2f}, target{0, 1.6f, 0};
        cam_.look_at(eye, target);
        sky_.draw(fb, cam_, light_, style_, time_);
        // The ground: discs of grass, the widest first, each fogged as far as its rim is (the haze in steps), and
        // mown in rings of two greens.
        int ring = 0;
        for (float r = 160; r > 3; r *= 0.7f, ++ring) {
            V3 disc[14];
            for (int k = 0; k < 14; ++k) {
                disc[k] = {r * cosf(float(k) * TAU / 14), 0, r * sinf(float(k) * TAU / 14)};
            }
            cam_.poly_world(fb, disc, 14, light_.px(ring & 1 ? GRASS : MOWN, {0, 1, 0}, {0, 0, -r}, eye));
        }
        // A soft shadow under the cottage, away from the sun.
        V3 blob[12];
        for (int k = 0; k < 12; ++k) {
            const float a = float(k) * TAU / 12;
            blob[k] = {-light_.sun.x * 1.6f + 3.0f * cosf(a), 0.01f, -light_.sun.z * 1.6f + 3.0f * sinf(a)};
        }
        cam_.tint_world(fb, blob, 12, 0, 10);
        // The cottage: where it stands (model space to the world, turned by yaw_), then drawn part by part in an
        // order that hides what is behind, with this frame's per-frame parts (none here).
        xf_ = {{0, 0, 0}, {cosf(yaw_), 0, -sinf(yaw_)}, {0, 1, 0}, {sinf(yaw_), 0, cosf(yaw_)}};
        ModelDrawOpts opts;
        opts.outline = 16;  // how dark the line round the silhouette is (0..32)
        draw_model(fb, cam_, light_, cottage_, xf_, frame_, shader_, opts, aerial, this, mask_);
    }

    void hud(Hud *out) const override
    {
        snprintf(out->line, sizeof out->line, "%d parts, %d faces, %d decals", int(cottage_.parts.size()), int(cottage_.faces.size()),
                 int(cottage_.decals.size()));
    }
    const char *ending() const override
    {
        return "";
    }

private:
    float time_ = 0, yaw_ = 0, height_ = 0;
    Camera cam_;
    Light light_;
    SkyStyle style_;
    Sky sky_;
    Model cottage_;
    ModelFrame frame_;  // this frame's own parts and decals (none here), and the drawer's scratch for its order
    Sunlit shader_;
    Xf xf_{};
    uint16_t mask_[W * H] = {};  // the outline's scratch: which pixels the model covers

    void build()
    {
        Model &m = cottage_;
        m.box({-2.3f, 0, -1.9f}, {2.3f, 0.22f, 2.3f}, STONE, 0.05f, PAVING);  // the plinth, paved on top
        const int walls = m.box({-1.8f, 0.22f, -1.4f}, {1.8f, 2.15f, 1.4f}, WALL, 0.05f);
        // the walls' faces: 0 -x, 1 +x, 2 -y, 3 +y, 4 -z, 5 +z (Model::box)
        const int front = m.face(walls, 5), left = m.face(walls, 0), right = m.face(walls, 1), back = m.face(walls, 4);
        print(m, front, false, 1.4f, -0.36f, 0.22f, 0.36f, 1.62f, WOOD);  // the door, a panel on it, its knob
        print(m, front, false, 1.4f, -0.26f, 0.95f, 0.26f, 1.5f, mixhex(WOOD, 0, 0.25f));
        print(m, front, false, 1.4f, 0.2f, 0.86f, 0.27f, 0.93f, 0xE0B040, 0.8f);
        window(m, front, false, 1.4f, -1.1f, 1.3f, 0.6f, 0.6f);
        window(m, front, false, 1.4f, 1.1f, 1.3f, 0.6f, 0.6f);
        window(m, back, false, -1.4f, 0, 1.3f, 0.9f, 0.6f);
        window(m, left, true, -1.8f, 0, 1.3f, 0.7f, 0.6f);
        window(m, right, true, 1.8f, 0, 1.3f, 0.7f, 0.6f);
        // the roof: a triangle in (z, y) swept from x = -1.85 to 1.85; its caps are the gables (wall-coloured),
        // then one face per edge: the eaves' underside, the front slope, the back slope
        const P2 gable[3] = {{-1.6f, 2.15f}, {1.6f, 2.15f}, {0, 3.25f}};
        const uint32_t edges[3] = {EAVE, ROOF, ROOF};
        const int roof = m.loft_x(gable, 3, -1.85f, 1.85f, WALL, edges, 3, 0.2f);
        for (int s = 0; s < 2; ++s) {  // on each gable: a round window and dark boards along its slopes
            const int cap = m.face(roof, s);
            const float x = s ? 1.85f : -1.85f;
            for (int ring = 0; ring < 2; ++ring) {  // its frame, then the glass in it
                const float r = ring ? 0.16f : 0.22f;
                V3 round[10];
                for (int k = 0; k < 10; ++k) {
                    round[k] = {x, 2.6f + r * sinf(float(k) * TAU / 10), r * cosf(float(k) * TAU / 10)};
                }
                m.decal(cap, round, 10, ring ? GLASS : FRAME, ring ? 0.9f : 0);
            }
            for (int side = -1; side <= 1; side += 2) {
                const V3 board[4] = {{x, 2.15f, 1.6f * float(side)}, {x, 3.25f, 0}, {x, 3.1f, 0}, {x, 2.15f, 1.4f * float(side)}};
                m.decal(cap, board, 4, EAVE);
            }
        }
        m.box({0.75f, 2.95f, -0.2f}, {1.15f, 3.75f, 0.2f}, BRICK, 0.05f, 0x2E2624);  // the chimney, sooty on top
        m.box({-0.45f, 0.22f, 1.4f}, {0.45f, 0.34f, 1.68f}, STONE, 0.05f, PAVING);  // the door step
        m.box({1.6f, 0.22f, 1.96f}, {1.68f, 1.0f, 2.04f}, POST, 0.05f);             // the mailbox, on its post
        const int box = m.box({1.42f, 1.0f, 1.84f}, {1.86f, 1.28f, 2.16f}, RED, 0.4f);
        print(m, m.face(box, 5), false, 2.16f, 1.48f, 1.12f, 1.8f, 1.16f, 0x2A2A2A);
        // the bush: the hull of a ring of points, jittered (a few dozen points at most)
        V3 pts[13];
        for (int k = 0; k < 12; ++k) {
            const float a = float(k) * TAU / 6 + 0.4f * hash2(k, 1, 9), up = k < 6 ? 0.3f : 0.62f, r = (k < 6 ? 0.42f : 0.3f) * (0.85f + 0.3f * hash2(k, 2, 9));
            pts[k] = {-1.75f + r * cosf(a), 0.22f + up, 1.88f + r * sinf(a)};
        }
        pts[12] = {-1.75f, 0.23f, 1.88f};
        m.hull(pts, 13, leaf_color, nullptr);
        m.special({-1.45f, 3.2f, -0.3f}, {-0.75f, 4.1f, 0.3f}, AERIAL);  // the aerial: its box, for the drawing order
    }

    // The part the game draws itself, when the order comes to it: the aerial's mast and its bars, as lines.
    static void aerial(void *ctx, int id, uint16_t *fb, const Camera &cam)
    {
        const Cottage &g = *static_cast<const Cottage *>(ctx);
        if (id != AERIAL) {
            return;
        }
        const uint16_t c = to565(g.light_.lit(0x6A6A6A, {0, 1, 0}, g.xf_.o, cam.pos));
        cam.edge_world(fb, g.xf_.at({-1.1f, 3.15f, 0}), g.xf_.at({-1.1f, 4.05f, 0}), c);
        for (int k = 0; k < 3; ++k) {
            const float y = 3.7f + 0.13f * float(k), w = 0.3f - 0.07f * float(k);
            cam.edge_world(fb, g.xf_.at({-1.1f, y, -w}), g.xf_.at({-1.1f, y, w}), c);
        }
    }

    // The far ridges round the horizon (radians up): layer 0 far, 1 near.
    static float ridges(void *, float azimuth, int layer)
    {
        const float u = (azimuth + PI) / TAU;
        return layer == 0 ? 0.04f + 0.08f * value_noise(u * 9, 1, 9, 21) : 0.015f + 0.035f * value_noise(u * 19, 2, 19, 22);
    }
};
}  // namespace

std::unique_ptr<lampwork::Game> make_model()
{
    return std::make_unique<Cottage>();
}
