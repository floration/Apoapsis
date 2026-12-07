#pragma once
// Procedural meshes shared by the renderer (draw meshes) and game.dll (collision), so what you
// see is exactly what you collide with.

#include "core/core_math.h"

// Unit icosphere as a triangle list (3 positions per triangle, counter-clockwise from outside).
// subdiv 4 gives 5120 triangles. `out` must hold icosphere_vertex_count(subdiv) positions.
inline u32 icosphere_vertex_count(u32 subdiv) {
    u32 tris = 20;
    for (u32 i = 0; i < subdiv; ++i) tris *= 4;
    return tris * 3;
}

inline void icosphere_split(vec3 a, vec3 b, vec3 c, u32 depth, vec3* out, u32* n) {
    if (depth == 0) {
        out[(*n)++] = a;
        out[(*n)++] = b;
        out[(*n)++] = c;
        return;
    }
    vec3 ab = normalize_or_zero(a + b), bc = normalize_or_zero(b + c), ca = normalize_or_zero(c + a);
    icosphere_split(a, ab, ca, depth - 1, out, n);
    icosphere_split(ab, b, bc, depth - 1, out, n);
    icosphere_split(ca, bc, c, depth - 1, out, n);
    icosphere_split(ab, bc, ca, depth - 1, out, n);
}

inline u32 icosphere_build(u32 subdiv, vec3* out) {
    const f32 t = 1.6180339887f;
    const vec3 v[12] = {
        V3(-1, t, 0), V3(1, t, 0), V3(-1, -t, 0), V3(1, -t, 0), V3(0, -1, t), V3(0, 1, t),
        V3(0, -1, -t), V3(0, 1, -t), V3(t, 0, -1), V3(t, 0, 1), V3(-t, 0, -1), V3(-t, 0, 1),
    };
    static const u8 f[20][3] = {
        {0, 11, 5}, {0, 5, 1},  {0, 1, 7},   {0, 7, 10}, {0, 10, 11}, {1, 5, 9}, {5, 11, 4},
        {11, 10, 2}, {10, 7, 6}, {7, 1, 8},  {3, 9, 4},  {3, 4, 2},   {3, 2, 6}, {3, 6, 8},
        {3, 8, 9},   {4, 9, 5},  {2, 4, 11}, {6, 2, 10}, {8, 6, 7},   {9, 8, 1},
    };
    u32 n = 0;
    for (u32 i = 0; i < 20; ++i)
        icosphere_split(normalize_or_zero(v[f[i][0]]), normalize_or_zero(v[f[i][1]]), normalize_or_zero(v[f[i][2]]),
                        subdiv, out, &n);
    return n;
}

#define ICOSPHERE_SUBDIV 4
#define ICOSPHERE_VERTS 15360  // icosphere_vertex_count(4)
