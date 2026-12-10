// SPDX-License-Identifier: Apache-2.0
// Template Title: started from Lampwork's roll template (a marble on an island floating high over the sea, rolled by
// tilting the board, gathering gems): change this to say what your game is.
//
// The template's controls: tilt (x, y: on a board, the device itself; held, "absolute") rolls the marble, the action
// makes it hop. Each gem scores; gather them all and a new set appears, one more each level. Roll off the island's
// edge and the run is over. The title demo (reset(seed, true)) and the bot roll towards the nearest gem.
//
// The engine's parts it uses, all in this file:
//   draw_ball (lampwork_ball.h)          the marble: a lit sphere of flat faces, made once, drawn in one call;
//   Heightfield, draw_land_cell, LandColours (lampwork_terrain.h)  the island, its cells added to a Scene here (not
//                                        add_cells: only the island's cells, none of the drop below);
//   Scene                                the island's cells, the gems and the marble drawn far to near;
//   Mesh, draw_mesh, Particles           the gems, and their sparkle when gathered (lampwork_3d.h);
//   Sky, cloud_px                        the sky, and clouds drifting under the island (lampwork_sky.h, lampwork_fx.h).
// The minimal template says what each of reset(), step(), render(), hud() and inspect() is for. Nothing is allocated
// once it runs: everything lives in fixed members of the class.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lampwork_ball.h"
#include "lampwork_game.h"
#include "lampwork_sky.h"
#include "lampwork_terrain.h"

namespace {

using namespace lampwork;

constexpr float CELL = 3;             // m: the island's grid
constexpr float RADIUS = 21;          // m: the island's rim, at its widest
constexpr float BALL = 1.1f;          // m: the marble's radius
constexpr float GRAVITY = 12;         // m/s/s (a little more than Earth's: a snappier roll)
constexpr float TILT = 7;             // m/s/s from a full tilt
constexpr float DRAG = 0.8f;          // of its speed lost each second, rolling
constexpr float HOP = 5.5f, HOP_WAIT = 0.6f;  // the action: m/s up, and the wait before the next
constexpr float REACH = 1.8f;         // m: a gem this near is gathered
constexpr float CLOUDS = -14;         // m: the clouds under the island
constexpr float SEA = -70;            // m: the sea, far below
constexpr float FALL = -9;            // m: the marble this low has fallen off
constexpr float MAX_DT = 0.1f;        // longer steps are cut to this (a board can stall)
constexpr int MAX_GEMS = 9, PUFFS = 14;
enum : uint16_t { K_CELL, K_GEM, K_BALL, K_PUFF };  // what a scene item is

const uint32_t MARBLE = 0x2F6FDB, BAND = 0xF6F1E4, SAND = 0xE4D09C, CLOUD = 0xF6F4EE, CLOUD_SHADE = 0xB4C0D8;
const uint32_t SEA_NEAR = 0x2F67A8, SEA_FAR = 0x6E9ACB;

// A gem, in its own space: an octahedron, taller than wide, its faces in two tones.
const V3 GEM_V[] = {{0, 0.55f, 0}, {0.32f, 0, 0}, {0, 0, 0.32f}, {-0.32f, 0, 0}, {0, 0, -0.32f}, {0, -0.45f, 0}};
const uint8_t GEM_T[][3] = {{0, 1, 2}, {0, 2, 3}, {0, 3, 4}, {0, 4, 1}, {5, 2, 1}, {5, 3, 2}, {5, 4, 3}, {5, 1, 4}};
const uint32_t GEM_C[] = {0xFF6FB8, 0xE0479A, 0xFF6FB8, 0xE0479A, 0xB8307A, 0x9A2466, 0xB8307A, 0x9A2466};
const Mesh GEM = {GEM_V, 6, GEM_T, GEM_C, 8};

class TemplateGame : public Game {
public:
    TemplateGame()
    {
        icosphere();  // (the ball's shape, made once, before anything runs)
    }

    void reset(uint32_t seed, bool demo) override
    {
        rng_ = Rng(seed);
        seed_ = seed, demo_ = demo, over_ = false, score_ = 0, events_ = 0;
        time_ = 0, hop_wait_ = 0, level_ = 1, toast_[0] = 0, toast_seq_ = 0;
        land_.init(CELL, height, this);  // heights are worked out as they are first needed, then kept
        start();
        band_ = V3{1, 0, 0};
        sparks_.clear();
        // a bright morning: the sun high, ahead and to the right
        light_ = Light();
        light_.sun = norm(V3{0.55f, 0.7f, 0.45f});
        light_.sun_k = 0.7f, light_.amb_k = 0.55f;
        light_.fog0 = 40, light_.fog1 = 140;
        style_ = SkyStyle();
        style_.zenith = C3{40, 96, 200}, style_.haze = C3{186, 210, 238};
        style_.far_hills = style_.near_hills = c3(SEA_FAR);  // (no hills: the sea meets the sky)
        style_.cloud_scale = 1.3f;
        light_.haze = hexc(style_.haze);
        sky_.set_profile(no_hills, nullptr);
        sky_.make_clouds(seed, 7);
        colours_ = LandColours();
        colours_.low = 0x58A040, colours_.high = 0x9CCB5C, colours_.rock = 0x9A8C7A, colours_.y0 = -1, colours_.y1 = 3;
        colours_.vary = 0.25f, colours_.seed = seed;
        for (int k = 0; k < PUFFS; ++k) {  // the cloud puffs round the island, below its rim
            const float a = TAU * (float(k) + rng_.range(0, 0.6f)) / PUFFS, r = rng_.range(28, 70);
            puff_[k] = V3{sinf(a) * r, CLOUDS + rng_.range(0.5f, 4), cosf(a) * r};
            puff_r_[k] = rng_.range(7, 13);
        }
        gems_left_ = 0;
        new_gems(true);
    }

    void step(float dt, const Input &in) override
    {
        if (over_ || !(dt > 0)) {
            return;  // (a step of no time changes nothing)
        }
        dt = dt < MAX_DT ? dt : MAX_DT;
        time_ += dt;
        // the tilt: the player's, or the pilot's in the demo and for the bot
        float tx = in.x, ty = in.y;
        bool hop = in.action;
        if (demo_ || bot_) {
            pilot(&tx, &ty);
            hop = false;
        }
        hop_wait_ = hop_wait_ > dt ? hop_wait_ - dt : 0;
        // the marble: on the ground it rolls down slopes and the way it is tilted; in the air it falls
        const Ground g = land_.ground(pos_.x, pos_.z);
        const bool on_ground = pos_.y - BALL <= g.h + 0.05f;
        if (on_ground) {
            const V3 down = V3{0, -1, 0} + g.n * g.n.y;  // downhill along the ground (its length: the slope's sine)
            const V3 tilt = V3{1, 0, 0} * clampf(tx, -1, 1) + V3{0, 0, 1} * clampf(ty, -1, 1);  // (the camera looks +z)
            const V3 push = down * (GRAVITY * 5 / 7) + (tilt - g.n * dot(tilt, g.n)) * TILT;  // (5/7: a rolling ball)
            vel_ = vel_ + push * dt;
            vel_ = vel_ * clampf(1 - DRAG * dt, 0, 1);
            if (hop && hop_wait_ <= 0) {
                vel_ = vel_ + g.n * HOP;
                hop_wait_ = HOP_WAIT;
                events_ |= EV_POWER;
            }
        } else {
            vel_.y -= GRAVITY * dt;
        }
        pos_ = pos_ + vel_ * dt;
        const Ground under = land_.ground(pos_.x, pos_.z);
        if (pos_.y - BALL < under.h) {  // into the ground: back on it, moving along it (a hard landing thuds)
            const float into = dot(vel_, under.n);
            if (into < -4) {
                events_ |= EV_THUD;
            }
            pos_.y = under.h + BALL;
            vel_ = vel_ - under.n * (into < 0 ? into * 1.25f : 0);  // (a little bounce)
        }
        roll(dt);
        // the gems: gathered when near
        for (int i = 0; i < gems_; ++i) {
            const V3 d = gem_[i] - pos_;
            if (!taken_[i] && d.x * d.x + d.z * d.z < REACH * REACH && fabsf(d.y) < 1.6f) {
                gather(i);
            }
        }
        sparks_.step(dt, V3{0, -3, 0});
        // off the edge: the run is over (the demo starts again in the middle: a demo never ends)
        if (pos_.y < FALL) {
            if (demo_) {
                start();
            } else {
                over_ = true;
                events_ |= EV_OVER;
            }
        }
        // the camera: behind and above the marble, never following it far down
        const V3 want{pos_.x, (pos_.y > 0 ? pos_.y : 0) + 13, pos_.z - 11};
        eye_ = eye_ + (want - eye_) * clampf(dt * 4, 0, 1);
    }

    void render(uint16_t *fb) override
    {
        Camera cam;
        cam.focal = 170 * float(H) / 240;  // (a narrower view than the default: the marble larger, fewer cells)
        cam.look_at(eye_, V3{pos_.x, (pos_.y > -2 ? pos_.y : -2), pos_.z + 3});
        sky_.draw(fb, cam, light_, style_, time_);
        sea(fb, cam);
        // the island's cells, the cloud puffs, the gems and the marble, sorted far to near (the painter's algorithm)
        scene_.clear();
        const int r = int(RADIUS / CELL) + 3;
        for (int j = -r; j < r; ++j) {
            for (int i = -r; i < r; ++i) {
                float depth;
                const V3 mid = land_.vertex(i, j) + V3{CELL / 2, 0, CELL / 2};
                if (mid.y > CLOUDS && in_view(cam, mid, CELL, 120, &depth)) {
                    scene_.add(depth, K_CELL, i, j);
                }
            }
        }
        for (int k = 0; k < PUFFS; ++k) {
            const float d = cam.to_cam(puff_[k]).z;
            if (d > 1) {
                scene_.add(d, K_PUFF, k);
            }
        }
        for (int i = 0; i < gems_; ++i) {
            if (!taken_[i]) {
                scene_.add(cam.to_cam(gem_[i]).z - 0.5f, K_GEM, i);
            }
        }
        scene_.add(cam.to_cam(pos_).z - 1.2f, K_BALL, 0);  // (keyed nearer than its middle: after the cell it is on)
        scene_.sort();
        const P2 sun = light_screen(cam, light_.sun);
        for (int k = 0; k < scene_.size(); ++k) {
            const SceneItem &it = scene_[k];
            if (it.kind == K_CELL) {
                draw_land_cell(fb, cam, land_, it.a, it.b, [&](int i, int j, int, const V3 & n, const V3 & mid) {
                    return cell_colour(cam, i, j, n, mid);
                });
            } else if (it.kind == K_PUFF) {
                P2 at;
                float depth;
                if (cam.screen(puff_[it.a], &at, &depth)) {
                    const float px = puff_r_[it.a] * cam.focal / depth;
                    cloud_px(fb, at.x, at.y, px, c3(CLOUD), c3(CLOUD_SHADE), 1, sun, float(it.a), 0.5f, c3(CLOUD), 0,
                             0.5f);
                }
            } else if (it.kind == K_GEM) {
                draw_gem(fb, cam, it.a);
            } else {
                draw_marble(fb, cam);
            }
        }
        sparks_.draw(fb, cam);
    }

    void hud(Hud *out) const override
    {
        out->score = score_;
        out->stage = level_;  // ("Stage 2" at the top right)
        snprintf(out->line, sizeof out->line, "%d gem%s left \xC2\xB7 best %d", gems_left_, gems_left_ == 1 ? "" : "s",
                 best_);
        memcpy(out->toast, toast_, sizeof out->toast);
        out->toast_seq = toast_seq_;
        out->ambient_wind = 0.5f, out->ambient_birds = 0.2f;
        out->music = MUSIC_LAND;
    }

    const char *ending() const override
    {
        return over_ ? "Rolled off the edge" : "";
    }

    // A readout for you and the tools (key=value, numbers or words): lampwork run records it with each capture and
    // prints it under the contact sheet's pictures, and a scenario can test it: {"inspect": "speed", "op": ">", ...}.
    void inspect(char *out, int capacity) const override
    {
        const float speed = sqrtf(vel_.x * vel_.x + vel_.z * vel_.z);
        snprintf(out, size_t(capacity), "x=%.1f y=%.1f z=%.1f speed=%.1f level=%d gems_left=%d to_edge=%.1f",
                 double(pos_.x), double(pos_.y), double(pos_.z), double(speed), level_, gems_left_, double(to_edge()));
    }

    // The best score, kept between runs: a tag and a number.
    int save(uint8_t *out, int capacity) const override
    {
        if (capacity < 8) {
            return 0;
        }
        const int32_t best = best_;
        memcpy(out, "ROL1", 4);
        memcpy(out + 4, &best, 4);
        return 8;
    }
    bool load(const uint8_t *in, int size) override
    {
        int32_t best;
        if (size != 8 || memcmp(in, "ROL1", 4) != 0) {
            return false;
        }
        memcpy(&best, in + 4, 4);
        best_ = best > 0 ? best : 0;
        return true;
    }

    // Shortcuts for tests and tuning (lampwork run's "debug" input): 1 gathers every gem left (the next level), 2 sets
    // the score to arg.
    bool debug(int op, int arg) override
    {
        if (op == 1) {
            for (int i = 0; i < gems_; ++i) {
                if (!taken_[i]) {
                    gather(i);
                }
            }
            return true;
        }
        if (op == 2) {
            score_ = arg;
            return true;
        }
        return false;
    }

private:
    Rng rng_;
    mutable Heightfield land_;  // (its cache fills as it is asked, from const functions too)
    LandColours colours_;
    Light light_;
    SkyStyle style_;
    Sky sky_;
    Scene scene_;
    Particles sparks_;
    uint32_t seed_ = 1;
    V3 pos_{0, 0, 0}, vel_{0, 0, 0}, eye_{0, 0, 0}, band_{1, 0, 0};
    V3 gem_[MAX_GEMS] = {}, puff_[PUFFS] = {};
    bool taken_[MAX_GEMS] = {};
    float puff_r_[PUFFS] = {};
    float time_ = 0, hop_wait_ = 0;
    int gems_ = 0, gems_left_ = 0, level_ = 1;
    int best_ = 0;  // (kept between runs: not reset by reset())
    char toast_[96] = "";
    uint32_t toast_seq_ = 0;

    void say(const char *words)
    {
        snprintf(toast_, sizeof toast_, "%s", words);
        ++toast_seq_;
    }

    // The marble at rest in the middle, the camera behind it.
    void start()
    {
        pos_ = V3{0, land_.ground(0, 0).h + BALL, 0}, vel_ = V3{0, 0, 0};
        eye_ = V3{pos_.x, pos_.y + 13, pos_.z - 11};
    }

    // The island's rim, its distance from the middle, at an angle round it: it wanders in and out.
    float rim(float x, float z) const
    {
        const float a = (atan2f(z, x) + PI) / TAU;
        return RADIUS * (0.82f + 0.18f * value_noise(a * 7, 0, 7, seed_ + 3));
    }
    float to_edge() const
    {
        return rim(pos_.x, pos_.z) - sqrtf(pos_.x * pos_.x + pos_.z * pos_.z);
    }

    // The island: flat in the middle, low hills and hollows round it inside its rim, then a cliff, straight down
    // through the clouds.
    static float height(void *ctx, float x, float z)
    {
        const TemplateGame &g = *static_cast<const TemplateGame *>(ctx);
        const float r = sqrtf(x * x + z * z), past = r - g.rim(x, z);
        const float hills = 2.6f * value_noise(x / 10, z / 10, 4096, g.seed_) +
                            0.9f * value_noise(x / 4, z / 4, 4096, g.seed_ + 1);
        const float top = (hills - 1.2f) * smoothstep(4, 10, r);
        return past < 0 ? top : top - 1 - past * 14;
    }

    // A new set of gems, one more each level, on the island away from its rim; the first of a run straight ahead.
    void new_gems(bool first)
    {
        gems_ = 4 + level_ < MAX_GEMS ? 4 + level_ : MAX_GEMS;
        for (int i = 0; i < gems_; ++i) {
            float x = 0, z = 8;
            for (int tries = 0; tries < 20 && !(first && i == 0); ++tries) {  // (somewhere well inside the rim)
                const float a = rng_.range(0, TAU), d = rng_.range(4, RADIUS * 0.75f);
                x = sinf(a) * d, z = cosf(a) * d;
                if (rim(x, z) - sqrtf(x * x + z * z) > 4) {
                    break;
                }
            }
            gem_[i] = V3{x, land_.ground(x, z).h + 1.1f, z};
            taken_[i] = false;
        }
        gems_left_ = gems_;
    }

    void gather(int i)
    {
        taken_[i] = true;
        --gems_left_;
        ++score_;
        events_ |= EV_PICKUP;
        sparks_.burst(gem_[i], 16, 3, hex(0xFF9AD0), 0.6f, 0.12f, rng_, V3{0, 1.5f, 0});
        if (!demo_ && score_ > best_) {
            best_ = score_;
            events_ |= EV_SAVE;  // (the host saves the game's blob)
        }
        if (gems_left_ == 0) {
            ++level_;
            events_ |= EV_LEVEL;
            char words[40];
            snprintf(words, sizeof words, "Level %d!", level_);
            say(words);
            new_gems(false);
        }
    }

    // The band round the marble turns as it rolls: about the axis across its way, by the distance over its radius.
    void roll(float dt)
    {
        const V3 axis = cross(V3{0, 1, 0}, vel_);
        const float l = length(axis);
        if (l < 1e-3f) {
            return;
        }
        const V3 k = axis * (1 / l);
        const float a = l * dt / BALL, c = cosf(a), s = sinf(a);
        band_ = norm(band_ * c + cross(k, band_) * s + k * (dot(k, band_) * (1 - c)));  // (Rodrigues' rotation)
    }

    // The demo's and the bot's tilt: towards the nearest gem, easing off as it gets there, and in from the rim.
    void pilot(float *tx, float *ty) const
    {
        int best = -1;
        float best_d2 = 1e9f;
        for (int i = 0; i < gems_; ++i) {
            const float dx = gem_[i].x - pos_.x, dz = gem_[i].z - pos_.z;
            if (!taken_[i] && dx * dx + dz * dz < best_d2) {
                best = i, best_d2 = dx * dx + dz * dz;
            }
        }
        V3 want{-pos_.x, 0, -pos_.z};  // (no gem: the middle)
        if (best >= 0) {
            want = V3{gem_[best].x - pos_.x, 0, gem_[best].z - pos_.z};
        }
        const float d = length(want);
        want = want * (d > 0.01f ? clampf(d * 0.6f, 0, 5) / d : 0);  // the speed it wants: slower when near
        if (to_edge() < 5) {  // too near the rim: in towards the middle
            want = want + norm(V3{-pos_.x, 0, -pos_.z}) * 4;
        }
        *tx = clampf((want.x - vel_.x) * 0.5f, -1, 1);
        *ty = clampf((want.z - vel_.z) * 0.5f, -1, 1);
    }

    // A cell's colour: grass by height, mown in a chequer (it shows the marble's speed), sand round the rim, rock on
    // the cliff fading into the haze as it goes down.
    uint16_t cell_colour(const Camera &cam, int i, int j, V3 n, V3 mid) const
    {
        uint32_t base = colours_.at(i, j, n, mid);
        if (n.y >= colours_.steep) {
            const bool shore = rim(mid.x, mid.z) - sqrtf(mid.x * mid.x + mid.z * mid.z) < 2.5f;
            base = shore ? SAND : mixhex(base, 0xFFFFFF, (i + j) & 1 ? 0.1f : 0);
        }
        const C3 lit = light_.lit(base, n, mid, cam.pos);
        return to565(mixc(lit, c3(light_.haze), smoothstep(-2, CLOUDS, mid.y)));
    }

    // The sea: a flat disc far wider than the view, in two rings (the far one hazier).
    void sea(uint16_t *fb, const Camera &cam) const
    {
        for (int ring = 0; ring < 2; ++ring) {
            const float r = ring ? 260 : 4000;
            V3 disc[12];
            for (int k = 0; k < 12; ++k) {
                const float a = float(k) * TAU / 12;
                disc[k] = V3{cam.pos.x + r * cosf(a), SEA, cam.pos.z + r * sinf(a)};
            }
            cam.poly_world(fb, disc, 12, hex(ring ? SEA_NEAR : SEA_FAR));
        }
    }

    void draw_gem(uint16_t *fb, const Camera &cam, int i) const
    {
        Pose pose;
        pose.pos = gem_[i] + V3{0, 0.12f * sinf(time_ * 3 + float(i)), 0};
        pose.yaw = time_ * 1.8f + float(i), pose.scale = 1.5f;
        MeshStyle style;
        style.light = cam.to_cam(cam.pos + light_.sun);  // (the sun's way, in camera space)
        style.ambient = 0.55f;
        cam.glow_at(fb, pose.pos, 1.3f, hex(0x70284A), 0.2f, 30);
        draw_mesh(fb, cam, GEM, pose, style);
    }

    // The marble: its shadow on the ground under it, the ball, and a white band round it that turns as it rolls.
    void draw_marble(uint16_t *fb, const Camera &cam) const
    {
        const Ground g = land_.ground(pos_.x, pos_.z);
        if (pos_.y - g.h < 6) {
            V3 blot[10];
            const float s = BALL * (1 - (pos_.y - BALL - g.h) * 0.1f);
            for (int k = 0; k < 10; ++k) {
                const float a = float(k) * TAU / 10;
                blot[k] = V3{pos_.x + s * cosf(a), g.h + 0.06f, pos_.z + s * sinf(a)};
            }
            cam.tint_world(fb, blot, 10, 0, 14);
        }
        draw_ball(fb, cam, light_, pos_, BALL, MARBLE, 0.7f, 14);  // (all 80 faces from 14 pixels: it's the star)
        const V3 b = norm(cross(band_, fabsf(band_.y) < 0.9f ? V3{0, 1, 0} : V3{1, 0, 0})), c = cross(band_, b);
        for (int k = 0; k < 10; ++k) {  // the band: its quads turned to the camera
            const float a0 = float(k) * TAU / 10, a1 = float(k + 1) * TAU / 10;
            const V3 r0 = b * cosf(a0) + c * sinf(a0), r1 = b * cosf(a1) + c * sinf(a1);
            if (dot(r0 + r1, cam.pos - pos_) <= 0) {
                continue;
            }
            const float w = 0.2f, out = BALL * 1.02f;
            const V3 q[4] = {pos_ + (r0 - band_ * w) * out, pos_ + (r1 - band_ * w) * out,
                             pos_ + (r1 + band_ * w) * out, pos_ + (r0 + band_ * w) * out
                            };
            cam.poly_world(fb, q, 4, light_.px(BAND, norm(r0 + r1), pos_ + (r0 + r1) * (BALL / 2), cam.pos, 0.4f));
        }
    }

    // No hills round the horizon: the sky's ridges kept below it, under the clouds.
    static float no_hills(void *, float, int)
    {
        return -0.2f;
    }
};

}  // namespace

LAMPWORK_GAME(TemplateGame, "template_id", "Template Title");
