// SPDX-License-Identifier: Apache-2.0
// The runner's test game, small but real: a red box driven over rolling grass under the engine's sky, past a blue ball
// (lampwork_ball.h), picking up gems.
// It uses every part of the HUD the runner reports: a score that rises with each gem (EV_PICKUP), a fuel meter, a
// status line, a message per gem, a Menu button whose card has two rows (Resume, Reset score), and a save of the
// score; and inspect() says where the box is, how fast it goes and whether it is in the air. The title demo and the
// bot drive themselves to the gems; a played run ends when the fuel runs out.
//
// Controls: x steers, y drives forward and back, the action hops. Debug ops: 1 sets the score to arg, 2 the fuel to
// arg percent, 3 turns on faults (arg, FAULT_* bits) for the runner's warnings to catch, 4 draws the ground arg times
// more each frame (too much for a board, for the runner's board estimate to catch).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <limits>
#include <vector>

#include "lampwork_3d.h"
#include "lampwork_ball.h"
#include "lampwork_game.h"
#include "lampwork_light.h"
#include "lampwork_sky.h"
#include "lampwork_terrain.h"

namespace {

using namespace lampwork;

constexpr float CELL = 2;           // the ground's grid, m
constexpr int GEMS = 4;
constexpr float SPEED = 6;          // m/s at full steer
constexpr float REACH = 1.4f;       // a gem is picked up within this, m
constexpr float FUEL_USE = 0.04f;   // a second: 25 s from full
constexpr float GEM_FUEL = 0.35f;
constexpr float GEM_GAP = 7;        // m between gems along the way
constexpr float HOP = 5, GRAVITY = 15;
constexpr float BALL_X = 2.6f, BALL_Z = 9, BALL_R = 0.7f;  // the ball, resting on the ground

// Faults a test turns on (debug op 3), each a mistake the runner reports.
enum : uint32_t {
    FAULT_METER_RANGE = 1,  // Hud::meter past 1
    FAULT_NAN = 2,          // Hud::night not a number
    FAULT_NAME = 4,         // Hud::meter_name in a buffer that moves
    FAULT_ALLOC = 8,        // step() allocates
    FAULT_STILL = 16,       // still() says so while the frame moves
    FAULT_CRASH = 32,       // step() writes through a bad pointer
    FAULT_LOCAL_NAME = 64,  // Hud::meter_name in a buffer local to hud(), gone when it returns
    FAULT_LONG_INSPECT = 128,  // inspect() writes more than it has room for
};

float height(void *, float x, float z)
{
    return 0.9f * sinf(x * 0.15f) * cosf(z * 0.11f) + 0.35f * sinf(x * 0.37f + z * 0.23f);
}

class Fixture : public Game {
public:
    void reset(uint32_t seed, bool demo) override
    {
        rng_ = Rng(seed);
        demo_ = demo, over_ = false, score_ = 0, events_ = 0;
        ground_.init(CELL, height, nullptr);
        sky_.make_clouds(seed, 6);
        x_ = 0, z_ = 0, hop_ = 0, vy_ = 0, fuel_ = 1, time_ = 0, speed_ = 0;
        picked_ = 0, low_said_ = false, faults_ = 0, steps_ = 0, heavy_ = 0;
        toast_[0] = 0, toast_seq_ = 0;
        menu_ = Menu();
        menu_.rows = 2;
        snprintf(menu_.title, sizeof menu_.title, "Paused");
        snprintf(menu_.body, sizeof menu_.body, "The box waits while this card is up.");
        snprintf(menu_.row[0], sizeof menu_.row[0], "Resume");
        snprintf(menu_.row[1], sizeof menu_.row[1], "Reset score");
        menu_.enabled[0] = menu_.enabled[1] = true;
        for (int i = 0; i < GEMS; ++i) {
            gem_x_[i] = i == 0 ? 0 : rng_.range(-5, 5);  // (the first straight ahead: a push forward reaches it)
            gem_z_[i] = 8 + GEM_GAP * float(i);
        }
    }

    void step(float dt, const Input &in) override
    {
        if (over_ || dt <= 0) {
            return;
        }
        // the card: its rows, or closed; nothing else moves while it is up
        if (menu_.open) {
            if (in.choice == 1) {
                score_ = 0;
                say("Score reset");
            }
            if (in.choice == 0 || in.choice == 1 || in.choice == -2) {
                menu_.open = false;
                ++menu_.seq;
            }
            return;
        }
        if (in.button == 0) {
            menu_.open = true;
            ++menu_.seq;
            return;
        }
        time_ += dt;
        ++steps_;
        if (faults_ & FAULT_ALLOC) {
            junk_.assign(32, int(steps_));
            junk_.clear();
            junk_.shrink_to_fit();
        }
        if (faults_ & FAULT_CRASH) {
            volatile uintptr_t bad = 16;  // (volatile: a real store, not one the compiler turns into a trap)
            *reinterpret_cast<volatile int *>(bad) = 1;
        }
        float sx = in.x, sz = in.y;
        if (demo_ || bot_) {
            pilot(&sx, &sz);
        }
        x_ += sx * SPEED * dt;
        z_ += sz * SPEED * dt;
        speed_ = sqrtf(sx * sx + sz * sz) * SPEED;
        // a hop on the action
        if (in.action && hop_ <= 0) {
            vy_ = HOP;
            events_ |= EV_POWER;
        }
        if (hop_ > 0 || vy_ > 0) {
            hop_ += vy_ * dt;
            vy_ -= GRAVITY * dt;
            if (hop_ <= 0) {
                hop_ = 0, vy_ = 0;
                events_ |= EV_THUD;
            }
        }
        if (!demo_) {
            fuel_ -= FUEL_USE * dt;
            if (fuel_ < 0.2f && !low_said_) {
                low_said_ = true;
                events_ |= EV_WARN;
                say("Fuel low: find a gem");
            }
            if (fuel_ <= 0) {
                fuel_ = 0, over_ = true;
                events_ |= EV_OVER;
                return;
            }
        }
        for (int i = 0; i < GEMS; ++i) {
            const float dx = gem_x_[i] - x_, dz = gem_z_[i] - z_;
            if (dx * dx + dz * dz < REACH * REACH && hop_ < 1) {
                score_ += 10, ++picked_;
                fuel_ = fuel_ + GEM_FUEL < 1 ? fuel_ + GEM_FUEL : 1;
                events_ |= EV_PICKUP | EV_SAVE;
                char words[40];
                snprintf(words, sizeof words, "Gem %d picked up", picked_);
                say(words);
                move_ahead(i);
            } else if (dz < -6) {
                move_ahead(i);  // (passed by: it comes round again further on)
            }
        }
    }

    void render(uint16_t *fb) override
    {
        Camera cam;
        const float gy = ground_.ground(x_, z_).h;
        cam.look_at(V3{x_, gy + 3.4f, z_ - 7}, V3{x_, gy + 0.6f, z_ + 5});
        sky_.draw(fb, cam, light_, style_, time_);
        // the ground, far rows first (the camera looks along +z)
        const int ci = int(floorf(x_ / CELL)), cj = int(floorf(z_ / CELL));
        for (int k = 0; k <= heavy_; ++k) {
            for (int j = cj + 26; j >= cj - 4; --j) {
                for (int i = ci - 14; i <= ci + 14; ++i) {
                    cell(fb, cam, i, j);
                }
            }
        }
        // the ball and the gems beyond the box, the box and its shadow, the ball and the gems nearer than it
        for (int pass = 0; pass < 2; ++pass) {
            if ((BALL_Z > z_) == (pass == 0)) {
                draw_ball(fb, cam, light_, V3{BALL_X, ground_.ground(BALL_X, BALL_Z).h + BALL_R, BALL_Z}, BALL_R, 0x3A7BD5, 0.5f);
            }
            for (int i = 0; i < GEMS; ++i) {
                if ((gem_z_[i] > z_) == (pass == 0)) {
                    gem(fb, cam, i);
                }
            }
            if (pass == 0) {
                box(fb, cam, gy);
            }
        }
    }

    void hud(Hud *out) const override
    {
        out->score = score_;
        out->meter = fuel_;
        out->meter_name = "Fuel";
        out->meter_color = fuel_ < 0.2f ? 0xE5533D : 0xF4B740;
        snprintf(out->line, sizeof out->line, "%d gem%s \xC2\xB7 %d m", picked_, picked_ == 1 ? "" : "s", int(z_));
        memcpy(out->toast, toast_, sizeof out->toast);
        out->toast_seq = toast_seq_;
        snprintf(out->button[0].label, sizeof out->button[0].label, "Menu");
        out->button[0].on = menu_.open;
        if (faults_ & FAULT_METER_RANGE) {
            out->meter = 1.5f;
        }
        if (faults_ & FAULT_NAN) {
            out->night = std::numeric_limits<float>::quiet_NaN();
        }
        if (faults_ & FAULT_NAME) {
            out->meter_name = names_[steps_ & 1];
        }
        if (faults_ & FAULT_LOCAL_NAME) {
            char name[8];
            snprintf(name, sizeof name, "Fuel %d", int(fuel_ * 9));
            char *volatile at = name;  // (through a volatile, so that no compiler warns of the mistake made on purpose)
            out->meter_name = at;
        }
    }

    const char *ending() const override
    {
        return over_ ? "The tank ran dry" : "";
    }
    const Menu *menu() const override
    {
        return &menu_;
    }
    bool still() const override
    {
        return menu_.open || (faults_ & FAULT_STILL);  // (the card is up: nothing moves)
    }
    int save(uint8_t *out, int capacity) const override
    {
        if (capacity < 8) {
            return 0;
        }
        const int32_t score = score_;
        memcpy(out, "FXS1", 4);
        memcpy(out + 4, &score, 4);
        return 8;
    }
    bool load(const uint8_t *in, int size) override
    {
        if (size != 8 || memcmp(in, "FXS1", 4) != 0) {
            return false;
        }
        int32_t score;
        memcpy(&score, in + 4, 4);
        score_ = score;
        return true;
    }
    // What the HUD doesn't show, for the tools: key=value pairs, numbers or words.
    void inspect(char *out, int capacity) const override
    {
        if (faults_ & FAULT_LONG_INSPECT) {  // k0=1234 to k59=1234: 530 characters, so 256 bytes end it at "k29="
            int n = 0;
            for (int k = 0; k < 60 && n < capacity; ++k) {
                n += snprintf(out + n, size_t(capacity - n), "k%d=1234 ", k);
            }
            return;
        }
        snprintf(out, size_t(capacity), "x=%.1f z=%.1f speed=%.1f gems=%d state=%s", double(x_), double(z_), double(speed_), picked_,
                 hop_ > 0 ? "hop" : "ground");
    }
    int progress() const override
    {
        return picked_ * 100 < 1000 ? picked_ * 100 : 1000;
    }
    bool debug(int op, int arg) override
    {
        if (op == 1) {
            score_ = arg;
            return true;
        }
        if (op == 2) {
            fuel_ = float(arg) / 100;
            return true;
        }
        if (op == 3) {
            faults_ = uint32_t(arg);
            return true;
        }
        if (op == 4) {
            heavy_ = arg;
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

    void move_ahead(int i)
    {
        float far = z_;
        for (int k = 0; k < GEMS; ++k) {
            far = gem_z_[k] > far ? gem_z_[k] : far;
        }
        gem_x_[i] = x_ + rng_.range(-5, 5);
        gem_z_[i] = far + GEM_GAP;
    }

    // The demo's and the bot's driving: to the nearest gem ahead.
    void pilot(float *sx, float *sz) const
    {
        int best = -1;
        for (int i = 0; i < GEMS; ++i) {
            if (gem_z_[i] > z_ - 0.5f && (best < 0 || gem_z_[i] < gem_z_[best])) {
                best = i;
            }
        }
        *sz = 1;
        *sx = best < 0 ? 0 : clampf((gem_x_[best] - x_) * 0.8f, -1, 1);
    }

    void cell(uint16_t *fb, const Camera &cam, int i, int j)
    {
        const V3 v00 = ground_.vertex(i, j), v10 = ground_.vertex(i + 1, j);
        const V3 v01 = ground_.vertex(i, j + 1), v11 = ground_.vertex(i + 1, j + 1);
        float depth;
        if (!in_view(cam, (v00 + v11) * 0.5f, CELL, 70, &depth)) {
            return;
        }
        const uint32_t base = ((i + j) & 1) ? 0x6FA544 : 0x64993C;
        const V3 tri[2][3] = {{v00, v11, v10}, {v00, v01, v11}};
        for (const auto &t : tri) {
            V3 n = norm(cross(t[1] - t[0], t[2] - t[0]));
            if (n.y < 0) {
                n = n * -1;
            }
            const V3 mid = (t[0] + t[1] + t[2]) * (1.0f / 3);
            cam.poly_world(fb, t, 3, light_.px(base, n, mid, cam.pos));  // (poly_world takes RGB565)
        }
    }

    void gem(uint16_t *fb, const Camera &cam, int i)
    {
        const float gy = ground_.ground(gem_x_[i], gem_z_[i]).h + 0.7f + 0.15f * sinf(time_ * 3 + float(i));
        const V3 c{gem_x_[i], gy, gem_z_[i]};
        const float f = light_.fog(length(c - cam.pos));
        draw_box(fb, cam, c - V3{0.25f, 0.25f, 0.25f}, c + V3{0.25f, 0.25f, 0.25f}, 0xF2C230, 0.6f, light_.haze, f);
        cam.glow_at(fb, c, 0.7f, hex(0x806020), 0.3f, 30);
    }

    void box(uint16_t *fb, const Camera &cam, float gy)
    {
        // a shadow on the ground under it, then the box (draw_box takes 0xRRGGBB)
        const V3 shadow[4] = {
            {x_ - 0.7f, ground_.ground(x_ - 0.7f, z_ - 0.9f).h + 0.03f, z_ - 0.9f},
            {x_ + 0.7f, ground_.ground(x_ + 0.7f, z_ - 0.9f).h + 0.03f, z_ - 0.9f},
            {x_ + 0.7f, ground_.ground(x_ + 0.7f, z_ + 0.9f).h + 0.03f, z_ + 0.9f},
            {x_ - 0.7f, ground_.ground(x_ - 0.7f, z_ + 0.9f).h + 0.03f, z_ + 0.9f},
        };
        cam.tint_world(fb, shadow, 4, 0, 12);
        draw_box(fb, cam, V3{x_ - 0.6f, gy + hop_, z_ - 0.8f}, V3{x_ + 0.6f, gy + hop_ + 1, z_ + 0.8f}, 0xD8462B);
    }

    Rng rng_;
    Heightfield ground_;
    Sky sky_;
    SkyStyle style_;
    Light light_;
    float x_ = 0, z_ = 0, hop_ = 0, vy_ = 0, fuel_ = 1, time_ = 0;
    float speed_ = 0;  // m/s, this step's
    float gem_x_[GEMS] = {}, gem_z_[GEMS] = {};
    int picked_ = 0;
    bool low_said_ = false;
    char toast_[96] = "";
    uint32_t toast_seq_ = 0;
    Menu menu_;
    uint32_t faults_ = 0, steps_ = 0;
    int heavy_ = 0;  // the ground drawn this many times more
    std::vector<int> junk_;
    const char names_[2][8] = {"Fuel", "Fuel"};
};

}  // namespace

LAMPWORK_GAME(Fixture, "fixture", "Fixture Field");
