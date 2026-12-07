// SPDX-License-Identifier: Apache-2.0
// A minimal PNG writer for the runner's captures: 8-bit RGB, no filtering, the image data in stored (uncompressed)
// deflate blocks with its CRC-32 and Adler-32 checks. Files are about as big as the pixels (3 bytes each), which is
// fine for a few captures a run and needs no zlib. Also the frame's pixels as RGB, upright and scaled.
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

namespace lampwork {
namespace runner {

// The PNG file for w x h pixels of 8-bit RGB (rgb: 3 * w * h bytes, rows top to bottom).
std::vector<uint8_t> png_encode(const uint8_t *rgb, int w, int h);
// The same written to path; false (and *error set) when it can't be.
bool png_write(const std::string &path, const uint8_t *rgb, int w, int h, std::string *error);

// CRC-32 (PNG's and zip's) and Adler-32 (zlib's), each continued from a previous value.
uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n);
uint32_t adler32(uint32_t adler, const uint8_t *p, size_t n);

// An RGB565 colour as 8-bit RGB (each channel's top bits repeated in its low bits: 0x1F is 255).
inline void rgb888(uint16_t c, uint8_t *out)
{
    const int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    out[0] = uint8_t(r << 3 | r >> 2), out[1] = uint8_t(g << 2 | g >> 4), out[2] = uint8_t(b << 3 | b >> 2);
}

// A frame (W x H RGB565; transposed: column-major) as upright 8-bit RGB, each pixel scale x scale (nearest
// neighbour). dim (0..32): every odd output row at dim/32 brightness, as a board shows a doubled frame's dimmed rows
// (32: none). out gets 3 * W * scale * H * scale bytes.
void frame_rgb(const uint16_t *frame, bool transposed, int scale, int dim, std::vector<uint8_t> *out);

}  // namespace runner
}  // namespace lampwork
