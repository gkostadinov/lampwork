// SPDX-License-Identifier: Apache-2.0
// Input: a reader task polls the board's touch panel and IMU 100 times a second; the game task makes each step's
// lampwork::Input from what it saw (make()). The reader keeps a quick tap that went down and up between two steps
// (the most fingers seen down since the last step count), turns the IMU's axes into the screen's, filters gravity,
// adds up the board's turn and latches a shake.
//
// The controls, as Glimdock's games had them: tilting steers (levelled where the board is held as a run starts or
// resumes: level_tilt()), else a finger's drag does; a quick tap, a second finger or a shake is the action; a finger
// held on either half is Input::left or right; a game that asks for two thumbs (WANT_TWO_THUMBS, the tilt off) is
// steered by a thumb on the left half and driven by one on the right, a finger along the top looking round.
//
// The HUD's buttons and the menu's rows: make() runs on the game task, which draws the default HUD, so it hit-tests
// fingers against the HUD's layout as last drawn there (lampwork_hud.h: the hit tests read what draw() wrote, on the
// same thread, between draws), never on the reader task. A finger that goes down on a button presses it on the lift
// (Input::button, still on it; at once while the tilt steers); while a menu shows, every finger is the menu's: one
// let go on the row (or the close button) it went down on chooses it (Input::choice; -2: closed). No finger steers,
// looks, holds a half or taps for the game behind it, one already down as it opened included, and a shake isn't the
// action (Input::shake is still set). The tilt still steers: a game stops what must stop behind its card.
// Config::button_at, when set, says where the app's own buttons are instead.
#include <math.h>
#include <stdlib.h>
#include <time.h>

#include <algorithm>
#include <atomic>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "internal.h"
#include "lampwork_common.h"
#include "sdkconfig.h"

namespace lampwork::esp32 {
namespace {
const char *TAG = "lw_input";
constexpr int PERIOD_MS = 10, STACK = 4096;
constexpr int64_t KEEP_US = 150000;  // no new touch report: the fingers as they were, this long (a lift is never invented)
// In the frame's pixels: half the panel's on the 480-pixel panel they were tuned on.
constexpr float DRAG_REACH = 35;   // a drag's travel for full steering
constexpr float THUMB_REACH = 30;  // a thumb's, with two thumbs
constexpr float LOOK_REACH = 75;   // a drag's to look right round
constexpr int TAP_MOVE = 9;        // a tap moves less than this
constexpr int MATCH = 45;          // a finger now is the one it was, within this
constexpr int TOP_BAND = H * 130 / 480;  // with two thumbs: a finger above this looks, and its tap is the action
constexpr int64_t TAP_US = 260000;       // a tap: up within this
constexpr float TILT_FULL = 0.5f;        // radians of tilt for full steering (about 29 degrees)
constexpr float SHAKE_G = 0.7f;          // a shake: gravity's length this far from 1 g
constexpr int64_t SHAKE_WAIT_US = 800000;
constexpr float YAW_DEAD_DPS = 2;   // a turn slower than this is the gyroscope's drift
constexpr float GRAVITY_K = 0.25f;  // gravity's low pass, a sample

enum Role : uint8_t {
    DRAG,    // steers by its drag (or looks round, the tilt steering, for WANT_DRAG_LOOK)
    LOOK,    // looks round (the map up; along the top with two thumbs)
    STEER,   // two thumbs: the left one
    PEDAL,   // two thumbs: the right one
    BUTTON,  // went down on one of the game's HUD buttons
    ROW,     // went down while a menu showed: on its row (or its close button), or on neither (it does nothing)
    EXTRA,   // a second finger: the action as it lands, nothing more
};

struct Finger {
    bool on = false, fired = false;
    Role role = DRAG;
    int button = -1;  // BUTTON: the button; ROW: the row, -2 the close button, -1 none
    int sx = 0, sy = 0, x = 0, y = 0;  // frame pixels: where it went down, where it is
    int64_t t0 = 0;
};

struct {
    // the reader's, from start()
    esp_err_t (*read_touch)(void *ctx, Touch *out) = nullptr;
    esp_err_t (*read_motion)(void *ctx, Motion *out) = nullptr;
    void *ctx = nullptr;
    float ex[3] = {}, ey[3] = {}, ez[3] = {};  // the screen's right, up and out of the glass, in the sensor's axes
    // shared, under lock
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    Touch fingers, pressed;  // the fingers now; the most seen down since the last take
    int floor_n = 0;         // (the fewest since then)
    uint32_t skipped = 0;
    bool motion_ok = false;
    float g[3] = {};  // the way down in the screen's axes (x right, y down, z into the glass), filtered
    float yaw = 0;    // radians the board turned (+ right) since the last take
    bool shook = false;
    // the game task's
    std::atomic<bool> level_now{true};
    float pitch0 = 0, roll0 = 0;
    int64_t shake_until = 0;
    Finger f[2];
} I;

float dot3(const float *a, const float *b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

// Board::imu_map (Glimdock's encoding) as the screen's axes in the sensor's.
void axes(uint8_t map)
{
    int ix = map & 3, iy = (map >> 3) & 3;
    if (ix > 2 || iy > 2 || ix == iy) {
        ESP_LOGW(TAG, "IMU axis map %u names no two axes: 8 (x right, y up) taken", unsigned(map));
        map = 8, ix = 0, iy = 1;
    }
    for (int k = 0; k < 3; ++k) {
        I.ex[k] = I.ey[k] = 0;
    }
    I.ex[ix] = (map & 4) ? -1.f : 1.f;
    I.ey[iy] = (map & 32) ? -1.f : 1.f;
    I.ez[0] = I.ex[1] * I.ey[2] - I.ex[2] * I.ey[1];  // (right x up: out of the glass)
    I.ez[1] = I.ex[2] * I.ey[0] - I.ex[0] * I.ey[2];
    I.ez[2] = I.ex[0] * I.ey[1] - I.ex[1] * I.ey[0];
}

void reader(void *)
{
    TickType_t wake = xTaskGetTickCount();
    const TickType_t period = std::max<TickType_t>(1, pdMS_TO_TICKS(PERIOD_MS));
    int64_t last = esp_timer_get_time(), late_since = 0;
    Touch kept;
    float gf[3] = {};
    bool filtered = false;
    for (;;) {
        const int64_t now = esp_timer_get_time();
        const float dt = float(now - last) * 1e-6f;
        last = now;
        Touch t;
        bool late = false;
        if (I.read_touch) {
            const esp_err_t got = I.read_touch(I.ctx, &t);
            if (got == ESP_OK) {
                t.n = std::clamp(t.n, 0, 2);
                kept = t, late_since = 0;
            } else if (got == ESP_ERR_NOT_FINISHED) {  // (no new report: the fingers as they were, a while)
                late_since = late_since ? late_since : now;
                t = now - late_since > KEEP_US ? Touch{} : kept;
                late = true;
            } else {
                t = Touch{};
            }
        }
        Motion m;
        bool moved = false, shake = false;
        float turn = 0;
        if (I.read_motion && I.read_motion(I.ctx, &m) == ESP_OK) {
            moved = true;
            const float v[3] = {-dot3(m.accel, I.ex), dot3(m.accel, I.ey), dot3(m.accel, I.ez)};
            for (int k = 0; k < 3; ++k) {
                gf[k] = filtered ? gf[k] + GRAVITY_K * (v[k] - gf[k]) : v[k];
            }
            filtered = true;
            const float len = sqrtf(dot3(m.accel, m.accel));
            if (len > 0.5f) {  // (the turn about the way up: the gyro along gravity)
                const float w = dot3(m.gyro, m.accel) / len;
                turn = fabsf(w) < YAW_DEAD_DPS ? 0 : -w * std::min(dt, 0.1f) * (PI / 180);
            }
            shake = fabsf(sqrtf(dot3(gf, gf)) - 1) > SHAKE_G;
        }
        taskENTER_CRITICAL(&I.lock);
        I.fingers = t;
        I.floor_n = std::min(I.floor_n, t.n);
        if (t.n > std::max(I.floor_n, I.pressed.n)) {
            I.pressed = t;
        }
        I.skipped += late ? 1 : 0;
        if (moved) {
            I.motion_ok = true;
            I.g[0] = gf[0], I.g[1] = gf[1], I.g[2] = gf[2];
            I.yaw += turn;
            I.shook = I.shook || shake;
        }
        taskEXIT_CRITICAL(&I.lock);
        vTaskDelayUntil(&wake, period);
    }
}

float dead_zone(float v, float zone)
{
    const float a = fabsf(v);
    return a < zone ? 0 : std::min(1.f, (a - zone) / (1 - zone)) * (v < 0 ? -1.f : 1.f);
}

float reach(int d, float full)
{
    return std::clamp(float(d) / full, -1.f, 1.f);
}

int floor_div(int a, int b)
{
    return a >= 0 ? a / b : -((-a + b - 1) / b);
}

void look(const Finger &f, Input &in)
{
    in.look = true;
    in.look_x = reach(f.x - f.sx, LOOK_REACH);
    in.look_y = reach(f.sy - f.y, LOOK_REACH);
}

using input::Targets;

// The HUD's button at frame pixel x, y: the app's (Config::button_at) or the default HUD's as last drawn; -1: none.
int button_at(const Config &c, const Targets &t, int x, int y)
{
    return c.button_at ? c.button_at(c.ctx, x, y) : t.hud ? t.hud->button_at(x, y) : -1;
}

// The menu's row at x, y as last drawn (-2: its close button; -1: none, or no menu shown now).
int row_at(const Targets &t, int x, int y)
{
    return t.menu && t.hud ? t.hud->menu_row_at(x, y) : -1;
}

// A finger lifted: a HUD button or a menu's row let go on, a tap, or the end of a drag.
void lifted(const Config &c, const Targets &t, const Finger &f, bool thumbs, int64_t now, Input &in)
{
    if (f.role == BUTTON) {
        if (!f.fired && button_at(c, t, f.x, f.y) == f.button) {  // (still on it)
            in.button = f.button;
        }
        return;
    }
    if (f.role == ROW) {
        if (f.button != -1 && row_at(t, f.x, f.y) == f.button) {  // (still on it, the menu still up)
            in.choice = f.button;
        }
        return;
    }
    if (t.menu || f.role == EXTRA || now - f.t0 >= TAP_US || abs(f.x - f.sx) + abs(f.y - f.sy) >= TAP_MOVE) {
        return;  // (a menu came up under it: no tap is the game's while one shows)
    }
    if (f.sx >= 0 && f.sx < W && f.sy >= 0 && f.sy < H) {
        in.tap_x = f.sx, in.tap_y = f.sy;
    }
    if (!thumbs || f.sy < TOP_BAND) {
        in.action = true;
    }
}

void fingers(const Config &c, const Targets &targets, const Touch &t, uint32_t wants, bool tilt, bool map, int64_t now, Input &in)
{
    const int s = present::scale(), ox = present::x0(), oy = present::y0();
    int px[2] = {}, py[2] = {};
    for (int i = 0; i < t.n; ++i) {
        px[i] = floor_div(t.x[i] - ox, s), py[i] = floor_div(t.y[i] - oy, s);
    }
    const bool thumbs = (wants & WANT_TWO_THUMBS) && !tilt;
    bool used[2] = {};
    for (Finger &f : I.f) {  // each finger seen before: the nearest one now, else it lifted
        if (!f.on) {
            continue;
        }
        int best = -1, bd = MATCH * MATCH;
        for (int i = 0; i < t.n; ++i) {
            const int d = (px[i] - f.x) * (px[i] - f.x) + (py[i] - f.y) * (py[i] - f.y);
            if (!used[i] && d < bd) {
                bd = d, best = i;
            }
        }
        if (best >= 0) {
            used[best] = true;
            f.x = px[best], f.y = py[best];
            continue;
        }
        lifted(c, targets, f, thumbs, now, in);
        f.on = false;
    }
    for (int i = 0; i < t.n; ++i) {  // the new ones
        if (used[i]) {
            continue;
        }
        int others = 0;
        for (const Finger &o : I.f) {
            others += (o.on && o.role != BUTTON && o.role != ROW) ? 1 : 0;
        }
        for (Finger &f : I.f) {
            if (f.on) {
                continue;
            }
            f = Finger{};
            f.on = true, f.sx = f.x = px[i], f.sy = f.y = py[i], f.t0 = now;
            if (targets.menu) {  // (a menu shows: every finger is its own, chosen on the lift)
                f.role = ROW;
                f.button = row_at(targets, px[i], py[i]);
            } else if ((f.button = button_at(c, targets, px[i], py[i])) >= 0) {
                f.role = BUTTON;
                if (tilt) {  // (the tilt steers: a button acts as it is pressed, no wait for the lift)
                    in.button = f.button, f.fired = true;
                }
            } else if (map) {
                f.role = LOOK;  // (the map up: every finger drags it)
            } else if (thumbs) {
                f.role = f.sy < TOP_BAND ? LOOK : f.sx < W / 2 ? STEER : PEDAL;
            } else if (others > 0) {
                f.role = EXTRA;  // (a second finger, one already driving: the action)
                in.action = true;
            } else {
                f.role = DRAG;
            }
            break;
        }
    }
    if (targets.menu) {
        return;  // (a menu shows: a finger down from before it drives the game again once it closes, if still down)
    }
    for (const Finger &f : I.f) {  // what the fingers down do
        if (!f.on || f.role == BUTTON || f.role == ROW) {
            continue;
        }
        if (f.x < W / 2) {
            in.left = true;
        } else {
            in.right = true;
        }
        switch (f.role) {
        case LOOK:
            look(f, in);
            break;
        case STEER:
            in.x = reach(f.x - f.sx, THUMB_REACH);
            break;
        case PEDAL:
            in.y = reach(f.sy - f.y, THUMB_REACH);
            break;
        case DRAG:
            if (tilt && (wants & WANT_DRAG_LOOK)) {  // (the tilt steers; the finger looks round)
                look(f, in);
            } else {  // (the finger wins over the tilt)
                in.x = reach(f.x - f.sx, DRAG_REACH), in.y = reach(f.sy - f.y, DRAG_REACH);
                in.absolute = false;
            }
            break;
        default:
            break;
        }
    }
}
}  // namespace

void level_tilt()
{
    I.level_now = true;
}

namespace input {
esp_err_t start(const Board &board)
{
    if (!board.read_touch && !board.read_motion) {
        ESP_LOGI(TAG, "no touch panel, no IMU: the game gets no input from the board");
        return ESP_OK;
    }
    I.read_touch = board.read_touch, I.read_motion = board.read_motion, I.ctx = board.ctx;
    axes(board.imu_map);
    if (spawn(reader, "lw_input", STACK, nullptr, CONFIG_LAMPWORK_ESP32_INPUT_PRIORITY, CONFIG_LAMPWORK_ESP32_INPUT_CORE, true) != pdPASS) {
        ESP_LOGE(TAG, "no memory for the input reader");
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "%s%s%s, read every %d ms", board.read_touch ? "touch" : "", board.read_touch && board.read_motion ? " and " : "",
             board.read_motion ? "IMU" : "", PERIOD_MS);
    return ESP_OK;
}

Input make(const Config &c, uint32_t wants, bool map, const Targets &targets, int64_t now)
{
    Input in;
    Touch t;
    float g[3];
    taskENTER_CRITICAL(&I.lock);
    t = I.pressed.n > I.fingers.n ? I.pressed : I.fingers;  // (a press already lifted: seen down now, up next time)
    I.pressed = Touch{};
    I.floor_n = t.n;
    const bool imu = I.motion_ok;
    g[0] = I.g[0], g[1] = I.g[1], g[2] = I.g[2];
    const float yaw = I.yaw;
    const bool shook = I.shook;
    I.yaw = 0, I.shook = false;
    taskEXIT_CRITICAL(&I.lock);
    const bool tilt = c.tilt && imu;
    if (tilt) {
        // pitch: 0 lying flat, 90 degrees standing up and on past it (a board held upright reads both ways);
        // roll: as a steering wheel
        const float pitch = atan2f(g[1], g[2]);
        const float roll = atan2f(g[0], sqrtf(g[1] * g[1] + g[2] * g[2]));
        if (I.level_now.exchange(false)) {
            I.pitch0 = pitch, I.roll0 = roll;
        }
        in.x = dead_zone((roll - I.roll0) / TILT_FULL, 0.03f);
        // (a game with pedals: they wait for about 3.5 degrees, so a hand at rest keeps a vehicle still)
        in.y = dead_zone(angle_diff(I.pitch0, pitch) / TILT_FULL * (c.tilt_flip ? -1.f : 1.f), (wants & WANT_PEDALS) ? 0.12f : 0.03f);
        in.absolute = true;
        in.turn = yaw;
    }
    if (shook && now >= I.shake_until) {
        in.shake = true;
        in.action = !(wants & WANT_NO_SHAKE) && !targets.menu;  // (behind a menu, a nudge but not the action)
        I.shake_until = now + SHAKE_WAIT_US;
    }
    fingers(c, targets, t, wants, tilt, map, now, in);
    const time_t secs = time(nullptr);
    if (secs > 1600000000) {  // (the board knows the date)
        in.day = uint32_t(secs / 86400);
    }
    return in;
}

uint32_t take_skipped()
{
    taskENTER_CRITICAL(&I.lock);
    const uint32_t n = I.skipped;
    I.skipped = 0;
    taskEXIT_CRITICAL(&I.lock);
    return n;
}
}  // namespace input
}  // namespace lampwork::esp32
