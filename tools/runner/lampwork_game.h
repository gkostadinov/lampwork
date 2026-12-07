// SPDX-License-Identifier: Apache-2.0
// Naming a game to Lampwork's desktop tools: the headless runner (<id>_run), the player (<id>_play) and the checks.
// One line in one of the game's .cpp files, after its class and outside any namespace:
//
//     #include "lampwork_game.h"
//     ...
//     LAMPWORK_GAME(MarbleHill, "marble", "Marble Hill");
//
// and in CMake, with the same id (cmake/LampworkGame.cmake):
//
//     lampwork_add_game(marble SOURCES marble.cpp)
//
// The macro defines lampwork_new_game(), which returns a new game each call (the caller deletes it; checks compare
// fresh objects, so a game keeps no state outside its object), and the game's id and title. The id is lower-case
// letters, digits and '_', starting with a letter; the title is what people see. A board's app uses neither: it makes
// its game object its own way.
#pragma once

#include <type_traits>

#include "lampwork.h"

// Defined by LAMPWORK_GAME.
lampwork::Game *lampwork_new_game();
const char *lampwork_game_id();
const char *lampwork_game_title();

#define LAMPWORK_GAME(Class, id, title)                                                                                 \
    lampwork::Game *lampwork_new_game()                                                                                 \
    {                                                                                                                   \
        return new Class();                                                                                             \
    }                                                                                                                   \
    const char *lampwork_game_id()                                                                                      \
    {                                                                                                                   \
        return id;                                                                                                      \
    }                                                                                                                   \
    const char *lampwork_game_title()                                                                                   \
    {                                                                                                                   \
        return title;                                                                                                   \
    }                                                                                                                   \
    static_assert(std::is_base_of<lampwork::Game, Class>::value, "LAMPWORK_GAME: " #Class " is not a lampwork::Game")
