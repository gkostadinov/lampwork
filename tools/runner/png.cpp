// SPDX-License-Identifier: Apache-2.0
// The PNG writer (png.h): signature, IHDR, one IDAT holding a zlib stream of stored blocks, IEND.
#include "png.h"

#include <stdio.h>

#include "lampwork_common.h"

namespace lampwork {
namespace runner {

namespace {

struct CrcTable {
    uint32_t t[256];
    CrcTable()
    {
        for (uint32_t n = 0; n < 256; ++n) {
            uint32_t c = n;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            t[n] = c;
        }
    }
};

void put32(std::vector<uint8_t> &v, uint32_t x)  // big-endian, as PNG and zlib have it
{
    v.push_back(uint8_t(x >> 24)), v.push_back(uint8_t(x >> 16)), v.push_back(uint8_t(x >> 8)), v.push_back(uint8_t(x));
}

// A chunk: its length, type, data and the CRC of type and data.
void chunk(std::vector<uint8_t> &png, const char type[4], const std::vector<uint8_t> &data)
{
    put32(png, uint32_t(data.size()));
    const size_t start = png.size();
    png.insert(png.end(), type, type + 4);
    png.insert(png.end(), data.begin(), data.end());
    put32(png, crc32(0, png.data() + start, png.size() - start));
}

}  // namespace

uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    static const CrcTable table;
    uint32_t c = crc ^ 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c = table.t[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFu;
}

uint32_t adler32(uint32_t adler, const uint8_t *p, size_t n)
{
    uint32_t a = adler & 0xFFFF, b = adler >> 16;
    while (n > 0) {
        const size_t run = n < 5552 ? n : 5552;  // (the most bytes before b could pass 2^32)
        for (size_t i = 0; i < run; ++i) {
            a += p[i];
            b += a;
        }
        a %= 65521, b %= 65521;
        p += run, n -= run;
    }
    return b << 16 | a;
}

std::vector<uint8_t> png_encode(const uint8_t *rgb, int w, int h)
{
    // the raw image: each row a filter byte (0: none) then its pixels
    const size_t row = size_t(w) * 3;
    std::vector<uint8_t> raw;
    raw.reserve((row + 1) * size_t(h));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgb + size_t(y) * row, rgb + size_t(y + 1) * row);
    }
    // zlib: a header (deflate, 32 KB window, no dictionary, check bits), stored blocks of at most 65535 bytes
    // (each: final flag and type 00, then the length and its complement, little-endian), Adler-32
    std::vector<uint8_t> z;
    z.reserve(raw.size() + raw.size() / 65535 * 5 + 16);
    z.push_back(0x78), z.push_back(0x01);
    size_t at = 0;
    do {
        const size_t n = raw.size() - at < 65535 ? raw.size() - at : 65535;
        const bool last = at + n == raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(uint8_t(n)), z.push_back(uint8_t(n >> 8));
        z.push_back(uint8_t(~n)), z.push_back(uint8_t(~n >> 8));
        z.insert(z.end(), raw.data() + at, raw.data() + at + n);
        at += n;
    } while (at < raw.size());
    put32(z, adler32(1, raw.data(), raw.size()));

    static const uint8_t signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<uint8_t> png(signature, signature + 8);
    std::vector<uint8_t> ihdr;
    put32(ihdr, uint32_t(w)), put32(ihdr, uint32_t(h));
    ihdr.push_back(8);  // bits per channel
    ihdr.push_back(2);  // colour type: RGB
    ihdr.push_back(0), ihdr.push_back(0), ihdr.push_back(0);  // deflate, adaptive filtering, not interlaced
    chunk(png, "IHDR", ihdr);
    chunk(png, "IDAT", z);
    chunk(png, "IEND", {});
    return png;
}

bool png_write(const std::string &path, const uint8_t *rgb, int w, int h, std::string *error)
{
    const std::vector<uint8_t> png = png_encode(rgb, w, h);
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) {
        *error = "can't write " + path;
        return false;
    }
    const bool ok = fwrite(png.data(), 1, png.size(), f) == png.size();
    if (fclose(f) != 0 || !ok) {
        *error = "can't write " + path;
        return false;
    }
    return true;
}

void frame_rgb(const uint16_t *frame, bool transposed, int scale, int dim, std::vector<uint8_t> *out)
{
    const int ow = W * scale, oh = H * scale;
    out->resize(size_t(ow) * size_t(oh) * 3);
    uint8_t *p = out->data();
    for (int oy = 0; oy < oh; ++oy) {
        const int y = oy / scale;
        const bool dimmed = (oy & 1) && dim < 32;
        for (int x = 0; x < W; ++x) {
            uint16_t c = frame[at(x, y, transposed)];
            if (dimmed) {
                c = scale565(c, dim);
            }
            uint8_t px[3];
            rgb888(c, px);
            for (int k = 0; k < scale; ++k, p += 3) {
                p[0] = px[0], p[1] = px[1], p[2] = px[2];
            }
        }
    }
}

}  // namespace runner
}  // namespace lampwork
