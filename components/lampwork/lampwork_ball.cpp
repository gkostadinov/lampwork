// SPDX-License-Identifier: Apache-2.0
// A lit ball (lampwork_ball.h).
#include "lampwork_ball.h"

#include <algorithm>

namespace lampwork {

namespace {

Icosphere sphere;  // (static storage: made once by icosphere(), nothing allocated)
bool made = false;

// The icosahedron: its corners on three golden rectangles, and its faces by corner.
constexpr float GOLDEN = 1.6180339887f;
// The icosahedron sits further inside the sphere than the 80 faces do (its faces 0.79 from the middle, theirs 0.93):
// drawn this much bigger, its outline covers as much as theirs on average (the square root of their surfaces' ratio,
// 11.666 to 9.575), so a ball doesn't shrink as it goes small enough to switch.
constexpr float BASE_SIZE = 1.1038f;
const V3 CORNERS[12] = {
    {-1, GOLDEN, 0}, {1, GOLDEN, 0}, {-1, -GOLDEN, 0}, {1, -GOLDEN, 0}, {0, -1, GOLDEN}, {0, 1, GOLDEN},
    {0, -1, -GOLDEN}, {0, 1, -GOLDEN}, {GOLDEN, 0, -1}, {GOLDEN, 0, 1}, {-GOLDEN, 0, -1}, {-GOLDEN, 0, 1},
};
const uint8_t FACES[Icosphere::BASE_FACES][3] = {
    {0, 11, 5}, {0, 5, 1}, {0, 1, 7}, {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4}, {11, 10, 2}, {10, 7, 6}, {7, 1, 8},
    {3, 9, 4}, {3, 4, 2}, {3, 2, 6}, {3, 6, 8}, {3, 8, 9}, {4, 9, 5}, {2, 4, 11}, {6, 2, 10}, {8, 6, 7}, {9, 8, 1},
};

// A face on corners a, b, c, turned so that cross(b - a, c - a) points outwards, with its plane.
Icosphere::Face face_of(int a, int b, int c)
{
    const V3 *v = sphere.v;
    V3 n = cross(v[b] - v[a], v[c] - v[a]);
    if (dot(n, v[a] + v[b] + v[c]) < 0) {
        std::swap(b, c);
        n = n * -1;
    }
    Icosphere::Face f;
    f.v[0] = uint8_t(a), f.v[1] = uint8_t(b), f.v[2] = uint8_t(c);
    f.n = norm(n);
    f.d = dot(f.n, v[a]);
    return f;
}

// The corner in the middle of the edge from a to b, made the first time an edge is asked for (each is asked for by
// both its faces).
struct Edges {
    int ends[30][3];  // a, b (a < b) and the middle corner
    int n = 0, corners = 12;
    int middle(int a, int b)
    {
        if (a > b) {
            std::swap(a, b);
        }
        for (int e = 0; e < n; ++e) {
            if (ends[e][0] == a && ends[e][1] == b) {
                return ends[e][2];
            }
        }
        sphere.v[corners] = norm((sphere.v[a] + sphere.v[b]) * 0.5f);
        ends[n][0] = a, ends[n][1] = b, ends[n][2] = corners;
        ++n;
        return corners++;
    }
};

void make()
{
    for (int k = 0; k < 12; ++k) {
        sphere.v[k] = norm(CORNERS[k]);
    }
    Edges edges;
    for (int f = 0; f < Icosphere::BASE_FACES; ++f) {
        const int a = FACES[f][0], b = FACES[f][1], c = FACES[f][2];
        sphere.base[f] = face_of(a, b, c);
        const int ab = edges.middle(a, b), bc = edges.middle(b, c), ca = edges.middle(c, a);
        Icosphere::Face *four = sphere.face + 4 * f;
        four[0] = face_of(a, ab, ca);
        four[1] = face_of(b, bc, ab);
        four[2] = face_of(c, ca, bc);
        four[3] = face_of(ab, bc, ca);
    }
}

}  // namespace

const Icosphere &icosphere()
{
    if (!made) {
        make();
        made = true;
    }
    return sphere;
}

void draw_ball(uint16_t *fb, const Camera &cam, const Light &light, V3 at, float radius, uint32_t color, float gloss, float detail_px)
{
    const V3 c = cam.to_cam(at);
    if (!(radius > 0) || c.z + radius <= cam.z_near) {
        return;  // (none, or behind the camera)
    }
    // off the screen altogether (past a side by more than its radius; the view's widest half taken both ways, so a
    // ball in sight is never left out)
    const float half = std::max(std::max(cam.cx, float(W) - cam.cx), std::max(cam.cy, float(H) - cam.cy));
    const float past = radius * sqrtf(cam.focal * cam.focal + half * half);
    if (cam.focal * fabsf(c.x) - half * c.z > past || cam.focal * fabsf(c.y) - half * c.z > past) {
        return;
    }
    LAMPWORK_COUNT(++stats.meshes);
    const Icosphere &s = icosphere();
    const bool fine = c.z <= radius || 2 * radius * cam.focal >= detail_px * c.z;  // (near, or big on the screen)
    const Icosphere::Face *faces = fine ? s.face : s.base;
    const int n = fine ? Icosphere::FACES : Icosphere::BASE_FACES;
    const float size = fine ? radius : radius * BASE_SIZE;
    const V3 eye = cam.pos - at;  // (the camera, from the middle)
    const C3 haze = c3(light.haze);
    const float fog = light.fog(length(eye));
    for (int f = 0; f < n; ++f) {
        const Icosphere::Face &face = faces[f];
        if (dot(face.n, eye) <= face.d * size) {
            continue;  // turned away (a ball's faces turned to the camera never overlap: no order needed)
        }
        const V3 w[3] = {at + s.v[face.v[0]] * size, at + s.v[face.v[1]] * size, at + s.v[face.v[2]] * size};
        const V3 mid = (w[0] + w[1] + w[2]) * (1.f / 3);
        cam.poly_world(fb, w, 3, to565(mixc(light.lit(color, face.n, mid, cam.pos, gloss), haze, fog)));
    }
}

}  // namespace lampwork
