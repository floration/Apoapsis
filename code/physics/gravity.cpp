// Gravity fields. See gravity.h.

#include "physics/gravity.h"

void gravity_clear(GravityWorld* w) { w->count = 0; }

GravityField* gravity_add(GravityWorld* w, u32 shape, vec3 center, f32 radius, f32 strength, i32 priority) {
    if (w->count >= GRAVITY_MAX_FIELDS) return nullptr;
    GravityField* f = &w->fields[w->count++];
    *f = {};
    f->shape = shape;
    f->priority = priority;
    f->center = center;
    f->rot = quat_identity();
    f->radius = radius;
    f->strength = strength;
    f->blend = 2.0f;
    return f;
}

// For field f at point p: the pull direction (unit, may be zero at a singular point) and the
// depth inside the field's boundary (negative = outside).
static bool field_eval(const GravityField* f, vec3 p, vec3* dir, f32* depth) {
    vec3 d = p - f->center;
    switch (f->shape) {
        case GRAV_POINT:
        case GRAV_INV_SPHERE: {
            f32 dist = length(d);
            *depth = f->radius - dist;
            vec3 toward = dist > 1e-6f ? -d / dist : V3(0, 0, 0);
            *dir = f->shape == GRAV_POINT ? toward : -toward;
            return true;
        }
        case GRAV_PLANAR:
        case GRAV_DIRECTIONAL: {
            vec3 local = quat_rotate(quat_conjugate(f->rot), d);
            f32 dx = f->half.x - absf(local.x), dy = f->half.y - absf(local.y), dz = f->half.z - absf(local.z);
            *depth = minf(dx, minf(dy, dz));
            *dir = quat_rotate(f->rot, V3(0, -1, 0));
            return true;
        }
        case GRAV_LINE: {
            vec3 axis = quat_rotate(f->rot, V3(0, 1, 0));
            f32 s = clampf(dot(d, axis), -f->length, f->length);
            vec3 to = (f->center + axis * s) - p;
            f32 dist = length(to);
            *depth = f->radius - dist;
            *dir = dist > 1e-6f ? to / dist : V3(0, 0, 0);
            return true;
        }
        case GRAV_RING: {
            vec3 n = quat_rotate(f->rot, V3(0, 1, 0));
            vec3 in_plane = reject_from(d, n);
            f32 l = length(in_plane);
            vec3 on_circle = f->center + (l > 1e-6f ? in_plane / l : quat_rotate(f->rot, V3(1, 0, 0))) * f->length;
            vec3 to = on_circle - p;
            f32 dist = length(to);
            *depth = f->radius - dist;
            *dir = dist > 1e-6f ? to / dist : V3(0, 0, 0);
            return true;
        }
        case GRAV_ROUNDED_BOX: {
            vec3 local = quat_rotate(quat_conjugate(f->rot), d);
            vec3 c = V3(clampf(local.x, -f->half.x, f->half.x), clampf(local.y, -f->half.y, f->half.y),
                        clampf(local.z, -f->half.z, f->half.z));
            vec3 to = quat_rotate(f->rot, c - local);
            f32 dist = length(to);
            *depth = f->radius - dist;
            *dir = dist > 1e-6f ? to / dist : V3(0, 0, 0);
            return true;
        }
    }
    return false;
}

GravitySample gravity_sample(const GravityWorld* w, vec3 p) {
    GravitySample out = {};
    out.field = -1;
    out.in_void = true;
    i32 best_priority = 0;
    bool any = false;
    // Highest priority among the fields containing p.
    for (u32 i = 0; i < w->count; ++i) {
        vec3 dir;
        f32 depth;
        if (!field_eval(&w->fields[i], p, &dir, &depth) || depth < 0.0f) continue;
        if (!any || w->fields[i].priority > best_priority) best_priority = w->fields[i].priority;
        any = true;
    }
    if (!any) return out;
    vec3 sum = V3(0, 0, 0);
    f32 total = 0.0f, strongest = -1.0f;
    for (u32 i = 0; i < w->count; ++i) {
        const GravityField* f = &w->fields[i];
        if (f->priority != best_priority) continue;
        vec3 dir;
        f32 depth;
        if (!field_eval(f, p, &dir, &depth) || depth < 0.0f) continue;
        f32 weight = f->blend > 0.0f ? clampf(depth / f->blend, 0.0f, 1.0f) : 1.0f;
        weight = maxf(weight, 1e-4f);  // on the boundary it still counts
        sum += dir * (f->strength * weight);
        total += weight;
        if (weight > strongest) {
            strongest = weight;
            out.field = (i32)i;
        }
    }
    out.g = sum / total;
    out.in_void = false;
    return out;
}
