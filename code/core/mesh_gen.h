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

// Torus around the Y axis: the tube's centre circle has radius 1 in the XZ plane and the tube
// radius is TORUS_MINOR. Triangle list (counter-clockwise from outside) plus smooth normals.
#define TORUS_MINOR 0.3f
#define TORUS_SEG_U 48
#define TORUS_SEG_V 16
#define TORUS_VERTS (TORUS_SEG_U * TORUS_SEG_V * 6)

inline void torus_point(f32 u, f32 v, vec3* p, vec3* n) {
    f32 cu = std::cos(u), su = std::sin(u), cv = std::cos(v), sv = std::sin(v);
    f32 ring = 1.0f + TORUS_MINOR * cv;
    *p = V3(ring * cu, TORUS_MINOR * sv, ring * su);
    *n = V3(cv * cu, sv, cv * su);
}

inline u32 torus_build(vec3* pos, vec3* nrm) {
    u32 k = 0;
    for (u32 i = 0; i < TORUS_SEG_U; ++i) {
        for (u32 j = 0; j < TORUS_SEG_V; ++j) {
            f32 u0 = TAU32 * (f32)i / TORUS_SEG_U, u1 = TAU32 * (f32)(i + 1) / TORUS_SEG_U;
            f32 v0 = TAU32 * (f32)j / TORUS_SEG_V, v1 = TAU32 * (f32)(j + 1) / TORUS_SEG_V;
            vec3 p[4], n[4];
            torus_point(u0, v0, &p[0], &n[0]);
            torus_point(u0, v1, &p[1], &n[1]);
            torus_point(u1, v1, &p[2], &n[2]);
            torus_point(u1, v0, &p[3], &n[3]);
            const u32 order[6] = {0, 1, 2, 0, 2, 3};
            for (u32 o = 0; o < 6; ++o) {
                pos[k] = p[order[o]];
                nrm[k] = n[order[o]];
                k += 1;
            }
        }
    }
    return k;
}