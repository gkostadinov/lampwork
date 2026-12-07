// SPDX-License-Identifier: Apache-2.0
// The examples by name, for tools/play and the checks in tests/.
#pragma once

#include <memory>

#include "lampwork.h"

namespace lampwork_examples {

struct Example {
    const char *name;   // as tools/play takes it: "hello"
    const char *about;  // one line
    std::unique_ptr<lampwork::Game> (*make)();
};

extern const Example EXAMPLES[];
extern const int EXAMPLE_COUNT;

// The example of that name, or nullptr.
const Example *find(const char *name);

}  // namespace lampwork_examples
