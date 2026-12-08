// SPDX-License-Identifier: Apache-2.0
// An example named to the desktop tools: examples/CMakeLists.txt builds this file into each example's <name>_run (the
// headless runner) and <name>_play (a window), with LAMPWORK_EXAMPLE its name in examples.h. It defines what
// LAMPWORK_GAME (lampwork_game.h) would, from the example's make function: the examples' classes stay inside their
// own sources, which a board's app builds too.
#include <stdio.h>
#include <stdlib.h>

#include "examples.h"
#include "lampwork_game.h"

#ifndef LAMPWORK_EXAMPLE
#error "LAMPWORK_EXAMPLE names the example (examples/CMakeLists.txt sets it)"
#endif

lampwork::Game *lampwork_new_game()
{
    const lampwork_examples::Example *example = lampwork_examples::find(LAMPWORK_EXAMPLE);
    if (!example) {
        fprintf(stderr, "examples.h has no example \"%s\"\n", LAMPWORK_EXAMPLE);
        abort();
    }
    return example->make().release();
}

const char *lampwork_game_id()
{
    return LAMPWORK_EXAMPLE;
}

const char *lampwork_game_title()
{
    return LAMPWORK_EXAMPLE;
}
