// SPDX-License-Identifier: Apache-2.0
// Template Title: started from Lampwork's minimal template (a small boat on a lake at dusk, gathering floating lanterns
// before night falls): change this to say what your game is.
//
// The template's controls: x steers, y is the throttle (back to reverse), the action is a burst of speed. Each lantern scores and
// gives back a little daylight; when the daylight runs out, the run is over. The title demo (reset(seed, true)) and
// the bot steer themselves to the nearest lantern.
//
// What a Lampwork game does, all in this file:
//   reset()        sets every member from the seed: the same seed and input give the same frames;
//   step()         moves the world on by dt seconds from the input and raises EV_* events (sounds, saves);
//   render()       draws every pixel of the W x H RGB565 frame (nothing clears it for you);
//   hud()          says what the HUD shows: the score, a meter, a status line, a message;
//   inspect()      says what the HUD doesn't, for you and the tools (each capture's, under it on the contact sheet);
//   save(), load() keep the best score between runs.
// Nothing is allocated once it runs: everything lives in fixed members of the class.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "lampwork_3d.h"
#include "lampwork_game.h"
#include "lampwork_light.h"
#include "lampwork_sky.h"

namespace {

using namespace lampwork;

constexpr int LANTERNS = 6;
constexpr float SPEED = 6;           // m/s at full throttle
constexpr float BURST = 1.8f;        // the action: speed times this, for BURST_TIME
constexpr float BURST_TIME = 1, BURST_WAIT = 3;
constexpr float TURN = 1.7f;         // rad/s at full steer, at speed
constexpr float REACH = 1.4f;        // m: a lantern this near is gathered
constexpr float DAYLIGHT = 40;       // s of light at the start, and the most there is
constexpr float LANTERN_LIGHT = 4;   // s each lantern gives back
constexpr float LOW_LIGHT = 8;       // s left: the warning
constexpr float NEAR = 14, FAR = 40; // m: where new lanterns float, ahead of the boat
constexpr float MAX_DT = 0.1f;       // longer steps are cut to this (a board can stall)

const uint32_t WATER_NEAR = 0x1E4A62, WATER_FAR = 0xC98B78, LANTERN = 0xF2A94A, GLINT = 0x6A4A2A;

// Low hills round the lake: the sky's far (layer 0) and near (1) ridge lines, by azimuth.
float hills(void *, float az, int layer)
{
    if (layer == 0) {
        return 0.05f + 0.025f * sinf(az * 3 + 1) + 0.012f * sinf(az * 7);
    }
    if (layer == 1) {
        return 0.024f + 0.018f * sinf(az * 5 + 2) + 0.01f * sinf(az * 11 + 0.5f);
    }
    return -1;
}

// The boat, in its own space (x right, y up, z ahead): a hull with a pointed bow, and a sail.
const V3 HULL_V[] = {
    {0, 0.35f, 0.95f}, {-0.38f, 0.32f, 0.1f}, {-0.3f, 0.3f, -0.7f}, {0.38f, 0.32f, 0.1f},
    {0.3f, 0.3f, -0.7f}, {0, -0.05f, 0.6f}, {0, -0.05f, -0.6f},
};
const uint8_t HULL_T[][3] = {
    {0, 1, 3}, {1, 2, 4}, {1, 4, 3},  // the deck
    {0, 5, 1}, {1, 5, 6}, {1, 6, 2},  // the left side
    {0, 3, 5}, {3, 6, 5}, {3, 4, 6},  // the right side
    {2, 6, 4},                        // the stern
};
const uint32_t HULL_C[] = {
    0xB98552, 0xB98552, 0xB98552, 0x9E3B2C, 0x9E3B2C, 0x8A3226, 0x9E3B2C, 0x9E3B2C, 0x8A3226, 0x6E2A20,
};
// (the sail bellies out to one side, so it shows from behind)
const V3 SAIL_V[] = {{0, 1.6f, 0.12f}, {0, 0.42f, 0.55f}, {0, 0.45f, -0.55f}, {0.22f, 0.85f, 0.02f}};
const uint8_t SAIL_T[][3] = {{0, 1, 3}, {0, 3, 2}, {3, 1, 2}};
const uint32_t SAIL_C[] = {0xF2E8D2, 0xE2D6BC, 0xD8CBB0};
const Mesh HULL = {HULL_V, 7, HULL_T, HULL_C, 10};
const Mesh SAIL = {SAIL_V, 4, SAIL_T, SAIL_C, 3};

class TemplateGame : public Game {
public:
    void reset(uint32_t seed, bool demo) override
    {
        rng_ = Rng(seed);
        demo_ = demo, over_ = false, score_ = 0, events_ = 0;
        x_ = 0, z_ = 0, heading_ = 0, speed_ = 0, lean_ = 0, cam_yaw_ = 0;
        burst_ = 0, burst_wait_ = 0, daylight_ = DAYLIGHT, time_ = 0;
        warned_ = false, toast_[0] = 0, toast_seq_ = 0;
        particles_.clear();
        // dusk: a low warm sun ahead and to the left, peach haze, the first stars
        light_ = Light();
        light_.sun = norm(V3{-0.45f, 0.16f, 0.88f});
        light_.sun_col = C3{255, 188, 128}, light_.amb_col = C3{118, 128, 170};
        light_.haze = 0xE0A07E, light_.fog0 = 18, light_.fog1 = 75;
        style_ = SkyStyle();
        style_.zenith = C3{38, 58, 108}, style_.haze = C3{228, 162, 124};
        style_.far_hills = C3{96, 88, 116}, style_.near_hills = C3{56, 56, 82};
        style_.cloud = C3{248, 196, 168}, style_.dusk_k = 0.85f, style_.stars = 0.25f;
        sky_.set_profile(hills, nullptr);
        sky_.make_clouds(seed, 5);
        for (int i = 0; i < LANTERNS; ++i) {
            place(i, i == 0);
        }
    }

    void step(float dt, const Input &in) override
    {
        if (over_ || dt <= 0) {
            return;  // (a step of no time changes nothing)
        }
        dt = dt < MAX_DT ? dt : MAX_DT;
        time_ += dt;
        // the controls: the player's, or the pilot's in the demo and for the bot
        float steer = in.x, throttle = in.y;
        if (demo_ || bot_) {
            pilot(&steer, &throttle);
        }
        if (in.action && burst_wait_ <= 0) {
            burst_ = BURST_TIME, burst_wait_ = BURST_WAIT;
            events_ |= EV_POWER;
            const V3 stern{x_ - sinf(heading_) * 0.7f, 0.2f, z_ - cosf(heading_) * 0.7f};
            particles_.burst(stern, 14, 2.2f, hex(0xF4F1EA), 0.7f, 0.14f, rng_, V3{0, 1.6f, 0});
        }
        burst_ = burst_ > dt ? burst_ - dt : 0;
        burst_wait_ = burst_wait_ > dt ? burst_wait_ - dt : 0;
        // the boat: speed eases towards the throttle's; it turns better the faster it goes
        const float want = clampf(throttle, -0.4f, 1) * SPEED * (burst_ > 0 ? BURST : 1);
        speed_ += (want - speed_) * clampf(dt * 1.5f, 0, 1);
        const float grip = 0.35f + 0.65f * clampf(fabsf(speed_) / SPEED, 0, 1);
        const float turn = clampf(steer, -1, 1) * TURN * grip;
        heading_ += turn * dt + in.turn;
        lean_ += (-turn * 0.12f - lean_) * clampf(dt * 4, 0, 1);
        x_ += sinf(heading_) * speed_ * dt;
        z_ += cosf(heading_) * speed_ * dt;
        cam_yaw_ += angle_diff(cam_yaw_, heading_) * clampf(dt * 2.5f, 0, 1);
        particles_.step(dt, V3{0, -6, 0});
        // the lanterns: gathered when near, moved ahead again when left far behind
        for (int i = 0; i < LANTERNS; ++i) {
            const float dx = lx_[i] - x_, dz = lz_[i] - z_, d2 = dx * dx + dz * dz;
            if (d2 < REACH * REACH) {
                gather();
                place(i, false);
            } else if (d2 > (FAR + 30) * (FAR + 30)) {
                place(i, false);
            }
        }
        // the daylight (the demo keeps it: a demo never ends)
        if (!demo_) {
            daylight_ -= dt;
            if (daylight_ < LOW_LIGHT && !warned_) {
                warned_ = true;
                events_ |= EV_WARN;
                say("Night is falling");
            }
            if (daylight_ <= 0) {
                daylight_ = 0, over_ = true;
                events_ |= EV_OVER;
            }
        }
    }

    void render(uint16_t *fb) override
    {
        Camera cam;
        const float s = sinf(cam_yaw_), c = cosf(cam_yaw_);
        cam.look_at(V3{x_ - s * 5, 2.2f, z_ - c * 5}, V3{x_ + s * 6, 0.5f, z_ + c * 6});
        sky_.draw(fb, cam, light_, style_, time_);
        water(fb, cam);
        wake(fb, cam);
        // far to near: the lanterns beyond the boat, the boat, the lanterns nearer than it
        const float boat_depth = cam.to_cam(V3{x_, 0, z_}).z;
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < LANTERNS; ++i) {
                if ((cam.to_cam(V3{lx_[i], 0, lz_[i]}).z > boat_depth) == (pass == 0)) {
                    lantern(fb, cam, i);
                }
            }
            if (pass == 0) {
                boat(fb, cam);
            }
        }
        particles_.draw(fb, cam);
    }

    void hud(Hud *out) const override
    {
        out->score = score_;
        out->meter = clampf(daylight_ / DAYLIGHT, 0, 1);
        out->meter_name = "Daylight";  // (static text: the host keeps the pointer)
        out->meter_color = daylight_ < LOW_LIGHT ? 0xE5533D : 0xF4B740;
        snprintf(out->line, sizeof out->line, "Lanterns %d \xC2\xB7 best %d", score_, best_);
        memcpy(out->toast, toast_, sizeof out->toast);
        out->toast_seq = toast_seq_;
        out->night = 0.25f;
        out->speed = fabsf(speed_);
        out->ambient_wind = 0.2f;
    }

    const char *ending() const override
    {
        return over_ ? "Night fell on the lake" : "";
    }

    // A readout for you and the tools (key=value, numbers or words): lampwork run records it with each capture and
    // prints it under the contact sheet's pictures, and a scenario can test it: {"inspect": "speed", "op": ">", ...}.
    void inspect(char *out, int capacity) const override
    {
        snprintf(out, size_t(capacity), "x=%.1f z=%.1f speed=%.1f daylight=%.1f burst=%s", double(x_), double(z_), double(speed_),
                 double(daylight_), burst_ > 0 ? "on" : "off");
    }

    // The best score, kept between runs: a tag and a number.
    int save(uint8_t *out, int capacity) const override
    {
        if (capacity < 8) {
            return 0;
        }
        const int32_t best = best_;
        memcpy(out, "BST1", 4);
        memcpy(out + 4, &best, 4);
        return 8;
    }
    bool load(const uint8_t *in, int size) override
    {
        int32_t best;
        if (size != 8 || memcmp(in, "BST1", 4) != 0) {
            return false;
        }
        memcpy(&best, in + 4, 4);
        best_ = best > 0 ? best : 0;
        return true;
    }

    // Shortcuts for tests and tuning (lampwork run's "debug" input): 1 sets the daylight left to arg seconds, 2 the
    // score to arg.
    bool debug(int op, int arg) override
    {
        if (op == 1) {
            daylight_ = clampf(float(arg), 0, DAYLIGHT);
            return true;
        }
        if (op == 2) {
            score_ = arg;
            return true;
        }
        return false;
    }

private:
    void say(const char *words)
    {
        snprintf(toast_, sizeof toast_, "%s", words);
        ++toast_seq_;
    }

    void gather()
    {
        ++score_;
        events_ |= EV_PICKUP;
        daylight_ = daylight_ + LANTERN_LIGHT < DAYLIGHT ? daylight_ + LANTERN_LIGHT : DAYLIGHT;
        if (daylight_ >= LOW_LIGHT) {
            warned_ = false;
        }
        if (score_ % 5 == 0) {
            events_ |= EV_LEVEL;
            char words[40];
            snprintf(words, sizeof words, "%d lanterns!", score_);
            say(words);
        }
        if (!demo_ && score_ > best_) {
            best_ = score_;
            events_ |= EV_SAVE;  // (the host saves the game's blob)
        }
    }

    // A lantern somewhere ahead of the boat; the first of a run straight ahead, so a push forward finds it.
    void place(int i, bool first)
    {
        const float a = first ? 0 : heading_ + rng_.range(-1.1f, 1.1f);
        const float d = first ? NEAR : rng_.range(NEAR, FAR);
        lx_[i] = x_ + sinf(a) * d;
        lz_[i] = z_ + cosf(a) * d;
        phase_[i] = rng_.range(0, TAU);
    }

    // The demo's and the bot's helmsman: full ahead, towards the nearest lantern.
    void pilot(float *steer, float *throttle) const
    {
        int best = 0;
        float best_d2 = 1e9f;
        for (int i = 0; i < LANTERNS; ++i) {
            const float dx = lx_[i] - x_, dz = lz_[i] - z_;
            if (dx * dx + dz * dz < best_d2) {
                best = i, best_d2 = dx * dx + dz * dz;
            }
        }
        const float want = atan2f(lx_[best] - x_, lz_[best] - z_);
        *steer = clampf(angle_diff(heading_, want) * 2, -1, 1);
        *throttle = 0.85f;
    }

    // The lake: each row below the horizon is one depth on the water, so its colour (towards the haze far off) is
    // worked out once a row; ripples are bands in world space, and the low sun glints in a column under it.
    void water(uint16_t *fb, const Camera &cam) const
    {
        P2 sun;
        const bool sun_seen = cam.screen(cam.pos + light_.sun * 1000, &sun);
        const uint32_t tick = uint32_t(time_ * 8);
        for (int y = 0; y < H; ++y) {
            const float k = (float(y) + 0.5f - cam.cy) / cam.focal;
            const V3 dir = cam.fwd - cam.up * k;  // (the row's ray through the frame's middle column)
            if (dir.y > -0.004f) {
                continue;  // the sky's
            }
            const float t = cam.pos.y / -dir.y;  // its depth on the water
            const float f = light_.fog(t * 1.5f);
            const uint32_t base = mixhex(WATER_NEAR, WATER_FAR, f);
            const uint16_t c0 = shade(base, 1), c1 = shade(base, 0.93f);
            // world x and z along the row, a step a pixel
            const V3 left = cam.pos + (dir - cam.right * (cam.cx / cam.focal)) * t;
            const V3 step = cam.right * (t / cam.focal);
            const float wave = time_ * 0.9f;
            const int glint_w = sun_seen ? int(2 + float(y - int(sun.y)) * 0.16f) : -1;
            uint16_t *row = fb + y * W;
            for (int x = 0; x < W; ++x) {
                const float wx = left.x + step.x * float(x), wz = left.z + step.z * float(x);
                float u = wx * 0.21f + 4096.f;  // (a triangle wave across: the crests wander)
                u = fabsf(2 * (u - float(int(u))) - 1);
                const int band = int(wz * 1.4f + u * 0.8f + wave + 4096.f);
                uint16_t px = t < 34 && (band & 1) ? c1 : c0;
                if (glint_w > 0 && abs(x - int(sun.x)) < glint_w && hash2(x, y, tick) < 0.07f) {
                    px = add565(px, hex(GLINT));
                }
                row[x] = px;
            }
        }
    }

    // A pale V spreading behind the boat as it goes.
    void wake(uint16_t *fb, const Camera &cam) const
    {
        const float len = clampf(fabsf(speed_) * 0.7f, 0, 5);
        if (len < 0.3f) {
            return;
        }
        const float s = sinf(heading_), c = cosf(heading_);
        const V3 back{-s, 0, -c}, side{c, 0, -s};
        const V3 stern{x_ - s * 0.6f, 0.01f, z_ - c * 0.6f};
        for (int sgn = -1; sgn <= 1; sgn += 2) {
            const float k = float(sgn);
            const V3 v[3] = {stern + side * (0.25f * k), stern + back * len + side * (len * 0.44f * k),
                             stern + back * len + side * (len * 0.36f * k)
                            };
            cam.tint_world(fb, v, 3, hex(0xF0EEE8), 7);
        }
    }

    void lantern(uint16_t *fb, const Camera &cam, int i) const
    {
        const float bob = 0.07f * sinf(time_ * 2.1f + phase_[i]);
        const V3 at{lx_[i], 0.28f + bob, lz_[i]};
        const float f = light_.fog(length(at - cam.pos));
        cam.glow_at(fb, V3{at.x, -0.35f, at.z}, 0.6f, hex(0x4A2A12), 0.15f, 18);  // (its light on the water)
        draw_box(fb, cam, at - V3{0.18f, 0.22f, 0.18f}, at + V3{0.18f, 0.22f, 0.18f}, LANTERN, 0.9f, light_.haze, f);
        cam.glow_at(fb, at + V3{0, 0.05f, 0}, 0.9f, hex(0x8A5020), 0.3f, 26);
    }

    void boat(uint16_t *fb, const Camera &cam) const
    {
        Pose pose;
        pose.pos = V3{x_, 0.02f * sinf(time_ * 1.7f), z_};
        pose.yaw = heading_, pose.roll = lean_, pose.pitch = clampf(speed_ * 0.012f, -0.05f, 0.08f);
        pose.scale = 1.4f;
        MeshStyle style;
        style.light = cam.to_cam(cam.pos + light_.sun);  // (the sun's way, in camera space)
        style.ambient = 0.45f;
        draw_mesh(fb, cam, HULL, pose, style);
        style.two_sided = true;
        draw_mesh(fb, cam, SAIL, pose, style);
    }

    Rng rng_;
    Sky sky_;
    SkyStyle style_;
    Light light_;
    Particles particles_;
    float x_ = 0, z_ = 0, heading_ = 0, speed_ = 0, lean_ = 0, cam_yaw_ = 0;
    float burst_ = 0, burst_wait_ = 0, daylight_ = DAYLIGHT, time_ = 0;
    float lx_[LANTERNS] = {}, lz_[LANTERNS] = {}, phase_[LANTERNS] = {};
    int best_ = 0;  // (kept between runs: not reset by reset())
    bool warned_ = false;
    char toast_[96] = "";
    uint32_t toast_seq_ = 0;
};

}  // namespace

LAMPWORK_GAME(TemplateGame, "template_id", "Template Title");
