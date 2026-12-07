// SPDX-License-Identifier: Apache-2.0
// <id>_play's main, built into each game's player by lampwork_add_game() with the game's sources (player.cpp is the
// player itself).
#include "lampwork_game.h"
#include "runner.h"

// The CMake target's id and title (lampwork_add_game writes them into a source of their own).
extern const char lampwork_target_id[];
extern const char lampwork_target_title[];

int main(int argc, char **argv)
{
    lampwork::runner::GameInfo info;
    info.make = lampwork_new_game;
    info.id = lampwork_game_id(), info.title = lampwork_game_title();
    info.target_id = lampwork_target_id, info.target_title = lampwork_target_title;
    return lampwork::runner::play_main(argc, argv, info);
}
