// SPDX-License-Identifier: Apache-2.0
// The examples by name, for the checks in tests/, the ESP32 apps (esp32/games, esp32/bench) and the desktop tools
// (example_game.cpp).
#pragma once

#include <memory>

#include "lampwork.h"

namespace lampwork_examples {

struct Example {
    const char *name;   // as the ESP32 apps and the desktop tools name it: "hello"
    const char *about;  // one line
    std::unique_ptr<lampwork::Game> (*make)();
};

extern const Example EXAMPLES[];
extern const int EXAMPLE_COUNT;

// The example of that name, or nullptr.
const Example *find(const char *name);

}  // namespace lampwork_examples
