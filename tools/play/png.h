// SPDX-License-Identifier: Apache-2.0
// A minimal PNG writer for Lampwork's frames: 8-bit RGB, no compression (stored deflate blocks), no dependencies.
#pragma once

#include <stdint.h>

namespace lampwork_play {

// Writes a w x h RGB565 image (native byte order, row-major) to path as a PNG, each pixel scaled up by zoom (1 or
// more: a doubled frame as the reference board shows it). False when the file can't be written.
bool write_png(const char *path, const uint16_t *rgb565, int w, int h, int zoom = 1);

}  // namespace lampwork_play
