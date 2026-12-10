// SPDX-License-Identifier: Apache-2.0
// Template Title: started from Lampwork's explore template (a calm walk through a valley at golden hour, finding the
// five landmarks that stand in it): change this to say what your game is.
//
// The template's controls: y walks (back to step back), x turns; the action, or the Journal button, opens the journal,
// whose rows point the way to a landmark. There is no score and no end: each landmark found is a message and a line in
// the journal, which is kept between runs. The title demo (reset(seed, true)) and the bot walk from landmark to
// landmark.
//
// The engine's parts it uses, all in this file:
//   Model, draw_model (lampwork_model.h)      the landmarks, each built once from parts (boxes, prisms, lofts, a hull)
//                                             with doors and windows printed on, drawn with a dark outline;
//   Menu, Hud (lampwork.h)                    the journal card, the Journal button, messages, a status line, no score
//                                             (Hud::no_score), and a cinematic title when every landmark is found;
//   Heightfield, add_cells, draw_land_cell    the valley and its lake (lampwork_terrain.h), in a Scene with the trees;
//   Mesh, draw_mesh                           the pines (lampwork_3d.h); Sky and Light at golden hour.
// The minimal template says what each of reset(), step(), render(), hud() and inspect() is for. Nothing is allocated
// once it runs: the models are built in the constructor, everything else lives in fixed members.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lampwork_game.h"
#include "lampwork_model.h"
#include "lampwork_sky.h"
#include "lampwork_terrain.h"

namespace {

using namespace lampwork;

constexpr float CELL = 4, REACH = 72;      // m: the land's grid, and how far it is drawn (the haze is thick by then)
constexpr float WALK = 4.5f, TURN = 1.6f;  // m/s ahead (half that back), rad/s at a full turn
constexpr float EYE = 1.7f;                // m: the eye over the ground
constexpr float FIND = 13;                 // m: a landmark this near is found
constexpr float EDGE = 125;                // m: how far from the start the walk goes (the woods are thick there)
constexpr float WATER = -1.2f;             // m: the lake's level
constexpr float MAX_DT = 0.1f;             // longer steps are cut to this (a board can stall)
constexpr int MARKS = 5;
enum : uint16_t { K_CELL, K_TREE, K_MARK };  // what a scene item is

// The landmarks: where each stands (metres from the start: x east, z north, the way the walk starts), how far round it
// the ground is level, its name, a line about it and its picture.
struct Landmark {
    float x, z, flat;
    const char *name, *about;
    uint8_t icon;
};
const Landmark MARK[MARKS] = {
    {0, 34, 11, "The Ring of Stones", "Seven stones, two still bridged", ICON_PEAK},
    {52, 70, 8, "The Old Tower", "A watchtower with no door left", ICON_SIGN},
    {-58, 52, 9, "The Lake Cabin", "A lamp in the window, no one home", ICON_HOUSE},
    {-40, -62, 7, "The Arch", "A gate in the middle of nowhere", ICON_ARCH},
    {70, -30, 9, "The Great Oak", "Older than the valley's name", ICON_TREE},
};
// Where the walk can't go round a landmark: circles on the ground in its model space, added as it is built, a metre
// or more wider than what they stand for (the eye kept back from a wall: a view all wall shows nothing).
struct Blocks {
    struct Circle {
        float x, z, r;
    } c[8];
    int n = 0;
    void add(float x, float z, float r)
    {
        if (n < 8) {
            c[n++] = Circle{x, z, r};
        }
    }
};
const float LAKE_X = -30, LAKE_Z = 62, LAKE_R = 22;  // the lake: its middle and about how far its water reaches (m)

const uint32_t STONE = 0xA7A096, DARK_STONE = 0x6E6A64, SLATE = 0x4A5568, LOG = 0x8A5A36, ROOF = 0x9C4630;
const uint32_t GLASS = 0x2E4560, WOOD = 0x5A3A22, LEAF = 0x5E8A3A, BARK = 0x5C4630;

// A pine, in its own space: two cones, one over the other.
const V3 PINE_V[] = {
    {0, 7.5f, 0},
    {1.6f, 3.4f, 0}, {0.49f, 3.4f, 1.52f}, {-1.29f, 3.4f, 0.94f}, {-1.29f, 3.4f, -0.94f}, {0.49f, 3.4f, -1.52f},
    {0, 4.8f, 0},
    {2.3f, 0.6f, 0}, {0.71f, 0.6f, 2.19f}, {-1.86f, 0.6f, 1.35f}, {-1.86f, 0.6f, -1.35f}, {0.71f, 0.6f, -2.19f},
};
const uint8_t PINE_T[][3] = {
    {6, 7, 8}, {6, 8, 9}, {6, 9, 10}, {6, 10, 11}, {6, 11, 7}, {0, 1, 2}, {0, 2, 3}, {0, 3, 4}, {0, 4, 5}, {0, 5, 1},
};
const uint32_t PINE_C[] = {
    0x2F5A34, 0x33603A, 0x2F5A34, 0x2A5230, 0x33603A, 0x3A6C40, 0x3E7244, 0x3A6C40, 0x346238, 0x3E7244,
};
const Mesh PINE = {PINE_V, 12, PINE_T, PINE_C, 10};

// ---- the landmarks, each built once in its own model space (metres; x right, y up, z towards its front) ----------

// A colour for a hull's faces, by which way each looks (ctx: the colour): lighter on top, darker below.
uint32_t by_light(void *ctx, V3 n, float *gloss)
{
    const uint32_t c = *static_cast<const uint32_t *>(ctx);
    *gloss = 0.05f;
    return n.y > 0.5f ? mixhex(c, 0xFFFFFF, 0.12f) : n.y < -0.3f ? mixhex(c, 0x000000, 0.3f) : c;
}

// A block standing at (x, z) from height y0, turned by yaw (a box turned, which Model::box can't): a loft from its
// foot to its top, the top moved along by lean (an old stone leans).
void slab(Model &m, float x, float z, float yaw, V3 half, float lean, uint32_t colour, float y0 = 0)
{
    V3 foot[4], top[4];
    const float us[4] = {-half.x, half.x, half.x, -half.x}, ws[4] = {-half.z, -half.z, half.z, half.z};
    for (int k = 0; k < 4; ++k) {
        for (int up = 0; up < 2; ++up) {
            const float u = us[k] + lean * float(up), w = ws[k];
            (up ? top : foot)[k] = V3{x + u * cosf(yaw) + w * sinf(yaw), y0 + 2 * half.y * float(up),
                                      z - u * sinf(yaw) + w * cosf(yaw)};
        }
    }
    m.loft(foot, top, 4, colour, 0.05f, mixhex(colour, 0x000000, 0.3f), mixhex(colour, 0xFFFFFF, 0.12f));
}

// A rectangle printed on a box's face: on its front or back (z = at) or a side (x = at); u across, v up.
void print(Model &m, int face, bool side, float at, float u0, float v0, float u1, float v1, uint32_t color,
           float glow = 0)
{
    const float us[4] = {u0, u1, u1, u0}, vs[4] = {v0, v0, v1, v1};
    V3 q[4];
    for (int k = 0; k < 4; ++k) {
        q[k] = side ? V3{at, vs[k], us[k]} : V3{us[k], vs[k], at};
    }
    m.decal(face, q, 4, color, 0.2f, glow);
}

void build_stones(Model &m, Blocks &b)
{
    for (int k = 0; k < 7; ++k) {
        const float a = TAU * float(k) / 7;
        const float h = k == 0 || k == 1 ? 2.2f : 1.3f + 0.6f * hash2(k, 1, 5);
        const float turn = k < 2 ? 0 : 0.3f * (hash2(k, 2, 5) - 0.5f);  // (each a little askew, but the bridged two)
        slab(m, 6 * sinf(a), 6 * cosf(a), a + turn, V3{0.75f, h / 2, 0.35f}, k == 4 ? 0.3f : 0,
             k == 3 ? DARK_STONE : STONE);
        b.add(6 * sinf(a), 6 * cosf(a), 1.8f);
    }
    const float a = TAU / 14, r = 6 * cosf(a);  // the lintel over the first two
    slab(m, r * sinf(a), r * cosf(a), a, V3{3.1f, 0.3f, 0.4f}, 0, STONE, 2.2f);
}

void build_tower(Model &m, Blocks &b)
{
    b.add(0, 0, 3.8f);
    const int base = m.box({-2.2f, 0, -2.2f}, {2.2f, 10, 2.2f}, STONE, 0.05f);
    print(m, m.face(base, 5), false, 2.2f, -0.6f, 0, 0.6f, 2.2f, WOOD);  // the doorway, and windows up it
    for (int k = 0; k < 3; ++k) {
        print(m, m.face(base, 5), false, 2.2f, -0.3f, 4 + 2.2f * float(k), 0.3f, 5 + 2.2f * float(k), GLASS);
        print(m, m.face(base, 1), true, 2.2f, -0.3f, 5 + 2.2f * float(k), 0.3f, 6 + 2.2f * float(k), GLASS);
        print(m, m.face(base, 0), true, -2.2f, -0.3f, 5 + 2.2f * float(k), 0.3f, 6 + 2.2f * float(k), GLASS);
    }
    m.box({-2.6f, 10, -2.6f}, {2.6f, 10.8f, 2.6f}, DARK_STONE, 0.05f);  // the parapet, and a roof of slate over it
    const V3 eaves[4] = {{-2.4f, 10.8f, -2.4f}, {2.4f, 10.8f, -2.4f}, {2.4f, 10.8f, 2.4f}, {-2.4f, 10.8f, 2.4f}};
    const V3 tip[4] = {{-0.1f, 14.5f, -0.1f}, {0.1f, 14.5f, -0.1f}, {0.1f, 14.5f, 0.1f}, {-0.1f, 14.5f, 0.1f}};
    m.loft(eaves, tip, 4, SLATE, 0.1f, SLATE, SLATE);
}

void build_cabin(Model &m, Blocks &b)
{
    b.add(-1.6f, 0, 3.4f), b.add(1.6f, 0, 3.4f);
    const int walls = m.box({-3, 0, -2.2f}, {3, 2.6f, 2.2f}, LOG, 0.05f);
    print(m, m.face(walls, 5), false, 2.2f, -0.5f, 0, 0.5f, 1.9f, WOOD);           // the door
    print(m, m.face(walls, 5), false, 2.2f, -2.3f, 1, -1.2f, 1.9f, 0xF2C26A, 0.5f);  // a window, lamplit
    print(m, m.face(walls, 5), false, 2.2f, 1.2f, 1, 2.3f, 1.9f, 0xF2C26A, 0.5f);
    const P2 gable[3] = {{-2.7f, 2.6f}, {2.7f, 2.6f}, {0, 4.6f}};  // the roof: a triangle in (z, y) along x
    const uint32_t edges[3] = {WOOD, ROOF, ROOF};
    m.loft_x(gable, 3, -3.3f, 3.3f, LOG, edges, 3, 0.15f);
    m.box({1.6f, 3.2f, -0.9f}, {2.3f, 5.3f, -0.2f}, DARK_STONE, 0.05f, 0x2A2624);  // the chimney, sooty on top
}

void build_arch(Model &m, Blocks &b)
{
    b.add(-2.2f, 0, 1.6f), b.add(2.2f, 0, 1.6f);  // (the pillars: the way between them is narrow, but open)
    m.box({-2.8f, 0, -0.7f}, {-1.6f, 4.6f, 0.7f}, STONE, 0.05f);
    m.box({1.6f, 0, -0.7f}, {2.8f, 4.6f, 0.7f}, STONE, 0.05f);
    m.box({-3.2f, 4.6f, -0.8f}, {3.2f, 5.6f, 0.8f}, STONE, 0.05f);
    m.box({-0.5f, 5.6f, -0.6f}, {0.5f, 6.1f, 0.6f}, DARK_STONE, 0.05f);  // the keystone, proud of the top
}

void build_oak(Model &m, Blocks &b)
{
    b.add(0, 0, 2);
    const V3 trunk_a[4] = {{-0.9f, 0, -0.9f}, {0.9f, 0, -0.9f}, {0.9f, 0, 0.9f}, {-0.9f, 0, 0.9f}};
    const V3 trunk_b[4] = {{-0.5f, 4, -0.5f}, {0.5f, 4, -0.5f}, {0.5f, 4, 0.5f}, {-0.5f, 4, 0.5f}};
    m.loft(trunk_a, trunk_b, 4, BARK, 0.02f, BARK, BARK);
    for (int c = 0; c < 2; ++c) {  // the crown: two lumps of leaves, each a hull of jittered points in three rings
        V3 pts[19];
        const V3 mid = c ? V3{1.6f, 6.8f, 0.8f} : V3{-1.3f, 5.8f, -0.6f};
        const float ring_y[3] = {-1.8f, 0, 1.7f}, ring_r[3] = {2.6f, 4.2f, 2.6f};
        for (int k = 0; k < 18; ++k) {
            const int ring = k / 6;
            const float a = (float(k) + 0.5f * float(ring)) * TAU / 6 + 0.4f * hash2(k, c, 3);
            const float r = ring_r[ring] * (0.85f + 0.3f * hash2(k, c, 4));
            pts[k] = mid + V3{r * cosf(a), ring_y[ring] + 0.5f * hash2(k, c, 6), r * sinf(a)};
        }
        pts[18] = mid + V3{0, 2.6f, 0};
        m.hull(pts, 19, by_light, const_cast<uint32_t *>(&LEAF));
    }
}

// The landmarks' faces lit by the sun and the sky; the drawer fogs them.
class Sunlit : public ModelShader {
public:
    const Light *light = nullptr;
    C3 shade(const ShadeIn &in, const Camera &cam) const override
    {
        return light->lit(in.color, in.n, in.c, cam.pos, in.gloss, in.emissive);
    }
};

class TemplateGame : public Game {
public:
    TemplateGame()
    {
        build_stones(model_[0], blocks_[0]), build_tower(model_[1], blocks_[1]), build_cabin(model_[2], blocks_[2]);
        build_arch(model_[3], blocks_[3]), build_oak(model_[4], blocks_[4]);
    }

    void reset(uint32_t seed, bool demo) override
    {
        seed_ = seed, demo_ = demo, over_ = false, score_ = 0, events_ = 0;
        x_ = 0, z_ = 0, yaw_ = 0, time_ = 0, bob_ = 0, pace_ = 0, done_time_ = -1;
        found_ = 0, guide_ = -1, pilot_to_ = 0;
        toast_[0] = 0, toast_seq_ = 0;
        menu_ = Menu();
        for (int i = 0; i < MARKS; ++i) {  // each landmark on level ground, facing the middle of the valley
            const float y = base_height(MARK[i].x, MARK[i].z), a = atan2f(-MARK[i].x, -MARK[i].z);
            level_[i] = y > WATER + 1 ? y : WATER + 1;
            xf_[i] = Xf{{MARK[i].x, level_[i], MARK[i].z}, {cosf(a), 0, -sinf(a)}, {0, 1, 0}, {sinf(a), 0, cosf(a)}};
        }
        land_.init(CELL, height, this);  // heights are worked out as they are first needed, then kept
        eye_y_ = land_.ground(0, 0).h + EYE;
        // golden hour: the sun low in the south, behind the walk at the start (the landmarks' fronts lit), a warm haze
        light_ = Light();
        light_.sun = norm(V3{0.4f, 0.3f, -0.85f});
        light_.sun_col = C3{255, 214, 160}, light_.amb_col = C3{176, 186, 214}, light_.sun_k = 0.75f;
        light_.fog0 = 26, light_.fog1 = REACH;
        style_ = SkyStyle();
        style_.zenith = C3{64, 96, 168}, style_.haze = C3{238, 196, 150};
        style_.far_hills = C3{150, 132, 150}, style_.near_hills = C3{104, 108, 96};
        style_.dusk_k = 0.7f, style_.sun_glow_over = true;
        light_.haze = hexc(style_.haze);
        sky_.set_profile(ridges, nullptr);
        sky_.make_clouds(seed, 8);
        colours_ = LandColours();
        colours_.low = 0x5C8A3A, colours_.high = 0xA6A85A, colours_.y0 = 0, colours_.y1 = 14;
        colours_.vary = 0.35f, colours_.seed = seed;
        shader_.light = &light_;
        frame_.forget_order();  // (the model drawer's kept order: made afresh for a new run)
    }

    void step(float dt, const Input &in) override
    {
        if (!(dt > 0)) {
            return;  // (a step of no time changes nothing)
        }
        dt = dt < MAX_DT ? dt : MAX_DT;
        // the journal: open, the world waits (still() says so); a row points the way to its landmark
        if (menu_.open) {
            if (in.choice >= 0 && in.choice < MARKS) {
                guide_ = in.choice;
                char words[80];
                snprintf(words, sizeof words, "%s: %s", MARK[guide_].name, way_to(guide_));
                say(words);
            }
            if (in.choice >= 0 || in.choice == -2 || in.action || in.button == 0) {
                menu_.open = false, ++menu_.seq;
            }
            return;
        }
        if (in.action || in.button == 0) {
            open_journal();
            return;
        }
        time_ += dt;
        // the walk: the player's, or the guide's in the demo and for the bot
        float turn = in.x, ahead = in.y;
        if (demo_ || bot_) {
            pilot(&turn, &ahead);
        }
        yaw_ += clampf(turn, -1, 1) * TURN * dt + in.turn;
        const float speed = clampf(ahead, -1, 1) * (ahead < 0 ? WALK / 2 : WALK);
        walk(x_ + sinf(yaw_) * speed * dt, z_ + cosf(yaw_) * speed * dt);
        pace_ = fabsf(speed) / WALK;
        bob_ += fabsf(speed) * dt * 2.2f;
        const float ground = land_.ground(x_, z_).h + EYE;
        eye_y_ += (ground - eye_y_) * clampf(dt * 6, 0, 1);
        // a landmark found when near
        for (int i = 0; i < MARKS; ++i) {
            const float dx = MARK[i].x - x_, dz = MARK[i].z - z_;
            if (!(found_ >> i & 1) && dx * dx + dz * dz < FIND * FIND) {
                discover(i);
            }
        }
    }

    void render(uint16_t *fb) override
    {
        Camera cam;
        cam.focal = 160 * float(H) / 240;  // (a narrower view than the default: the land's far cells fewer)
        const float bob = 0.05f * sinf(bob_ * 2);
        cam.look_at(V3{x_, eye_y_ + bob, z_}, V3{x_ + sinf(yaw_), eye_y_ + bob - 0.07f, z_ + cosf(yaw_)});
        sky_.draw(fb, cam, light_, style_, time_);
        // the valley's cells, the pines and the landmarks, sorted far to near (the painter's algorithm)
        scene_.clear();
        add_cells(scene_, land_, cam, REACH, K_CELL);
        const int cells = scene_.size();
        for (int k = 0; k < cells; ++k) {  // a pine on some cells, keyed a little nearer than its cell
            const SceneItem it = scene_[k];
            float tx, tz;
            if (it.depth < 60 && tree(it.a, it.b, &tx, &tz)) {
                scene_.add(it.depth - 0.5f, K_TREE, it.a, it.b);
            }
        }
        for (int i = 0; i < MARKS; ++i) {  // keyed at their near side: drawn after the ground they stand on
            float depth;
            if (in_view(cam, xf_[i].o + V3{0, 3, 0}, 9, REACH, &depth)) {
                scene_.add(depth - 6, K_MARK, i);
            }
        }
        scene_.sort();
        const uint32_t tick = uint32_t(time_ * 6);
        for (int k = 0; k < scene_.size(); ++k) {
            const SceneItem &it = scene_[k];
            if (it.kind == K_CELL) {
                draw_land_cell(fb, cam, land_, it.a, it.b, [&](int i, int j, int t, const V3 & n, const V3 & mid) {
                    return cell_colour(cam, i, j, t, n, mid, tick);
                });
            } else if (it.kind == K_TREE) {
                draw_tree(fb, cam, it.a, it.b);
            } else {
                draw_mark(fb, cam, it.a);
            }
        }
    }

    void hud(Hud *out) const override
    {
        out->no_score = true;  // a walk: nothing to count
        int n = 0;
        for (int i = 0; i < MARKS; ++i) {
            n += found_ >> i & 1;
        }
        if (guide_ >= 0) {
            snprintf(out->line, sizeof out->line, "%d of %d found \xC2\xB7 %s %d m %s", n, MARKS,
                     short_name(guide_), int(distance_to(guide_)), way_to(guide_));
        } else {
            snprintf(out->line, sizeof out->line, "%d of %d landmarks found", n, MARKS);
        }
        snprintf(out->button[0].label, sizeof out->button[0].label, "Journal");
        out->button[0].icon = ICON_BOOK, out->button[0].on = menu_.open;
        memcpy(out->toast, toast_, sizeof out->toast);
        out->toast_seq = toast_seq_;
        // every landmark found: the view bare for a moment, a title over it
        const float since = done_time_ >= 0 ? time_ - done_time_ : -1;
        if (since >= 0 && since < 6) {
            out->cinematic = clampf(since * 0.8f, 0, 1) * clampf((6 - since) * 0.8f, 0, 1);
            snprintf(out->title, sizeof out->title, "The valley, walked");
            snprintf(out->subtitle, sizeof out->subtitle, "every landmark found");
        }
        out->night = 0.1f;
        out->ambient_wind = 0.25f, out->ambient_birds = 0.6f;
        out->crunch = 0.25f * pace_, out->ground = GROUND_GRASS;  // footsteps on grass
        out->music = MUSIC_LAND;
    }

    const char *ending() const override
    {
        return "";  // (a walk never ends)
    }

    const Menu *menu() const override
    {
        return &menu_;
    }
    // While the journal is open nothing moves (the world waits in step()), so the host may keep the last frame.
    bool still() const override
    {
        return menu_.open;
    }
    int progress() const override
    {
        int n = 0;
        for (int i = 0; i < MARKS; ++i) {
            n += found_ >> i & 1;
        }
        return n * 1000 / MARKS;
    }

    // A readout for you and the tools (key=value, numbers or words): lampwork run records it with each capture and
    // prints it under the contact sheet's pictures, and a scenario can test it: {"inspect": "found", "op": ">", ...}.
    void inspect(char *out, int capacity) const override
    {
        int n = 0;
        for (int i = 0; i < MARKS; ++i) {
            n += found_ >> i & 1;
        }
        const int near = nearest();
        // (facing: degrees from +z, -180..180 however often the walker has turned round)
        snprintf(out, size_t(capacity), "x=%.1f z=%.1f facing=%d found=%d nearest=%d dist=%.1f guide=%d journal=%s",
                 double(x_), double(z_), int(angle_diff(0, yaw_) * 180 / PI), n, near, double(distance_to(near)),
                 guide_, menu_.open ? "open" : "closed");
    }

    // The journal, kept between runs: which landmarks were ever found.
    int save(uint8_t *out, int capacity) const override
    {
        if (capacity < 8) {
            return 0;
        }
        const uint32_t ever = ever_;
        memcpy(out, "JRN1", 4);
        memcpy(out + 4, &ever, 4);
        return 8;
    }
    bool load(const uint8_t *in, int size) override
    {
        if (size != 8 || memcmp(in, "JRN1", 4) != 0) {
            return false;
        }
        memcpy(&ever_, in + 4, 4);
        ever_ &= (1u << MARKS) - 1;
        return true;
    }

    // Shortcuts for tests and tuning (lampwork run's "debug" input): 1 takes the walker to landmark arg's doorstep.
    bool debug(int op, int arg) override
    {
        if (op == 1 && arg >= 0 && arg < MARKS) {
            walk(MARK[arg].x, MARK[arg].z - FIND + 1);
            yaw_ = 0;
            return true;
        }
        return false;
    }

private:
    mutable Heightfield land_;  // (its cache fills as it is asked, from const functions too)
    LandColours colours_;
    Light light_;
    SkyStyle style_;
    Sky sky_;
    Scene scene_;
    Model model_[MARKS];
    Blocks blocks_[MARKS];
    Xf xf_[MARKS];  // where each landmark stands, and which way it faces (model space to the world)
    float level_[MARKS] = {};  // the height of each one's clearing
    ModelFrame frame_;  // (no parts of its own here: the model drawer's scratch for its order)
    Sunlit shader_;
    uint16_t mask_[W * H] = {};  // the outline's scratch: which pixels a model covers
    Menu menu_;
    uint32_t seed_ = 1, found_ = 0;
    uint32_t ever_ = 0;  // (kept between runs: not reset by reset())
    float x_ = 0, z_ = 0, yaw_ = 0, eye_y_ = 0, time_ = 0, bob_ = 0, pace_ = 0, done_time_ = -1;
    int guide_ = -1, pilot_to_ = 0;
    char toast_[96] = "";
    uint32_t toast_seq_ = 0;

    void say(const char *words)
    {
        snprintf(toast_, sizeof toast_, "%s", words);
        ++toast_seq_;
    }
    const char *short_name(int i) const
    {
        return MARK[i].name + (strncmp(MARK[i].name, "The ", 4) == 0 ? 4 : 0);
    }
    float distance_to(int i) const
    {
        const float dx = MARK[i].x - x_, dz = MARK[i].z - z_;
        return sqrtf(dx * dx + dz * dz);
    }
    int nearest() const  // the nearest landmark not yet found this walk (of them all when every one is)
    {
        int best = -1;
        for (int pass = 0; pass < 2 && best < 0; ++pass) {
            for (int i = 0; i < MARKS; ++i) {
                if ((pass == 1 || !(found_ >> i & 1)) && (best < 0 || distance_to(i) < distance_to(best))) {
                    best = i;
                }
            }
        }
        return best;
    }
    // Which way landmark i lies, from where the walker faces.
    const char *way_to(int i) const
    {
        static const char *const WAY[8] = {"ahead", "ahead right", "right", "behind right", "behind", "behind left",
                                           "left", "ahead left"
                                          };
        const float a = angle_diff(yaw_, atan2f(MARK[i].x - x_, MARK[i].z - z_));
        return WAY[int(floorf(a / (TAU / 8) + 0.5f)) & 7];
    }

    void discover(int i)
    {
        found_ |= 1u << i;
        events_ |= EV_DISCOVER | EV_LEVEL;  // (EV_LEVEL for a host that knows only that)
        char words[80];
        snprintf(words, sizeof words, "You found %s", MARK[i].name);
        say(words);
        if (!demo_ && !(ever_ >> i & 1)) {
            ever_ |= 1u << i;
            events_ |= EV_SAVE;  // (the host saves the game's blob)
        }
        if (guide_ == i) {
            guide_ = -1;
        }
        if (found_ == (1u << MARKS) - 1) {
            events_ |= EV_FANFARE;
            done_time_ = time_;
        }
    }

    void open_journal()
    {
        menu_.open = true, ++menu_.seq;
        snprintf(menu_.title, sizeof menu_.title, "Journal");
        snprintf(menu_.body, sizeof menu_.body, "Tap a landmark to be shown its way.");
        menu_.rows = MARKS, menu_.title_icon = ICON_BOOK;
        for (int i = 0; i < MARKS; ++i) {
            const bool found = found_ >> i & 1, before = ever_ >> i & 1;
            snprintf(menu_.row[i], sizeof menu_.row[i], "%s", MARK[i].name);
            snprintf(menu_.note[i], sizeof menu_.note[i], "%s", found ? "found" : way_to(i));
            const char *sub = found ? MARK[i].about : before ? "Found on an earlier walk" : "Not found yet";
            snprintf(menu_.sub[i], sizeof menu_.sub[i], "%s", sub);
            menu_.enabled[i] = true, menu_.icon[i] = MARK[i].icon;
        }
    }

    // A step to (x, z), unless the lake or the valley's wall is there; pushed out of the pines and the landmarks.
    void walk(float x, float z)
    {
        if (raw_height(x, z) < WATER - 0.3f || x * x + z * z > EDGE * EDGE) {
            return;
        }
        const int ci = int(floorf(x / CELL)), cj = int(floorf(z / CELL));
        for (int j = cj - 1; j <= cj + 1; ++j) {
            for (int i = ci - 1; i <= ci + 1; ++i) {
                float tx, tz;
                if (tree(i, j, &tx, &tz)) {
                    push_out(&x, &z, tx, tz, 0.9f);
                }
            }
        }
        for (int i = 0; i < MARKS; ++i) {
            for (int k = 0; k < blocks_[i].n; ++k) {
                const Blocks::Circle &c = blocks_[i].c[k];
                const V3 at = xf_[i].at(V3{c.x, 0, c.z});
                push_out(&x, &z, at.x, at.z, c.r);
            }
        }
        x_ = x, z_ = z;
    }
    static void push_out(float *x, float *z, float cx, float cz, float r)
    {
        const float dx = *x - cx, dz = *z - cz, d2 = dx * dx + dz * dz;
        if (d2 < r * r && d2 > 1e-6f) {
            const float k = r / sqrtf(d2);
            *x = cx + dx * k, *z = cz + dz * k;
        }
    }

    // The demo's and the bot's walk: to each landmark in turn (the bot to those not yet found), round the pines and
    // the lake in the way.
    void pilot(float *turn, float *ahead)
    {
        if (distance_to(pilot_to_) < FIND - 3 || (bot_ && (found_ >> pilot_to_ & 1))) {
            pilot_to_ = (pilot_to_ + 1) % MARKS;
        }
        float off = angle_diff(yaw_, atan2f(MARK[pilot_to_].x - x_, MARK[pilot_to_].z - z_));
        for (int k = 2; k <= 6; k += 2) {  // a pine a few metres ahead: bear right of it
            const float ax = x_ + sinf(yaw_) * float(k), az = z_ + cosf(yaw_) * float(k);
            float tx, tz;
            if (tree(int(floorf(ax / CELL)), int(floorf(az / CELL)), &tx, &tz) &&
                    (tx - ax) * (tx - ax) + (tz - az) * (tz - az) < 4) {
                off = 0.8f;
                break;
            }
        }
        for (int k = 3; k <= 9; k += 3) {  // the lake ahead: along its shore, the water on the left
            if (raw_height(x_ + sinf(yaw_) * float(k), z_ + cosf(yaw_) * float(k)) < WATER) {
                off = 0.8f;
                break;
            }
        }
        *turn = clampf(off * 2, -1, 1);
        *ahead = fabsf(off) < 1 ? 0.9f : 0.2f;
    }

    // ---- the land -------------------------------------------------------------------------------------------------
    float base_height(float x, float z) const  // the valley: hills, its sides and the lake's bowl
    {
        const uint32_t s = seed_;
        float h = 9 * value_noise(x / 64, z / 64, 4096, s) + 3 * value_noise(x / 22, z / 22, 4096, s + 1) +
                  0.8f * value_noise(x / 8, z / 8, 4096, s + 2);
        const float r = sqrtf(x * x + z * z);
        h += r > 100 ? (r - 100) * (r - 100) * 0.012f : 0;  // the valley's sides: low (the sky's ridges: its mountains)
        const float lx = x - LAKE_X, lz = z - LAKE_Z;
        // (a wide bowl, any hills)
        return mixf(h, -4, 1 - smoothstep(LAKE_R * 0.3f, LAKE_R * 2, sqrtf(lx * lx + lz * lz)));
    }
    float raw_height(float x, float z) const  // with each landmark's clearing levelled, before the lake fills it
    {
        float h = base_height(x, z);
        for (int i = 0; i < MARKS; ++i) {
            const float d = sqrtf((x - MARK[i].x) * (x - MARK[i].x) + (z - MARK[i].z) * (z - MARK[i].z));
            h = mixf(h, level_[i], 1 - smoothstep(MARK[i].flat, MARK[i].flat + 8, d));
        }
        return h;
    }
    static float height(void *ctx, float x, float z)
    {
        const float h = static_cast<const TemplateGame *>(ctx)->raw_height(x, z);
        return h > WATER ? h : WATER;  // (the lake: flat water)
    }

    // Whether cell (i, j) has a pine, and where: thick in some places, none in others, none in the lake, on the
    // clearings or on the walk's first steps.
    bool tree(int i, int j, float *x, float *z) const
    {
        *x = (float(i) + 0.2f + 0.6f * hash2(i, j, seed_ + 11)) * CELL;
        *z = (float(j) + 0.2f + 0.6f * hash2(i, j, seed_ + 12)) * CELL;
        const float r = sqrtf(*x * *x + *z * *z);  // (the woods thicken towards the valley's edge)
        const float forest = value_noise(*x / 40, *z / 40, 4096, seed_ + 13) + smoothstep(108, 124, r);
        if (hash2(i, j, seed_ + 14) > (forest - 0.45f) * 0.9f || r < 10) {
            return false;
        }
        for (const Landmark &m : MARK) {
            if ((*x - m.x) * (*x - m.x) + (*z - m.z) * (*z - m.z) < (m.flat + 3) * (m.flat + 3)) {
                return false;
            }
        }
        return raw_height(*x, *z) > WATER + 0.4f;
    }

    // A triangle's colour: grass by height (lighter on the tops), rock where steep, the lake's water (a glint here and
    // there, moving), lit by the low sun and hazed by distance.
    uint16_t cell_colour(const Camera &cam, int i, int j, int t, V3 n, V3 mid, uint32_t tick) const
    {
        if (mid.y < WATER + 0.01f) {
            const uint32_t water = hash2(i * 2 + t, j, tick) < 0.08f ? 0x9CC4D8 : 0x4E7E9E;
            return to565(mixc(c3(water), c3(light_.haze), light_.fog(length(mid - cam.pos))));
        }
        uint32_t c = colours_.at(i, j, n, mid);
        if (n.y > colours_.steep) {  // meadows gone to seed, and darker hollows
            const float meadow = value_noise(float(i) / 4, float(j) / 4, 4096, seed_ + 9);
            c = meadow > 0.5f ? mixhex(c, 0xE6C25A, clampf((meadow - 0.5f) * 3, 0, 0.75f))
                : mixhex(c, 0x2E5C2A, (0.5f - meadow) * 1.5f);
        }
        return light_.px(c, n, mid, cam.pos);
    }

    void draw_tree(uint16_t *fb, const Camera &cam, int i, int j) const
    {
        Pose pose;
        float x, z;
        tree(i, j, &x, &z);
        pose.pos = V3{x, land_.ground(x, z).h - 0.2f, z};
        pose.yaw = hash2(i, j, 5) * TAU, pose.scale = 0.8f + 0.5f * hash2(i, j, 6);
        MeshStyle style;
        style.light = cam.to_cam(cam.pos + light_.sun);  // (the sun's way, in camera space)
        style.ambient = 0.5f;
        draw_mesh(fb, cam, PINE, pose, style);
    }

    void draw_mark(uint16_t *fb, const Camera &cam, int i)
    {
        ModelDrawOpts opts;
        opts.outline = 12;  // a dark line round it, so it reads against the land (0..32)
        draw_model(fb, cam, light_, model_[i], xf_[i], frame_, shader_, opts, nullptr, nullptr, mask_);
    }

    // The far ridges round the valley (radians up): layer 0 far, 1 near.
    static float ridges(void *, float azimuth, int layer)
    {
        const float u = (azimuth + PI) / TAU;
        if (layer == 0) {
            return 0.06f + 0.1f * value_noise(u * 5, 0, 5, 51) + 0.03f * value_noise(u * 23, 0, 23, 52);
        }
        return 0.03f + 0.04f * value_noise(u * 9, 0, 9, 53) + 0.012f * value_noise(u * 41, 0, 41, 54);
    }
};

}  // namespace

LAMPWORK_GAME(TemplateGame, "template_id", "Template Title");
