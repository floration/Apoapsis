#pragma once
// Swept capsule collision against static triangles (T-010).
//
// Everything static in a level is triangles: boxes are added as 12 triangles, meshes as they
// come. A capsule is a segment (p0..p1) plus a radius. coll_sweep_capsule finds the exact
// first time of impact of a capsule moving along d against the candidate triangles, which is
// what keeps fast bunny hops from tunnelling. The broadphase is a flat AABB scan done once per
// tick (coll_gather), through a BVH over the static triangles once coll_build_bvh has run (M4),
// plus a linear scan of the few moving-platform triangles.
//
// Triangles are two-sided. Units are metres.

#include "core/core_math.h"

#define COLL_MAX_TRIS 65536
#define COLL_MAX_DYNAMIC 1024

struct BvhNode {
    vec3 lo, hi;
    u32 start;  // leaf: first entry in bvh_tris; inner: index of the left child (right = start + 1)
    u32 count;  // leaf: triangle count; 0 for inner nodes
};
#define COLL_MAX_CANDIDATES 2048

struct CollTri {
    vec3 a, b, c;
    vec3 n;       // unit normal, (b-a) x (c-a)
    vec3 lo, hi;  // bounds
    i32 body;     // kinematic body index, -1 for static geometry
    u32 flags;    // CollFlag bits
};

// Triangle kinds that only some movers treat as solid (game/powerups.h).
enum CollFlag : u32 {
    COLL_PHASE = 1u << 0,  // phase wall: the Phase Cloak passes through it
    COLL_WATER = 1u << 1,  // water surface: solid only when frozen (Frost Skates)
};

struct CollWorld {
    u32 count;
    u32 dropped;  // triangles that did not fit
    i32 current_body;  // tag for triangles added next (-1 = static); set by coll_clear
    u32 current_flags; // CollFlag bits for triangles added next; set to 0 by coll_clear
    CollTri tris[COLL_MAX_TRIS];
    // Broadphase (coll_build_bvh): static triangles in a BVH, moving ones listed.
    bool bvh_built;
    u32 bvh_node_count;
    BvhNode bvh[2 * COLL_MAX_TRIS];
    u32 bvh_tris[COLL_MAX_TRIS];
    u32 dyn_count;
    u32 dyn_tris[COLL_MAX_DYNAMIC];
};

// Drops the candidates whose flags intersect `skip`. Returns the new count.
inline u32 coll_filter(const CollWorld* w, u32* cand, u32 n, u32 skip) {
    if (!skip) return n;
    u32 k = 0;
    for (u32 i = 0; i < n; ++i)
        if (!(w->tris[cand[i]].flags & skip)) cand[k++] = cand[i];
    return k;
}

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

// Builds the broadphase over the current triangles (call after the world is built; adding
// triangles later drops back to the linear scan until it is rebuilt).
void coll_build_bvh(CollWorld* w);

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
