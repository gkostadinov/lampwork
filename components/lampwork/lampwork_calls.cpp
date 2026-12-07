// SPDX-License-Identifier: Apache-2.0
// The rarer animals' calls (lampwork_audio.h's Call, from CALL_ELK on), as the effects' notes. Apart from
// lampwork_audio.cpp, which the build for the ESP32-S31 reference board maps whole into its scarce internal RAM: these
// stay out of it, and the mixer reads them a note at a time. An elk's bugle (a low grunt rising to a long whistle,
// falling away, then grunts), a lynx's yowl (rising and wavering, twice), a tortoise clambering (its shell knocking on
// stone) and drawing into its shell (a thump, a hiss).
#include "lampwork_audio.h"

namespace lampwork {

namespace {
#define NOTES const Mixer::Note
NOTES ELK[] = {{0, 0, 12, 40, 4}, {260, 420, 160, 55, 8}, {700, 1500, 260, 55, 0}, {1500, 1650, 520, 60, 6}, {1650, 1250, 220, 50, 6},
    {1250, 500, 180, 40, 0}, {0, 0, 160, 0, 0}, {220, 170, 110, 50, 8}, {0, 0, 90, 0, 0}, {210, 165, 100, 45, 8}, {0, 0, 90, 0, 0},
    {200, 160, 90, 38, 8}
};
NOTES LYNX[] = {{0, 0, 10, 30, 4}, {330, 480, 260, 50, 0}, {480, 520, 240, 55, 8}, {520, 440, 200, 52, 0}, {440, 500, 220, 50, 8},
    {500, 340, 380, 42, 0}, {0, 0, 220, 0, 0}, {360, 470, 220, 40, 8}, {470, 330, 300, 32, 0}
};
NOTES SHELL[] = {{0, 0, 10, 45, 4}, {300, 260, 40, 40, 3}, {0, 0, 90, 12, 1}, {0, 0, 90, 0, 0}, {0, 0, 8, 38, 4}, {320, 280, 35, 34, 3},
    {0, 0, 260, 0, 0}, {0, 0, 10, 42, 4}, {290, 250, 45, 36, 3}, {0, 0, 140, 0, 0}, {0, 0, 8, 30, 4}, {310, 270, 30, 26, 3}
};
NOTES HISS[] = {{0, 0, 20, 40, 2}, {0, 0, 40, 30, 1}, {0, 0, 300, 22, 1}, {0, 0, 200, 10, 1}};
#undef NOTES
}  // namespace

#define FX(notes) {notes, int(sizeof(notes) / sizeof(notes[0]))}
const Mixer::Effect Mixer::RARE_CALLS[CALL_COUNT - CALL_ELK] = {FX(ELK), FX(LYNX), FX(SHELL), FX(HISS)};
#undef FX

}  // namespace lampwork
