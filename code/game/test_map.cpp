// M1 flat test map. See test_map.h. Yaw 0 looks down -Z; +X is to the right of the spawn.

#include "game/test_map.h"

#include <cmath>

#include "core/mesh_gen.h"
#include "game/game_api.h"

static void add_box(TestMap* m, vec3 center, vec3 half, quat rot, vec3 rgb, f32 checker, u32 kind = MAP_PLAIN,
                    f32 value = 0) {
    if (m->count >= MAP_MAX_BOXES) return;
    MapBox* b = &m->boxes[m->count++];
    b->mesh = MESH_CUBE;
    b->center = center;
    b->half = half;
    b->rot = rot;
    b->color = V4(rgb, checker);
    b->kind = kind;
    b->value = value;
}

// A slab whose top face is the segment a..b (in a plane containing the box's width axis), with
// the given surface normal. Used for ramps and the planks of curved pieces.
static void add_slab(TestMap* m, vec3 a, vec3 b, vec3 normal, f32 width, f32 thick, vec3 rgb, f32 checker,
                     u32 kind = MAP_PLAIN, f32 value = 0) {
    vec3 mid = (a + b) * 0.5f;
    f32 len = length(b - a);
    quat rot = quat_from_to(V3(0, 1, 0), normal);
    // Find which local axis (x or z) runs along a..b; the other one is the width.
    vec3 local_x = quat_rotate(rot, V3(1, 0, 0));
    bool along_x = absf(dot(local_x, normalize_or_zero(b - a))) > 0.7f;
    vec3 half = along_x ? V3(len * 0.5f, thick * 0.5f, width * 0.5f) : V3(width * 0.5f, thick * 0.5f, len * 0.5f);
    add_box(m, mid - normal * (thick * 0.5f), half, rot, rgb, checker, kind, value);
}

void test_map_build(TestMap* m, CollWorld* w) {
    m->count = 0;
    m->has_gravity = false;
    gravity_clear(&m->gravity);
    m->spawn_pos = V3(0, 0.02f, 0);
    m->spawn_yaw = 0;
    const quat I = quat_identity();

    // Floor: top at y = 0.
    add_box(m, V3(0, -0.5f, 0), V3(160, 0.5f, 160), I, V3(0.36f, 0.38f, 0.42f), 1.0f);

    // Runway straight ahead, posts every 10 m (orange every 50 m) and a long wall on its left.
    for (u32 i = 1; i <= 15; ++i) {
        f32 z = -10.0f * (f32)i;
        bool major = i % 5 == 0;
        vec3 rgb = major ? V3(1.0f, 0.55f, 0.15f) : V3(0.85f, 0.87f, 0.92f);
        f32 h = major ? 2.5f : 1.2f;
        add_box(m, V3(-6, h * 0.5f, z), V3(0.15f, h * 0.5f, 0.15f), I, rgb, 0.0f);
        add_box(m, V3(6, h * 0.5f, z), V3(0.15f, h * 0.5f, 0.15f), I, rgb, 0.0f);
    }
    add_box(m, V3(-10, 1.5f, -75), V3(0.25f, 1.5f, 55), I, V3(0.5f, 0.52f, 0.6f), 0.6f);

    // Step row (right): heights either side of step_height (green climbs, red blocks).
    const f32 steps[] = {0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f};
    for (u32 i = 0; i < ARRAY_COUNT(steps); ++i) {
        f32 h = steps[i];
        add_box(m, V3(14, h * 0.5f, -6.0f - 6.0f * (f32)i), V3(1.5f, h * 0.5f, 1.5f), I, V3(0.5f, 0.5f, 0.5f), 0.4f,
                MAP_STEP, h);
    }

    // Staircase: 12 steps of 0.25 m up to a 3 m platform.
    for (u32 i = 0; i < 12; ++i) {
        f32 top = 0.25f * (f32)(i + 1);
        add_box(m, V3(22, top * 0.5f, -4.0f - 0.6f * (f32)i - 0.3f), V3(1.5f, top * 0.5f, 0.3f), I,
                V3(0.55f, 0.6f, 0.7f), 0.4f);
    }
    add_box(m, V3(22, 1.5f, -14.2f), V3(1.5f, 1.5f, 3.0f), I, V3(0.55f, 0.6f, 0.7f), 0.6f);

    // Ramps rising toward -Z: below the walkable limit (blue) and above it (orange, surfable).
    const f32 ramp_deg[] = {15, 30, 45, 49, 52, 65};
    for (u32 i = 0; i < ARRAY_COUNT(ramp_deg); ++i) {
        f32 th = deg_to_rad(ramp_deg[i]);
        f32 x = 32.0f + 7.0f * (f32)i;
        vec3 bottom = V3(x, 0, -4);
        vec3 top = bottom + V3(0, std::sin(th), -std::cos(th)) * 8.0f;
        add_slab(m, bottom, top, V3(0, std::cos(th), std::sin(th)), 4.0f, 0.6f, V3(0.5f, 0.5f, 0.5f), 0.5f, MAP_RAMP,
                 ramp_deg[i]);
    }

    // Surf ridge: a 60 degree roof, 9 m tall and 60 m long, reached from a 12 m platform.
    {
        f32 th = deg_to_rad(60);
        f32 peak = 9.0f, x = 90.0f, foot = peak / std::tan(th);
        vec3 rgb = V3(0.6f, 0.45f, 0.9f);
        vec3 nr = V3(std::sin(th), std::cos(th), 0), nl = V3(-std::sin(th), std::cos(th), 0);
        add_slab(m, V3(x, peak, -40), V3(x + foot, 0, -40), nr, 60.0f, 1.0f, rgb, 0.5f, MAP_RAMP, 60);
        add_slab(m, V3(x, peak, -40), V3(x - foot, 0, -40), nl, 60.0f, 1.0f, rgb, 0.5f, MAP_RAMP, 60);
        // The slabs above have their top edge running along Z through the peak; add_slab needs
        // a..b across the slope, so they are given as the cross-section at z = -40.
        f32 ramp_th = deg_to_rad(40);
        f32 rise = 12.0f, run = rise / std::tan(ramp_th);
        vec3 ramp_top = V3(79, rise, -14), ramp_bottom = V3(79, 0, -14.0f + run);
        add_slab(m, ramp_bottom, ramp_top, V3(0, std::cos(ramp_th), std::sin(ramp_th)), 6.0f, 0.6f,
                 V3(0.5f, 0.5f, 0.5f), 0.5f, MAP_RAMP, 40);
        add_box(m, V3(79, rise * 0.5f, -17), V3(3, rise * 0.5f, 3), I, V3(0.45f, 0.42f, 0.6f), 0.6f);
    }

    // Gap jumps (left): 1 m platforms with gaps of 2..7 m.
    {
        f32 z = -4.0f;
        vec3 rgb = V3(0.85f, 0.8f, 0.4f);
        add_box(m, V3(-16, 0.5f, z - 2.0f), V3(2, 0.5f, 2), I, rgb, 0.5f);
        z -= 4.0f;
        for (u32 gap = 2; gap <= 7; ++gap) {
            z -= (f32)gap;
            add_box(m, V3(-16, 0.5f, z - 2.0f), V3(2, 0.5f, 2), I, rgb, 0.5f);
            z -= 4.0f;
        }
    }

    // Ledges for jump vs crouch-jump.
    const f32 ledges[] = {1.0f, 1.4f, 1.7f, 2.0f, 2.3f};
    for (u32 i = 0; i < ARRAY_COUNT(ledges); ++i) {
        f32 h = ledges[i];
        add_box(m, V3(-28, h * 0.5f, -6.0f - 7.0f * (f32)i), V3(2, h * 0.5f, 1.5f), I, V3(0.5f, 0.75f, 0.75f), 0.5f);
    }

    // Crouch tunnel: 1.3 m clearance, 20 m long.
    {
        vec3 rgb = V3(0.65f, 0.55f, 0.5f);
        add_box(m, V3(-41.5f, 0.65f, -14), V3(0.25f, 0.65f, 10), I, rgb, 0.4f);
        add_box(m, V3(-38.5f, 0.65f, -14), V3(0.25f, 0.65f, 10), I, rgb, 0.4f);
        add_box(m, V3(-40, 1.55f, -14), V3(1.75f, 0.25f, 10), I, rgb, 0.4f);
    }

    // Corners: a square inside corner and a 60 degree V.
    {
        vec3 rgb = V3(0.7f, 0.7f, 0.6f);
        add_box(m, V3(-55, 1.5f, -10), V3(4, 1.5f, 0.25f), I, rgb, 0.4f);
        add_box(m, V3(-59, 1.5f, -6), V3(0.25f, 1.5f, 4), I, rgb, 0.4f);
        vec3 apex = V3(-55, 1.5f, -32);
        f32 a = deg_to_rad(30);
        add_box(m, apex + V3(std::sin(a), 0, std::cos(a)) * 4.0f, V3(0.25f, 1.5f, 4),
                quat_axis_angle(V3(0, 1, 0), a), rgb, 0.4f);
        add_box(m, apex + V3(-std::sin(a), 0, std::cos(a)) * 4.0f, V3(0.25f, 1.5f, 4),
                quat_axis_angle(V3(0, 1, 0), -a), rgb, 0.4f);
    }

    // Quarter pipe behind the spawn: radius 7, rising toward +Z.
    {
        f32 R = 7.0f;
        vec3 c = V3(0, R, 20);
        const u32 N = 10;
        for (u32 i = 0; i < N; ++i) {
            f32 a0 = (PI32 * 0.5f) * (f32)i / (f32)N, a1 = (PI32 * 0.5f) * (f32)(i + 1) / (f32)N;
            vec3 p0 = c + V3(0, -std::cos(a0), std::sin(a0)) * R;
            vec3 p1 = c + V3(0, -std::cos(a1), std::sin(a1)) * R;
            vec3 n = normalize_or_zero(c - (p0 + p1) * 0.5f);
            add_slab(m, p0, p1, n, 16.0f, 0.5f, V3(0.4f, 0.75f, 0.6f), 0.5f);
        }
    }

    // A round hill (convex), 3 m high, behind and to the left.
    {
        f32 R = 14.0f, top = 3.0f;
        vec3 c = V3(-30, top - R, 30);
        f32 span = std::acos((R - top) / R);
        const u32 N = 8;
        for (u32 i = 0; i < N; ++i) {
            f32 a0 = -span + 2.0f * span * (f32)i / (f32)N, a1 = -span + 2.0f * span * (f32)(i + 1) / (f32)N;
            vec3 p0 = c + V3(std::sin(a0), std::cos(a0), 0) * R;
            vec3 p1 = c + V3(std::sin(a1), std::cos(a1), 0) * R;
            vec3 n = normalize_or_zero((p0 + p1) * 0.5f - c);
            add_slab(m, p0, p1, n, 12.0f, 0.5f, V3(0.55f, 0.7f, 0.35f), 0.5f);
        }
    }

    coll_clear(w);
    for (u32 i = 0; i < m->count; ++i) coll_add_box(w, m->boxes[i].center, m->boxes[i].half, m->boxes[i].rot);
}

vec4 test_map_color(const MapBox* b, const MoveTuning* m) {
    if (b->kind == MAP_STEP) {
        vec3 rgb = b->value <= m->step_height + 1e-4f ? V3(0.3f, 0.8f, 0.35f) : V3(0.85f, 0.3f, 0.25f);
        return V4(rgb, b->color.w);
    }
    if (b->kind == MAP_RAMP) {
        vec3 rgb = b->value <= m->walkable_slope_deg ? V3(0.35f, 0.6f, 0.85f) : V3(0.95f, 0.6f, 0.25f);
        if (b->value >= 59.0f && b->value <= 61.0f) rgb = V3(0.6f, 0.45f, 0.9f);  // the surf ridge
        return V4(rgb, b->color.w);
    }
    return b->color;
}

// ---------------------------------------------------------------------------------------------
// M2 planetoid map

static vec3 g_ico[ICOSPHERE_VERTS];

static void add_planet(TestMap* m, CollWorld* w, vec3 center, f32 radius, vec3 rgb) {
    if (m->count >= MAP_MAX_BOXES) return;
    MapBox* b = &m->boxes[m->count++];
    *b = {};
    b->mesh = MESH_SPHERE;
    b->center = center;
    b->half = V3(radius, radius, radius);
    b->rot = quat_identity();
    b->color = V4(rgb, 0.7f);
    u32 n = icosphere_build(ICOSPHERE_SUBDIV, g_ico);
    for (u32 i = 0; i + 2 < n; i += 3)
        coll_add_tri(w, center + g_ico[i] * radius, center + g_ico[i + 1] * radius, center + g_ico[i + 2] * radius);
}

void planet_map_build(TestMap* m, CollWorld* w) {
    m->count = 0;
    coll_clear(w);
    m->has_gravity = true;
    GravityWorld* g = &m->gravity;
    gravity_clear(g);
    m->spawn_pos = V3(0, 0.02f, 0);
    m->spawn_yaw = 0;
    const quat I = quat_identity();
    const f32 G = 25.0f;

    // Start platform with ordinary downward gravity (priority 1 beats the planets near it).
    add_box(m, V3(0, -0.5f, 0), V3(6, 0.5f, 6), I, V3(0.45f, 0.47f, 0.52f), 1.0f);
    GravityField* f = gravity_add(g, GRAV_PLANAR, V3(0, -5, 0), 0, G, 1);
    f->half = V3(9, 15, 9);

    // Planet A, straight ahead and a little below: jump off the platform's far edge to reach it.
    vec3 a = V3(0, -8, -34);
    add_planet(m, w, a, 10, V3(0.35f, 0.7f, 0.4f));
    gravity_add(g, GRAV_POINT, a, 26, G, 0)->blend = 4;

    // Planet B, small and far: its field overlaps A's, so you can fall from one to the other.
    vec3 b = V3(28, 6, -58);
    add_planet(m, w, b, 6, V3(0.35f, 0.55f, 0.9f));
    gravity_add(g, GRAV_POINT, b, 18, G, 0)->blend = 4;

    // Cube planet C: rounded-box gravity, so every face is "down" and you can walk over edges.
    vec3 cc = V3(-30, -4, -62);
    add_box(m, cc, V3(6, 6, 6), I, V3(0.95f, 0.6f, 0.25f), 0.8f);
    f = gravity_add(g, GRAV_ROUNDED_BOX, cc, 14, G, 0);
    f->half = V3(6, 6, 6);
    f->blend = 4;

    // Pillar P: line gravity toward its axis, so you can run around it.
    vec3 p = V3(28, -4, -20);
    add_box(m, p, V3(1.5f, 14, 1.5f), I, V3(0.6f, 0.45f, 0.9f), 0.8f);
    f = gravity_add(g, GRAV_LINE, p, 9, G, 0);
    f->length = 14;
    f->blend = 3;

    for (u32 i = 0; i < m->count; ++i)
        if (m->boxes[i].mesh == MESH_CUBE) coll_add_box(w, m->boxes[i].center, m->boxes[i].half, m->boxes[i].rot);
}

void map_build(u32 id, TestMap* map, CollWorld* world) {
    if (id == MAP_PLANETS) planet_map_build(map, world);
    else test_map_build(map, world);
}

const char* map_name(u32 id) { return id == MAP_PLANETS ? "planetoids (M2)" : "flat test map (M1)"; }