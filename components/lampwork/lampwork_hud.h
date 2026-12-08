// SPDX-License-Identifier: Apache-2.0
// The default HUD: a game's Hud (lampwork.h: its score, meters, status line, buttons, messages, map marks and
// cinematic title) and its open Menu, drawn into the frame itself after render(), so the desktop, every board and an
// agent looking at a captured frame all see the same pixels. Every host shares it; a game's own app may draw its own.
//
// Each frame, on the thread that runs the game (a HudPainter belongs to one game's view):
//     game.step(dt, input);
//     game.render(frame);
//     game.hud(&hud);
//     painter.draw(frame, game.transposed(), hud, game.menu(), dt);  // then show or capture the frame
// (lampwork_sound.h shows the same frame with its sound.) draw() writes over the frame (behind a menu it dims all of
// it), so it is given a freshly rendered frame each time: a host that keeps a still() frame keeps a clean copy to draw
// over. dt (seconds since the last draw) times the messages; the same calls give the same pixels. Nothing is
// allocated.
//
// Cost, on a desktop: about 9 us for a typical HUD (a score, a meter, a status line, three buttons), which touches
// about a tenth of the frame's pixels, most of them see-through panels mixed over the scene; a two-line message adds
// about 15 us while it shows; a menu halves every pixel of the frame (on the ESP32 a full pass over a frame in PSRAM)
// and fills its card (about 40 us). Not yet measured on the board. Stack: about 1.5 KB at the deepest (a menu's
// words). Code on the ESP32: about 31 KB with the font's tables, at the component's -O3.
//
// Taps: after the draw that showed what was tapped, a host turns a touch or a click at x, y in frame pixels (on the
// reference board, panel pixels halved) into Input:
//   - with a menu open: menu_row_at(x, y) >= 0 is Input::choice, that row; -2 is Input::choice = -2 (closed); -1, none;
//   - else button_at(x, y) >= 0 is Input::button, that button;
//   - else it is the game's: Input::tap_x, tap_y = x, y (and Input::action, as the host's controls have it).
// While Hud::cinematic is past 0.5 the buttons are hidden and button_at() is -1: every tap is the game's.
// button_at() and menu_row_at() read what draw() wrote: call them on the same thread, between draws (a touch task
// hands its point to that thread).
//
// Text: Lampwork's own bitmap font, drawn straight into the frame (row-major, or column-major for a transposed game).
// Two faces of one design: a small one, crisp at 1:1 on a 240-pixel frame, and a large one (the small face at twice
// the size, its diagonals smoothed) for scores and titles. The small face's capitals are 5 x 7 pixels in a cell 9
// high (descenders below); it is proportional: each glyph its own width (an i 1 pixel, an m 5, a space 3) and a pixel
// between, the digits all 5 wide so numbers keep their places. Measure with text_width(): about 40 small characters
// cross a 240-pixel frame. Printable ASCII, a middle dot, a degree sign and an ellipsis; text is UTF-8, other
// characters show as a small box. Words can wear an outline or a shadow, so they read over any scene; boxes wrap at
// spaces and end a cut line with an ellipsis. The font's tables are made at compile time.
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

// The font's two faces.
enum TextFace : uint8_t {
    // capitals 5 x 7 in a cell 9 high, lines 10 pixels apart; proportional: each glyph its own width (an i 1 pixel, an
    // m 5, a space 3) and a pixel between, the digits all 5 wide (measure with text_width())
    TEXT_SMALL,
    TEXT_LARGE,  // twice that: capitals 10 x 14 in a cell 18 high, lines 20 apart, 2 pixels between glyphs
};
// Where a line sits in its box.
enum TextAlign : uint8_t { TEXT_LEFT, TEXT_CENTER, TEXT_RIGHT };
// The edge drawn round words, so they read over a busy scene.
enum TextEdge : uint8_t {
    TEXT_PLAIN,    // the letters alone
    TEXT_SHADOW,   // a shadow one pixel down and right
    // a ring one pixel wide all round, the large face's two wide below and to the right (the default: reads over
    // anything)
    TEXT_OUTLINE,
};

// How words are drawn: their colour and their edge's (RGB565: lampwork_common.h's hex(0xRRGGBB) makes one), and how
// solid they are (0 none .. 32 solid; between, mixed over what is there).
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
// The room between two glyphs, in pixels.
inline int text_gap(TextFace face)
{
    return face == TEXT_LARGE ? 2 : 1;
}

// The width of s in pixels (its first len bytes; -1: up to its end or a newline), edges not counted.
int text_width(TextFace face, const char *s, int len = -1);
// Draws s on one line (up to len bytes, or its end or a newline), the top of its cell at y and its left at x; returns
// the x just after it. An edge reaches one pixel further on each side (the large face's outline two below and to the
// right: a shadow under its ring).
int draw_text(const Canvas &c, TextFace face, int x, int y, const char *s, const TextInk &ink, int len = -1);
// The same, ending with an ellipsis when s is wider than width (cut at a character); returns the width drawn.
int draw_text_fit(const Canvas &c, TextFace face, int x, int y, int width, TextAlign align, const char *s, const TextInk &ink);
// How many lines s takes wrapped at spaces (and at its newlines) in width pixels, at most max_lines; *widest (if
// given) gets the widest line's width. A word wider than a line is broken where it reaches the edge.
int text_lines(TextFace face, const char *s, int width, int max_lines, int *widest = nullptr);
// Draws s wrapped as text_lines() has it, each line aligned in the box from x to x + width, the first line's top at y,
// and the last line ending with an ellipsis when s is cut short; returns the number of lines drawn.
int draw_text_box(const Canvas &c, TextFace face, int x, int y, int width, int max_lines, TextAlign align, const char *s, const TextInk &ink);

// ---- shapes ---------------------------------------------------------------------------------------
// Fills the rectangle x, y, w, h, its corners rounded to radius r (their edges smoothed), mixed over what is there by
// alpha (0 none .. 32 solid). color is RGB565 (lampwork_common.h's hex(0xRRGGBB) makes one).
void fill_round(const Canvas &c, int x, int y, int w, int h, int r, uint16_t color, int alpha = 32);

// ---- the HUD --------------------------------------------------------------------------------------
// How the HUD looks, and what it keeps clear of. Colours are 0xRRGGBB.
struct HudStyle {
    int inset = 3;  // pixels kept clear of the frame's edges
    // The display's rounded corners' radius in frame pixels, which the HUD keeps inset clear of (the reference
    // board's: 80 panel pixels; 0: a square display).
    int corner = 40;
    uint32_t text = 0xF7F1E3;    // words
    uint32_t muted = 0xC2BBAA;   // quieter words: a meter's name, a row's second line, a card's body
    uint32_t edge = 0x0B0E12;    // the outline round words, bars' tracks
    uint32_t panel = 0x111820;   // the see-through panels under words, over the scene
    int panel_alpha = 20;        // how solid those are, 0..32
    uint32_t accent = 0xF4B740;  // a button that is on, a row's note, a message on a card
    uint32_t card = 0x1B232D;    // a menu's card
    uint32_t row = 0x303B4A;     // its rows
    float night_dim = 0.35f;     // how much Hud::night (0..1) dims the light parts: words, bars, a button that is on
    TextEdge text_edge = TEXT_OUTLINE;  // words over the scene
    // The HUD's own words, for a game in another language: each "%d" is the number (the stage, the Best score; the
    // words are copied, never used as a printf format, and its digits are grouped in threes).
    const char *stage = "Stage %d";
    const char *best = "Best %d";
    const char *close = "Close";  // a menu's close button when Menu::close is empty
};

// Draws the HUD into the frame and keeps where its buttons and the menu's rows were, for taps (the top of this file).
// Its layout follows W and H, inside HudStyle's inset and corners:
//   - the score large at the top middle (0 too), its digits grouped in threes, with Hud::lifetime under it as "Best"
//     when set; neither when Hud::no_score is set (a game that keeps no score); the meters at the top left (a bar in its colour after its name; a
//     meter is shown only when named, its name cut to a quarter of the frame); the stage at the top right (when not
//     0; under the meters when they leave it no room);
//   - a message (Hud::toast) for about 2.5 s after Hud::toast_seq changes (longer ones a little longer), on a panel
//     under those, two lines at most, fading in and out; Hud::line on a panel along the bottom, over the buttons;
//   - the game's buttons in a row along the bottom, each as wide as its label (filled in the accent colour when on);
//     when the row is short of room the widest are cut down alike: about 6 characters fit with four buttons on a
//     240-pixel frame, 9 with three;
//   - Hud::quiet: only the message; Hud::cinematic past 0.5: no words, meters or buttons, the title large across the
//     lower frame and the subtitle (or a message) under it, fading in (below 0.5 the HUD fades out as it rises);
//   - Hud::map: no score, meters or stage; each MapMark a dot in its tone's colour with its name beside it, and the
//     vehicle an arrow. Their positions are panel pixels (0..2W, 0..2H: the frame's doubled, as the reference
//     board shows it), so they are halved here whatever the frame's size;
//   - an open Menu: the frame dimmed, a card over it (the title; the body wrapped; up to MENU_ROWS rows with their
//     notes at the right, second lines, paint chips and pips; rows not enabled greyed, plain rows flat; a close button
//     at the bottom), and nothing else. A message shows in the body's place (else the title's), so the rows never
//     move under a finger. On a small frame the card squeezes its words, then drops the rows' second lines and the
//     body, then cuts its last rows off; its close button is always in the frame;
//   - not drawn (a host's own, or later): the Icon pictures (HudButton::icon, Menu::icon and title_icon,
//     MapMark::icon), Hud::cargo's gauge, Hud::tip's warning lights and Hud::scan's camera view; a game draws its own
//     speed (Input::show_speed).
// Fixed size, nothing allocated.
class HudPainter {
public:
    HudStyle style;  // (a host may change it between draws: a display's corners, say)
    HudPainter() = default;
    explicit HudPainter(const HudStyle &s) : style(s) {}
    // Forgets the message on show and the last layout (a new game).
    void reset();
    // Draws hud, and menu when it is open (nullptr: none), over a frame render() has just drawn (transposed:
    // Game::transposed()); dt: the seconds since the last draw.
    void draw(uint16_t *frame, bool transposed, const Hud &hud, const Menu *menu, float dt);
    // The game's button at frame pixel x, y as last drawn (its index in Hud::button), or -1.
    int button_at(int x, int y) const;
    // The menu's row at x, y as last drawn (its index; only a row enabled and not plain), -2: its close button; -1: none.
    int menu_row_at(int x, int y) const;
    // Whether the last draw showed a message (Hud::toast). A host showing a still() frame keeps drawing while this is
    // true: the message is fading in or out.
    bool toast_shown() const
    {
        return toast_shown_;
    }

private:
    struct Box {
        int16_t x = 0, y = 0, w = 0, h = 0;
        bool hit(int px, int py, int sx, int sy) const
        {
            return px >= x - sx && px < x + w + sx && py >= y - sy && py < y + h + sy;
        }
    };
    struct Look;  // this draw's colours
    int clear_x(int y, int h, int r) const;
    float toast_alpha(const Hud &hud) const;
    int draw_top(const Canvas &c, const Hud &hud, const Look &k);
    void draw_toast(const Canvas &c, const Hud &hud, const Look &k, int y, float alpha);
    int draw_buttons(const Canvas &c, const Hud &hud, const Look &k);
    void draw_line(const Canvas &c, const Hud &hud, const Look &k, int buttons_y);
    void draw_map(const Canvas &c, const Hud &hud, const Look &k);
    void draw_cinematic(const Canvas &c, const Hud &hud, const Look &k, float toast);
    void draw_menu(const Canvas &c, const Menu &m, const Hud &hud, const Look &k, float toast);
    Box button_[HUD_BUTTONS], row_[MENU_ROWS], close_;
    bool button_live_[HUD_BUTTONS] = {}, row_live_[MENU_ROWS] = {}, close_live_ = false;
    uint32_t toast_seq_ = 0;
    float toast_age_ = 1e9f;
    bool toast_shown_ = false;
};

}  // namespace lampwork
