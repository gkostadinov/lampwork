// SPDX-License-Identifier: Apache-2.0
// lampwork-play: runs one of the examples headless at a fixed step of 1/30 s, writes a frame as a PNG every few
// seconds and prints a one-line summary with the average time a step and a render took. The frames are the game's
// own: the HUD is the host's, and is not drawn. The clock (lampwork::clock_us) is left unset, so a run with the same
// options draws the same frames every time.
//
//   lampwork-play <example> [--seconds S] [--every K] [--input P] [--seed N] [--demo] [--zoom Z] [--out PREFIX]
//   lampwork-play --list
//
// --input: none (the default), ahead, back, left, right, weave (ahead, steering from side to side), or two numbers
// "x,y" held all the way (Input::x and Input::y, -1..1). --demo: the example plays itself (Game::reset's demo).
// --every 0 writes no frames. The PNGs are PREFIX-00.png, PREFIX-01.png and so on (PREFIX: the example's name).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

#include "examples.h"
#include "png.h"

namespace {
int64_t now_us()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The input at time t for a pattern (false: not a pattern this knows).
bool pattern(const char *p, float t, lampwork::Input *in)
{
    *in = lampwork::Input{};
    float x = 0, y = 0;
    if (strcmp(p, "none") == 0) {
    } else if (strcmp(p, "ahead") == 0) {
        y = 1;
    } else if (strcmp(p, "back") == 0) {
        y = -1;
    } else if (strcmp(p, "left") == 0 || strcmp(p, "right") == 0) {
        x = p[0] == 'l' ? -1.f : 1.f, y = 0.6f;
    } else if (strcmp(p, "weave") == 0) {
        x = sinf(t * 1.2f), y = 1;
    } else if (sscanf(p, "%f,%f", &x, &y) != 2) {
        return false;
    }
    in->x = x < -1 ? -1 : x > 1 ? 1 : x;
    in->y = y < -1 ? -1 : y > 1 ? 1 : y;
    return true;
}

int usage()
{
    fprintf(stderr, "usage: lampwork-play <example> [--seconds S] [--every K] [--input P] [--seed N] [--demo] [--zoom Z] [--out PREFIX]\n"
            "       lampwork-play --list\n");
    return 2;
}
}  // namespace

int main(int argc, char **argv)
{
    using namespace lampwork_examples;
    if (argc < 2) {
        return usage();
    }
    if (strcmp(argv[1], "--list") == 0) {
        for (int i = 0; i < EXAMPLE_COUNT; ++i) {
            printf("%-8s %s\n", EXAMPLES[i].name, EXAMPLES[i].about);
        }
        return 0;
    }
    const Example *ex = find(argv[1]);
    if (!ex) {
        fprintf(stderr, "lampwork-play: no example \"%s\" (--list shows them)\n", argv[1]);
        return 2;
    }
    float seconds = 10, every = 2;
    const char *input = "none";
    uint32_t seed = 1;
    bool demo = false;
    int zoom = 1;
    std::string out = ex->name;
    for (int i = 2; i < argc; ++i) {
        const bool more = i + 1 < argc;
        if (strcmp(argv[i], "--demo") == 0) {
            demo = true;
        } else if (strcmp(argv[i], "--seconds") == 0 && more) {
            seconds = float(atof(argv[++i]));
        } else if (strcmp(argv[i], "--every") == 0 && more) {
            every = float(atof(argv[++i]));
        } else if (strcmp(argv[i], "--input") == 0 && more) {
            input = argv[++i];
        } else if (strcmp(argv[i], "--seed") == 0 && more) {
            seed = uint32_t(strtoul(argv[++i], nullptr, 10));
        } else if (strcmp(argv[i], "--zoom") == 0 && more) {
            zoom = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--out") == 0 && more) {
            out = argv[++i];
        } else {
            return usage();
        }
    }
    lampwork::Input in;
    if (!pattern(input, 0, &in)) {
        fprintf(stderr, "lampwork-play: no input pattern \"%s\"\n", input);
        return 2;
    }

    auto game = ex->make();
    game->reset(seed, demo);
    // The frame: W x H RGB565, 4-byte aligned (a vector's storage is aligned for any fundamental type).
    std::vector<uint16_t> frame(size_t(lampwork::W) * lampwork::H);
    const float dt = 1.f / 30;
    const int steps = std::max(1, int(seconds * 30 + 0.5f)), shot_every = every > 0 ? std::max(1, int(every * 30 + 0.5f)) : 0;
    int64_t step_us = 0, render_us = 0, render_max = 0;
    int shots = 0, failed = 0;
    for (int n = 0; n < steps; ++n) {
        pattern(input, float(n) * dt, &in);
        const int64_t a = now_us();
        game->step(dt, in);
        const int64_t b = now_us();
        game->render(frame.data());
        const int64_t c = now_us();
        step_us += b - a, render_us += c - b, render_max = std::max(render_max, c - b);
        if (shot_every && n % shot_every == 0) {
            char name[1024];
            snprintf(name, sizeof name, "%s-%02d.png", out.c_str(), shots++);
            if (!lampwork_play::write_png(name, frame.data(), lampwork::W, lampwork::H, zoom)) {
                fprintf(stderr, "lampwork-play: can't write %s\n", name);
                ++failed;
            }
        }
    }
    lampwork::Hud hud;
    game->hud(&hud);
    printf("%s: %d steps (%.1f s) at %dx%d; step %.3f ms, render %.3f ms on average (at most %.3f); %d frames written; \"%s\"\n",
           ex->name, steps, double(steps) * dt, lampwork::W, lampwork::H, double(step_us) / steps / 1000, double(render_us) / steps / 1000,
           double(render_max) / 1000, shots - failed, hud.line);
    return failed ? 1 : 0;
}
