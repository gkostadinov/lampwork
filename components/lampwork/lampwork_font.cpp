// SPDX-License-Identifier: Apache-2.0
// Lampwork's bitmap font (lampwork_hud.h): the glyphs, drawn here as pictures and packed into tables at compile time,
// and the text drawing, measuring and wrapping on them.
#include "lampwork_hud.h"

#include "lampwork_common.h"

namespace lampwork {

namespace {

// ---- the glyphs ---------------------------------------------------------------------------------
// Each glyph is 5 columns by 9 rows ('#' lit): capitals and digits fill rows 0..6, a lowercase letter's body rows
// 2..6, descenders rows 7..8. A glyph starts at its left column and is as wide as its rightmost lit column (the space:
// 3); one blank column follows each. Twelve glyphs to a band, a space between them; bands in character order:
// printable ASCII from the space, then a middle dot, a degree sign, an ellipsis and the box for anything else. The
// zero has a dot in it, so it is never taken for an O.
constexpr int BAND = 12, ROWS = 9, COLS = 5;
constexpr const char *SHEET[][ROWS] = {
    {
        // space ! " # $ % & ' ( ) * +
        "..... #.... #.#.. .#.#. ..#.. ##... .##.. #.... .#... #.... ..... .....",
        "..... #.... #.#.. .#.#. .#### ##..# #..#. #.... #.... .#... ..#.. ..#..",
        "..... #.... ..... ##### #.#.. ...#. #.#.. ..... #.... .#... #.#.# ..#..",
        "..... #.... ..... .#.#. .###. ..#.. .#... ..... #.... .#... .###. #####",
        "..... #.... ..... ##### ..#.# .#... #.#.# ..... #.... .#... #.#.# ..#..",
        "..... ..... ..... .#.#. ####. #..## #..#. ..... #.... .#... ..#.. ..#..",
        "..... #.... ..... .#.#. ..#.. ...## .##.# ..... .#... #.... ..... .....",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
    },
    {
        // , - . / 0 1 2 3 4 5 6 7
        "..... ..... ..... ....# .###. ..#.. .###. .###. ...#. ##### ..##. #####",
        "..... ..... ..... ....# #...# .##.. #...# #...# ..##. #.... .#... ....#",
        "..... ..... ..... ...#. #...# #.#.. ....# ....# .#.#. ####. #.... ...#.",
        "..... ####. ..... ..#.. #.#.# ..#.. ...#. ..##. #..#. ....# ####. ..#..",
        "..... ..... ..... .#... #...# ..#.. ..#.. ....# ##### ....# #...# ..#..",
        ".#... ..... ..... #.... #...# ..#.. .#... #...# ...#. #...# #...# ..#..",
        ".#... ..... #.... #.... .###. ##### ##### .###. ...#. .###. .###. ..#..",
        "#.... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
    },
    {
        // 8 9 : ; < = > ? @ A B C
        ".###. .###. ..... ..... ..... ..... ..... .###. .###. .###. ####. .###.",
        "#...# #...# ..... ..... ..#.. ..... #.... #...# #...# #...# #...# #...#",
        "#...# #...# #.... .#... .#... ####. .#... ....# #.### #...# #...# #....",
        ".###. .#### ..... ..... #.... ..... ..#.. ...#. #.#.# ##### ####. #....",
        "#...# ....# ..... ..... .#... ####. .#... ..#.. #.### #...# #...# #....",
        "#...# ...#. #.... .#... ..#.. ..... #.... ..... #.... #...# #...# #...#",
        ".###. .##.. ..... #.... ..... ..... ..... ..#.. .###. #...# ####. .###.",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
    },
    {
        // D E F G H I J K L M N O
        "####. ####. ####. .###. #...# ###.. ...#. #...# #.... #...# #...# .###.",
        "#...# #.... #.... #...# #...# .#... ...#. #..#. #.... ##.## #...# #...#",
        "#...# #.... #.... #.... #...# .#... ...#. #.#.. #.... #.#.# ##..# #...#",
        "#...# ###.. ###.. #.### ##### .#... ...#. ##... #.... #.#.# #.#.# #...#",
        "#...# #.... #.... #...# #...# .#... ...#. #.#.. #.... #...# #..## #...#",
        "#...# #.... #.... #...# #...# .#... #..#. #..#. #.... #...# #...# #...#",
        "####. ####. #.... .###. #...# ###.. .##.. #...# ####. #...# #...# .###.",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
    },
    {
        // P Q R S T U V W X Y Z [
        "####. .###. ####. .###. ##### #...# #...# #...# #...# #...# ##### ##...",
        "#...# #...# #...# #...# ..#.. #...# #...# #...# #...# #...# ....# #....",
        "#...# #...# #...# #.... ..#.. #...# #...# #...# .#.#. .#.#. ...#. #....",
        "####. #...# ####. .###. ..#.. #...# #...# #.#.# ..#.. ..#.. ..#.. #....",
        "#.... #.#.# #.#.. ....# ..#.. #...# .#.#. #.#.# .#.#. ..#.. .#... #....",
        "#.... #..#. #..#. #...# ..#.. #...# .#.#. #.#.# #...# ..#.. #.... #....",
        "#.... .##.# #...# .###. ..#.. .###. ..#.. .#.#. #...# ..#.. ##### ##...",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .....",
    },
    {
        // \ ] ^ _ ` a b c d e f g
        "#.... ##... ..#.. ..... #.... ..... #.... ..... ....# ..... ..##. .....",
        "#.... .#... .#.#. ..... .#... ..... #.... ..... ....# ..... .#... .....",
        ".#... .#... #...# ..... ..... .###. #.##. .###. .##.# .###. ###.. .##.#",
        "..#.. .#... ..... ..... ..... ....# ##..# #.... #..## #...# .#... #..##",
        "...#. .#... ..... ..... ..... .#### #...# #.... #...# ##### .#... #...#",
        "....# .#... ..... ..... ..... #...# #...# #.... #...# #.... .#... #...#",
        "....# ##... ..... ..... ..... .#### ####. .###. .#### .###. .#... .####",
        "..... ..... ..... ##### ..... ..... ..... ..... ..... ..... ..... ....#",
        "..... ..... ..... ..... ..... ..... ..... ..... ..... ..... ..... .###.",
    },
    {
        // h i j k l m n o p q r s
        "#.... #.... ..#.. #.... #.... ..... ..... ..... ..... ..... ..... .....",
        "#.... ..... ..... #.... #.... ..... ..... ..... ..... ..... ..... .....",
        "#.##. #.... ..#.. #..#. #.... ##.#. #.##. .###. #.##. .##.# #.##. .###.",
        "##..# #.... ..#.. #.#.. #.... #.#.# ##..# #...# ##..# #..## ##... #....",
        "#...# #.... ..#.. ##... #.... #.#.# #...# #...# #...# #...# #.... .##..",
        "#...# #.... ..#.. #.#.. #.... #.#.# #...# #...# #...# #...# #.... ...#.",
        "#...# #.... ..#.. #..#. .#... #.#.# #...# .###. ####. .#### #.... ###..",
        "..... ..... ..#.. ..... ..... ..... ..... ..... #.... ....# ..... .....",
        "..... ..... ##... ..... ..... ..... ..... ..... #.... ....# ..... .....",
    },
    {
        // t u v w x y z { | } ~ middle-dot
        "..... ..... ..... ..... ..... ..... ..... .##.. #.... ##... ..... .....",
        ".#... ..... ..... ..... ..... ..... ..... .#... #.... .#... ..... .....",
        "###.. #...# #...# #...# #...# #...# ##### .#... #.... .#... .##.# .....",
        ".#... #...# #...# #...# .#.#. #...# ...#. #.... #.... ..#.. #..#. #....",
        ".#... #...# .#.#. #.#.# ..#.. #...# ..#.. .#... #.... .#... ..... .....",
        ".#... #..## .#.#. #.#.# .#.#. #...# .#... .#... #.... .#... ..... .....",
        "..#.. .##.# ..#.. .#.#. #...# .#### ##### .##.. #.... ##... ..... .....",
        "..... ..... ..... ..... ..... ....# ..... ..... #.... ..... ..... .....",
        "..... ..... ..... ..... ..... .###. ..... ..... ..... ..... ..... .....",
    },
    {
        // degree ellipsis box
        ".#... ..... .....",
        "#.#.. ..... ####.",
        ".#... ..... #..#.",
        "..... ..... #..#.",
        "..... ..... #..#.",
        "..... ..... #..#.",
        "..... #.#.# ####.",
        "..... ..... .....",
        "..... ..... .....",
    },
};
constexpr int GLYPHS = 99, MIDDOT = 95, DEGREE = 96, ELLIPSIS = 97, BOX = 98;
constexpr int SPACE_W = 3;
static_assert(sizeof(SHEET) / sizeof(SHEET[0]) == (GLYPHS + BAND - 1) / BAND, "a band for every twelve glyphs");

constexpr int length(const char *s)
{
    int n = 0;
    while (s[n]) {
        ++n;
    }
    return n;
}
// Every band's rows as long as its glyphs need, made of '#' and '.' with a space between glyphs.
constexpr bool sheet_well_formed()
{
    for (int b = 0; b * BAND < GLYPHS; ++b) {
        const int n = GLYPHS - b * BAND < BAND ? GLYPHS - b * BAND : BAND;
        for (int r = 0; r < ROWS; ++r) {
            const char *row = SHEET[b][r];
            if (length(row) != n * (COLS + 1) - 1) {
                return false;
            }
            for (int i = 0; row[i]; ++i) {
                const char want = i % (COLS + 1) == COLS ? ' ' : row[i] == '#' ? '#' : '.';
                if (row[i] != want) {
                    return false;
                }
            }
        }
    }
    return true;
}
static_assert(sheet_well_formed(), "a glyph band is the wrong length or has a stray character");

// The small face: each glyph's width and its rows (bit c: column c).
struct SmallFace {
    uint8_t w[GLYPHS] = {};
    uint8_t rows[GLYPHS][ROWS] = {};
};
constexpr SmallFace pack_small()
{
    SmallFace f;
    for (int g = 0; g < GLYPHS; ++g) {
        int w = 0;
        for (int r = 0; r < ROWS; ++r) {
            const char *row = SHEET[g / BAND][r] + (g % BAND) * (COLS + 1);
            for (int c = 0; c < COLS; ++c) {
                if (row[c] == '#') {
                    f.rows[g][r] = uint8_t(f.rows[g][r] | 1 << c);
                    w = c + 1 > w ? c + 1 : w;
                }
            }
        }
        f.w[g] = uint8_t(g == 0 ? SPACE_W : w);
    }
    return f;
}
constexpr SmallFace SMALL = pack_small();

// The large face: the small one doubled, a step in a diagonal filled in (an unlit pixel's quarter between two lit
// neighbours, the pixel between those unlit as well: a step, not a corner), so diagonals and curves come out smooth
// while square corners stay square.
struct LargeFace {
    uint16_t rows[GLYPHS][2 * ROWS] = {};
};
constexpr bool lit(int g, int x, int y)
{
    return x >= 0 && x < COLS && y >= 0 && y < ROWS && (SMALL.rows[g][y] >> x & 1);
}
// Whether the quarter of unlit pixel x, y towards dx, dy (each -1 or 1) is filled.
constexpr bool step(int g, int x, int y, int dx, int dy)
{
    return lit(g, x + dx, y) && lit(g, x, y + dy) && !lit(g, x + dx, y + dy) && !lit(g, x - dx, y) && !lit(g, x, y - dy);
}
constexpr LargeFace pack_large()
{
    LargeFace f;
    for (int g = 0; g < GLYPHS; ++g) {
        for (int y = 0; y < ROWS; ++y) {
            for (int x = 0; x < COLS; ++x) {
                const bool p = lit(g, x, y);
                const bool q0 = p || step(g, x, y, -1, -1), q1 = p || step(g, x, y, 1, -1);
                const bool q2 = p || step(g, x, y, -1, 1), q3 = p || step(g, x, y, 1, 1);
                f.rows[g][2 * y] = uint16_t(f.rows[g][2 * y] | int(q0) << 2 * x | int(q1) << (2 * x + 1));
                f.rows[g][2 * y + 1] = uint16_t(f.rows[g][2 * y + 1] | int(q2) << 2 * x | int(q3) << (2 * x + 1));
            }
        }
    }
    return f;
}
constexpr LargeFace LARGE = pack_large();

// ---- characters ---------------------------------------------------------------------------------
// The glyph for the character at *at (UTF-8), moving *at past it; -1 at the end of the text (its end, a NUL or a
// newline, which *at is left on).
int next_glyph(const char **at, const char *end)
{
    const char *p = *at;
    if ((end && p >= end) || !*p || *p == '\n') {
        return -1;
    }
    const uint8_t c = uint8_t(*p++);
    *at = p;
    if (c >= 32 && c < 127) {
        return c - 32;
    }
    if (c < 32) {
        return 0;  // (a tab or a control character: a space)
    }
    // a multi-byte character: its lead byte says how long; the few the font has, and look-alikes for common ones
    const int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = c & (0x3Fu >> more);
    for (int i = 0; i < more; ++i) {
        if ((end && p >= end) || (uint8_t(*p) & 0xC0) != 0x80) {
            *at = p;
            return BOX;  // (cut short)
        }
        cp = cp << 6 | (uint8_t(*p++) & 0x3Fu);
    }
    *at = p;
    switch (cp) {
    case 0xB7:    // middle dot
    case 0x2022:  // bullet
    case 0x2219:  // bullet operator
        return MIDDOT;
    case 0xB0:
        return DEGREE;
    case 0x2026:
        return ELLIPSIS;
    case 0xA0:  // no-break space
        return 0;
    case 0x2018:
    case 0x2019:  // curly single quotes
        return '\'' - 32;
    case 0x201C:
    case 0x201D:  // curly double quotes
        return '"' - 32;
    case 0x2013:
    case 0x2014:
    case 0x2212:  // dashes, minus
        return '-' - 32;
    case 0xD7:  // multiplication sign
        return 'x' - 32;
    default:
        return BOX;
    }
}

inline int glyph_w(TextFace face, int g)
{
    return face == TEXT_LARGE ? 2 * SMALL.w[g] : SMALL.w[g];
}

// ---- drawing ------------------------------------------------------------------------------------
inline void put(const Canvas &c, int x, int y, uint16_t color, int alpha)
{
    uint16_t &px = c.frame[at(x, y, c.transposed)];
    px = alpha >= 32 ? color : mix565(px, color, alpha);
}

// Draws the lit bits of n rows (bit b of row r: pixel x + b, y + r), clipped.
void plot(const Canvas &c, int x, int y, const uint32_t *rows, int n, uint16_t color, int alpha)
{
    for (int r = 0; r < n; ++r) {
        const int py = y + r;
        if (!rows[r] || py < c.y0 || py >= c.y1) {
            continue;
        }
        int px = x;
        for (uint32_t m = rows[r]; m; m >>= 1, ++px) {
            if ((m & 1) && px >= c.x0 && px < c.x1) {
                put(c, px, py, color, alpha);
            }
        }
    }
}

constexpr int MAX_ROWS = 2 * ROWS + 3;
// What of glyph g a pass draws at x, y: its letters (pass 1), or its edge (pass 0: a ring round them, or them again
// one pixel down and right). The large face's ring has a shadow too, one pixel further down and right: over a bright
// scene a ring alone leaves its big letters looking hollow.
void draw_glyph(const Canvas &c, TextFace face, int g, int x, int y, int pass, const TextInk &ink)
{
    const int n = text_cell(face);
    // its rows a column to the right, with an empty row above and two below: room for the ring and its shadow
    uint32_t rows[MAX_ROWS] = {};
    for (int r = 0; r < n; ++r) {
        rows[r + 1] = uint32_t(face == TEXT_LARGE ? LARGE.rows[g][r] : SMALL.rows[g][r]) << 1;
    }
    if (pass == 1) {
        plot(c, x - 1, y - 1, rows, n + 2, ink.color, ink.alpha);
    } else if (ink.edge == TEXT_SHADOW) {
        plot(c, x, y, rows, n + 2, ink.edge_color, ink.alpha);
    } else {
        uint32_t ring[MAX_ROWS] = {};
        for (int r = 0; r < n + 2; ++r) {
            const uint32_t m = (r ? rows[r - 1] : 0) | rows[r] | rows[r + 1];
            ring[r] = (m | m << 1 | m >> 1) & ~rows[r];
        }
        int drawn = n + 2;
        if (face == TEXT_LARGE) {
            // the ring and the letters again, a pixel down and right, where not on a letter: from the bottom up, so
            // each row reads the row above as it was (one mask: no edge pixel is mixed twice as words fade)
            for (int r = n + 2; r > 0; --r) {
                ring[r] = (ring[r] | (ring[r - 1] | rows[r - 1]) << 1) & ~rows[r];
            }
            drawn = n + 3;
        }
        plot(c, x - 1, y - 1, ring, drawn, ink.edge_color, ink.alpha);
    }
}

// Draws [s, end) (to a NUL or a newline), then an ellipsis if asked: the edges first, so no glyph's edge covers its
// neighbour's letters. Returns the x after it.
int draw_run(const Canvas &c, TextFace face, int x, int y, const char *s, const char *end, bool ellipsis, const TextInk &ink)
{
    int after = x;
    for (int pass = ink.edge == TEXT_PLAIN ? 1 : 0; pass < 2; ++pass) {
        int cx = x;
        const char *p = s;
        for (int g; (g = next_glyph(&p, end)) >= 0;) {
            if (ink.alpha && g) {
                draw_glyph(c, face, g, cx, y, pass, ink);
            }
            cx += glyph_w(face, g) + text_gap(face);
        }
        if (ellipsis) {
            if (ink.alpha) {
                draw_glyph(c, face, ELLIPSIS, cx, y, pass, ink);
            }
            cx += glyph_w(face, ELLIPSIS) + text_gap(face);
        }
        after = cx;
    }
    return after > x ? after - text_gap(face) : x;
}

int run_width(TextFace face, const char *s, const char *end)
{
    int w = 0;
    for (int g; (g = next_glyph(&s, end)) >= 0;) {
        w += glyph_w(face, g) + text_gap(face);
    }
    return w;
}

// The longest start of [s, end) (to a NUL or a newline) that fits in width with an ellipsis after it, trailing spaces
// dropped: where it ends, and its width with the ellipsis in *w.
const char *fit_with_ellipsis(TextFace face, const char *s, const char *end, int width, int *w)
{
    const int tail = glyph_w(face, ELLIPSIS);
    const char *cut = s, *p = s;
    int adv = 0, cut_adv = 0;
    for (int g; (g = next_glyph(&p, end)) >= 0;) {
        adv += glyph_w(face, g) + text_gap(face);
        if (adv + tail > width) {
            break;
        }
        if (g) {  // (a cut after a space would leave it before the ellipsis)
            cut = p, cut_adv = adv;
        }
    }
    *w = cut_adv + tail;
    return cut;
}

// One line of wrapped text: [begin, end), its width, and where the next starts (nullptr: none).
struct Line {
    const char *begin, *end, *next;
    int width;
};

// The line of s that fits in width, broken after the last space that lets it fit (else where it reaches the edge).
Line next_line(TextFace face, const char *s, int width)
{
    const int gp = text_gap(face);
    Line ln = {s, s, nullptr, 0};
    const char *p = s, *brk = nullptr, *brk_next = nullptr;
    int adv = 0, brk_w = 0;
    bool spaces = false;
    for (;;) {
        const char *at_glyph = p;
        const int g = next_glyph(&p, nullptr);
        if (g < 0) {  // the text's end or a newline: the whole of it fits
            ln.end = at_glyph, ln.width = adv ? adv - gp : 0;
            ln.next = *at_glyph == '\n' ? at_glyph + 1 : nullptr;
            break;
        }
        if (g == 0) {  // the first of some spaces: the line may end here (the spaces dropped)
            if (!spaces && at_glyph > s) {
                brk = at_glyph, brk_w = adv - gp, brk_next = nullptr;
            }
            spaces = true;
        } else {
            if (spaces && brk && !brk_next) {
                brk_next = at_glyph;  // (the first letter after them: where the next line starts)
            }
            spaces = false;
        }
        adv += glyph_w(face, g) + gp;
        if (g && adv - gp > width) {
            if (brk) {
                ln.end = brk, ln.width = brk_w, ln.next = brk_next ? brk_next : at_glyph;
            } else {  // one word wider than the line: broken where it reaches the edge (at least one glyph a line)
                ln.end = at_glyph > s ? at_glyph : p;
                ln.width = at_glyph > s ? adv - glyph_w(face, g) - 2 * gp : adv - gp;
                ln.next = ln.end;
            }
            break;
        }
    }
    // a wrapped line's next starts at its next letter
    while (ln.next && *ln.next == ' ') {
        ++ln.next;
    }
    if (ln.next && !*ln.next) {
        ln.next = nullptr;
    }
    return ln;
}

// Lays s out in lines as text_lines() and draw_text_box() have it: drawn when c is given. Returns the lines.
int lay_out(const Canvas *c, TextFace face, int x, int y, int width, int max_lines, TextAlign align, const char *s, const TextInk *ink,
            int *widest)
{
    int lines = 0, wide = 0;
    for (const char *p = s; p && *p && lines < max_lines; ++lines) {
        Line ln = next_line(face, p, width);
        bool ellipsis = false;
        if (ln.next && lines + 1 == max_lines) {  // the last line, with more to come: cut with an ellipsis
            const char *stop = ln.begin;
            while (*stop && *stop != '\n') {
                ++stop;
            }
            ln.end = fit_with_ellipsis(face, ln.begin, stop, width, &ln.width);
            ellipsis = true;
        }
        wide = ln.width > wide ? ln.width : wide;
        if (c) {
            const int lx = x + (align == TEXT_CENTER ? (width - ln.width) / 2 : align == TEXT_RIGHT ? width - ln.width : 0);
            draw_run(*c, face, lx, y + lines * text_pitch(face), ln.begin, ln.end, ellipsis, *ink);
        }
        p = ln.next;
    }
    if (widest) {
        *widest = wide;
    }
    return lines;
}

}  // namespace

int text_width(TextFace face, const char *s, int len)
{
    const int w = run_width(face, s, len < 0 ? nullptr : s + len);
    return w ? w - text_gap(face) : 0;
}

int draw_text(const Canvas &c, TextFace face, int x, int y, const char *s, const TextInk &ink, int len)
{
    return draw_run(c, face, x, y, s, len < 0 ? nullptr : s + len, false, ink);
}

int draw_text_fit(const Canvas &c, TextFace face, int x, int y, int width, TextAlign align, const char *s, const TextInk &ink)
{
    int w = text_width(face, s);
    const char *end = nullptr;
    bool ellipsis = false;
    if (w > width) {
        end = fit_with_ellipsis(face, s, nullptr, width, &w);
        ellipsis = true;
    }
    const int lx = x + (align == TEXT_CENTER ? (width - w) / 2 : align == TEXT_RIGHT ? width - w : 0);
    draw_run(c, face, lx, y, s, end, ellipsis, ink);
    return w;
}

int text_lines(TextFace face, const char *s, int width, int max_lines, int *widest)
{
    return lay_out(nullptr, face, 0, 0, width, max_lines, TEXT_LEFT, s, nullptr, widest);
}

int draw_text_box(const Canvas &c, TextFace face, int x, int y, int width, int max_lines, TextAlign align, const char *s, const TextInk &ink)
{
    return lay_out(&c, face, x, y, width, max_lines, align, s, &ink, nullptr);
}

}  // namespace lampwork
