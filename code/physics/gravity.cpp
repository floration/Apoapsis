// Gravity fields. See gravity.h.

#include "physics/gravity.h"

void gravity_clear(GravityWorld* w) {
    w->count = 0;
    w->spline_count = 0;
}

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

static vec3 catmull_rom(vec3 p0, vec3 p1, vec3 p2, vec3 p3, f32 t) {
    f32 t2 = t * t, t3 = t2 * t;
    return (p1 * 2.0f + (p2 - p0) * t + (p0 * 2.0f - p1 * 5.0f + p2 * 4.0f - p3) * t2 + (p1 * 3.0f - p0 - p2 * 3.0f + p3) * t3) * 0.5f;
}

vec3 gravity_spline_point(const GravityWorld* w, const GravityField* f, f32 t) {
    const vec3* p = &w->spline[f->spline_first];
    u32 n = f->spline_count;
    f32 x = clampf(t, 0.0f, 1.0f) * (f32)(n - 1);
    u32 i = (u32)x;
    if (i >= n - 1) i = n - 2;
    f32 u = x - (f32)i;
    vec3 a = i > 0 ? p[i - 1] : p[i] * 2.0f - p[i + 1];
    vec3 d = i + 2 < n ? p[i + 2] : p[i + 1] * 2.0f - p[i];
    return catmull_rom(a, p[i], p[i + 1], d, u);
}

GravityField* gravity_add_spline(GravityWorld* w, const vec3* points, u32 count, f32 radius, f32 strength, i32 priority) {
    if (count < 2 || w->spline_count + count > ARRAY_COUNT(w->spline)) return nullptr;
    GravityField* f = gravity_add(w, GRAV_SPLINE, points[0], radius, strength, priority);
    if (!f) return nullptr;
    f->spline_first = w->spline_count;
    f->spline_count = count;
    for (u32 i = 0; i < count; ++i) w->spline[w->spline_count++] = points[i];
    return f;
}

// Nearest point on the curve, by walking a 16-step polyline per control segment.
static vec3 spline_nearest(const GravityWorld* w, const GravityField* f, vec3 p) {
    u32 steps = (f->spline_count - 1) * 16;
    vec3 prev = gravity_spline_point(w, f, 0.0f), best = prev;
    f32 best_d = length_sq(p - prev);
    for (u32 i = 1; i <= steps; ++i) {
        vec3 cur = gravity_spline_point(w, f, (f32)i / (f32)steps);
        vec3 seg = cur - prev;
        f32 l2 = length_sq(seg);
        f32 s = l2 > 1e-12f ? clampf(dot(p - prev, seg) / l2, 0.0f, 1.0f) : 0.0f;
        vec3 q = prev + seg * s;
        f32 d = length_sq(p - q);
        if (d < best_d) {
            best_d = d;
            best = q;
        }
        prev = cur;
    }
    return best;
}

// For field f at point p: the pull direction (unit, may be zero at a singular point) and the
// depth inside the field's boundary (negative = outside).
static bool field_eval(const GravityWorld* w, const GravityField* f, vec3 p, vec3* dir, f32* depth) {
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
        case GRAV_SPLINE: {
            if (f->spline_count < 2) return false;
            vec3 to = spline_nearest(w, f, p) - p;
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

// Fields are layered by priority, highest first. Each layer's fields blend by weight, and the
// layer covers what is below it in proportion to how deep the point is inside it (0 at its
// boundary, 1 once `blend` metres in). So a higher-priority field (a rail, a platform volume)
// fades in over its blend width instead of snapping gravity around the moment you cross its
// edge, and gravity also fades out into the void at the edge of the last field.
GravitySample gravity_sample(const GravityWorld* w, vec3 p) {
    GravitySample out = {};
    out.field = -1;
    out.in_void = true;
    vec3 dirs[GRAVITY_MAX_FIELDS];
    f32 weights[GRAVITY_MAX_FIELDS];
    bool inside[GRAVITY_MAX_FIELDS];
    for (u32 i = 0; i < w->count; ++i) {
        f32 depth;
        const GravityField* f = &w->fields[i];
        inside[i] = field_eval(w, f, p, &dirs[i], &depth) && depth >= 0.0f;
        weights[i] = inside[i] ? (f->blend > 0.0f ? clampf(depth / f->blend, 0.0f, 1.0f) : 1.0f) : 0.0f;
        if (inside[i]) out.in_void = false;
    }
    if (out.in_void) return out;
    vec3 total = V3(0, 0, 0);
    f32 remaining = 1.0f, best_share = -1.0f;
    bool done[GRAVITY_MAX_FIELDS] = {};
    for (;;) {
        // Next priority layer down among the fields containing p.
        bool any = false;
        i32 level = 0;
        for (u32 i = 0; i < w->count; ++i)
            if (inside[i] && !done[i] && (!any || w->fields[i].priority > level)) {
                level = w->fields[i].priority;
                any = true;
            }
        if (!any || remaining <= 1e-6f) break;
        vec3 sum = V3(0, 0, 0);
        f32 wsum = 0.0f, cover = 0.0f;
        for (u32 i = 0; i < w->count; ++i) {
            if (!inside[i] || done[i] || w->fields[i].priority != level) continue;
            done[i] = true;
            f32 wt = maxf(weights[i], 1e-4f);
            sum += dirs[i] * (w->fields[i].strength * wt);
            wsum += wt;
            cover = maxf(cover, weights[i]);
            f32 share = remaining * weights[i];
            if (share > best_share) {
                best_share = share;
                out.field = (i32)i;
            }
        }
        // The lowest layer takes whatever is left, so the deep inside of a field is never weakened.
        bool lowest = true;
        for (u32 i = 0; i < w->count; ++i)
            if (inside[i] && !done[i]) lowest = false;
        f32 take = lowest ? remaining * maxf(cover, 1e-4f) : remaining * cover;
        if (lowest && cover >= 1.0f) take = remaining;
        total += (sum / wsum) * take;
        remaining -= take;
    }
    out.g = total;
    return out;
}