// SPDX-License-Identifier: Apache-2.0
// A minimal PNG writer (png.h). A PNG is a signature and chunks, each its length, type, data and a CRC-32. The image
// data (IDAT) is a zlib stream: a 2-byte header, deflate blocks, then an Adler-32 of the raw bytes. Stored blocks
// (no compression, up to 65535 bytes each) keep the writer short; a 240 x 240 frame is about 170 KB.
#include "png.h"

#include <stdio.h>

#include <vector>

namespace lampwork_play {

namespace {
uint32_t crc32(const uint8_t *p, size_t n, uint32_t crc = 0)
{
    crc = ~crc;
    for (size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

void put32(std::vector<uint8_t> &out, uint32_t v)
{
    const uint8_t b[4] = {uint8_t(v >> 24), uint8_t(v >> 16), uint8_t(v >> 8), uint8_t(v)};
    out.insert(out.end(), b, b + 4);
}

// A chunk: its length, then its type and data (which the CRC covers), then the CRC.
void chunk(std::vector<uint8_t> &out, const char *type, const std::vector<uint8_t> &data)
{
    put32(out, uint32_t(data.size()));
    const size_t start = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), data.begin(), data.end());
    put32(out, crc32(out.data() + start, out.size() - start));
}
}  // namespace

bool write_png(const char *path, const uint16_t *rgb565, int w, int h, int zoom)
{
    zoom = zoom < 1 ? 1 : zoom;
    const int zw = w * zoom, zh = h * zoom;
    // The raw image: each row a filter byte (0: none), then R, G, B per pixel. RGB565 is widened to 8 bits by
    // repeating its top bits, so white stays 255.
    std::vector<uint8_t> raw;
    raw.reserve(size_t(zh) * size_t(zw * 3 + 1));
    for (int y = 0; y < zh; ++y) {
        raw.push_back(0);
        for (int x = 0; x < zw; ++x) {
            const uint16_t c = rgb565[(y / zoom) * w + x / zoom];
            const int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
            raw.push_back(uint8_t(r << 3 | r >> 2));
            raw.push_back(uint8_t(g << 2 | g >> 4));
            raw.push_back(uint8_t(b << 3 | b >> 2));
        }
    }
    // The zlib stream: header 0x78 0x01 (deflate, a 32 KB window, no dictionary), stored blocks, Adler-32.
    // Each stored block: a byte saying whether it is the last, then its length and the length's complement (16 bits
    // each, low byte first), then the bytes.
    std::vector<uint8_t> z = {0x78, 0x01};
    size_t at = 0;
    do {
        const size_t n = raw.size() - at < 65535 ? raw.size() - at : 65535;
        const bool last = at + n == raw.size();
        const uint8_t head[5] = {uint8_t(last ? 1 : 0), uint8_t(n), uint8_t(n >> 8), uint8_t(~n), uint8_t(~n >> 8)};
        z.insert(z.end(), head, head + 5);
        z.insert(z.end(), raw.data() + at, raw.data() + at + n);
        at += n;
    } while (at < raw.size());
    uint32_t a = 1, b = 0;
    for (const uint8_t v : raw) {
        a = (a + v) % 65521, b = (b + a) % 65521;
    }
    put32(z, b << 16 | a);

    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> ihdr;
    put32(ihdr, uint32_t(zw));
    put32(ihdr, uint32_t(zh));
    const uint8_t rest[5] = {8, 2, 0, 0, 0};  // 8 bits a channel, RGB, deflate, the standard filters, not interlaced
    ihdr.insert(ihdr.end(), rest, rest + 5);
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});

    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    const bool ok = fwrite(png.data(), 1, png.size(), f) == png.size();
    return fclose(f) == 0 && ok;
}

}  // namespace lampwork_play
