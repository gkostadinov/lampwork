// SPDX-License-Identifier: Apache-2.0
// Drive: a four-wheel vehicle on open land, with the engine's vehicle module. The vehicle is a rigid body on four
// sprung wheels that grip by their load and the ground (Vehicle); its wheels throw dust and leave tracks (VehicleFx,
// Fx, Tracks). A chase camera follows it, the HUD line shows its speed, and the engine's revs and load go to the host,
// which sounds them (Hud::engine), with events for the engine starting (EV_CRANK) and a hard landing (EV_THUD). The
// input steers (x) and drives (y: ahead; against the way it rolls, it brakes, then backs); in demo mode a pilot drives.
#include "drive.h"

#include <stdio.h>

#include "lampwork_model.h"
#include "lampwork_sky.h"
#include "lampwork_terrain.h"
#include "lampwork_vehicle.h"

namespace {
using namespace lampwork;

constexpr float CELL = 2.5f, REACH = 62, STEP = 1.f / 120;  // the land's grid (m), how far it is drawn, a physics step (s)
enum : uint8_t { DIRT, GRASS };                              // the land's surfaces (Contact::surface)
enum : uint16_t { K_CELL, K_CAR, K_FX };                     // what a scene item is
constexpr uint32_t PAINT = 0xD8682A, TRIM = 0x34322F, GLASS = 0x2C3C4E, LAMP = 0xFFF0C8, TAIL = 0xC02A22, STRIPE = 0xF2E6C8;
// The body's corners, which hit the ground when it lands hard or rolls (model space, as the vehicle has it).
const V3 HULL[8] = {{-0.74f, -0.02f, -1.95f}, {0.74f, -0.02f, -1.95f}, {-0.74f, -0.02f, 1.9f}, {0.74f, -0.02f, 1.9f},
    {-0.7f, 1.28f, -1.05f}, {0.7f, 1.28f, -1.05f}, {-0.7f, 1.28f, 0}, {0.7f, 1.28f, 0}
};

// The land as the vehicle (VehicleWorld) and its effects (WheelFxWorld) ask about it: rolling hills of dry dirt, with
// patches of grass.
class Land : public VehicleWorld, public WheelFxWorld {
public:
    mutable Heightfield hf;  // (const to the vehicle and the effects: its cache still fills as they ask)
    void init(uint32_t seed)
    {
        seed_ = seed;
        hf.init(CELL, height, this);
    }
    uint8_t surface(float x, float z) const
    {
        return value_noise(x / 13, z / 13, 4096, seed_ + 2) > 0.62f ? GRASS : DIRT;
    }
    Contact touch(float x, float z) const override
    {
        const Ground g = hf.ground(x, z);
        return {g.h, g.n, surface(x, z), false, false};
    }
    float grip(uint8_t s, bool) const override
    {
        return s == GRASS ? 0.75f : 0.85f;
    }
    float drag(uint8_t s) const override  // rolling drag, N per m/s
    {
        return s == GRASS ? 110 : 70;
    }
    float ground(float x, float z) const override
    {
        return hf.ground(x, z).h;
    }
    SurfaceLook surface_look(uint8_t s) const override  // dry dirt throws dust; grass tears up as turf
    {
        SurfaceLook look;
        look.soil = s == GRASS ? 0x6A5A36 : 0xD4BE98, look.dust = 0.01f;
        if (s == GRASS) {
            look.kind = SURF_TURF, look.track = 0x4E6430, look.track_k = 6, look.dust = 0;
        }
        return look;
    }

private:
    uint32_t seed_ = 1;
    static float height(void *ctx, float x, float z)
    {
        const uint32_t s = static_cast<const Land *>(ctx)->seed_;
        return 8 * value_noise(x / 45, z / 45, 4096, s) + 1.5f * value_noise(x / 10, z / 10, 4096, s + 1);
    }
};

// The body's colours lit by the sun, with the dust it picks up settling low on it (VehicleFx::dust).
class Paint : public ModelShader {
public:
    const Light *light = nullptr;
    const VehicleFx *wear = nullptr;
    C3 shade(const ShadeIn &in, const Camera &cam) const override
    {
        const C3 c = light->lit(in.color, in.n, in.c, cam.pos, in.gloss, in.emissive);
        const float dust = in.emissive > 0.3f ? 0 : wear->dust * 0.4f * smoothstep(0.6f, 0.1f, in.dy);
        return mixc(c, modulate(wear->dust_col, light->light_at(in.n)), dust);
    }
};

// The body, built once in model space (x right, y up, z ahead; the wheels' centres near y = -0.1): a box, a cabin
// (a prism of its side outline), bumpers, wheel arches and a spare wheel, with lamps, a grille and stripes printed on.
void build_body(Model &m)
{
    const int body = m.box({-0.74f, -0.02f, -1.95f}, {0.74f, 0.58f, 1.9f}, PAINT, 0.5f);
    auto print = [&](int face, float x0, float y0, float x1, float y1, float z, uint32_t col, float glow) {  // on the front or back
        const V3 q[4] = {{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}};
        m.decal(m.face(body, face), q, 4, col, 0.3f, glow);
    };
    for (int s = -1; s <= 1; s += 2) {
        print(5, 0.4f * float(s), 0.3f, 0.62f * float(s), 0.46f, 1.9f, LAMP, 0.6f);   // headlamps
        print(4, 0.5f * float(s), 0.32f, 0.66f * float(s), 0.46f, -1.95f, TAIL, 0.4f);  // tail lamps
        const float x = 0.74f * float(s);
        const V3 stripe[4] = {{x, 0.34f, -1.85f}, {x, 0.34f, 1.8f}, {x, 0.4f, 1.8f}, {x, 0.4f, -1.85f}};
        m.decal(m.face(body, s < 0 ? 0 : 1), stripe, 4, STRIPE, 0.3f);
    }
    print(5, -0.3f, 0.18f, 0.3f, 0.48f, 1.9f, TRIM, 0);  // the grille
    const P2 cab[4] = {{-1.15f, 0.58f}, {0.45f, 0.58f}, {0, 1.28f}, {-1.05f, 1.28f}};  // (z, y): the windscreen leans back
    const uint32_t cab_faces[4] = {PAINT, GLASS, PAINT, GLASS};
    const int cabin = m.loft_x(cab, 4, -0.7f, 0.7f, PAINT, cab_faces, 4, 0.5f);
    for (int s = 0; s < 2; ++s) {  // the side windows, on the cabin's caps
        const float x = s ? 0.7f : -0.7f;
        const V3 w[4] = {{x, 0.68f, -1.0f}, {x, 0.68f, 0.33f}, {x, 1.2f, -0.02f}, {x, 1.2f, -0.95f}};
        m.decal(m.face(cabin, s), w, 4, GLASS, 0.8f);
    }
    m.box({-0.8f, -0.06f, 1.9f}, {0.8f, 0.18f, 2.06f}, TRIM, 0.2f);  // bumpers
    m.box({-0.8f, -0.06f, -2.11f}, {0.8f, 0.18f, -1.95f}, TRIM, 0.2f);
    for (int k = 0; k < 4; ++k) {  // arches over the wheels (the vehicle's mounts: x 0.95, z 1.32 and -1.3)
        const float x0 = (k & 1) ? 0.74f : -1.2f, z = k < 2 ? 1.32f : -1.3f;
        m.box({x0, 0.44f, z - 0.62f}, {x0 + 0.46f, 0.52f, z + 0.62f}, TRIM, 0.2f);
    }
    const int spare = m.begin_poly_part();  // a part of any polygons: the spare wheel, upright on the back
    add_wheel(m, WheelStyle{}, {0, 0.6f, -2.08f}, {0, 0, -1}, {1, 0, 0}, {0, 1, 0}, 0, 0.36f, 0.2f, 0.6f);
    m.end_poly_part(spare);
}

class Drive : public Game {
public:
    Drive()
    {
        build_body(body_);  // once: the model's lists grow here, and never while drawing
        car_.spec.hull = HULL, car_.spec.hull_n = 8;
    }

    void reset(uint32_t seed, bool demo) override
    {
        demo_ = demo, over_ = false, score_ = 0;
        events_ = EV_CRANK;  // the engine starts: the host plays the starter, then the engine runs
        time_ = 0, revs_ = 0.14f, thud_ = 0, yaw_ = 0;
        land_.init(seed);
        looks_.forget();
        fx_.clear(), tracks_.clear();
        wear_ = VehicleFx{};  // (as new: clear() keeps the colours the dust and dirt took on)
        fx_.rng = Rng(seed);
        frame_.order.n = 0;  // (the model drawer's kept order: made afresh for a new run)
        car_.ctl = VehicleControls{};
        car_.place({0, land_.ground(0, 0) + 1.1f, 0}, 0);
        for (int k = 0; k < 120; ++k) {  // settled on its springs before the first frame
            car_.step(STEP, land_);
        }
        for (VehicleWheel &w : car_.wheel) {
            w.hit = 0;
        }
        sky_.set_profile(ridges, nullptr);
        sky_.make_clouds(seed + 1, 6);
        light_.sun = norm(V3{-0.4f, 0.5f, 0.75f});  // ahead and to the left: the dust lit from behind
        light_.haze = hexc(style_.haze);
        light_.fog0 = 20, light_.fog1 = REACH;
        style_.near_hills = {150, 132, 104};  // the near ridges: dry hills
        shader_.light = &light_, shader_.wear = &wear_;
        eye_ = car_.p;
        chase(0);
    }

    void step(float dt, const Input &in) override
    {
        if (!(dt > 0)) {
            return;
        }
        dt = std::min(dt, 0.1f);  // a long pause (a hitch, a bad first reading of the clock) counts as a tenth of a second
        time_ += dt;
        float steer = in.x, pedal = in.y;
        if (demo_) {  // the pilot: a weave along a wide loop, at a steady pace
            steer = 0.08f + 0.22f * sinf(time_ * 0.35f), pedal = 0.5f;
        }
        const bool braking = car_.speed() * pedal < 0 && fabsf(car_.speed()) > 0.5f;  // (the pedal against the way it rolls)
        car_.ctl.steer = clampf(steer, -1, 1);
        car_.ctl.throttle = braking ? 0 : clampf(pedal, -1, 1);
        car_.ctl.brake = braking ? fabsf(pedal) : 0;
        const int n = std::max(1, int(dt / STEP + 0.5f));  // steps near STEP (1/80 s at most): stiff springs stay stable
        for (int k = 0; k < n; ++k) {
            car_.step(dt / float(n), land_);
        }
        float hit = 0;  // a hard landing: how fast a wheel's travel closed
        for (VehicleWheel &w : car_.wheel) {
            hit = std::max(hit, w.hit), w.hit = 0;
        }
        thud_ = clampf((hit - 2.5f) / 3, 0, 1);
        if (thud_ > 0) {
            events_ |= EV_THUD;
        }
        // the engine's revs follow the speed and climb with the pedal (0.14: idling)
        const float revs = 0.16f + 0.7f * fabsf(car_.speed()) / car_.spec.top_speed + 0.25f * fabsf(car_.ctl.throttle);
        revs_ += (clampf(revs, 0.14f, 1) - revs_) * std::min(1.f, dt * 4);
        // the world round it: the wheels throw dust and leave tracks, and the dust drifts on the wind
        fx_.step(dt, {0.8f, 0, 0.3f}, land_);
        wear_.step(dt, car_, land_, fx_, tracks_, splats_, time_, false);
        chase(dt);
    }

    void render(uint16_t *fb) override
    {
        sky_.draw(fb, cam_, light_, style_, time_);
        // the land's cells, the vehicle and the dust, sorted far to near (the painter's algorithm)
        scene_.clear();
        const int ci = int(floorf(cam_.pos.x / CELL)), cj = int(floorf(cam_.pos.z / CELL)), r = int(REACH / CELL) + 1;
        for (int j = cj - r; j <= cj + r; ++j) {
            for (int i = ci - r; i <= ci + r; ++i) {
                float depth;
                if (in_view(cam_, land_.hf.vertex(i, j) + V3{CELL / 2, 0, CELL / 2}, CELL, REACH, &depth)) {
                    scene_.add(depth, K_CELL, i, j);
                }
            }
        }
        // the vehicle keyed a little nearer than its middle, so the ground it stands on goes first; the puffs of
        // dust nearer than it go after it
        const float car_d = cam_.to_cam(car_.p).z, car_key = car_d - 2.6f;
        scene_.add(car_key, K_CAR, 0);
        for (int k = 0; k < fx_.count(); ++k) {
            const float d = cam_.to_cam(fx_.bit(k).p).z;
            if (d > 0.35f && d < REACH) {
                scene_.add(d < car_d ? std::min(d, car_key - 0.001f) : d, K_FX, k);
            }
        }
        scene_.sort();
        tracks_.index(CELL);  // the tracks by the cell they lie in: each cell draws its own
        FxView view;
        view.light = light_screen(cam_, light_.sun);
        view.cloud_scale = fx_.cloud_scale(cam_, 0.42f * float(W * H));  // a thick plume's puffs drawn smaller: its cost bounded
        for (int k = 0; k < scene_.size(); ++k) {
            const SceneItem &it = scene_[k];
            if (it.kind == K_CELL) {
                draw_cell(fb, it.a, it.b, it.depth);
            } else if (it.kind == K_CAR) {
                draw_car(fb);
            } else {
                fx_.draw(fb, cam_, light_, it.a, view);
            }
        }
    }

    void hud(Hud *out) const override
    {
        const float speed = fabsf(car_.speed());
        snprintf(out->line, sizeof out->line, "%d km/h", int(speed * 3.6f + 0.5f));
        out->speed = speed;
        out->engine = revs_, out->engine_load = fabsf(car_.ctl.throttle);  // the host's mixer runs the engine from these
        float slip = 0;  // the tyres spinning under power (past their grip: VehicleWheel::slip over 1), as grit in the hum
        for (const VehicleWheel &w : car_.wheel) {
            slip += w.contact && car_.ctl.throttle != 0 ? clampf(w.slip - 1, 0, 1) : 0;
        }
        out->engine_slip = slip / 4;
        out->crunch = std::min(1.f, speed / 12);
        out->ground = land_.surface(car_.p.x, car_.p.z) == GRASS ? 7 : 2;  // under the tyres (AudioState::ground): grass, dirt
        out->thud = thud_;
        out->reversing = car_.speed() < -0.3f;
        out->ambient_wind = 0.3f, out->ambient_birds = 0.4f;
    }
    const char *ending() const override
    {
        return "";
    }

private:
    struct CellLook {
        uint16_t lit[2];  // a cell's two triangles, lit (the sun stays where it is, so this is kept)
    };
    float time_ = 0, revs_ = 0, thud_ = 0, yaw_ = 0;
    V3 eye_{0, 0, 0};
    Land land_;
    Vehicle car_;
    VehicleFx wear_;  // what the wheels throw up and leave, and the dust on the body
    Fx fx_;
    Tracks tracks_;
    Splats splats_;  // (foam on water: none on this land, so never drawn; VehicleFx::step takes them)
    Model body_;
    ModelFrame frame_;  // this frame's wheels, and the drawer's scratch for its order
    WheelStyle wheel_;
    Paint shader_;
    CellCache<CellLook> looks_;
    Camera cam_;
    Light light_;
    SkyStyle style_;
    Sky sky_;
    Scene scene_;

    // The chase camera: behind the vehicle and above it, swinging round after it with a lag.
    void chase(float dt)
    {
        yaw_ += angle_diff(yaw_, atan2f(car_.bz.x, car_.bz.z)) * std::min(1.f, dt * 2.5f);
        V3 want = car_.p + V3{-sinf(yaw_) * 6, 2.4f, -cosf(yaw_) * 6};
        want.y = std::max(want.y, land_.ground(want.x, want.z) + 1.6f);
        eye_ = dt > 0 ? eye_ + (want - eye_) * std::min(1.f, dt * 8) : want;
        cam_.look_at(eye_, car_.p + V3{0, 0.8f, 0});
    }

    // A cell's two triangles: lit once and kept (CellCache), fogged each frame by how far they are.
    void draw_cell(uint16_t *fb, int i, int j, float depth)
    {
        Heightfield &hf = land_.hf;
        const V3 a = hf.vertex(i, j), b = hf.vertex(i + 1, j), c = hf.vertex(i + 1, j + 1), d = hf.vertex(i, j + 1);
        const V3 tris[2][3] = {{a, b, c}, {a, c, d}};
        const CellLook &look = looks_.get(i, j, [&](int, int, CellLook * out) {
            for (int k = 0; k < 2; ++k) {
                const V3 *t = tris[k];
                const V3 n = norm(cross(t[2] - t[0], t[1] - t[0])), mid = (t[0] + t[1] + t[2]) * (1.f / 3);
                const float v = hash2(i, j, 7);  // (a cell's two triangles alike: they differ by their light)
                const bool grass = land_.surface(mid.x, mid.z) == GRASS;
                out->lit[k] = to565(light_.lit(grass ? mixhex(0x5E8236, 0x749644, v) : mixhex(0xA07E52, 0xB08E60, v), n, mid, mid));
            }
        });
        const int fog = int(light_.fog(depth) * 32 + 0.5f);
        for (int k = 0; k < 2; ++k) {
            cam_.poly_world(fb, tris[k], 3, mix565(look.lit[k], to565(c3(light_.haze)), fog));
        }
        if (depth < 32) {
            tracks_.draw_cell(fb, cam_, i, j, time_);
        }
    }

    // The vehicle: a soft shadow under it, then the body with this frame's wheels, each at its turn and steer.
    void draw_car(uint16_t *fb)
    {
        V3 shadow[4];
        for (int k = 0; k < 4; ++k) {
            const V3 p = car_.at({(k == 1 || k == 2) ? 0.95f : -0.95f, 0, k < 2 ? -2.1f : 2.05f});
            shadow[k] = {p.x, land_.ground(p.x, p.z) + 0.03f, p.z};
        }
        cam_.tint_world(fb, shadow, 4, 0, 14);
        const Xf xf{car_.at({0, 0, 0}), car_.bx, car_.by, car_.bz};  // model space to the world, as the body stands
        frame_.clear();
        for (int k = 0; k < 4; ++k) {
            V3 axle, fwd, up;
            car_.wheel_axes(k, &axle, &fwd, &up);
            frame_.begin_part();
            add_wheel(frame_, wheel_, car_.wheel_centre(k), axle, fwd, up, car_.wheel[k].spin, car_.spec.radius, car_.spec.width, -0.1f);
            frame_.end_part(xf);
        }
        ModelDrawOpts opts;
        opts.outline = 0;  // no dark line round it (that needs a W x H mask)
        draw_model(fb, cam_, light_, body_, xf, frame_, shader_, opts, nullptr, nullptr, nullptr);
    }

    // The far ridges round the horizon (radians up): layer 0 far, 1 near.
    static float ridges(void *, float azimuth, int layer)
    {
        const float u = (azimuth + PI) / TAU;
        if (layer == 0) {
            return 0.05f + 0.09f * value_noise(u * 6, 0, 6, 31) + 0.03f * value_noise(u * 29, 0, 29, 32);
        }
        return 0.012f + 0.03f * value_noise(u * 11, 0, 11, 33) + 0.01f * value_noise(u * 47, 0, 47, 34);
    }
};
}  // namespace

std::unique_ptr<lampwork::Game> make_drive()
{
    return std::make_unique<Drive>();
}
