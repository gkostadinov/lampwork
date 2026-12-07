// SPDX-License-Identifier: Apache-2.0
// The examples by name (examples.h).
#include "examples.h"

#include <string.h>

#include "drive.h"
#include "hello.h"
#include "model.h"

namespace lampwork_examples {

const Example EXAMPLES[] = {
    {"hello", "the smallest complete scene: sky, hills in the haze, a flying camera", make_hello},
    {"model", "a cottage built from parts, with printed-on detail and an outline, turning in the sun", make_model},
    {"drive", "a four-wheel vehicle on open land: dust, tracks, a chase camera and engine sound", make_drive},
};
const int EXAMPLE_COUNT = int(sizeof(EXAMPLES) / sizeof(EXAMPLES[0]));

const Example *find(const char *name)
{
    for (const Example &e : EXAMPLES) {
        if (strcmp(e.name, name) == 0) {
            return &e;
        }
    }
    return nullptr;
}

}  // namespace lampwork_examples
