// SPDX-License-Identifier: Apache-2.0
// A lit ball: a sphere of flat faces, the unit icosphere (an icosahedron with each triangle cut in four: 42 corners,
// 80 faces), made once on the first call in static storage, so nothing is allocated while drawing. draw_ball() draws
// the faces turned to the camera, each lit by a Light and the ball fogged by its distance; a ball is convex, so those
// faces never overlap and need no sorting. Seen small (under detail_px across) it draws the icosahedron's own 20
// faces instead.
//
//     // a blue ball 1 m across resting on the land at (x, z), lit as the land is, a little shiny
//     draw_ball(fb, cam, light, {x, land.ground(x, z).h + 0.5f, z}, 0.5f, 0x3A7BD5, 0.4f);
//
// In a Scene with land cells, add it keyed nearer than its middle by half a cell's diagonal and its radius
// (cam.to_cam(at).z - 0.71f * land.cell() - radius), so the cells under it are drawn first, and draw it when its turn
// comes (lampwork_terrain.h shows how): keyed at its middle, a ball over a cell's far half is painted over by that
// cell. Cost: the faces turned to the camera, about 40 polygons up close and 10 when small (lampwork::stats counts
// them in polys), each lit once and filled by Camera::poly_world().
#pragma once

#include "lampwork_light.h"

namespace lampwork {

// The unit icosphere: every corner one unit from the middle.
struct Icosphere {
    static constexpr int VERTS = 42, FACES = 80, BASE_FACES = 20;
    struct Face {
        uint8_t v[3];  // its corners, in the order that makes cross(b - a, c - a) point outwards
        V3 n;          // its plane's normal, outwards, unit
        float d;       // and its distance from the middle (dot(n, a corner))
    };
    V3 v[VERTS];             // the icosahedron's 12 corners first, then the middles of its 30 edges
    Face face[FACES];        // the fine faces, each of the icosahedron's cut in four
    Face base[BASE_FACES];   // the icosahedron's own, on corners 0..11
};
// The icosphere, made on the first call (not thread-safe the first time: call it once at start-up to share it).
const Icosphere &icosphere();

// A ball of radius (m) at a world point, colour 0xRRGGBB lit by light (gloss as Light::lit's: a highlight and a rim),
// mixed towards light.haze by its distance. Small on the screen, under detail_px across, it draws 20 faces, not 80,
// a little bigger than the sphere's corners so that it covers as much of the screen as the 80 do.
void draw_ball(uint16_t *fb, const Camera &cam, const Light &light, V3 at, float radius, uint32_t color, float gloss = 0,
               float detail_px = 24);

}  // namespace lampwork
