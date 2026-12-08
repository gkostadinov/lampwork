// SPDX-License-Identifier: Apache-2.0
// <id>_play (runner.h): the game in an SDL2 window, for people trying it on a desktop. The frame is shown scaled up
// (2x, 3x or 4x) with the default HUD drawn into it by HudPainter, as a board shows it, at 30 frames a second with a
// fixed dt of 1/30 s. Keys stand in for a board's tilt and touch (KEYS below, printed at the start); a mouse click is
// a tap, hit-tested through the HUD as a board's host does. No sound yet.
#define SDL_MAIN_HANDLED
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <memory>
#include <string>
#include <vector>

#include "lampwork_common.h"
#include "lampwork_hud.h"
#include "png.h"
#include "runner.h"

namespace lampwork {
namespace runner {

namespace {

constexpr float DT = 1.0f / 30;
constexpr float TURN = 0.06f;  // radians a step while Q or E is held
constexpr int DIM_ROWS = 26;   // the dimmed rows' brightness in 32nds (a board's ribbed look)

const char *const KEYS =
    "keys:\n"
    "  arrows, WASD         steer: x left and right, y up (forward) and down\n"
    "  Q, E                 turn left, right\n"
    "  space                the action\n"
    "  Z or left shift      left held  (the module's left pedal, for a game that wants pedals)\n"
    "  X or right shift     right held (its right pedal)\n"
    "  K                    a shake\n"
    "  T                    tilt on or off: x and y as a held tilt (Input::absolute) rather than a push\n"
    "  1-4                  the HUD's buttons; with a menu open, 1-6 its rows, 0 or backspace closes it\n"
    "  mouse click          a tap: a menu's row, a HUD button, else the game's tap\n"
    "  F2, F3, F4           2x, 3x, 4x (- and = smaller, larger)\n"
    "  L                    dimmed rows on or off, as a board shows a doubled frame\n"
    "  P pause, R a new run, F12 a screenshot (PNG), Esc quit\n";

const char *const USAGE =
    "usage: %s [--seed N] [--level 0-2] [--demo | --bot] [--scale 2-4] [--dim] [--frames N] [--shot FILE]\n"
    "  --demo      the title demo (it plays itself)\n"
    "  --bot       the game's pilot plays a real run\n"
    "  --frames N  quit after N frames (with --shot FILE: a screenshot of the last)\n";

struct Options {
    uint32_t seed = 1;
    int level = 1, scale = 3, frames = 0;
    bool demo = false, bot = false, dim = false;
    std::string shot;
};

bool parse(int argc, char **argv, Options *o, bool *help)
{
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--help" || a == "-h") {
            *help = true;
        } else if (a == "--seed" && more) {
            o->seed = uint32_t(strtoul(argv[++i], nullptr, 0));
        } else if (a == "--level" && more) {
            o->level = atoi(argv[++i]);
            if (o->level < 0 || o->level > 2) {
                return false;
            }
        } else if (a == "--scale" && more) {
            o->scale = atoi(argv[++i]);
            if (o->scale < 2 || o->scale > 4) {
                return false;
            }
        } else if (a == "--frames" && more) {
            o->frames = atoi(argv[++i]);
        } else if (a == "--shot" && more) {
            o->shot = argv[++i];
        } else if (a == "--demo") {
            o->demo = true;
        } else if (a == "--bot") {
            o->bot = true;
        } else if (a == "--dim") {
            o->dim = true;
        } else {
            return false;
        }
    }
    return !(o->demo && o->bot);
}

// One-frame input waiting for the next step.
struct Pending {
    bool action = false, shake = false;
    int button = -1, choice = -1, tap_x = -1, tap_y = -1;
};

class Player {
public:
    Player(const GameInfo &info, const Options &o) : info_(info), o_(o), game_(info.make()) {}
    ~Player();
    bool open();
    int loop();

private:
    void new_run();
    void key(const SDL_KeyboardEvent &k);
    Input input();
    void step();
    void show();
    void overlay(const char *title, const char *line1, const char *line2);
    void screenshot(const std::string &file);

    const GameInfo &info_;
    Options o_;
    std::unique_ptr<Game> game_;
    HudPainter painter_;
    Hud hud_;
    SDL_Window *window_ = nullptr;
    SDL_Renderer *renderer_ = nullptr;
    SDL_Texture *texture_ = nullptr;
    std::vector<uint16_t> frame_ = std::vector<uint16_t>(size_t(W) * H), shown_ = frame_, upright_ = frame_;
    Pending pending_;
    bool quit_ = false, paused_ = false, tilt_ = false, menu_open_ = false, over_said_ = false;
    int frames_ = 0, shots_ = 0;
    uint32_t toast_seq_ = 0;
};

Player::~Player()
{
    if (texture_) {
        SDL_DestroyTexture(texture_);
    }
    if (renderer_) {
        SDL_DestroyRenderer(renderer_);
    }
    if (window_) {
        SDL_DestroyWindow(window_);
    }
    SDL_Quit();
}

bool Player::open()
{
    SDL_SetMainReady();
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        fprintf(stderr, "can't start SDL's video: %s\n", SDL_GetError());
        return false;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");  // nearest neighbour: whole pixels, as on a board
    const std::string title = std::string(info_.shown_title()) + " - Lampwork";
    window_ = SDL_CreateWindow(title.c_str(), SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, W * o_.scale, H * o_.scale, 0);
    if (!window_) {
        fprintf(stderr, "can't open a window: %s\n", SDL_GetError());
        return false;
    }
    renderer_ = SDL_CreateRenderer(window_, -1, 0);
    if (!renderer_) {
        fprintf(stderr, "can't draw in the window: %s\n", SDL_GetError());
        return false;
    }
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, W, H);
    if (!texture_) {
        fprintf(stderr, "can't make the frame's texture: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

void Player::new_run()
{
    if (o_.bot) {
        game_->set_bot(true);
    }
    game_->reset(o_.seed, o_.demo);
    painter_.reset();
    pending_ = Pending();
    over_said_ = false, menu_open_ = false;
    printf("%s, seed %u, %s\n", info_.shown_title(), unsigned(o_.seed), o_.demo ? "the title demo" : o_.bot ? "its pilot playing" : "playing");
}

void Player::key(const SDL_KeyboardEvent &k)
{
    if (k.repeat) {
        return;
    }
    const SDL_Keycode c = k.keysym.sym;
    if (c == SDLK_ESCAPE) {
        quit_ = true;
    } else if (c == SDLK_SPACE) {
        pending_.action = true;
    } else if (c == SDLK_k) {
        pending_.shake = true;
    } else if (c == SDLK_t) {
        tilt_ = !tilt_;
        printf("tilt %s\n", tilt_ ? "on: x and y held as a tilt" : "off: x and y a push");
    } else if (c == SDLK_p) {
        paused_ = !paused_;
    } else if (c == SDLK_r) {
        new_run();
    } else if (c == SDLK_l) {
        o_.dim = !o_.dim;
    } else if (c == SDLK_F2 || c == SDLK_F3 || c == SDLK_F4) {
        o_.scale = c == SDLK_F2 ? 2 : c == SDLK_F3 ? 3 : 4;
        SDL_SetWindowSize(window_, W * o_.scale, H * o_.scale);
    } else if (c == SDLK_MINUS || c == SDLK_KP_MINUS || c == SDLK_EQUALS || c == SDLK_PLUS || c == SDLK_KP_PLUS) {
        const bool smaller = c == SDLK_MINUS || c == SDLK_KP_MINUS;
        o_.scale = smaller ? (o_.scale > 2 ? o_.scale - 1 : 2) : (o_.scale < 4 ? o_.scale + 1 : 4);
        SDL_SetWindowSize(window_, W * o_.scale, H * o_.scale);
    } else if (c == SDLK_F12) {
        char name[64];
        snprintf(name, sizeof name, "%s-%03d.png", info_.id, ++shots_);
        screenshot(name);
    } else if (menu_open_ && (c == SDLK_0 || c == SDLK_BACKSPACE)) {
        pending_.choice = -2;
    } else if (c >= SDLK_1 && c <= SDLK_6) {
        const int n = int(c - SDLK_1);
        if (menu_open_) {
            pending_.choice = n;
        } else if (n < HUD_BUTTONS) {
            pending_.button = n;
        }
    }
}

Input Player::input()
{
    const Uint8 *k = SDL_GetKeyboardState(nullptr);
    Input in;
    in.level = uint8_t(o_.level);
    in.x = float((k[SDL_SCANCODE_RIGHT] || k[SDL_SCANCODE_D]) - (k[SDL_SCANCODE_LEFT] || k[SDL_SCANCODE_A]));
    in.y = float((k[SDL_SCANCODE_UP] || k[SDL_SCANCODE_W]) - (k[SDL_SCANCODE_DOWN] || k[SDL_SCANCODE_S]));
    in.turn = TURN * float(k[SDL_SCANCODE_E] - k[SDL_SCANCODE_Q]);
    in.absolute = tilt_;
    const bool left = k[SDL_SCANCODE_Z] || k[SDL_SCANCODE_LSHIFT], right = k[SDL_SCANCODE_X] || k[SDL_SCANCODE_RSHIFT];
    if (game_->wants() & WANT_PEDALS) {
        in.module = true, in.module_left = left, in.module_right = right;
    } else {
        in.left = left, in.right = right;
    }
    in.action = pending_.action;
    in.shake = pending_.shake;
    if (pending_.shake && !(game_->wants() & WANT_NO_SHAKE)) {
        in.action = true;
    }
    in.button = pending_.button, in.choice = pending_.choice;
    if (pending_.tap_x >= 0) {
        // a click, as a board's host takes a tap (lampwork_hud.h)
        const int x = pending_.tap_x, y = pending_.tap_y;
        if (menu_open_) {
            const int r = painter_.menu_row_at(x, y);
            if (r != -1) {
                in.choice = r;
            }
        } else if (painter_.button_at(x, y) >= 0) {
            in.button = painter_.button_at(x, y);
        } else {
            in.tap_x = x, in.tap_y = y;
            in.action = in.action || !(game_->wants() & WANT_TWO_THUMBS) || y < H * 130 / 480;
        }
    }
    pending_ = Pending();
    return in;
}

void Player::step()
{
    game_->step(DT, input());
    game_->take_events();
    game_->render(frame_.data());
    hud_ = Hud();
    game_->hud(&hud_);
    const Menu *menu = game_->menu();
    shown_ = frame_;
    painter_.draw(shown_.data(), game_->transposed(), hud_, menu, DT);
    menu_open_ = menu && menu->open;
    if (hud_.toast_seq != toast_seq_ && hud_.toast[0]) {
        printf("[%.1fs] %.96s\n", double(frames_) * double(DT), hud_.toast);
    }
    toast_seq_ = hud_.toast_seq;
    if (game_->over() && !over_said_) {
        const char *ending = game_->ending();
        printf("over: %s (score %d); R plays again\n", ending ? ending : "", game_->score());
        over_said_ = true;
    }
}

// A card over the frame for the player's own states (paused, the game over).
void Player::overlay(const char *title, const char *line1, const char *line2)
{
    for (uint16_t &p : upright_) {
        p = uint16_t((p >> 1) & 0x7BEF);
    }
    const Canvas c(upright_.data(), false);
    TextInk ink;
    const int y = H / 2 - 30;
    draw_text_fit(c, TEXT_LARGE, 8, y, W - 16, TEXT_CENTER, title, ink);
    ink.color = 0xC618;
    draw_text_box(c, TEXT_SMALL, 16, y + 26, W - 32, 3, TEXT_CENTER, line1, ink);
    draw_text_fit(c, TEXT_SMALL, 8, y + 60, W - 16, TEXT_CENTER, line2, ink);
}

void Player::show()
{
    // the frame upright (row-major), with the player's own card over it when paused or over
    const bool transposed = game_->transposed();
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            upright_[size_t(y) * W + size_t(x)] = shown_[size_t(at(x, y, transposed))];
        }
    }
    if (game_->over()) {
        const char *ending = game_->ending();
        const std::string score = "Score " + std::to_string(game_->score()) + " \xC2\xB7 R plays again";
        overlay("Game over", ending ? ending : "", score.c_str());
    } else if (paused_) {
        overlay("Paused", "P goes on", "");
    }
    SDL_UpdateTexture(texture_, nullptr, upright_.data(), W * 2);
    SDL_RenderClear(renderer_);
    SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
    if (o_.dim) {
        // a board doubles each frame row and shows the second darker; at 3x and 4x the lower rows of each
        std::vector<SDL_Rect> rows;
        for (int y = 0; y < H * o_.scale; ++y) {
            if (y % o_.scale >= (o_.scale + 1) / 2) {
                rows.push_back(SDL_Rect{0, y, W * o_.scale, 1});
            }
        }
        SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);
        SDL_SetRenderDrawColor(renderer_, 0, 0, 0, Uint8(255 * (32 - DIM_ROWS) / 32));
        SDL_RenderFillRects(renderer_, rows.data(), int(rows.size()));
    }
    SDL_RenderPresent(renderer_);
}

// The frame doubled with its HUD (and the dimmed rows when on): what a board's panel shows.
void Player::screenshot(const std::string &file)
{
    std::vector<uint8_t> rgb;
    frame_rgb(upright_.data(), false, 2, o_.dim ? DIM_ROWS : 32, &rgb);
    std::string error;
    if (png_write(file, rgb.data(), 2 * W, 2 * H, &error)) {
        printf("screenshot: %s\n", file.c_str());
    } else {
        fprintf(stderr, "%s\n", error.c_str());
    }
}

int Player::loop()
{
    fputs(KEYS, stdout);
    new_run();
    const Uint64 tick = SDL_GetPerformanceFrequency() / 30;
    Uint64 next = SDL_GetPerformanceCounter();
    while (!quit_) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) {
                quit_ = true;
            } else if (e.type == SDL_KEYDOWN) {
                key(e.key);
            } else if (e.type == SDL_MOUSEBUTTONDOWN && e.button.button == SDL_BUTTON_LEFT) {
                const int x = e.button.x / o_.scale, y = e.button.y / o_.scale;
                if (x >= 0 && x < W && y >= 0 && y < H) {
                    pending_.tap_x = x, pending_.tap_y = y;
                }
            }
        }
        if (!paused_ && !game_->over()) {
            step();
        } else {
            pending_ = Pending();
        }
        show();
        ++frames_;
        if (o_.frames > 0 && frames_ >= o_.frames) {
            quit_ = true;
        }
        // 30 frames a second: wait for the next tick, or start at once when behind
        next += tick;
        const Uint64 now = SDL_GetPerformanceCounter();
        if (now < next) {
            SDL_Delay(Uint32((next - now) * 1000 / SDL_GetPerformanceFrequency()));
        } else {
            next = now;
        }
    }
    if (!o_.shot.empty()) {
        screenshot(o_.shot);
    }
    return 0;
}

}  // namespace

int play_main(int argc, char **argv, const GameInfo &info)
{
    Options o;
    bool help = false;
    const char *me = argc > 0 ? argv[0] : "play";
    if (!parse(argc, argv, &o, &help)) {
        fprintf(stderr, USAGE, me);
        return 2;
    }
    if (help) {
        printf(USAGE, me);
        fputs(KEYS, stdout);
        return 0;
    }
#ifdef _WIN32
    setvbuf(stdout, nullptr, _IONBF, 0);  // (Windows has no line buffering: _IOLBF is full buffering there)
#else
    setvbuf(stdout, nullptr, _IOLBF, BUFSIZ);
#endif
    Player p(info, o);
    if (!p.open()) {
        return 1;
    }
    return p.loop();
}

}  // namespace runner
}  // namespace lampwork
