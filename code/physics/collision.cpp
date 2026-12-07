// Swept capsule vs triangles (T-010). See collision.h.
//
// How the sweep works: a capsule touches a triangle when the distance between its axis segment
// and the triangle equals r. The set of capsule offsets where that happens is the boundary of
// the Minkowski sum of the triangle, the reversed axis segment and a ball of radius r. That
// solid is a convex polytope with rounded edges, so a ray (the capsule's motion d) first hits
// one of these pieces:
//   - a triangle face offset by r, reached by one of the two axis end points;
//   - a cylinder of radius r around a triangle edge, reached by an end point;
//   - a sphere of radius r around a triangle vertex, reached by an end point;
//   - the capsule's own axis cylinder, reached by a triangle vertex (moving by -d);
//   - a parallelogram (axis x edge) offset by r: the axis interior meeting an edge interior.
// The smallest hit time over all pieces is the exact time of impact. The contact normal is then
// taken from the closest points between the moved axis and the triangle.

#include "physics/collision.h"

#include <algorithm>

static inline vec3 vmin(vec3 a, vec3 b) { return V3(minf(a.x, b.x), minf(a.y, b.y), minf(a.z, b.z)); }
static inline vec3 vmax(vec3 a, vec3 b) { return V3(maxf(a.x, b.x), maxf(a.y, b.y), maxf(a.z, b.z)); }
static inline bool aabb_overlap(vec3 alo, vec3 ahi, vec3 blo, vec3 bhi) {
    return alo.x <= bhi.x && ahi.x >= blo.x && alo.y <= bhi.y && ahi.y >= blo.y && alo.z <= bhi.z && ahi.z >= blo.z;
}

void coll_clear(CollWorld* w) {
    w->count = 0;
    w->dropped = 0;
    w->current_body = -1;
    w->current_flags = 0;
    w->bvh_built = false;
    w->bvh_node_count = 0;
    w->dyn_count = 0;
}

bool coll_add_tri(CollWorld* w, vec3 a, vec3 b, vec3 c) {
    vec3 n = cross(b - a, c - a);
    f32 len_sq = length_sq(n);
    if (len_sq < 1e-14f) return false;  // degenerate
    if (w->count >= COLL_MAX_TRIS) {
        w->dropped += 1;
        return false;
    }
    CollTri* t = &w->tris[w->count++];
    t->a = a;
    t->b = b;
    t->c = c;
    t->n = n * (1.0f / sqrtf32(len_sq));
    t->lo = vmin(a, vmin(b, c));
    t->hi = vmax(a, vmax(b, c));
    t->body = w->current_body;
    t->flags = w->current_flags;
    w->bvh_built = false;  // stale until rebuilt
    return true;
}

// The 12 triangles of an oriented box, as corner triples (counter-clockwise from outside).
static void box_triangles(vec3 center, vec3 h, quat q, vec3 out[12][3]) {
    vec3 ax = quat_rotate(q, V3(h.x, 0, 0));
    vec3 ay = quat_rotate(q, V3(0, h.y, 0));
    vec3 az = quat_rotate(q, V3(0, 0, h.z));
    vec3 p[8];
    for (u32 i = 0; i < 8; ++i)
        p[i] = center + ax * ((i & 1) ? 1.0f : -1.0f) + ay * ((i & 2) ? 1.0f : -1.0f) + az * ((i & 4) ? 1.0f : -1.0f);
    static const u8 faces[6][4] = {
        {1, 3, 7, 5},  // +x
        {0, 4, 6, 2},  // -x
        {2, 6, 7, 3},  // +y
        {0, 1, 5, 4},  // -y
        {4, 5, 7, 6},  // +z
        {0, 2, 3, 1},  // -z
    };
    for (u32 f = 0; f < 6; ++f) {
        const u8* k = faces[f];
        out[f * 2][0] = p[k[0]];
        out[f * 2][1] = p[k[1]];
        out[f * 2][2] = p[k[2]];
        out[f * 2 + 1][0] = p[k[0]];
        out[f * 2 + 1][1] = p[k[2]];
        out[f * 2 + 1][2] = p[k[3]];
    }
}

void coll_add_box(CollWorld* w, vec3 center, vec3 h, quat q) {
    vec3 t[12][3];
    box_triangles(center, h, q, t);
    for (u32 i = 0; i < 12; ++i) coll_add_tri(w, t[i][0], t[i][1], t[i][2]);
}

void coll_write_box(CollWorld* w, u32 first, vec3 center, vec3 h, quat q) {
    if (first + 12 > w->count) return;
    vec3 t[12][3];
    box_triangles(center, h, q, t);
    for (u32 i = 0; i < 12; ++i) {
        CollTri* tri = &w->tris[first + i];
        tri->a = t[i][0];
        tri->b = t[i][1];
        tri->c = t[i][2];
        tri->n = normalize_or(cross(tri->b - tri->a, tri->c - tri->a), tri->n);
        tri->lo = vmin(tri->a, vmin(tri->b, tri->c));
        tri->hi = vmax(tri->a, vmax(tri->b, tri->c));
    }
}
// Median-split BVH, 4 triangles per leaf. Built once per level load; uses std::nth_element.
static void bvh_bounds(const CollWorld* w, u32 start, u32 count, vec3* lo, vec3* hi, vec3* clo, vec3* chi) {
    *lo = *clo = V3(1e30f, 1e30f, 1e30f);
    *hi = *chi = V3(-1e30f, -1e30f, -1e30f);
    for (u32 i = start; i < start + count; ++i) {
        const CollTri* t = &w->tris[w->bvh_tris[i]];
        *lo = vmin(*lo, t->lo);
        *hi = vmax(*hi, t->hi);
        vec3 c = (t->lo + t->hi) * 0.5f;
        *clo = vmin(*clo, c);
        *chi = vmax(*chi, c);
    }
}

void coll_build_bvh(CollWorld* w) {
    w->dyn_count = 0;
    u32 n = 0;
    for (u32 i = 0; i < w->count; ++i) {
        if (w->tris[i].body >= 0) {
            if (w->dyn_count < COLL_MAX_DYNAMIC) w->dyn_tris[w->dyn_count++] = i;
        } else {
            w->bvh_tris[n++] = i;
        }
    }
    w->bvh_node_count = 1;
    struct Item {
        u32 node, start, count;
    } stack[128];
    u32 sp = 0;
    stack[sp++] = {0, 0, n};
    while (sp) {
        Item it = stack[--sp];
        BvhNode* node = &w->bvh[it.node];
        vec3 clo, chi;
        bvh_bounds(w, it.start, it.count, &node->lo, &node->hi, &clo, &chi);
        if (it.count <= 4 || w->bvh_node_count + 2 > ARRAY_COUNT(w->bvh) || sp + 2 > ARRAY_COUNT(stack)) {
            node->start = it.start;
            node->count = it.count;
            continue;
        }
        vec3 ext = chi - clo;
        int axis = ext.x > ext.y && ext.x > ext.z ? 0 : (ext.y > ext.z ? 1 : 2);
        u32 half = it.count / 2;
        const CollWorld* cw = w;
        std::nth_element(w->bvh_tris + it.start, w->bvh_tris + it.start + half, w->bvh_tris + it.start + it.count,
                         [cw, axis](u32 a, u32 b) {
                             return cw->tris[a].lo[axis] + cw->tris[a].hi[axis] < cw->tris[b].lo[axis] + cw->tris[b].hi[axis];
                         });
        u32 left = w->bvh_node_count;
        w->bvh_node_count += 2;
        node->start = left;
        node->count = 0;
        stack[sp++] = {left, it.start, half};
        stack[sp++] = {left + 1, it.start + half, it.count - half};
    }
    w->bvh_built = true;
}

u32 coll_gather(const CollWorld* w, vec3 lo, vec3 hi, u32* out, u32 cap) {
    if (w->bvh_built) {
        u32 n = 0;
        u32 stack[128];
        u32 sp = 0;
        if (w->bvh_node_count) stack[sp++] = 0;
        while (sp && n < cap) {
            const BvhNode* node = &w->bvh[stack[--sp]];
            if (!aabb_overlap(node->lo, node->hi, lo, hi)) continue;
            if (node->count) {
                for (u32 i = node->start; i < node->start + node->count && n < cap; ++i) {
                    u32 ti = w->bvh_tris[i];
                    if (aabb_overlap(w->tris[ti].lo, w->tris[ti].hi, lo, hi)) out[n++] = ti;
                }
            } else if (sp + 2 <= ARRAY_COUNT(stack)) {
                stack[sp++] = node->start;
                stack[sp++] = node->start + 1;
            }
        }
        for (u32 i = 0; i < w->dyn_count && n < cap; ++i) {
            u32 ti = w->dyn_tris[i];
            if (aabb_overlap(w->tris[ti].lo, w->tris[ti].hi, lo, hi)) out[n++] = ti;
        }
        return n;
    }
    u32 n = 0;
    for (u32 i = 0; i < w->count && n < cap; ++i)
        if (aabb_overlap(w->tris[i].lo, w->tris[i].hi, lo, hi)) out[n++] = i;
    return n;
}

// ---------------------------------------------------------------------------------------------
// Closest points

vec3 closest_point_on_triangle(vec3 p, vec3 a, vec3 b, vec3 c) {
    // Ericson, Real-Time Collision Detection 5.1.5.
    vec3 ab = b - a, ac = c - a, ap = p - a;
    f32 d1 = dot(ab, ap), d2 = dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return a;
    vec3 bp = p - b;
    f32 d3 = dot(ab, bp), d4 = dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return b;
    f32 vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) return a + ab * (d1 / (d1 - d3));
    vec3 cp = p - c;
    f32 d5 = dot(ab, cp), d6 = dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return c;
    f32 vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) return a + ac * (d2 / (d2 - d6));
    f32 va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f)
        return b + (c - b) * ((d4 - d3) / ((d4 - d3) + (d5 - d6)));
    f32 denom = 1.0f / (va + vb + vc);
    return a + ab * (vb * denom) + ac * (vc * denom);
}

// Returns the squared distance between segments p1q1 and p2q2 (Ericson 5.1.9).
f32 closest_points_segments(vec3 p1, vec3 q1, vec3 p2, vec3 q2, vec3* c1, vec3* c2) {
    vec3 d1 = q1 - p1, d2 = q2 - p2, r = p1 - p2;
    f32 a = dot(d1, d1), e = dot(d2, d2), f = dot(d2, r);
    const f32 TINY = 1e-12f;
    f32 s, t;
    if (a <= TINY && e <= TINY) {
        s = t = 0.0f;
    } else if (a <= TINY) {
        s = 0.0f;
        t = clampf(f / e, 0.0f, 1.0f);
    } else {
        f32 c = dot(d1, r);
        if (e <= TINY) {
            t = 0.0f;
            s = clampf(-c / a, 0.0f, 1.0f);
        } else {
            f32 b = dot(d1, d2);
            f32 denom = a * e - b * b;
            s = denom > TINY * a * e ? clampf((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f) {
                t = 0.0f;
                s = clampf(-c / a, 0.0f, 1.0f);
            } else if (t > 1.0f) {
                t = 1.0f;
                s = clampf((b - c) / a, 0.0f, 1.0f);
            }
        }
    }
    *c1 = p1 + d1 * s;
    *c2 = p2 + d2 * t;
    return length_sq(*c1 - *c2);
}

static inline bool point_in_tri(vec3 x, const CollTri* t) {
    return dot(cross(t->b - t->a, x - t->a), t->n) >= 0.0f && dot(cross(t->c - t->b, x - t->b), t->n) >= 0.0f &&
           dot(cross(t->a - t->c, x - t->c), t->n) >= 0.0f;
}

// Returns the squared distance between segment pq and the triangle.
f32 closest_points_segment_triangle(vec3 p, vec3 q, const CollTri* t, vec3* on_seg, vec3* on_tri) {
    f32 dp = dot(p - t->a, t->n), dq = dot(q - t->a, t->n);
    if ((dp <= 0.0f && dq >= 0.0f) || (dp >= 0.0f && dq <= 0.0f)) {
        f32 den = dp - dq;
        if (den != 0.0f) {
            vec3 x = p + (q - p) * (dp / den);
            if (point_in_tri(x, t)) {
                *on_seg = *on_tri = x;
                return 0.0f;
            }
        }
    }
    vec3 x = closest_point_on_triangle(p, t->a, t->b, t->c);
    f32 best = length_sq(p - x);
    *on_seg = p;
    *on_tri = x;
    x = closest_point_on_triangle(q, t->a, t->b, t->c);
    f32 d = length_sq(q - x);
    if (d < best) {
        best = d;
        *on_seg = q;
        *on_tri = x;
    }
    const vec3 v[3] = {t->a, t->b, t->c};
    for (u32 i = 0; i < 3; ++i) {
        vec3 cs, ct;
        d = closest_points_segments(p, q, v[i], v[(i + 1) % 3], &cs, &ct);
        if (d < best) {
            best = d;
            *on_seg = cs;
            *on_tri = ct;
        }
    }
    return best;
}

// Unit direction from the triangle toward the capsule at a contact.
static vec3 contact_normal(vec3 on_seg, vec3 on_tri, const CollTri* t, vec3 capsule_mid) {
    vec3 v = on_seg - on_tri;
    f32 l = length_sq(v);
    if (l > 1e-14f) return v * (1.0f / sqrtf32(l));
    return dot(capsule_mid - t->a, t->n) >= 0.0f ? t->n : -t->n;
}

// ---------------------------------------------------------------------------------------------
// Ray pieces. Each lowers *best when the ray o + t*d (t in [0, *best)) hits the piece from the
// outside. Rays that start inside a piece are skipped: overlap is handled separately.

static void ray_sphere(vec3 o, vec3 d, vec3 center, f32 r, f32* best) {
    vec3 m = o - center;
    f32 b = dot(m, d);
    if (b >= 0.0f) return;
    f32 a = dot(d, d);
    f32 c = dot(m, m) - r * r;
    if (c < 0.0f || a < 1e-20f) return;
    f32 disc = b * b - a * c;
    if (disc < 0.0f) return;
    f32 t = (-b - sqrtf32(disc)) / a;
    if (t >= 0.0f && t < *best) *best = t;
}

static void ray_cylinder(vec3 o, vec3 d, vec3 s0, vec3 s1, f32 r, f32* best) {
    vec3 ax = s1 - s0;
    f32 l2 = dot(ax, ax);
    if (l2 < 1e-12f) return;
    vec3 m = o - s0;
    f32 md = dot(m, ax), nd = dot(d, ax);
    vec3 mp = m - ax * (md / l2);
    vec3 dp = d - ax * (nd / l2);
    f32 b = dot(mp, dp);
    if (b >= 0.0f) return;
    f32 a = dot(dp, dp);
    f32 c = dot(mp, mp) - r * r;
    if (c < 0.0f || a < 1e-20f) return;
    f32 disc = b * b - a * c;
    if (disc < 0.0f) return;
    f32 t = (-b - sqrtf32(disc)) / a;
    if (t < 0.0f || t >= *best) return;
    f32 axial = md + t * nd;
    if (axial < 0.0f || axial > l2) return;
    *best = t;
}

static void ray_face(vec3 q, vec3 d, const CollTri* tri, f32 r, f32* best) {
    f32 dist0 = dot(q - tri->a, tri->n), dn = dot(d, tri->n);
    f32 side = dist0 >= 0.0f ? 1.0f : -1.0f;
    if (side * dn >= 0.0f) return;
    f32 t = (side * r - dist0) / dn;
    if (t < 0.0f || t >= *best) return;
    if (!point_in_tri(q + d * t - tri->n * (side * r), tri)) return;
    *best = t;
}

// Axis segment p0p1 (moving by d) against triangle edge e0e1: the offset parallelogram piece.
static void ray_edge_axis(vec3 p0, vec3 p1, vec3 e0, vec3 e1, vec3 d, f32 r, f32* best) {
    vec3 A = p1 - p0, E = e1 - e0;
    f32 aa = dot(A, A), ee = dot(E, E);
    vec3 m = cross(A, E);
    f32 ml2 = dot(m, m);
    if (ml2 <= 1e-10f * aa * ee) return;  // parallel (or a point): the other pieces cover it
    m = m * (1.0f / sqrtf32(ml2));
    vec3 w0 = p0 - e0;
    f32 dist0 = dot(w0, m), dn = dot(d, m);
    f32 side = dist0 >= 0.0f ? 1.0f : -1.0f;
    if (side * dn >= 0.0f) return;
    f32 t = (side * r - dist0) / dn;
    if (t < 0.0f || t >= *best) return;
    // Y = s*E - u*A with s, u in [0, 1] means the closest points are interior to both segments.
    vec3 Y = w0 + d * t - m * (side * r);
    f32 ae = dot(A, E), ye = dot(Y, E), ya = dot(Y, A);
    f32 det = ae * ae - ee * aa;
    f32 s = (ae * ya - aa * ye) / det;
    f32 u = (ee * ya - ae * ye) / det;
    if (s < 0.0f || s > 1.0f || u < 0.0f || u > 1.0f) return;
    *best = t;
}

static f32 sweep_tri(const CollTri* tri, const Capsule& c, vec3 d, f32 best) {
    const vec3 v[3] = {tri->a, tri->b, tri->c};
    const vec3 ends[2] = {c.p0, c.p1};
    for (u32 e = 0; e < 2; ++e) {
        ray_face(ends[e], d, tri, c.r, &best);
        for (u32 i = 0; i < 3; ++i) {
            ray_sphere(ends[e], d, v[i], c.r, &best);
            ray_cylinder(ends[e], d, v[i], v[(i + 1) % 3], c.r, &best);
        }
    }
    for (u32 i = 0; i < 3; ++i) {
        ray_cylinder(v[i], -d, c.p0, c.p1, c.r, &best);
        ray_edge_axis(c.p0, c.p1, v[i], v[(i + 1) % 3], d, c.r, &best);
    }
    return best;
}

SweepHit coll_sweep_capsule(const CollWorld* w, const u32* cand, u32 n, Capsule c, vec3 d) {
    SweepHit h = {};
    h.t = 1.0f;
    h.tri = -1;
    vec3 rr = V3(c.r, c.r, c.r);
    vec3 lo = vmin(c.p0, c.p1) - rr, hi = vmax(c.p0, c.p1) + rr;
    vec3 slo = vmin(lo, lo + d), shi = vmax(hi, hi + d);
    vec3 mid = (c.p0 + c.p1) * 0.5f;
    f32 best = 1.0f;
    i32 best_tri = -1;
    for (u32 k = 0; k < n; ++k) {
        const CollTri* t = &w->tris[cand[k]];
        if (!aabb_overlap(t->lo, t->hi, slo, shi)) continue;
        if (aabb_overlap(t->lo, t->hi, lo, hi)) {
            vec3 cs, ct;
            f32 dsq = closest_points_segment_triangle(c.p0, c.p1, t, &cs, &ct);
            if (dsq < c.r * c.r) {
                vec3 nrm = contact_normal(cs, ct, t, mid);
                if (dot(nrm, d) < 0.0f) {
                    h.hit = true;
                    h.start_solid = true;
                    h.t = 0.0f;
                    h.normal = nrm;
                    h.point = ct;
                    h.tri = (i32)cand[k];
                    return h;
                }
                continue;  // already touching but moving out of it
            }
        }
        f32 t_hit = sweep_tri(t, c, d, best);
        if (t_hit < best) {
            best = t_hit;
            best_tri = (i32)cand[k];
        }
    }
    if (best_tri < 0) return h;
    const CollTri* t = &w->tris[best_tri];
    vec3 cs, ct;
    closest_points_segment_triangle(c.p0 + d * best, c.p1 + d * best, t, &cs, &ct);
    h.hit = true;
    h.t = best;
    h.normal = contact_normal(cs, ct, t, mid + d * best);
    h.point = ct;
    h.tri = best_tri;
    return h;
}

bool coll_capsule_overlap(const CollWorld* w, const u32* cand, u32 n, Capsule c, f32 tolerance, vec3* push,
                          f32* depth) {
    vec3 rr = V3(c.r, c.r, c.r);
    vec3 lo = vmin(c.p0, c.p1) - rr, hi = vmax(c.p0, c.p1) + rr;
    vec3 mid = (c.p0 + c.p1) * 0.5f;
    f32 limit = c.r - tolerance;
    if (limit <= 0.0f) return false;
    f32 deepest = 0.0f;
    bool any = false;
    for (u32 k = 0; k < n; ++k) {
        const CollTri* t = &w->tris[cand[k]];
        if (!aabb_overlap(t->lo, t->hi, lo, hi)) continue;
        vec3 cs, ct;
        f32 dsq = closest_points_segment_triangle(c.p0, c.p1, t, &cs, &ct);
        if (dsq >= limit * limit) continue;
        f32 pen = c.r - sqrtf32(dsq);
        if (!any || pen > deepest) {
            any = true;
            deepest = pen;
            *push = contact_normal(cs, ct, t, mid);
        }
    }
    if (any) *depth = deepest;
    return any;
}
