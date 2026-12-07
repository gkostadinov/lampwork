// SPDX-License-Identifier: Apache-2.0
// The default HUD (lampwork_hud.h): rounded panels, the play HUD, the map's marks, the cinematic title and the menu
// card, laid out by the frame's size, and the hit tests on what was drawn.
#include "lampwork_hud.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "lampwork_common.h"

namespace lampwork {

namespace {

// The play HUD's measures, in pixels: a one-line panel's height and corners, a button's, the gap between buttons, a
// meter's bar's height, words' padding in a panel and on a button.
constexpr int CHIP_H = 15, CHIP_R = 7, BUTTON_H = 18, BUTTON_R = 6, BUTTON_GAP = 4, BAR_H = 5, PAD = 6, BUTTON_PAD = 4;
constexpr int TOP = 3;  // the top row's distance below the inset
// The menu card's: its padding, a row's height (with a second line), the gap between rows, the close button's height.
constexpr int CARD_PAD = 7, ROW_H = 18, ROW_H2 = 26, ROW_GAP = 3, CLOSE_H = 16;

// A copy of a game's fixed-size words, ended for certain (a game that fills every byte leaves no NUL).
template <int N>
struct Words {
    char s[N + 1];
    explicit Words(const char (&from)[N])
    {
        memcpy(s, from, N);
        s[N] = 0;
    }
};

// The length of s, counted no further than most.
int length(const char *s, int most)
{
    int n = 0;
    while (n < most && s[n]) {
        ++n;
    }
    return n;
}

// A run of pixels [x0, x1) of row y, mixed towards color by alpha (0..32), clipped.
void span(const Canvas &c, int x0, int x1, int y, uint16_t color, int alpha)
{
    x0 = x0 > c.x0 ? x0 : c.x0;
    x1 = x1 < c.x1 ? x1 : c.x1;
    if (x0 >= x1 || y < c.y0 || y >= c.y1 || alpha <= 0) {
        return;
    }
    const int step = c.transposed ? H : 1;
    uint16_t *p = c.frame + at(x0, y, c.transposed);
    if (alpha >= 32) {
        for (int n = x1 - x0; n > 0; --n, p += step) {
            *p = color;
        }
        return;
    }
    const uint32_t add = spread(color) * uint32_t(alpha) + ROUND565, keep = uint32_t(32 - alpha);
    for (int n = x1 - x0; n > 0; --n, p += step) {
        *p = unspread((spread(*p) * keep + add) >> 5);
    }
}

// The whole frame at half its brightness (behind a menu's card).
void dim_frame(uint16_t *frame)
{
    for (int i = 0; i < W * H; ++i) {
        frame[i] = uint16_t((frame[i] >> 1) & 0x7BEF);
    }
}

// v within 0..1 (not a number: 0).
inline float unit(float v)
{
    return v > 0 ? (v < 1 ? v : 1) : 0;
}

// An alpha 0..32 from a strength 0..1.
inline int alpha_of(float a)
{
    return int(unit(a) * 32 + 0.5f);
}

// A row's place in a box's rounded corners, rows h, corners r: 1 the outermost row .. r; 0 between the corners.
inline int corner_row(int j, int h, int r)
{
    return j < r ? r - j : j >= h - r ? j - (h - r) + 1 : 0;
}

// fill_round(), or only its rim one pixel wide (ring: what is inside costs nothing).
void round_rect(const Canvas &c, int x, int y, int w, int h, int r, uint16_t color, int alpha, bool ring)
{
    if (w <= 0 || h <= 0 || alpha <= 0) {
        return;
    }
    r = std::max(0, std::min(r, std::min(w, h) / 2));
    const int ya = std::max(y, c.y0), yb = std::min(y + h, c.y1), ri = std::max(0, r - 1);
    for (int py = ya; py < yb; ++py) {
        // in a corner's rows the edge crosses the row's middle e pixels in from the side: the pixel it crosses gets
        // its share, those inside all of it
        const int j = py - y, k = corner_row(j, h, r);
        int in = 0, share = alpha;
        if (k) {
            const float dy = float(k) - 0.5f, e = float(r) - sqrtf(float(r * r) - dy * dy);
            in = int(e), share = int(float(alpha) * (float(in + 1) - e) + 0.5f);
        }
        const int left = x + in, right = x + w - 1 - in;
        // a ring leaves out what the box one pixel smaller covers whole (its edge's pixels stay in the rim)
        int hole0 = right, hole1 = right;
        if (ring && j > 0 && j < h - 1) {
            const int ki = corner_row(j - 1, h - 2, ri);
            int skip = 0;
            if (ki) {
                const float dy = float(ki) - 0.5f;
                skip = int(float(ri) - sqrtf(float(ri * ri) - dy * dy)) + 1;
            }
            hole0 = std::max(left + 1, x + 1 + skip), hole1 = std::max(hole0, std::min(right, x + w - 1 - skip));
        }
        span(c, left, left + 1, py, color, share);
        if (right > left) {
            span(c, right, right + 1, py, color, share);
            span(c, left + 1, hole0, py, color, alpha);
            span(c, hole1, right, py, color, alpha);
        }
    }
}

}  // namespace

void fill_round(const Canvas &c, int x, int y, int w, int h, int r, uint16_t color, int alpha)
{
    round_rect(c, x, y, w, h, r, color, alpha, false);
}

// ---- the painter --------------------------------------------------------------------------------
struct HudPainter::Look {
    uint16_t text, muted, accent, edge, panel, card, row, row_off, row_lit, faint;
    uint16_t on_text;  // words on a button that is on
    float kn;          // the night's dimming of light colours (1: none)
    int words;         // the words' alpha (0..32): the HUD fading as a cinematic view comes up
    int panels;        // the panels'
    TextEdge text_edge;
    TextInk ink(uint16_t color, int alpha = -1) const
    {
        TextInk i;
        i.color = color, i.edge_color = edge, i.edge = text_edge;
        i.alpha = uint8_t(alpha < 0 ? words : alpha);
        return i;
    }
    // Words on the menu's card (solid behind them: no edge).
    TextInk flat(uint16_t color) const
    {
        TextInk i;
        i.color = color, i.edge = TEXT_PLAIN;
        return i;
    }
};

void HudPainter::reset()
{
    const HudStyle s = style;
    *this = HudPainter(s);
}

// The least x a box at rows y .. y + h - 1 with corners rounded r may start at by the frame's left edge, keeping its
// corner inset clear of the display's rounded corner (by the right edge, W less this less its width).
int HudPainter::clear_x(int y, int h, int r) const
{
    const int m = style.inset, rd = style.corner;
    if (rd <= m) {
        return m;
    }
    // the box's corner circle nearest an edge: its centre's distance in from the top or the bottom
    const int d = std::min(y + r, H - (y + h) + r);
    if (d >= rd) {
        return m;
    }
    // that centre within the display's corner circle, inset and its own radius to spare
    const float room = float(rd - r - m), dy = float(rd - d);
    if (room <= 0 || dy > room) {
        return std::max(m, rd - r);  // (too near the top or bottom to clear the curve: in past it)
    }
    return std::max(m, int(ceilf(float(rd) - sqrtf(room * room - dy * dy))) - r);
}

float HudPainter::toast_alpha(const Hud &hud) const
{
    if (!hud.toast[0]) {
        return 0;
    }
    // shown about 2.5 s; a long one a little longer, to be read; a quick fade in, a slower one out
    const float shown = 2.5f + 0.02f * float(std::max(0, length(hud.toast, int(sizeof(hud.toast))) - 40));
    if (toast_age_ >= shown) {
        return 0;
    }
    const float in = toast_age_ < 0.15f ? 0.35f + 0.65f * toast_age_ / 0.15f : 1, out = (shown - toast_age_) / 0.4f;
    return clampf(std::min(in, out), 0, 1);
}

void HudPainter::draw(uint16_t *frame, bool transposed, const Hud &hud, const Menu *menu, float dt)
{
    if (hud.toast_seq != toast_seq_) {
        toast_seq_ = hud.toast_seq, toast_age_ = 0;
    } else if (dt > 0 && toast_age_ < 1e6f) {
        toast_age_ += dt;
    }
    for (int i = 0; i < HUD_BUTTONS; ++i) {
        button_live_[i] = false;
    }
    for (int i = 0; i < MENU_ROWS; ++i) {
        row_live_[i] = false;
    }
    close_live_ = false;
    const float toast = toast_alpha(hud);
    toast_shown_ = false;

    // this draw's colours: the light ones dimmed by night, everything faded as a cinematic view comes up
    const float cinematic = unit(hud.cinematic), kn = 1 - unit(hud.night) * unit(style.night_dim), fade = unit(1 - 2 * cinematic);
    Look k;
    k.text = shade(style.text, kn), k.muted = shade(style.muted, kn), k.accent = shade(style.accent, kn);
    k.edge = hex(style.edge), k.panel = hex(style.panel), k.card = hex(style.card), k.row = hex(style.row);
    k.row_off = mix565(k.card, k.row, 12), k.row_lit = mix565(k.row, k.text, 5), k.faint = mix565(k.muted, k.card, 14);
    k.on_text = k.edge, k.kn = kn;
    k.words = alpha_of(fade), k.panels = alpha_of(fade * float(std::clamp(style.panel_alpha, 0, 32)) / 32);
    k.text_edge = style.text_edge;
    const Canvas c(frame, transposed);

    if (menu && menu->open) {
        dim_frame(frame);
        draw_menu(c, *menu, hud, k, toast);
        return;
    }
    if (cinematic > 0.5f) {
        draw_cinematic(c, hud, k, toast);
        return;
    }
    const int top = style.inset + TOP;
    if (hud.quiet) {
        draw_toast(c, hud, k, top + 30, toast);
        return;
    }
    int below = top;
    if (hud.map) {
        draw_map(c, hud, k);
    } else {
        below = draw_top(c, hud, k) + 6;
    }
    draw_toast(c, hud, k, below, toast);
    draw_line(c, hud, k, draw_buttons(c, hud, k));
}

// The score, the meters and the stage along the top; returns the y under them.
int HudPainter::draw_top(const Canvas &c, const Hud &hud, const Look &k)
{
    const int y = style.inset + TOP;
    int bottom = y + CHIP_H, left_end = 0, right_start = W;
    // the meters: a panel at the top left, a row for each named one (its name, then its bar)
    const char *names[2] = {hud.meter_name, hud.meter2_name};
    const float values[2] = {hud.meter, hud.meter2};
    const uint32_t colors[2] = {hud.meter_color, hud.meter2_color};
    int shown[2], n = 0, name_w = 0;
    for (int i = 0; i < 2; ++i) {
        if (names[i] && names[i][0]) {
            shown[n++] = i;
            name_w = std::max(name_w, text_width(TEXT_SMALL, names[i]));
        }
    }
    if (n) {
        const int bar_w = W / 8, h = CHIP_H + (n - 1) * 11, w = PAD + name_w + 5 + bar_w + PAD, x = clear_x(y, h, CHIP_R);
        fill_round(c, x, y, w, h, CHIP_R, k.panel, k.panels);
        for (int j = 0; j < n; ++j) {
            const int i = shown[j], ly = y + 4 + j * 11, bx = x + PAD + name_w + 5;
            draw_text(c, TEXT_SMALL, x + PAD, ly, names[i], k.ink(k.muted));
            // the bar: a dark track, filled in its colour as far as its value (dimmed by night as the words are)
            const float v = values[i] > 0 ? (values[i] < 1 ? values[i] : 1) : 0;
            fill_round(c, bx, ly + 1, bar_w, BAR_H, 2, k.edge, k.words);
            fill_round(c, bx + 1, ly + 2, int(float(bar_w - 2) * v + 0.5f), BAR_H - 2, 1, shade(colors[i], k.kn), k.words);
        }
        left_end = x + w;
        bottom = std::max(bottom, y + h);
    }
    // the stage: a panel at the top right
    char s[24];
    if (hud.stage) {
        snprintf(s, sizeof(s), "Stage %d", hud.stage);
        const int w = text_width(TEXT_SMALL, s) + 2 * PAD, x = W - clear_x(y, CHIP_H, CHIP_R) - w;
        fill_round(c, x, y, w, CHIP_H, CHIP_R, k.panel, k.panels);
        draw_text(c, TEXT_SMALL, x + PAD, y + 4, s, k.ink(k.text));
        right_start = x;
    }
    // the score, large in the middle (moved aside as little as the panels need; under them if they leave no room)
    snprintf(s, sizeof(s), "%d", hud.score);
    const int sw = text_width(TEXT_LARGE, s);
    int sx = (W - sw) / 2, sy = y + 1;
    if (right_start - left_end - 16 >= sw) {
        sx = std::clamp(sx, left_end + 8, right_start - 8 - sw);
    } else {
        sy = bottom + 3;
    }
    draw_text(c, TEXT_LARGE, sx, sy, s, k.ink(k.text));
    bottom = std::max(bottom, sy + text_cap(TEXT_LARGE) + 1);
    if (hud.lifetime) {
        snprintf(s, sizeof(s), "Best %d", hud.lifetime);
        const int lw = text_width(TEXT_SMALL, s);
        draw_text(c, TEXT_SMALL, sx + (sw - lw) / 2, sy + 17, s, k.ink(k.muted));
        bottom = std::max(bottom, sy + 17 + text_cell(TEXT_SMALL));
    }
    return bottom;
}

// The message on a panel, its top at y, centred (two lines at most), faded by alpha.
void HudPainter::draw_toast(const Canvas &c, const Hud &hud, const Look &k, int y, float alpha)
{
    if (alpha <= 0) {
        return;
    }
    const Words<sizeof(hud.toast)> words(hud.toast);
    const int room = W - 2 * clear_x(y, CHIP_H + 10, CHIP_R) - 2 * PAD - 4;
    int widest = 0;
    const int lines = text_lines(TEXT_SMALL, words.s, room, 2, &widest);
    if (!lines) {
        return;
    }
    const int w = widest + 2 * PAD + 4, h = CHIP_H + (lines - 1) * 10, x = (W - w) / 2;
    const int a = alpha_of(alpha * float(k.words) / 32), pa = std::min(32, a * (k.panels + 8) / 32);
    round_rect(c, x, y, w, h, CHIP_R, k.accent, pa * 3 / 4, true);  // (a rim in the accent colour: the game speaking)
    fill_round(c, x + 1, y + 1, w - 2, h - 2, CHIP_R - 1, k.panel, pa);
    draw_text_box(c, TEXT_SMALL, x + PAD + 2, y + 4, widest, 2, TEXT_CENTER, words.s, k.ink(k.text, a));
    toast_shown_ = true;
}

// The game's buttons in a row along the bottom; returns their top (H: no buttons).
int HudPainter::draw_buttons(const Canvas &c, const Hud &hud, const Look &k)
{
    int n = 0, natural = 44;
    for (const HudButton &b : hud.button) {
        if (b.label[0]) {
            ++n;
            natural = std::max(natural, text_width(TEXT_SMALL, Words<sizeof(b.label)>(b.label).s) + 2 * BUTTON_PAD + 4);
        }
    }
    if (!n) {
        return H;
    }
    // as wide as the widest label needs (all alike), as far as the row's room goes
    const int y = H - style.inset - 2 - BUTTON_H, room = W - 2 * clear_x(y, BUTTON_H, BUTTON_R);
    const int w = std::min(natural, (room - (n - 1) * BUTTON_GAP) / n);
    int x = (W - (n * w + (n - 1) * BUTTON_GAP)) / 2;
    for (int i = 0; i < HUD_BUTTONS; ++i) {
        const HudButton &b = hud.button[i];
        if (!b.label[0]) {
            continue;
        }
        const Words<sizeof(b.label)> label(b.label);
        if (b.on) {  // lit: filled in the accent colour, dark words
            fill_round(c, x, y, w, BUTTON_H, BUTTON_R, k.accent, k.words);
            TextInk ink = k.flat(k.on_text);
            ink.alpha = uint8_t(k.words);
            draw_text_fit(c, TEXT_SMALL, x + BUTTON_PAD, y + 6, w - 2 * BUTTON_PAD, TEXT_CENTER, label.s, ink);
        } else {
            round_rect(c, x, y, w, BUTTON_H, BUTTON_R, k.muted, k.panels / 3, true);  // (a faint rim)
            fill_round(c, x + 1, y + 1, w - 2, BUTTON_H - 2, BUTTON_R - 1, k.panel, std::min(32, k.panels + 4));
            draw_text_fit(c, TEXT_SMALL, x + BUTTON_PAD, y + 6, w - 2 * BUTTON_PAD, TEXT_CENTER, label.s, k.ink(k.text));
        }
        button_[i] = {int16_t(x), int16_t(y), int16_t(w), int16_t(BUTTON_H)};
        button_live_[i] = k.words > 0;
        x += w + BUTTON_GAP;
    }
    return y;
}

// The status line on a panel along the bottom, over the buttons (or in their place).
void HudPainter::draw_line(const Canvas &c, const Hud &hud, const Look &k, int buttons_y)
{
    if (!hud.line[0]) {
        return;
    }
    const Words<sizeof(hud.line)> line(hud.line);
    const int y = buttons_y < H ? buttons_y - 4 - CHIP_H : H - style.inset - 2 - CHIP_H;
    const int room = W - 2 * clear_x(y, CHIP_H, CHIP_R) - 2 * PAD;
    const int tw = std::min(room, text_width(TEXT_SMALL, line.s)), w = tw + 2 * PAD, x = (W - w) / 2;
    fill_round(c, x, y, w, CHIP_H, CHIP_R, k.panel, k.panels);
    draw_text_fit(c, TEXT_SMALL, x + PAD, y + 4, tw, TEXT_LEFT, line.s, k.ink(k.text));
}

// The map's marks: a dot in its tone's colour, its name beside it; the vehicle an arrow.
void HudPainter::draw_map(const Canvas &c, const Hud &hud, const Look &k)
{
    // by MapMark::tone: known, done, the job's, the pin, not yet visited, a camp, a base, a run's start
    static const uint32_t TONES[8] = {0xF4F0E4, 0x7CD46A, 0xF4B740, 0xFF5B4A, 0x9AA1AA, 0xF08A3C, 0x5AA9F2, 0xF2E35A};
    const int marks = std::clamp(hud.map_marks, 0, MAP_MARKS);
    for (int i = 0; i < marks; ++i) {
        const MapMark &mk = hud.map_mark[i];
        const int x = mk.x / 2, y = mk.y / 2;  // (panel pixels: the frame's doubled)
        fill_round(c, x - 3, y - 3, 7, 7, 3, k.edge, k.words);
        fill_round(c, x - 2, y - 2, 5, 5, 2, shade(TONES[mk.tone & 7], k.kn), k.words);
        const Words<sizeof(mk.name)> name(mk.name);
        if (name.s[0]) {
            const int tw = text_width(TEXT_SMALL, name.s);
            const int tx = x + 6 + tw <= W - style.inset ? x + 6 : x - 6 - tw;
            draw_text(c, TEXT_SMALL, tx, y - 4, name.s, k.ink(k.text));
        }
    }
    if (hud.map_truck_x >= 0) {
        // an arrow pointing along the vehicle's heading (0 up the map, clockwise), dark-edged
        const float x = float(hud.map_truck_x) / 2, y = float(hud.map_truck_y) / 2;
        const float turn = hud.map_truck_yaw, yaw = turn > -100 && turn < 100 ? turn : 0, s = sinf(yaw), co = cosf(yaw);
        static const float SHAPE[4][2] = {{0, -7}, {-5, 5}, {0, 2.5f}, {5, 5}};
        P2 p[4];
        for (int i = 0; i < 4; ++i) {
            p[i] = {x + SHAPE[i][0] * co - SHAPE[i][1] * s, y + SHAPE[i][0] * s + SHAPE[i][1] * co};
        }
        static const int OFFSETS[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        for (int pass = 0; pass < 5; ++pass) {
            const float ox = pass < 4 ? float(OFFSETS[pass][0]) : 0, oy = pass < 4 ? float(OFFSETS[pass][1]) : 0;
            const P2 a[3] = {{p[0].x + ox, p[0].y + oy}, {p[1].x + ox, p[1].y + oy}, {p[2].x + ox, p[2].y + oy}};
            const P2 b[3] = {{p[0].x + ox, p[0].y + oy}, {p[2].x + ox, p[2].y + oy}, {p[3].x + ox, p[3].y + oy}};
            const uint16_t color = pass < 4 ? k.edge : k.accent;
            fill_poly(c.frame, a, 3, color, c.transposed);
            fill_poly(c.frame, b, 3, color, c.transposed);
        }
    }
}

// A view seen bare: the title large across the lower frame, the subtitle (or a message) under it, fading in.
void HudPainter::draw_cinematic(const Canvas &c, const Hud &hud, const Look &k, float toast)
{
    const int a = alpha_of((unit(hud.cinematic) - 0.5f) * 2);
    const Words<sizeof(hud.title)> title(hud.title);
    const Words<sizeof(hud.subtitle)> subtitle(hud.subtitle);
    const int room = W - 2 * (style.inset + 12);
    // large on up to two lines if it fits so, else small
    const TextFace face = text_lines(TEXT_LARGE, title.s, room, 3) <= 2 ? TEXT_LARGE : TEXT_SMALL;
    const int lines = text_lines(face, title.s, room, 2);
    int y = H * 7 / 10 - (lines - 1) * text_pitch(face);
    if (lines) {
        draw_text_box(c, face, (W - room) / 2, y, room, 2, TEXT_CENTER, title.s, k.ink(k.text, a));
        y += lines * text_pitch(face) + 3;
    }
    if (toast > 0) {
        const Words<sizeof(hud.toast)> words(hud.toast);
        draw_text_box(c, TEXT_SMALL, (W - room) / 2, y, room, 2, TEXT_CENTER, words.s, k.ink(k.text, alpha_of(toast)));
        toast_shown_ = true;
    } else if (subtitle.s[0]) {
        draw_text_box(c, TEXT_SMALL, (W - room) / 2, y, room, 2, TEXT_CENTER, subtitle.s, k.ink(k.muted, a));
    }
}

// The menu's card over the dimmed frame.
void HudPainter::draw_menu(const Canvas &c, const Menu &m, const Hud &hud, const Look &k, float toast)
{
    const int n = std::clamp(m.rows, 0, MENU_ROWS);
    const Words<sizeof(m.title)> title(m.title);
    const Words<sizeof(m.close)> close(m.close);
    const Words<sizeof(m.body)> body(m.body);
    const Words<sizeof(hud.toast)> notice(hud.toast);
    const char *words = toast > 0 ? notice.s : body.s;  // (a message from the game: in the body's place)
    const int close_w = std::max(56, text_width(TEXT_SMALL, close.s[0] ? close.s : "Close") + 2 * 12);

    // its size: as wide as the frame allows (within reason), as tall as what it holds (squeezed to fit the frame)
    int w = std::min(W - 2 * (style.inset + 3), 300), x = (W - w) / 2;
    const int room_h = H - 2 * (style.inset + 2);
    int rh[MENU_ROWS], gap = ROW_GAP, tight = 0, body_most = 3, h = 0, title_h = 0, body_lines = 0, r = 8;
    bool large = false;
    for (int pass = 0; pass < 2; ++pass) {
        const int inner = w - 2 * CARD_PAD;
        large = text_width(TEXT_LARGE, title.s) <= inner - 2 * r;
        for (int squeeze = 0;; ++squeeze) {
            title_h = title.s[0] ? (large ? text_cap(TEXT_LARGE) + 5 : text_cell(TEXT_SMALL) + 2) : 0;
            body_lines = text_lines(TEXT_SMALL, words, inner, body_most);
            h = CARD_PAD + title_h + (title_h ? 4 : 0) + (body_lines ? body_lines * 10 + 3 : 0);
            for (int i = 0; i < n; ++i) {  // (a row with no words: not shown)
                rh[i] = m.row[i][0] ? (m.sub[i][0] ? ROW_H2 : ROW_H) - tight : 0;
                h += rh[i] ? rh[i] + gap : 0;
            }
            h += 3 + CLOSE_H + CARD_PAD;
            if (h <= room_h || squeeze > 4) {
                break;
            }
            // too tall: two body lines, then the rows tighter, then one body line, then the title small
            if (body_most > 2) {
                --body_most;
            } else if (gap > 2) {
                gap = 2, tight = 3;
            } else if (body_most > 1) {
                --body_most;
            } else {
                large = false;
            }
        }
        if (h > room_h && n) {  // still too tall: the rows share what is left, down to what their words need
            const int cut = (h - room_h + n - 1) / n;
            for (int i = 0; i < n; ++i) {
                const int was = rh[i];
                rh[i] = was ? std::max(m.sub[i][0] ? 20 : 13, was - cut) : 0;
                h -= was - rh[i];
            }
        }
        // its corners: rounded enough to keep clear of the display's (else in from the sides)
        const int y0 = (H - h) / 2;
        int cx = clear_x(y0, h, r);
        while (cx > x && r < 30) {
            cx = clear_x(y0, h, ++r);
        }
        if (cx <= x) {
            break;
        }
        x = cx, w = W - 2 * cx;
    }
    const int y0 = (H - h) / 2, inner = w - 2 * CARD_PAD, ix = x + CARD_PAD;
    fill_round(c, x, y0, w, h, r, k.card, 32);

    int y = y0 + CARD_PAD;
    if (title_h) {
        const TextFace face = large ? TEXT_LARGE : TEXT_SMALL;
        draw_text_fit(c, face, ix + r / 2, y, inner - r, TEXT_CENTER, title.s, k.flat(k.text));
        y += title_h;
        span(c, ix, ix + inner, y + 1, k.row, 32);  // (a rule under it)
        y += 4;
    }
    if (body_lines) {
        draw_text_box(c, TEXT_SMALL, ix, y, inner, body_lines, toast > 0 ? TEXT_CENTER : TEXT_LEFT, words, k.flat(toast > 0 ? k.accent : k.muted));
        toast_shown_ = toast > 0;
        y += body_lines * 10 + 3;
    }
    for (int i = 0; i < n; ++i) {
        const int h_i = rh[i];
        if (!h_i) {
            continue;
        }
        const Words<sizeof(m.row[i])> name(m.row[i]);
        const Words<sizeof(m.note[i])> note(m.note[i]);
        const Words<sizeof(m.sub[i])> sub(m.sub[i]);
        // a button raised (lit along its top), or greyed and flat when not enabled; a plain row tells, it is not a
        // button: no panel, its words at full strength
        const bool plain = m.plain[i], on = m.enabled[i] && !plain;
        if (!plain) {
            fill_round(c, ix, y, inner, h_i, 4, on ? k.row : k.row_off, 32);
        }
        if (on) {
            span(c, ix + 3, ix + inner - 3, y, k.row_lit, 32);
        }
        const uint16_t ink = on || plain ? k.text : k.faint, sub_ink = on || plain ? k.muted : k.faint;
        int lx = ix + 5;
        const int name_y = y + (sub.s[0] ? (h_i - 17) / 2 : (h_i - 7) / 2);
        if (m.swatch[i] >> 24) {  // a paint chip in its colour
            const int sy = y + (h_i - 11) / 2;
            fill_round(c, lx, sy, 11, 11, 3, k.edge, 32);
            fill_round(c, lx + 1, sy + 1, 9, 9, 2, hex(m.swatch[i] & 0xFFFFFF), on || plain ? 32 : 16);
            lx += 15;
        }
        // its note at the right, its pips (how many of how many) left of the note or on the second line
        int right = ix + inner - 5;
        if (note.s[0]) {
            const int nw = std::min(inner / 3, text_width(TEXT_SMALL, note.s));
            draw_text_fit(c, TEXT_SMALL, right - nw, name_y, nw, TEXT_RIGHT, note.s, k.flat(on ? k.accent : plain ? k.muted : k.faint));
            right -= nw + 6;
        }
        const int have = m.pips[i] & 15, of = std::min(m.pips[i] >> 4, 10);
        int sub_right = ix + inner - 5;
        if (of) {
            const int pw = of * 6 - 2, py = sub.s[0] ? name_y + 11 : name_y + 1;
            int px = (sub.s[0] ? sub_right : right) - pw;
            for (int p = 0; p < of; ++p, px += 6) {
                fill_round(c, px, py, 4, 5, 1, p < have ? (on || plain ? k.accent : k.faint) : k.edge, 32);
            }
            if (sub.s[0]) {
                sub_right -= pw + 6;
            } else {
                right -= pw + 6;
            }
        }
        draw_text_fit(c, TEXT_SMALL, lx, name_y, right - lx, TEXT_LEFT, name.s, k.flat(ink));
        if (sub.s[0]) {
            draw_text_fit(c, TEXT_SMALL, lx, name_y + 10, sub_right - lx, TEXT_LEFT, sub.s, k.flat(sub_ink));
        }
        row_[i] = {int16_t(ix), int16_t(y), int16_t(inner), int16_t(h_i)};
        row_live_[i] = on;
        y += h_i + gap;
    }
    // the way out: a button at the bottom, in the middle
    const int cy = y0 + h - CARD_PAD - CLOSE_H, cxl = x + (w - close_w) / 2;
    fill_round(c, cxl, cy, close_w, CLOSE_H, CLOSE_H / 2, k.row, 32);
    span(c, cxl + 6, cxl + close_w - 6, cy, k.row_lit, 32);
    draw_text_fit(c, TEXT_SMALL, cxl + 6, cy + 5, close_w - 12, TEXT_CENTER, close.s[0] ? close.s : "Close", k.flat(k.text));
    close_ = {int16_t(cxl), int16_t(cy), int16_t(close_w), int16_t(CLOSE_H)};
    close_live_ = true;
}

int HudPainter::button_at(int x, int y) const
{
    for (int i = 0; i < HUD_BUTTONS; ++i) {
        if (button_live_[i] && button_[i].hit(x, y, BUTTON_GAP / 2, 4)) {
            return i;
        }
    }
    return -1;
}

int HudPainter::menu_row_at(int x, int y) const
{
    if (close_live_ && close_.hit(x, y, 4, 3)) {
        return -2;
    }
    for (int i = 0; i < MENU_ROWS; ++i) {
        if (row_live_[i] && row_[i].hit(x, y, 0, ROW_GAP / 2)) {
            return i;
        }
    }
    return -1;
}

}  // namespace lampwork
