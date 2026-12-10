// SPDX-License-Identifier: Apache-2.0
// Template Title: started from Lampwork's drive template (a buggy racing the clock over rolling hills, from one
// chequered flag to the next): change this to say what your game is.
//
// The template's controls: x steers, y drives (held against the way the buggy rolls, it brakes, then backs), the
// action puts a rolled or stuck buggy back on its wheels. Each flag reached scores and adds time; when the time runs
// out, the run is over. The title demo (reset(seed, true)) and the bot drive themselves from flag to flag.
//
// The engine's parts it uses, all in this file:
//   Vehicle (lampwork_vehicle.h)        a rigid body on four sprung wheels; the land answers its questions
//                                       (VehicleWorld: how high, how grippy);
//   VehicleFx, Fx, Tracks               the dust the wheels throw, the tracks they leave, dust settling on the body;
//   Heightfield, add_cells, LandColours the hills (lampwork_terrain.h), their cells in a Scene with everything else;
//   Model, ModelFrame, add_wheel        the body built once from parts (lampwork_model.h), the wheels each frame;
//   Sky, Light                          the sky, the sun and the haze (lampwork_sky.h, lampwork_light.h).
// The minimal template says what each of reset(), step(), render(), hud() and inspect() is for. Nothing is allocated
// once it runs: the body's model is built in the constructor, everything else lives in fixed members.
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lampwork_game.h"
#include "lampwork_model.h"
#include "lampwork_sky.h"
#include "lampwork_terrain.h"
#include "lampwork_vehicle.h"

namespace {

using namespace lampwork;

constexpr float CELL = 4, REACH = 64;  // m: the land's grid, and how far it is drawn (the haze is thick by then)
constexpr float STEP = 1.f / 120;      // s: a physics step (stiff springs want short ones)
constexpr float MAX_DT = 0.1f;         // longer steps are cut to this (a board can stall)
constexpr float TIME = 40, TIME_MAX = 60, FLAG_TIME = 12, LOW_TIME = 8;  // s: at the start, at most, per flag, warning
constexpr float FLAG_REACH = 6;        // m: a flag this near is reached
constexpr float FIRST_FLAG = 42, NEAR = 55, FAR = 80;  // m: the first flag straight ahead, then each next this far on
enum : uint8_t { DIRT, GRASS };                        // the land's surfaces (Contact::surface)
enum : uint16_t { K_CELL, K_CAR, K_FX, K_FLAG, K_BUSH };  // what a scene item is

const uint32_t PAINT = 0xD23B2F, ROOF = 0xF2EEE4, TRIM = 0x2A2826, GLASS = 0x26394C, LAMP = 0xFFF4D0;
// A bush, in its own space (x right, y up, z ahead): a dome of five sides on a narrower foot.
const V3 BUSH_V[] = {
    {0, 1.05f, 0},
    {0.9f, 0.5f, 0}, {0.28f, 0.5f, 0.86f}, {-0.73f, 0.5f, 0.53f}, {-0.73f, 0.5f, -0.53f}, {0.28f, 0.5f, -0.86f},
    {0.55f, 0, 0}, {0.17f, 0, 0.52f}, {-0.45f, 0, 0.32f}, {-0.45f, 0, -0.32f}, {0.17f, 0, -0.52f},
};
const uint8_t BUSH_T[][3] = {
    {0, 1, 2}, {0, 2, 3}, {0, 3, 4}, {0, 4, 5}, {0, 5, 1},                       // the top
    {1, 6, 7}, {1, 7, 2}, {2, 7, 8}, {2, 8, 3}, {3, 8, 9}, {3, 9, 4}, {4, 9, 10}, {4, 10, 5}, {5, 10, 6}, {5, 6, 1},
};
const uint32_t BUSH_C[] = {
    0x5E8C3A, 0x5A8638, 0x4F7A30, 0x55803A, 0x62903E, 0x3E6428, 0x3E6428, 0x3A5E26, 0x3A5E26, 0x36582A,
    0x36582A, 0x3A5E26, 0x3A5E26, 0x3E6428, 0x3E6428,
};
const Mesh BUSH = {BUSH_V, 11, BUSH_T, BUSH_C, 15};

// The body's corners that hit the ground when it lands hard or rolls (model space, as the vehicle has it).
const V3 HULL[8] = {{-0.74f, 0.05f, -1.95f}, {0.74f, 0.05f, -1.95f}, {-0.74f, 0.05f, 2.0f}, {0.74f, 0.05f, 2.0f},
    {-0.62f, 1.3f, -1.05f}, {0.62f, 1.3f, -1.05f}, {-0.62f, 1.3f, 0.1f}, {0.62f, 1.3f, 0.1f}
};

// The hills, as the vehicle (VehicleWorld) and its effects (WheelFxWorld) ask about them: grass, with bare dirt in
// patches, where the dust flies.
class Land : public VehicleWorld, public WheelFxWorld {
public:
    mutable Heightfield hf;  // (const to the vehicle and the effects: its cache still fills as they ask)
    void init(uint32_t seed)
    {
        seed_ = seed;
        hf.init(CELL, height, this);  // heights are worked out as they are first needed, then kept
    }
    uint8_t surface(float x, float z) const
    {
        return value_noise(x / 21, z / 21, 4096, seed_ + 5) > 0.6f ? DIRT : GRASS;
    }
    Contact touch(float x, float z) const override
    {
        const Ground g = hf.ground(x, z);
        return {g.h, g.n, surface(x, z), false, false};
    }
    float grip(uint8_t s, bool) const override
    {
        return s == DIRT ? 0.8f : 0.9f;
    }
    float drag(uint8_t s) const override  // rolling drag, N per m/s
    {
        return s == DIRT ? 60 : 90;
    }
    float ground(float x, float z) const override
    {
        return hf.ground(x, z).h;
    }
    SurfaceLook surface_look(uint8_t s) const override  // dirt throws dust; grass tears up as turf
    {
        SurfaceLook look;
        look.soil = s == DIRT ? 0xD2B48A : 0x6A5A36, look.dust = 0.008f;
        if (s == GRASS) {
            look.kind = SURF_TURF, look.track = 0x4E6430, look.track_k = 6, look.dust = 0;
        }
        return look;
    }

private:
    uint32_t seed_ = 1;
    // Broad hills, smaller ones on them, and bumps that shake the buggy.
    static float height(void *ctx, float x, float z)
    {
        const uint32_t s = static_cast<const Land *>(ctx)->seed_;
        return 16 * value_noise(x / 70, z / 70, 4096, s) + 3.5f * value_noise(x / 21, z / 21, 4096, s + 1) +
               0.6f * value_noise(x / 9, z / 9, 4096, s + 2);
    }
};

// The body's colours lit by the sun, with the dust it picks up settling on its lower half (VehicleFx::dust).
class Paint : public ModelShader {
public:
    const Light *light = nullptr;
    const VehicleFx *wear = nullptr;
    C3 shade(const ShadeIn &in, const Camera &cam) const override
    {
        const C3 c = light->lit(in.color, in.n, in.c, cam.pos, in.gloss, in.emissive);
        const float dust = in.emissive > 0.3f ? 0 : wear->dust * 0.5f * smoothstep(0.7f, 0.1f, in.dy);
        return mixc(c, modulate(wear->dust_col, light->light_at(in.n)), dust);
    }
};

// A rectangle printed on one of the body's sides (x = at): z0..z1 along it, y0..y1 up.
void side_print(Model &m, int face, float at, float z0, float y0, float z1, float y1, uint32_t color,
                float gloss = 0.3f)
{
    const V3 q[4] = {{at, y0, z0}, {at, y0, z1}, {at, y1, z1}, {at, y1, z0}};
    m.decal(face, q, 4, color, gloss);
}

// The buggy, built once in model space (x right, y up, z ahead; the wheels' centres near y = -0.1): a wedge of a
// body, a cabin with a white roof, fenders over the wheels, a bull bar and a light bar, a stripe and a number roundel
// printed on its sides. Make your own vehicle here: Model's parts are boxes, prisms (loft_x) and hulls of points.
void build_body(Model &m)
{
    const P2 wedge[6] = {{-1.95f, 0.05f}, {1.9f, 0.05f}, {2.1f, 0.32f}, {1.25f, 0.6f}, {-1.55f, 0.66f}, {-2.0f, 0.42f}};
    const uint32_t wedge_faces[6] = {TRIM, PAINT, PAINT, PAINT, PAINT, TRIM};  // (z, y) outline edges: under, nose, ...
    const int body = m.loft_x(wedge, 6, -0.74f, 0.74f, PAINT, wedge_faces, 6, 0.45f);
    const P2 cab[4] = {{-1.25f, 0.62f}, {0.75f, 0.6f}, {0.1f, 1.3f}, {-1.05f, 1.3f}};  // the windscreen leans back
    const uint32_t cab_faces[4] = {PAINT, GLASS, ROOF, GLASS};
    const int cabin = m.loft_x(cab, 4, -0.62f, 0.62f, PAINT, cab_faces, 4, 0.5f);
    for (int s = 0; s < 2; ++s) {  // each side (the prisms' caps: 0 left, 1 right)
        const float x = s ? 0.74f : -0.74f, cx = s ? 0.62f : -0.62f;
        const V3 window[4] = {{cx, 0.7f, -0.98f}, {cx, 0.7f, 0.56f}, {cx, 1.22f, 0.06f}, {cx, 1.22f, -0.92f}};
        m.decal(m.face(cabin, s), window, 4, GLASS, 0.8f);
        side_print(m, m.face(body, s), x, -1.9f, 0.3f, 1.95f, 0.38f, ROOF);  // a stripe the length of it
        V3 disc[10];  // a number roundel on the door, and a 7 on it
        for (int k = 0; k < 10; ++k) {
            const float a = float(k) * TAU / 10;
            disc[k] = {x, 0.47f + 0.15f * sinf(a), -0.35f + 0.15f * cosf(a) * (s ? 1.f : -1.f)};
        }
        m.decal(m.face(body, s), disc, 10, ROOF, 0.3f);
        side_print(m, m.face(body, s), x, -0.42f, 0.54f, -0.28f, 0.57f, TRIM);
        const V3 stroke[4] = {{x, 0.56f, -0.31f}, {x, 0.56f, -0.27f}, {x, 0.38f, -0.37f}, {x, 0.38f, -0.41f}};
        m.decal(m.face(body, s), stroke, 4, TRIM, 0.3f);
        // the fenders over the wheels (the vehicle's mounts: x 0.95, z 1.32, -1.3)
        const float x0 = s ? 0.62f : -1.24f;
        m.box({x0, 0.44f, 0.72f}, {x0 + 0.62f, 0.52f, 1.92f}, TRIM, 0.2f);
        m.box({x0, 0.44f, -1.9f}, {x0 + 0.62f, 0.52f, -0.7f}, TRIM, 0.2f);
    }
    m.box({-0.66f, 0.12f, 2.04f}, {0.66f, 0.42f, 2.16f}, TRIM, 0.3f);  // the bull bar
    const int bar = m.box({-0.5f, 1.3f, -0.16f}, {0.5f, 1.42f, 0.04f}, TRIM, 0.3f);  // the light bar, its lamps on it
    for (int k = 0; k < 4; ++k) {
        const float x = -0.44f + 0.23f * float(k);
        const V3 lamp[4] = {{x, 1.32f, 0.04f}, {x + 0.18f, 1.32f, 0.04f}, {x + 0.18f, 1.4f, 0.04f}, {x, 1.4f, 0.04f}};
        m.decal(m.face(bar, 5), lamp, 4, LAMP, 0.6f, 0.7f);
    }
}

class TemplateGame : public Game {
public:
    TemplateGame()
    {
        build_body(body_);  // once: the model's lists grow here, and never while playing
        car_.spec.hull = HULL, car_.spec.hull_n = 8;
        wheel_.segments = 12, wheel_.flat_lugs = true, wheel_.letters_on = false;  // (fewer faces: cheaper on a board)
    }

    void reset(uint32_t seed, bool demo) override
    {
        rng_ = Rng(seed);
        demo_ = demo, over_ = false, score_ = 0;
        events_ = EV_CRANK;  // the engine starts: the host plays the starter, then the engine runs
        time_ = 0, left_ = TIME, revs_ = 0.14f, thud_ = 0, yaw_ = 0, tipped_ = 0;
        warned_ = false, toast_[0] = 0, toast_seq_ = 0;
        land_.init(seed);
        looks_.forget();
        fx_.clear(), tracks_.clear(), splats_.clear();
        fx_.rng = Rng(seed + 1);
        wear_.reset();  // (clean, and the mud's colours too: a run after a muddy one starts as a fresh game)
        frame_.forget_order();  // (the model drawer's kept order: made afresh for a new run)
        car_.ctl = VehicleControls{};
        car_.place({0, land_.ground(0, 0) + 1.1f, 0}, 0);
        for (int k = 0; k < 120; ++k) {  // settled on its springs before the first frame
            car_.step(STEP, land_);
        }
        for (VehicleWheel &w : car_.wheel) {
            w.hit = 0;
        }
        flag_dir_ = 0;
        place_flag(V3{0, 0, 0}, FIRST_FLAG, 0);
        // a warm late afternoon: the sun low, ahead and to the right, so the hills' slopes are lit from the side
        light_ = Light();
        light_.sun = norm(V3{0.7f, 0.4f, 0.6f});
        light_.sun_col = C3{255, 232, 196}, light_.sun_k = 0.75f, light_.amb_k = 0.5f;
        style_ = SkyStyle();
        style_.zenith = C3{58, 112, 192}, style_.haze = C3{226, 208, 176};
        style_.far_hills = C3{150, 158, 180}, style_.near_hills = C3{118, 136, 92};
        style_.dusk_k = 0.3f, style_.sun_glow_over = true;
        light_.haze = hexc(style_.haze), light_.fog0 = 30, light_.fog1 = REACH;
        sky_.set_profile(ridges, nullptr);
        sky_.make_clouds(seed + 2, 6);
        colours_ = LandColours();
        colours_.low = 0x4F8A35, colours_.high = 0xA9B452, colours_.rock = 0x8C8070, colours_.y0 = 0, colours_.y1 = 13;
        colours_.vary = 0.3f, colours_.seed = seed;
        shader_.light = &light_, shader_.wear = &wear_;
        eye_ = car_.p;
        chase(0);
    }

    void step(float dt, const Input &in) override
    {
        if (over_ || !(dt > 0)) {
            return;  // (a step of no time changes nothing)
        }
        dt = dt < MAX_DT ? dt : MAX_DT;
        time_ += dt;
        // the controls: the player's, or the pilot's in the demo and for the bot
        float steer = in.x, pedal = in.y;
        if (demo_ || bot_) {
            pilot(&steer, &pedal);
        }
        const bool braking = car_.speed() * pedal < 0 && fabsf(car_.speed()) > 0.5f;  // (against the way it rolls)
        car_.ctl.steer = clampf(steer, -1, 1);
        car_.ctl.throttle = braking ? 0 : clampf(pedal, -1, 1);
        car_.ctl.brake = braking ? fabsf(pedal) : 0;
        const int n = int(dt / STEP + 0.5f) > 1 ? int(dt / STEP + 0.5f) : 1;  // steps near STEP each
        for (int k = 0; k < n; ++k) {
            car_.step(dt / float(n), land_);
        }
        float hit = 0;  // a hard landing: how fast a wheel's travel closed
        for (VehicleWheel &w : car_.wheel) {
            hit = w.hit > hit ? w.hit : hit, w.hit = 0;
        }
        thud_ = clampf((hit - 2.5f) / 3, 0, 1);
        if (thud_ > 0) {
            events_ |= EV_THUD;
        }
        // rolled over (its roof's way below the horizontal) or stuck: the action rights it; after 3 s it rights itself
        tipped_ = car_.by.y < 0.35f ? tipped_ + dt : 0;
        if (tipped_ > 3 || (in.action && (tipped_ > 0 || fabsf(car_.speed()) < 1)) ||
                ((demo_ || bot_) && tipped_ > 1)) {
            recover();
        }
        // the engine's revs follow the speed and climb with the pedal (0.14: idling)
        const float revs = 0.16f + 0.7f * fabsf(car_.speed()) / car_.spec.top_speed + 0.25f * fabsf(car_.ctl.throttle);
        revs_ += (clampf(revs, 0.14f, 1) - revs_) * clampf(dt * 4, 0, 1);
        // the world round it: the wheels throw dust and leave tracks, and the dust drifts on the wind
        fx_.step(dt, V3{0.8f, 0, 0.3f}, land_);
        wear_.step(dt, car_, land_, fx_, tracks_, splats_, time_, false);
        chase(dt);
        // the flag: reached when near, then the next one further on
        const float dx = flag_.x - car_.p.x, dz = flag_.z - car_.p.z;
        if (dx * dx + dz * dz < FLAG_REACH * FLAG_REACH) {
            reach_flag();
        }
        // the clock (the demo's never runs out: a demo never ends)
        if (!demo_) {
            left_ -= dt;
            if (left_ < LOW_TIME && !warned_) {
                warned_ = true;
                events_ |= EV_WARN;
                say("Hurry!");
            }
            if (left_ <= 0) {
                left_ = 0, over_ = true;
                events_ |= EV_OVER;
            }
        }
    }

    void render(uint16_t *fb) override
    {
        sky_.draw(fb, cam_, light_, style_, time_);  // every pixel: the land goes over it
        // the land's cells, the buggy, the flag and the dust, sorted far to near (the painter's algorithm)
        scene_.clear();
        add_cells(scene_, land_.hf, cam_, REACH, K_CELL);
        // the buggy keyed a little nearer than its middle, so the ground it stands on goes first; the puffs of dust
        // nearer than it go after it
        const float car_d = cam_.to_cam(car_.p).z, car_key = car_d - 2.6f;
        scene_.add(car_key, K_CAR, 0);
        const int cells = scene_.size();
        for (int k = 0; k < cells; ++k) {  // a bush on some of the near cells, keyed a little nearer than its cell
            const SceneItem it = scene_[k];
            if (it.depth < 48 && it.kind == K_CELL && bush(it.a, it.b)) {
                scene_.add(it.depth - 0.5f, K_BUSH, it.a, it.b);
            }
        }
        const float flag_d = cam_.to_cam(flag_ + V3{0, 2, 0}).z;
        if (flag_d > 0.5f) {
            scene_.add(flag_d, K_FLAG, 0);
        }
        for (int k = 0; k < fx_.count(); ++k) {
            const float d = cam_.to_cam(fx_.bit(k).p).z;
            if (d > 0.35f && d < REACH) {
                scene_.add(d < car_d ? (d < car_key ? d : car_key - 0.001f) : d, K_FX, k);
            }
        }
        scene_.sort();
        tracks_.index(CELL);  // the tracks by the cell they lie in: each cell draws its own
        FxView view;
        view.light = light_screen(cam_, light_.sun);
        view.cloud_scale = fx_.cloud_scale(cam_, 0.3f * float(W * H));  // a thick plume's puffs drawn smaller
        const uint16_t haze = hex(light_.haze);
        for (int k = 0; k < scene_.size(); ++k) {
            const SceneItem &it = scene_[k];
            if (it.kind == K_CELL) {
                draw_cell(fb, it.a, it.b, it.depth, haze);
            } else if (it.kind == K_CAR) {
                draw_car(fb);
            } else if (it.kind == K_FLAG) {
                draw_flag(fb);
            } else if (it.kind == K_BUSH) {
                draw_bush(fb, it.a, it.b);
            } else {
                fx_.draw(fb, cam_, light_, it.a, view);
            }
        }
        draw_arrow(fb);
    }

    void hud(Hud *out) const override
    {
        const float speed = fabsf(car_.speed());
        out->score = score_;
        out->meter = clampf(left_ / TIME_MAX, 0, 1);
        out->meter_name = "Time";  // (static text: the host keeps the pointer)
        out->meter_color = left_ < LOW_TIME ? 0xE5533D : 0xF4B740;
        snprintf(out->line, sizeof out->line, "Next flag %d m \xC2\xB7 best %d", int(flag_distance() + 0.5f), best_);
        memcpy(out->toast, toast_, sizeof out->toast);
        out->toast_seq = toast_seq_;
        out->speed = speed;
        // the host's mixer runs the engine from these
        out->engine = revs_, out->engine_load = fabsf(car_.ctl.throttle);
        float slip = 0;  // the tyres spinning under power (past their grip), as grit in the engine's hum
        for (const VehicleWheel &w : car_.wheel) {
            slip += w.contact && car_.ctl.throttle != 0 ? clampf(w.slip - 1, 0, 1) : 0;
        }
        out->engine_slip = slip / 4;
        out->crunch = clampf(speed / 12, 0, 1);
        out->ground = land_.surface(car_.p.x, car_.p.z) == GRASS ? GROUND_GRASS : GROUND_DIRT;  // under the tyres
        out->thud = thud_;
        out->tip = clampf((0.9f - car_.by.y) / 0.12f, 0, 1);  // (leaning past about 25 degrees)
        out->reversing = car_.speed() < -0.3f;
        out->ambient_wind = 0.3f, out->ambient_birds = 0.4f;
        out->music = MUSIC_LAND;
    }

    const char *ending() const override
    {
        return over_ ? "The clock ran out" : "";
    }

    // A readout for you and the tools (key=value, numbers or words): lampwork run records it with each capture and
    // prints it under the contact sheet's pictures, and a scenario can test it: {"inspect": "speed", "op": ">", ...}.
    void inspect(char *out, int capacity) const override
    {
        snprintf(out, size_t(capacity), "x=%.1f z=%.1f speed=%.1f flag=%d dist=%.1f time=%.1f air=%s tipped=%s",
                 double(car_.p.x), double(car_.p.z), double(car_.speed()), score_ + 1, double(flag_distance()),
                 double(left_), car_.airborne() ? "yes" : "no", tipped_ > 0 ? "yes" : "no");
    }

    // The best score, kept between runs: a tag and a number.
    int save(uint8_t *out, int capacity) const override
    {
        if (capacity < 8) {
            return 0;
        }
        const int32_t best = best_;
        memcpy(out, "DRV1", 4);
        memcpy(out + 4, &best, 4);
        return 8;
    }
    bool load(const uint8_t *in, int size) override
    {
        int32_t best;
        if (size != 8 || memcmp(in, "DRV1", 4) != 0) {
            return false;
        }
        memcpy(&best, in + 4, 4);
        best_ = best > 0 ? best : 0;
        return true;
    }

    // Shortcuts for tests and tuning (lampwork run's "debug" input): 1 sets the time left to arg seconds, 2 the score
    // to arg, 3 puts the next flag arg metres straight ahead of the buggy.
    bool debug(int op, int arg) override
    {
        if (op == 1) {
            left_ = clampf(float(arg), 0, TIME_MAX);
            warned_ = false;  // (the warning comes again when it is low)
            return true;
        }
        if (op == 2) {
            score_ = arg;
            return true;
        }
        if (op == 3) {
            place_flag(car_.p, float(arg), atan2f(car_.bz.x, car_.bz.z));
            return true;
        }
        return false;
    }

private:
    struct CellLook {
        uint16_t lit[2];  // a cell's two triangles, lit (the sun stays where it is, so this is kept)
    };
    Rng rng_;
    Land land_;
    Vehicle car_;
    VehicleFx wear_;  // what the wheels throw up and leave, and the dust on the body
    Fx fx_;
    Tracks tracks_;
    Splats splats_;  // (foam on water: there is none here, but VehicleFx::step takes them)
    Model body_;
    ModelFrame frame_;  // this frame's wheels, and the model drawer's scratch for its order
    WheelStyle wheel_;
    Paint shader_;
    CellCache<CellLook> looks_;
    LandColours colours_;
    Camera cam_;
    Light light_;
    SkyStyle style_;
    Sky sky_;
    Scene scene_;
    V3 eye_{0, 0, 0}, flag_{0, 0, 0};
    float time_ = 0, left_ = TIME, revs_ = 0, thud_ = 0, yaw_ = 0, tipped_ = 0, flag_dir_ = 0;
    int best_ = 0;  // (kept between runs: not reset by reset())
    bool warned_ = false;
    char toast_[96] = "";
    uint32_t toast_seq_ = 0;

    void say(const char *words)
    {
        snprintf(toast_, sizeof toast_, "%s", words);
        ++toast_seq_;
    }

    float flag_distance() const
    {
        const float dx = flag_.x - car_.p.x, dz = flag_.z - car_.p.z;
        return sqrtf(dx * dx + dz * dz);
    }

    // The next flag, distance metres from a point the way dir (radians) points, on the ground.
    void place_flag(V3 from, float distance, float dir)
    {
        flag_dir_ = dir;
        const float x = from.x + sinf(dir) * distance, z = from.z + cosf(dir) * distance;
        flag_ = V3{x, land_.ground(x, z), z};
    }

    void reach_flag()
    {
        ++score_;
        events_ |= EV_PICKUP;
        left_ = left_ + FLAG_TIME < TIME_MAX ? left_ + FLAG_TIME : TIME_MAX;
        if (left_ >= LOW_TIME) {
            warned_ = false;
        }
        char words[48];
        snprintf(words, sizeof words, "Flag %d! +%d s", score_, int(FLAG_TIME));
        say(words);
        if (score_ % 5 == 0) {
            events_ |= EV_LEVEL;
        }
        if (!demo_ && score_ > best_) {
            best_ = score_;
            events_ |= EV_SAVE;  // (the host saves the game's blob)
        }
        // the course wanders: each flag further on, turned a little from the way the last one led
        place_flag(flag_, rng_.range(NEAR, FAR), flag_dir_ + rng_.range(-0.9f, 0.9f));
    }

    // Back on its wheels where it is, facing the flag (the action, or after a while on its roof).
    void recover()
    {
        const float yaw = atan2f(flag_.x - car_.p.x, flag_.z - car_.p.z);
        car_.place({car_.p.x, land_.ground(car_.p.x, car_.p.z) + 1.2f, car_.p.z}, yaw);
        tipped_ = 0;
        events_ |= EV_CLUNK;
        say("Back on its wheels");
    }

    // The demo's and the bot's driver: towards the flag, slower through tight turns.
    void pilot(float *steer, float *pedal) const
    {
        const float off = angle_diff(atan2f(car_.bz.x, car_.bz.z), atan2f(flag_.x - car_.p.x, flag_.z - car_.p.z));
        *steer = clampf(off * 1.8f, -1, 1);
        *pedal = fabsf(off) > 0.7f ? 0.35f : 0.7f;
    }

    // The chase camera: behind the buggy and above it, swinging round after it with a lag.
    void chase(float dt)
    {
        yaw_ += angle_diff(yaw_, atan2f(car_.bz.x, car_.bz.z)) * clampf(dt * 2.5f, 0, 1);
        const V3 back{-sinf(yaw_), 0, -cosf(yaw_)};
        V3 want = car_.p + back * 6.5f + V3{0, 2.8f, 0};
        const float floor = land_.ground(want.x, want.z) + 1.6f;  // (never under a hill behind)
        want.y = want.y > floor ? want.y : floor;
        eye_ = dt > 0 ? eye_ + (want - eye_) * clampf(dt * 8, 0, 1) : want;
        cam_.look_at(eye_, car_.p - back * 3 + V3{0, 0.7f, 0});  // (a little ahead of it: more of the way on)
    }

    // A cell's two triangles: grass by height (LandColours), dirt where the surface is, lit once and kept
    // (CellCache: the sun stays put), fogged each frame by how far they are; the tracks on it when near.
    void draw_cell(uint16_t *fb, int i, int j, float depth, uint16_t haze)
    {
        V3 tris[2][3];
        cell_tris(land_.hf, i, j, tris);
        const CellLook &look = looks_.get(i, j, [&](int, int, CellLook * out) {
            for (int k = 0; k < 2; ++k) {
                V3 n, mid;
                tri_shape(tris[k], &n, &mid);
                uint32_t base = colours_.at(i, j, n, mid);
                if (n.y >= colours_.steep && land_.surface(mid.x, mid.z) == DIRT) {
                    base = mixhex(0xA87A4C, 0xBC8E5C, hash2(i, j, 9));
                }
                out->lit[k] = to565(light_.lit(base, n, mid, mid));
            }
        });
        const int fog = int(light_.fog(depth) * 32 + 0.5f);
        for (int k = 0; k < 2; ++k) {
            cam_.poly_world(fb, tris[k], 3, mix565(look.lit[k], haze, fog));
        }
        if (depth < 22) {
            tracks_.draw_cell(fb, cam_, i, j, time_);
        }
    }

    // The buggy: a soft shadow under it, then the body with this frame's wheels, each at its turn and steer.
    void draw_car(uint16_t *fb)
    {
        V3 shadow[4];
        for (int k = 0; k < 4; ++k) {
            const V3 p = car_.at({(k == 1 || k == 2) ? 1.0f : -1.0f, 0, k < 2 ? -2.1f : 2.1f});
            shadow[k] = {p.x, land_.ground(p.x, p.z) + 0.04f, p.z};
        }
        cam_.tint_world(fb, shadow, 4, 0, 14);
        const Xf xf{car_.at({0, 0, 0}), car_.bx, car_.by, car_.bz};  // model space to the world, as the body stands
        frame_.clear();
        for (int k = 0; k < 4; ++k) {
            V3 axle, fwd, up;
            car_.wheel_axes(k, &axle, &fwd, &up);
            frame_.begin_part();
            add_wheel(frame_, wheel_, car_.wheel_centre(k), axle, fwd, up, car_.wheel[k].spin, car_.spec.radius,
                      car_.spec.width, -0.1f);
            frame_.end_part(xf);
        }
        ModelDrawOpts opts;
        opts.outline = 0;  // no dark line round it (that takes a W x H mask)
        draw_model(fb, cam_, light_, body_, xf, frame_, shader_, opts, nullptr, nullptr, nullptr);
    }

    // Whether cell (i, j) has a bush: one cell in twelve of the grass, none on the steep.
    bool bush(int i, int j) const
    {
        const float x = (float(i) + 0.5f) * CELL, z = (float(j) + 0.5f) * CELL;
        return hash2(i, j, colours_.seed + 7) < 0.08f && land_.surface(x, z) == GRASS &&
               land_.hf.ground(x, z).n.y > 0.85f;
    }

    void draw_bush(uint16_t *fb, int i, int j) const
    {
        Pose pose;
        const float x = (float(i) + hash2(i, j, 3)) * CELL, z = (float(j) + hash2(i, j, 4)) * CELL;
        pose.pos = V3{x, land_.hf.ground(x, z).h - 0.1f, z};
        pose.yaw = hash2(i, j, 5) * TAU, pose.scale = 0.8f + 0.7f * hash2(i, j, 6);
        MeshStyle style;
        style.light = cam_.to_cam(cam_.pos + light_.sun);  // (the sun's way, in camera space)
        style.ambient = 0.5f;
        draw_mesh(fb, cam_, BUSH, pose, style);
    }

    // The flag: a pale beacon over it (seen above the hills from far off), its pole, and a chequered cloth rippling
    // in the wind.
    void draw_flag(uint16_t *fb) const
    {
        const float fog = light_.fog(length(flag_ - cam_.pos));
        const V3 side = norm(V3{cam_.right.x, 0, cam_.right.z}) * 0.8f, up{0, 36, 0};
        const V3 beam[4] = {flag_ - side, flag_ + side, flag_ + side * 0.3f + up, flag_ - side * 0.3f + up};
        cam_.tint_world(fb, beam, 4, hex(0xFFB84A), 12);
        const V3 pole_lo = flag_ + V3{-0.09f, 0, -0.09f}, pole_hi = flag_ + V3{0.09f, 5.6f, 0.09f};
        draw_box(fb, cam_, pole_lo, pole_hi, 0xE6E2D8, 0.5f, light_.haze, fog);
        const V3 top = flag_ + V3{0, 5.5f, 0};
        for (int r = 0; r < 2; ++r) {
            for (int c = 0; c < 3; ++c) {
                V3 q[4];
                for (int k = 0; k < 4; ++k) {
                    const float u = float(c + (k == 1 || k == 2)) / 3, v = float(r + (k >= 2)) / 2;
                    const float wave = 0.3f * u * sinf(time_ * 6 - u * 4);
                    q[k] = top + V3{2.4f * u, -1.6f * v, wave};
                }
                cam_.poly_world(fb, q, 4, shade((r + c) & 1 ? 0x1E1E22 : 0xF4F2EC, 1, light_.haze, fog));
            }
        }
    }

    // While the flag is out of sight, an arrow over the buggy, tipped towards the camera, pointing the way to it.
    void draw_arrow(uint16_t *fb) const
    {
        P2 seen;
        if (cam_.screen(flag_ + V3{0, 3, 0}, &seen) && seen.x > 0 && seen.x < float(W) && seen.y > 0 &&
                seen.y < float(H)) {
            return;
        }
        const float a = atan2f(flag_.x - car_.p.x, flag_.z - car_.p.z);
        const V3 f = norm(V3{sinf(a), 0, cosf(a)} + V3{0, 0.8f, 0} - cam_.fwd * 0.5f), s{cosf(a), 0, -sinf(a)};
        const V3 at = car_.p + V3{0, 2.2f, 0};
        const V3 head[3] = {at + f * 0.75f, at + s * 0.42f, at - s * 0.42f};
        const V3 tail[4] = {at + s * 0.16f, at - s * 0.16f, at - s * 0.16f - f * 0.6f, at + s * 0.16f - f * 0.6f};
        cam_.poly_world(fb, tail, 4, hex(0xD99A2B));
        cam_.poly_world(fb, head, 3, hex(0xF6C14A));
    }

    // The far ridges round the horizon (radians up): layer 0 far, 1 near. The noise wraps at its period, so the
    // outline meets itself all the way round.
    static float ridges(void *, float azimuth, int layer)
    {
        const float u = (azimuth + PI) / TAU;
        if (layer == 0) {
            return 0.05f + 0.08f * value_noise(u * 6, 0, 6, 41) + 0.025f * value_noise(u * 29, 0, 29, 42);
        }
        return 0.015f + 0.03f * value_noise(u * 11, 0, 11, 43) + 0.01f * value_noise(u * 47, 0, 47, 44);
    }
};

}  // namespace

LAMPWORK_GAME(TemplateGame, "template_id", "Template Title");
