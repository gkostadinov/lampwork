// SPDX-License-Identifier: Apache-2.0
// Land for 3D scenes, and a scene to draw it with everything on it:
// - Heightfield: a grid of heights (a game's own function, often noise,
//   costly) worked out once a lattice point and kept in a direct-mapped
//   cache, so drawing and physics near the camera reuse them. Each cell is
//   two triangles split corner (0,0) to (1,1); ground() is exact to them.
// - CellCache<T>: the same cache for anything a game works out per cell
//   (colours, what grows there).
// - Scene: items (cells, objects, effects) with a depth, sorted far to near,
//   drawn by the game in that order (the painter's algorithm).
// - The land drawn: a Heightfield's cells in view put in a Scene (add_cells),
//   each drawn as its two triangles in a colour of the game's (draw_land_cell)
//   or by height and slope (LandColours); draw_land() for land alone.
#pragma once

#include "lampwork_light.h"

namespace lampwork {

struct Ground {
    float h;
    V3 n;  // up, unit
};

class Heightfield {
public:
    using HeightFn = float (*)(void *ctx, float x, float z);
    void init(float cell, HeightFn fn, void *ctx);
    void forget();  // the land changed: work everything out again
    float cell() const
    {
        return cell_;
    }
    float vh(int i, int j);  // the height at lattice point (i, j)
    V3 vertex(int i, int j)
    {
        return {float(i) * cell_, vh(i, j), float(j) * cell_};
    }
    Ground ground(float x, float z);

private:
    static constexpr int N = 64;  // a power of two: 64 x 64 points round the camera
    float cell_ = 1;
    HeightFn fn_ = nullptr;
    void *ctx_ = nullptr;
    struct Slot {
        int32_t i, j;
        float h;
    } slot_[N * N];
};

template <class T, int N = 64>
class CellCache {
public:
    void forget()
    {
        for (Slot &s : slot_) {
            s.valid = false;
        }
    }
    // The value for cell (i, j), made by make(i, j, &value) the first time.
    template <class Make>
    const T &get(int i, int j, Make make)
    {
        Slot &s = slot_[(uint32_t(j) & (N - 1)) * N + (uint32_t(i) & (N - 1))];
        if (!s.valid || s.i != i || s.j != j) {
            make(i, j, &s.v);
            s.i = i, s.j = j, s.valid = true;
        }
        return s.v;
    }

private:
    struct Slot {
        int32_t i = 0, j = 0;
        bool valid = false;
        T v;
    } slot_[N * N];
};

struct SceneItem {
    float depth;
    uint16_t kind;
    int32_t a, b;
};
class Scene {
public:
    static constexpr int MAX = 2400;
    void clear()
    {
        n_ = 0;
    }
    // The first n items kept, those added after them dropped.
    void truncate(int n)
    {
        n_ = n < 0 ? 0 : n < n_ ? n : n_;
    }
    // false: the scene is full (MAX items), and this one was left out.
    bool add(float depth, int kind, int a, int b = 0)
    {
        if (n_ >= MAX) {
            return false;
        }
        items_[n_++] = {depth, uint16_t(kind), a, b};
        return true;
    }
    void sort();  // far first
    int size() const
    {
        return n_;
    }
    const SceneItem &operator[](int i) const
    {
        return items_[i];
    }

private:
    SceneItem items_[MAX];
    int n_ = 0;
};

// Whether a point (with a radius) is worth drawing: in front, within reach,
// inside the view (with margin). depth: its camera-space depth.
bool in_view(const Camera &cam, V3 c, float radius, float reach, float *depth);

// ---- the land, drawn --------------------------------------------------------------------------
// The usual way to draw a Heightfield: the cells in view put in a Scene with the game's own things, sorted far to near,
// and each cell drawn as it comes, its two triangles in colours the game gives. Land alone takes one call:
//
//     draw_land(fb, cam, land, scene, 64, [&](int i, int j, int, const V3 &n, const V3 &mid) {
//         return light.px(colours.at(i, j, n, mid), n, mid, cam.pos);  // grass by height, rock where steep
//     });
//
// With other things among the cells, put them in the scene too (first, so a full scene leaves out far cells rather
// than them) and draw each item as it comes:
//
//     scene.clear();
//     // a thing on the land keyed nearer than its middle by half a cell's diagonal and its radius, so the cells under
//     // it are drawn before it (keyed at its middle, a ball over the far half of a cell is painted over by that cell)
//     scene.add(cam.to_cam(ball_at).z - 0.71f * land.cell() - 0.5f, K_BALL, 0);
//     add_cells(scene, land, cam, 64, K_CELL);
//     scene.sort();
//     for (int k = 0; k < scene.size(); ++k) {
//         const SceneItem &it = scene[k];
//         if (it.kind == K_CELL) {
//             draw_land_cell(fb, cam, land, it.a, it.b, shade);
//         } else {
//             draw_ball(fb, cam, light, ball_at, 0.5f, 0x3A7BD5);  // (lampwork_ball.h)
//         }
//     }
//
// They are inline, so they cost what the same loops written in a game would: the work is the engine's in_view(),
// Heightfield::vh() and Camera::poly_world(), on a board from IRAM. A cell is two polygons (lampwork::stats' polys).
// A shade function takes n and mid by const reference, as above: taken by value, a board's compiler copies them
// through memory for each triangle (about two dozen more instructions a triangle on the ESP32-S31).

// Every cell within reach of the camera whose middle in_view() passes, added to the scene as an item of this kind:
// a = i, b = j, depth its middle's. How many were added. When more are in view than the scene has room for, the
// nearest go in and the farthest are left out (the cells are added again from the camera outwards, ring by ring,
// until it is full), and so would anything added after them: add a game's own items first. (examples/hello's land,
// 64 m of 2.5 m cells, takes about 800 of Scene::MAX.)
inline int add_cells(Scene &scene, Heightfield &land, const Camera &cam, float reach, int kind = 0)
{
    const float cell = land.cell();
    const int ci = int(floorf(cam.pos.x / cell)), cj = int(floorf(cam.pos.z / cell)), r = int(reach / cell) + 1;
    const int start = scene.size();
    auto take = [&](int i, int j) {  // false: in view, but the scene is full
        float depth;
        return !in_view(cam, land.vertex(i, j) + V3{cell / 2, 0, cell / 2}, cell, reach, &depth) ||
               scene.add(depth, kind, i, j);
    };
    auto rows = [&]() {  // (row by row: the order the scene has always had them in)
        for (int j = cj - r; j <= cj + r; ++j) {
            for (int i = ci - r; i <= ci + r; ++i) {
                if (!take(i, j)) {
                    return false;
                }
            }
        }
        return true;
    };
    if (!rows()) {
        scene.truncate(start);
        for (int d = 0; d <= r; ++d) {  // the square ring d cells out: its first and last rows whole, its sides' ends
            for (int j = cj - d; j <= cj + d; ++j) {
                const int step = j == cj - d || j == cj + d ? 1 : 2 * d;
                for (int i = ci - d; i <= ci + d; i += step) {
                    if (!take(i, j)) {
                        return scene.size() - start;
                    }
                }
            }
        }
    }
    return scene.size() - start;
}

// Cell (i, j)'s two triangles, split as Heightfield::ground() has them, corner (i, j) to (i + 1, j + 1). Always
// inlined, as the loops it replaced were: a board's compiler otherwise calls it, once a cell a frame.
LAMPWORK_INLINE void cell_tris(Heightfield &land, int i, int j, V3 tris[2][3])
{
    const V3 a = land.vertex(i, j), b = land.vertex(i + 1, j), c = land.vertex(i + 1, j + 1), d = land.vertex(i, j + 1);
    tris[0][0] = a, tris[0][1] = b, tris[0][2] = c;
    tris[1][0] = a, tris[1][1] = c, tris[1][2] = d;
}

// A land triangle's normal (unit, upwards) and middle, as cell_tris() makes them.
LAMPWORK_INLINE void tri_shape(const V3 *t, V3 *n, V3 *mid)
{
    *n = norm(cross(t[2] - t[0], t[1] - t[0]));
    *mid = (t[0] + t[1] + t[2]) * (1.f / 3);
}

// Cell (i, j) drawn: triangle k (0, 1) in shade(i, j, k, n, mid), an RGB565 colour from its normal and middle.
template <class Shade>
inline void draw_land_cell(uint16_t *fb, const Camera &cam, Heightfield &land, int i, int j, Shade shade)
{
    V3 tris[2][3];
    cell_tris(land, i, j, tris);
    for (int k = 0; k < 2; ++k) {
        // (tri_shape()'s sums, kept in registers: through its pointers they would go through memory on a board)
        const V3 *t = tris[k];
        const V3 n = norm(cross(t[2] - t[0], t[1] - t[0])), mid = (t[0] + t[1] + t[2]) * (1.f / 3);
        cam.poly_world(fb, t, 3, shade(i, j, k, n, mid));
    }
}

// The land alone: the scene cleared, the cells within reach in view added, sorted far to near and drawn, each
// triangle in shade (as draw_land_cell()'s). How many cells were drawn.
template <class Shade>
inline int draw_land(uint16_t *fb, const Camera &cam, Heightfield &land, Scene &scene, float reach, Shade shade)
{
    scene.clear();
    add_cells(scene, land, cam, reach);
    scene.sort();
    for (int k = 0; k < scene.size(); ++k) {
        draw_land_cell(fb, cam, land, scene[k].a, scene[k].b, shade);
    }
    return scene.size();
}

// Land coloured by its height and slope (0xRRGGBB, for Light::px): from low to high as the ground rises from y0 to
// y1 (m), each cell a little different (vary: 0 none, 1 all hash), and rock where steeper than steep (a normal's y
// under it). The defaults are examples/hello's grass.
struct LandColours {
    uint32_t low = 0x5C8C3A, high = 0xA2BC5C, rock = 0x9A9282;
    float y0 = -10, y1 = 12, steep = 0.78f, vary = 0.2f;
    uint32_t seed = 1;  // the cells' differences
    uint32_t at(int i, int j, V3 n, V3 mid) const
    {
        return at(i, j, n, mid, seed);
    }
    // With the cells' seed given: a game's `static constexpr LandColours` then folds to constants, as colours
    // written into its own loop would (a member's fields are read for each triangle).
    uint32_t at(int i, int j, V3 n, V3 mid, uint32_t cells_seed) const
    {
        const float k = smoothstep(y0, y1, mid.y) * (1 - vary) + vary * hash2(i, j, cells_seed);
        return n.y < steep ? rock : mixhex(low, high, k);
    }
};

}  // namespace lampwork
