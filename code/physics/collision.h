#pragma once
// Swept capsule collision against static triangles (T-010).
//
// Everything static in a level is triangles: boxes are added as 12 triangles, meshes as they
// come. A capsule is a segment (p0..p1) plus a radius. coll_sweep_capsule finds the exact
// first time of impact of a capsule moving along d against the candidate triangles, which is
// what keeps fast bunny hops from tunnelling. The broadphase is a flat AABB scan done once per
// tick (coll_gather); a BVH replaces it when levels get big (M2+).
//
// Triangles are two-sided. Units are metres.

#include "core/core_math.h"

#define COLL_MAX_TRIS 32768
#define COLL_MAX_CANDIDATES 2048

struct CollTri {
    vec3 a, b, c;
    vec3 n;       // unit normal, (b-a) x (c-a)
    vec3 lo, hi;  // bounds
    i32 body;     // kinematic body index, -1 for static geometry
};

struct CollWorld {
    u32 count;
    u32 dropped;  // triangles that did not fit
    i32 current_body;  // tag for triangles added next (-1 = static); set by coll_clear
    CollTri tris[COLL_MAX_TRIS];
};

struct Capsule {
    vec3 p0, p1;  // axis segment (sphere centres)
    f32 r;
};

struct SweepHit {
    bool hit;
    bool start_solid;  // already overlapping a triangle and moving further into it
    f32 t;             // fraction of d travelled at first contact, 0..1
    vec3 normal;       // unit, from the triangle toward the capsule
    vec3 point;        // contact point on the triangle
    i32 tri;           // index into CollWorld::tris, -1 for none
};

void coll_clear(CollWorld* w);
bool coll_add_tri(CollWorld* w, vec3 a, vec3 b, vec3 c);
void coll_add_box(CollWorld* w, vec3 center, vec3 half_extents, quat rotation);
// Rewrites the 12 triangles of a box added earlier at tris[first] (moving platforms).
void coll_write_box(CollWorld* w, u32 first, vec3 center, vec3 half_extents, quat rotation);

// Indices of all triangles whose bounds overlap [lo, hi]. Returns the count (capped at cap).
u32 coll_gather(const CollWorld* w, vec3 lo, vec3 hi, u32* out, u32 cap);

// First contact of capsule c moving by d against the candidate triangles.
SweepHit coll_sweep_capsule(const CollWorld* w, const u32* cand, u32 n, Capsule c, vec3 d);

// Deepest overlap of the capsule with any candidate: returns false if nothing is closer than
// c.r - tolerance. `push` is the unit direction out, `depth` how far.
bool coll_capsule_overlap(const CollWorld* w, const u32* cand, u32 n, Capsule c, f32 tolerance, vec3* push,
                          f32* depth);

// Geometry helpers (exposed for tests). The two closest-points functions return the SQUARED
// distance.
vec3 closest_point_on_triangle(vec3 p, vec3 a, vec3 b, vec3 c);
f32 closest_points_segments(vec3 p1, vec3 q1, vec3 p2, vec3 q2, vec3* c1, vec3* c2);
f32 closest_points_segment_triangle(vec3 p, vec3 q, const CollTri* t, vec3* on_seg, vec3* on_tri);
