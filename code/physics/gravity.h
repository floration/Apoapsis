#pragma once
// Gravity fields (M2, handoff "Gravity fields").
//
// A field is a volume with a shape, a strength, a blend width and a priority. At a point the
// highest-priority fields that contain it win; fields of equal priority blend by weight (how
// deep the point is inside each one's boundary, over `blend` metres). Outside every field is
// the void. A linear scan is plenty for the handful of fields in a level; a uniform grid comes
// when levels have many.

#include "core/core_math.h"

enum GravityShape : u32 {
    GRAV_POINT = 0,      // toward `center` (round planetoids)
    GRAV_INV_SPHERE,     // away from `center` (inside a hollow planet)
    GRAV_PLANAR,         // along -rot*Y inside a box volume (flat areas)
    GRAV_LINE,           // toward the nearest point on a segment (pillars, tubes)
    GRAV_RING,           // toward the nearest point on a circle (ring worlds)
    GRAV_ROUNDED_BOX,    // toward the nearest point on an inner box (cube planetoids)
    GRAV_DIRECTIONAL,    // like planar, meant for overrides (high priority)
    GRAV_SPLINE,         // toward the nearest point on a Catmull-Rom curve (gravity rails)
};

struct GravityField {
    u32 shape;
    i32 priority;
    vec3 center;
    quat rot;        // planar/directional: volume orientation (pull is -Y); line: segment along Y; ring: circle in XZ; box: orientation
    vec3 half;       // planar/directional: volume half extents; rounded box: inner box half extents
    f32 length;      // line: half length of the segment; ring: circle radius
    f32 radius;      // reach: distance from the shape's core (point, line, ring, box) or sphere radius (inverted)
    f32 strength;    // m/s^2
    f32 blend;       // metres over which the weight fades in at the boundary
    u32 spline_first, spline_count;  // spline: control points in GravityWorld::spline
};

#define GRAVITY_MAX_FIELDS 64

struct GravityWorld {
    u32 count;
    GravityField fields[GRAVITY_MAX_FIELDS];
    u32 spline_count;
    vec3 spline[256];
};

struct GravitySample {
    vec3 g;          // zero in the void
    bool in_void;
    i32 field;       // strongest contributing field, -1 in the void
};

void gravity_clear(GravityWorld* w);
GravityField* gravity_add(GravityWorld* w, u32 shape, vec3 center, f32 radius, f32 strength, i32 priority);
GravitySample gravity_sample(const GravityWorld* w, vec3 p);
// Adds a spline field through the given control points (at least 2).
GravityField* gravity_add_spline(GravityWorld* w, const vec3* points, u32 count, f32 radius, f32 strength, i32 priority);
// A point on a field's spline, t in [0, 1] over the whole curve.
vec3 gravity_spline_point(const GravityWorld* w, const GravityField* f, f32 t);
