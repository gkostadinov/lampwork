// SPDX-License-Identifier: Apache-2.0
// The bench's scenes (README.md): each example with a fixed seed and a scripted input, stepped 1/30 s of its time at
// a time for a set number of seconds, whatever the chip's speed, so every chip runs the same scenes. On the desktop,
// the runner plays each one from the script in its play line (examples/<name>/bench.script). The frames match the
// desktop's closely, not bit for bit: another compiler and libm, and -ffast-math, round the floats differently, and
// drive's 12 s of physics can drift.
//
// Bench is the game the runtime runs: it plays the scenes one after another (begin()), each through its own example,
// made anew. Plain C++17 with no ESP-IDF calls, so the scenes run the same on a desktop.
//
// Threads and memory: Bench is the game task's, as any game. begin() frees the scene before's example and makes the
// next one's (its allocations are the example's own); Bench itself holds only that and a few counters.
#pragma once

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <memory>

#include "examples.h"
#include "lampwork.h"

namespace bench {

constexpr int STEPS_PER_S = 30;
constexpr float DT = 1.f / STEPS_PER_S;  // each step's time, as the runner's

struct Scene {
    const char *example;  // its name in examples.h
    uint32_t seed;
    const char *input;    // none, ahead, back, left, right or weave (ahead, steering side to side: script() below)
    bool demo;            // the example plays itself (the runner's "mode demo")
    int seconds;          // of the game's time
    const char *play;     // the same run on the desktop, by the runner (after a desktop build of the checkout)
    int frames() const
    {
        return seconds * STEPS_PER_S;
    }
};

// Each example as its README shows it on the desktop.
inline const Scene SCENES[] = {
    {"hello", 1, "weave", false, 10, "build/examples/hello_run examples/hello/bench.script"},
    {"model", 1, "none", true, 8, "build/examples/model_run examples/model/bench.script"},
    {"drive", 1, "weave", false, 12, "build/examples/drive_run examples/drive/bench.script"},
};
constexpr int SCENE_COUNT = int(sizeof(SCENES) / sizeof(SCENES[0]));

// The scripted input at time t (false: a pattern it doesn't know: no input). The runner's weave hold makes weave's x
// the same way: sin(1.2 t), t the frame's time.
inline bool script(const char *pattern, float t, lampwork::Input *in)
{
    *in = lampwork::Input{};
    float x = 0, y = 0;
    if (strcmp(pattern, "none") == 0) {
    } else if (strcmp(pattern, "ahead") == 0) {
        y = 1;
    } else if (strcmp(pattern, "back") == 0) {
        y = -1;
    } else if (strcmp(pattern, "left") == 0 || strcmp(pattern, "right") == 0) {
        x = pattern[0] == 'l' ? -1.f : 1.f, y = 0.6f;
    } else if (strcmp(pattern, "weave") == 0) {
        x = sinf(t * 1.2f), y = 1;
    } else {
        return false;
    }
    in->x = x, in->y = y;
    return true;
}

// The scenes as one game: begin(0), then each turn a step of the scene's example, at DT and its scripted input,
// whatever dt and input the host passes. Once a scene has had all its frames (scene_done()), the host calls begin()
// for the next, or finish() to stand still on the last frame.
class Bench : public lampwork::Game {
public:
    // Scene i (0..SCENE_COUNT-1): the scene before's example freed, then this one's made and reset with its seed.
    // false: no such scene, or examples.h has no such example.
    bool begin(int i)
    {
        game_.reset();
        scene_ = -1, frame_ = 0, done_ = false;
        const lampwork_examples::Example *ex = i >= 0 && i < SCENE_COUNT ? lampwork_examples::find(SCENES[i].example) : nullptr;
        if (!ex) {
            return false;
        }
        game_ = ex->make();
        game_->reset(SCENES[i].seed, SCENES[i].demo);
        scene_ = i;
        return true;
    }
    // All done: the last frame stands still (still()), with a message saying so.
    void finish()
    {
        done_ = true;
    }
    int scene() const
    {
        return scene_;
    }
    // The scene's steps so far (its frames: a frame is drawn after each).
    int frame() const
    {
        return frame_;
    }
    bool scene_done() const
    {
        return scene_ >= 0 && frame_ >= SCENES[scene_].frames();
    }
    bool done() const
    {
        return done_;
    }

    void reset(uint32_t, bool) override {}  // (each scene resets its own example)
    void step(float, const lampwork::Input &) override
    {
        if (!game_ || done_ || scene_done()) {
            return;
        }
        lampwork::Input in;
        script(SCENES[scene_].input, float(frame_) * DT, &in);
        game_->step(DT, in);
        ++frame_;
        events_ |= game_->take_events();
        score_ = game_->score(), over_ = game_->over();
    }
    void render(uint16_t *frame) override
    {
        if (game_) {
            game_->render(frame);
        } else {
            memset(frame, 0, sizeof(uint16_t) * lampwork::W * lampwork::H);
        }
    }
    void hud(lampwork::Hud *out) const override
    {
        if (game_) {
            game_->hud(out);
        }
        if (done_) {  // (a message of its own: a number the example's own message doesn't have)
            snprintf(out->toast, sizeof out->toast, "Bench done: the results are on the console");
            out->toast_seq += 1;
        }
    }
    const char *ending() const override
    {
        return game_ ? game_->ending() : "";
    }
    bool transposed() const override
    {
        return game_ && game_->transposed();
    }
    uint32_t wants() const override
    {
        return game_ ? game_->wants() : 0;
    }
    const lampwork::Menu *menu() const override
    {
        return game_ ? game_->menu() : nullptr;
    }
    bool still() const override
    {
        return done_;
    }
    void profile(char *out, int capacity) override
    {
        if (game_) {
            game_->profile(out, capacity);
        } else if (capacity > 0) {
            out[0] = 0;
        }
    }

private:
    std::unique_ptr<lampwork::Game> game_;
    int scene_ = -1, frame_ = 0;
    bool done_ = false;
};

}  // namespace bench
