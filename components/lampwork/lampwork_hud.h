// SPDX-License-Identifier: Apache-2.0
// Text for the frame: Lampwork's own bitmap font, drawn straight into a W x H RGB565 frame (row-major, or
// column-major for a transposed game), so every host shows the same words in the same pixels.
//
// Two faces of one design: a small one (capitals 5 x 7 pixels in a 6 x 9 cell, descenders below), crisp at 1:1 on a
// 240-pixel frame, and a large one (the small face at twice the size, its diagonals smoothed) for scores and titles.
// Printable ASCII, a middle dot, a degree sign and an ellipsis; text is UTF-8, other characters show as a small box.
// Words can wear an outline or a shadow, so they read over any scene; boxes wrap at spaces and end a cut line with an
// ellipsis. Nothing is allocated and the font's tables are made at compile time.
#pragma once

#include <stdint.h>

#include "lampwork.h"

namespace lampwork {

// Where drawing goes: the frame (W x H RGB565 in native byte order; transposed: column-major, x * H + y) and a clip
// rectangle that nothing drawn leaves (x0, y0 included, x1, y1 not).
struct Canvas {
    uint16_t *frame = nullptr;
    bool transposed = false;
    int x0 = 0, y0 = 0, x1 = W, y1 = H;
    Canvas() = default;
    Canvas(uint16_t *f, bool t) : frame(f), transposed(t) {}
    // The same frame clipped further, to the rectangle x, y, w, h as well.
    Canvas clipped(int x, int y, int w, int h) const
    {
        Canvas c = *this;
        c.x0 = x > x0 ? x : x0, c.y0 = y > y0 ? y : y0;
        c.x1 = x + w < x1 ? x + w : x1, c.y1 = y + h < y1 ? y + h : y1;
        return c;
    }
};

enum TextFace : uint8_t {
    TEXT_SMALL,  // capitals 5 x 7 in a 6 x 9 cell; lines 10 pixels apart
    TEXT_LARGE,  // twice that: capitals 10 x 14 in a 12 x 18 cell; lines 20 apart
};
enum TextAlign : uint8_t { TEXT_LEFT, TEXT_CENTER, TEXT_RIGHT };
enum TextEdge : uint8_t {
    TEXT_PLAIN,    // the letters alone
    TEXT_SHADOW,   // a shadow one pixel down and right
    TEXT_OUTLINE,  // a ring one pixel wide all round (the default: reads over anything)
};

// How words are drawn: their colour and their edge's (RGB565), and how solid they are (0 none .. 32 solid; between,
// mixed over what is there).
struct TextInk {
    uint16_t color = 0xFFFF, edge_color = 0;
    TextEdge edge = TEXT_OUTLINE;
    uint8_t alpha = 32;
};

// A face's cell height (from the top of a capital to the bottom of a descender), its capitals' height and the
// distance from one line's top to the next's, in pixels.
inline int text_cell(TextFace face)
{
    return face == TEXT_LARGE ? 18 : 9;
}
inline int text_cap(TextFace face)
{
    return face == TEXT_LARGE ? 14 : 7;
}
inline int text_pitch(TextFace face)
{
    return face == TEXT_LARGE ? 20 : 10;
}

// The width of s in pixels (its first len bytes; -1: up to its end or a newline), edges not counted.
int text_width(TextFace face, const char *s, int len = -1);
// Draws s on one line (up to len bytes, or its end or a newline), the top of its cell at y and its left at x; returns
// the x just after it. An edge reaches one pixel further on each side.
int draw_text(const Canvas &c, TextFace face, int x, int y, const char *s, const TextInk &ink, int len = -1);
// The same, ending with an ellipsis when s is wider than width (cut at a character); returns the width drawn.
int draw_text_fit(const Canvas &c, TextFace face, int x, int y, int width, TextAlign align, const char *s, const TextInk &ink);
// How many lines s takes wrapped at spaces (and at its newlines) in width pixels, at most max_lines; *widest (if
// given) gets the widest line's width. A word wider than a line is broken where it reaches the edge.
int text_lines(TextFace face, const char *s, int width, int max_lines, int *widest = nullptr);
// Draws s wrapped as text_lines() has it, each line aligned in the box from x to x + width, the first line's top at y,
// and the last line ending with an ellipsis when s is cut short; returns the number of lines drawn.
int draw_text_box(const Canvas &c, TextFace face, int x, int y, int width, int max_lines, TextAlign align, const char *s, const TextInk &ink);

}  // namespace lampwork
