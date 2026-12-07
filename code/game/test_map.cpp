// M1 flat test map. See test_map.h. Yaw 0 looks down -Z; +X is to the right of the spawn.

#include "game/test_map.h"

#include <cmath>
#include <cstdio>

#include "core/mesh_gen.h"
#include "game/game_api.h"

static void add_box(TestMap* m, vec3 center, vec3 half, quat rot, vec3 rgb, f32 checker, u32 kind = MAP_PLAIN,
                    f32 value = 0) {
    if (m->count >= MAP_MAX_BOXES) return;
    MapBox* b = &m->boxes[m->count++];
    b->mesh = MESH_CUBE;
    b->kin = -1;
    b->coll_flags = 0;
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

static void add_entity(TestMap* m, u32 type, vec3 pos, vec3 dir, f32 value = 0.0f) {
    if (m->entity_count >= MAX_ENTITIES) return;
    Entity* e = &m->entity_defs[m->entity_count++];
    e->type = type;
    e->pos = pos;
    e->dir = normalize_or(dir, V3(0, 1, 0));
    e->radius = entity_default_radius(type);
    e->value = value;
}

// A ring of shards around a round planet's equator-ish circle.
static void add_shard_ring(TestMap* m, vec3 center, f32 radius, vec3 axis, u32 n) {
    vec3 t, b;
    basis_from_normal(normalize_or(axis, V3(0, 1, 0)), &t, &b);
    for (u32 i = 0; i < n; ++i) {
        f32 a = TAU32 * (f32)i / (f32)n;
        vec3 d = t * std::cos(a) + b * std::sin(a);
        add_entity(m, ENT_SHARD, center + d * radius, d);
    }
}

void test_map_build(TestMap* m, CollWorld* w) {
    m->count = 0;
    m->entity_count = 0;
    m->has_gravity = false;
    gravity_clear(&m->gravity);
    m->kin.count = 0;
    m->level_mesh = MESH_INVALID;
    m->submesh_count = 0;
    m->level_mesh = MESH_INVALID;
    m->submesh_count = 0;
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
    // Speed challenge: a goal gate at the end of the runway (gold par 17 s).
    add_entity(m, ENT_GOAL, V3(0, 2.0f, -150), V3(0, 0, 1), 17.0f);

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

    // Powerup yard (right of the spawn): every powerup in a row, grapple anchors, a phase-wall vault
    // with a shard inside, and a thin water sheet that the Frost Skates turn to ice.
    {
        for (u32 k = 1; k < POWER_COUNT; ++k) add_entity(m, ENT_POWERUP, V3(26.0f + 4.0f * (f32)k, 0.9f, 10), V3(0, 1, 0), (f32)k);
        add_entity(m, ENT_ANCHOR, V3(40, 14, 30), V3(0, 1, 0));
        add_entity(m, ENT_ANCHOR, V3(58, 16, 30), V3(0, 1, 0));
        add_entity(m, ENT_ANCHOR, V3(76, 14, 30), V3(0, 1, 0));
        vec3 vault = V3(40, 0, 48), purple = V3(0.55f, 0.3f, 0.85f);
        add_box(m, vault + V3(0, 1.5f, -2), V3(2.2f, 1.5f, 0.2f), I, purple, 0.2f);
        add_box(m, vault + V3(0, 1.5f, 2), V3(2.2f, 1.5f, 0.2f), I, purple, 0.2f);
        add_box(m, vault + V3(-2, 1.5f, 0), V3(0.2f, 1.5f, 1.8f), I, purple, 0.2f);
        add_box(m, vault + V3(2, 1.5f, 0), V3(0.2f, 1.5f, 1.8f), I, purple, 0.2f);
        add_box(m, vault + V3(0, 3.1f, 0), V3(2.2f, 0.1f, 2.2f), I, purple, 0.2f);
        for (u32 i = m->count - 5; i < m->count; ++i) m->boxes[i].coll_flags = COLL_PHASE;
        add_entity(m, ENT_SHARD, vault + V3(0, 0.9f, 0), V3(0, 1, 0));
        add_box(m, V3(60, 0.15f, 52), V3(9, 0.15f, 9), I, V3(0.15f, 0.35f, 0.75f), 0.1f);  // under step height: skate onto it
        m->boxes[m->count - 1].coll_flags = COLL_WATER;
        add_entity(m, ENT_SHARD, V3(60, 1.2f, 52), V3(0, 1, 0));
    }

    coll_clear(w);
    for (u32 i = 0; i < m->count; ++i) {
        w->current_flags = m->boxes[i].coll_flags;
        coll_add_box(w, m->boxes[i].center, m->boxes[i].half, m->boxes[i].rot);
    }
    w->current_flags = 0;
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
    b->kin = -1;
    b->coll_flags = 0;
    b->center = center;
    b->half = V3(radius, radius, radius);
    b->rot = quat_identity();
    b->color = V4(rgb, 0.7f);
    u32 n = icosphere_build(ICOSPHERE_SUBDIV, g_ico);
    for (u32 i = 0; i + 2 < n; i += 3)
        coll_add_tri(w, center + g_ico[i] * radius, center + g_ico[i + 1] * radius, center + g_ico[i + 2] * radius);
}

static void planet_map_extras(TestMap* m, CollWorld* w);

void planet_map_build(TestMap* m, CollWorld* w) {
    m->count = 0;
    coll_clear(w);
    m->has_gravity = true;
    GravityWorld* g = &m->gravity;
    gravity_clear(g);
    m->kin.count = 0;
    m->level_mesh = MESH_INVALID;
    m->submesh_count = 0;
    m->spawn_pos = V3(0, 0.02f, 0);
    m->spawn_yaw = 0;
    const quat I = quat_identity();
    const f32 G = 25.0f;

    // Start platform with ordinary downward gravity (priority 1 beats the planets near it).
    add_box(m, V3(0, -0.5f, 0), V3(6, 0.5f, 6), I, V3(0.45f, 0.47f, 0.52f), 1.0f);
    GravityField* f = gravity_add(g, GRAV_PLANAR, V3(0, -5, 0), 0, G, 1);
    f->half = V3(20, 15, 12);

    // Planet A, straight ahead and a little below: jump off the platform's far edge to reach it.
    vec3 a = V3(0, -8, -34);
    add_planet(m, w, a, 10, V3(0.35f, 0.7f, 0.4f));
    gravity_add(g, GRAV_POINT, a, 26, G, 0)->blend = 4;

    // Planet B, small and far: its field overlaps A's, so you can fall from one to the other.
    vec3 b = V3(28, 6, -58);
    add_planet(m, w, b, 6, V3(0.35f, 0.55f, 0.9f));
    gravity_add(g, GRAV_POINT, b, 18, 32, 0)->blend = 4;  // small bodies pull harder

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
        if (m->boxes[i].mesh == MESH_CUBE && m->boxes[i].kin < 0)
            coll_add_box(w, m->boxes[i].center, m->boxes[i].half, m->boxes[i].rot);

    planet_map_extras(m, w);
}

// Moving platforms, a gravity rail and a ring world (second M2 pass).
static void add_kinematic(TestMap* m, CollWorld* w, u32 motion, vec3 center, vec3 half, vec3 axis, f32 amplitude,
                          f32 period, f32 rate, vec3 rgb) {
    if (m->kin.count >= KIN_MAX_BODIES || m->count >= MAP_MAX_BOXES) return;
    i32 ki = (i32)m->kin.count++;
    KinBody* k = &m->kin.b[ki];
    *k = {};
    k->motion = motion;
    k->center0 = center;
    k->rot0 = quat_identity();
    k->half = half;
    k->axis = normalize_or(axis, V3(0, 1, 0));
    k->amplitude = amplitude;
    k->period = period;
    k->rate = rate;
    k->pos = k->prev_pos = center;
    k->rot = k->prev_rot = k->rot0;
    k->first_tri = w->count;
    w->current_body = ki;
    coll_add_box(w, center, half, k->rot0);
    w->current_body = -1;
    add_box(m, center, half, k->rot0, rgb, 0.6f);
    m->boxes[m->count - 1].kin = ki;
}

static void planet_map_extras(TestMap* m, CollWorld* w) {
    GravityWorld* g = &m->gravity;
    // Gameplay: shards around planet A, a checkpoint on its top, a launch pad toward planet B,
    // hazards on the cube planet, a core on planet B and a health-up on the pillar.
    m->entity_count = 0;
    add_shard_ring(m, V3(0, -8, -34), 11.0f, V3(0, 0, 1), 12);
    add_entity(m, ENT_CHECKPOINT, V3(0, 2, -34), V3(0, 1, 0));
    {
        vec3 n = normalize_or_zero(V3(0.6f, 0.5f, -0.6f));
        vec3 pad = V3(0, -8, -34) + n * 10.0f;
        vec3 dir = normalize_or_zero(normalize_or_zero(V3(28, 6, -58) - pad) + n * 0.8f);
        add_entity(m, ENT_LAUNCHPAD, pad, dir, 26.0f);
    }
    add_entity(m, ENT_CORE, V3(28, 13, -58), V3(0, 1, 0));
    add_entity(m, ENT_HAZARD, V3(-30, 2.8f, -62), V3(0, 1, 0));
    add_entity(m, ENT_HAZARD, V3(-36.8f, -1, -62), V3(-1, 0, 0));
    add_entity(m, ENT_HEALTHUP, V3(30.5f, 4, -20), V3(1, 0, 0));
    add_entity(m, ENT_GOAL, V3(28, 6, -58) + normalize_or_zero(V3(1, 0.3f, -0.4f)) * 7.5f, normalize_or_zero(V3(1, 0.3f, -0.4f)), 30.0f);
    // Enemies: walkers patrolling planet A and the cube planet, a flyer between the planets.
    add_entity(m, ENT_WALKER, V3(0, -8, -34) + normalize_or_zero(V3(-0.5f, 0.8f, 0.2f)) * 10.6f, V3(0, 1, 0));
    add_entity(m, ENT_WALKER, V3(0, -8, -34) + normalize_or_zero(V3(0.3f, -0.2f, 0.9f)) * 10.6f, V3(0, 1, 0));
    add_entity(m, ENT_WALKER, V3(-30, 2.6f, -59), V3(0, 1, 0));
    add_entity(m, ENT_FLYER, V3(12, 4, -46), V3(0, 1, 0));
    // On the start area: a spinning disc, a platform sliding sideways and an elevator.
    add_kinematic(m, w, KIN_SPIN, V3(13, -0.5f, 0), V3(4, 0.5f, 4), V3(0, 1, 0), 0, 0, 0.6f, V3(0.9f, 0.4f, 0.4f));
    add_kinematic(m, w, KIN_SLIDE, V3(0, 1.5f, 9), V3(2, 0.25f, 2), V3(1, 0, 0), 8, 6, 0, V3(0.9f, 0.8f, 0.3f));
    add_kinematic(m, w, KIN_SLIDE, V3(-12, 2.5f, 0), V3(2, 0.25f, 2), V3(0, 1, 0), 2.5f, 5, 0, V3(0.4f, 0.9f, 0.8f));

    // Gravity rail: a pipe from the cube planet's far face out to the ring world. Its spline
    // field pulls you toward the pipe, so you can run along it (and around it).
    // The rail beats the planets near it (priority 1), so within its reach the pipe is down.
    const vec3 rail[] = {V3(-30, -4, -69), V3(-34, -2, -77), V3(-40, 0, -84), V3(-46, 2, -89), V3(-50, 3, -92)};
    GravityField* f = gravity_add_spline(g, rail, ARRAY_COUNT(rail), 6, 25, 1);
    if (f) {
        f->blend = 4;  // full pull only within 2 m of the axis (the pipe surface is at 1 m)
        const u32 N = 32;
        vec3 prev = gravity_spline_point(g, f, 0.0f);
        for (u32 i = 1; i <= N; ++i) {
            vec3 cur = gravity_spline_point(g, f, (f32)i / (f32)N);
            vec3 d = cur - prev;
            f32 len = length(d);
            if (len > 1e-4f) {
                add_box(m, (prev + cur) * 0.5f, V3(1.0f, 1.0f, len * 0.5f + 0.02f),
                        quat_from_to(V3(0, 0, 1), d / len), V3(0.85f, 0.85f, 0.95f), 0.3f);
                coll_add_box(w, m->boxes[m->count - 1].center, m->boxes[m->count - 1].half, m->boxes[m->count - 1].rot);
            }
            prev = cur;
        }
    }

    // Ring world: a torus you walk around (ring gravity pulls toward the tube's centre circle).
    vec3 rc = V3(-60, 3, -103);
    f32 ring_r = 12.0f, tube_r = ring_r * TORUS_MINOR;
    if (m->count < MAP_MAX_BOXES) {
        MapBox* b = &m->boxes[m->count++];
        *b = {};
        b->mesh = MESH_TORUS;
        b->kin = -1;
        b->center = rc;
        b->half = V3(ring_r, ring_r, ring_r);
        b->rot = quat_identity();
        b->color = V4(0.85f, 0.45f, 0.7f, 0.7f);
        static vec3 pos[TORUS_VERTS], nrm[TORUS_VERTS];
        u32 n = torus_build(pos, nrm);
        for (u32 i = 0; i + 2 < n; i += 3)
            coll_add_tri(w, rc + pos[i] * ring_r, rc + pos[i + 1] * ring_r, rc + pos[i + 2] * ring_r);
    }
    f = gravity_add(g, GRAV_RING, rc, tube_r + 9.0f, 28, 0);
    if (f) {
        f->length = ring_r;
        f->blend = 3;
    }
}

void map_build(u32 id, TestMap* map, CollWorld* world) {
    if (id == MAP_PLANETS) planet_map_build(map, world);
    else test_map_build(map, world);
}

const char* map_name(u32 id) {
    return id == MAP_PLANETS ? "planetoids (M2)" : id == MAP_ORBIT ? "orbit (Blender level, M4)" : id == MAP_GARDEN ? "garden (World 1)" : id == MAP_BOSSES ? "boss arenas (keys 1-6)" : "flat test map (M1)";
}

bool level_build(const u8* pak, u64 size, TestMap* m, CollWorld* w, char* why, u32 why_cap) {
    u32 vbytes = 0, ibytes = 0, sbytes = 0, gbytes = 0, spbytes = 0;
    const PakVertex* verts = (const PakVertex*)pak_find(pak, size, PAK_LEVEL_VERTICES, &vbytes);
    const u32* idx = (const u32*)pak_find(pak, size, PAK_LEVEL_INDICES, &ibytes);
    const PakSubmesh* subs = (const PakSubmesh*)pak_find(pak, size, PAK_LEVEL_SUBMESHES, &sbytes);
    const PakGravity* grav = (const PakGravity*)pak_find(pak, size, PAK_LEVEL_GRAVITY, &gbytes);
    const PakSpawn* spawn = (const PakSpawn*)pak_find(pak, size, PAK_LEVEL_SPAWN, &spbytes);
    if (!verts || !idx || !subs) {
        snprintf(why, why_cap, "not a level .pak (or an older format)");
        return false;
    }
    u32 vcount = vbytes / sizeof(PakVertex), icount = ibytes / 4, scount = sbytes / sizeof(PakSubmesh);
    m->count = 0;
    m->kin.count = 0;
    m->spawn_pos = spawn && spbytes >= sizeof(PakSpawn) ? V3(spawn->pos[0], spawn->pos[1], spawn->pos[2]) : V3(0, 1, 0);
    m->spawn_yaw = spawn && spbytes >= sizeof(PakSpawn) ? spawn->yaw : 0.0f;
    m->submesh_count = 0;
    coll_clear(w);
    for (u32 s = 0; s < scount; ++s) {
        const PakSubmesh* sm = &subs[s];
        if ((u64)sm->first_index + sm->index_count > icount) continue;
        if (m->submesh_count < ARRAY_COUNT(m->submeshes)) m->submeshes[m->submesh_count++] = *sm;
        if (!sm->collide) continue;
        w->current_flags = sm->flags;
        for (u32 i = 0; i + 2 < sm->index_count; i += 3) {
            u32 a = idx[sm->first_index + i], b = idx[sm->first_index + i + 1], c = idx[sm->first_index + i + 2];
            if (a >= vcount || b >= vcount || c >= vcount) continue;
            coll_add_tri(w, V3(verts[a].pos[0], verts[a].pos[1], verts[a].pos[2]), V3(verts[b].pos[0], verts[b].pos[1], verts[b].pos[2]),
                         V3(verts[c].pos[0], verts[c].pos[1], verts[c].pos[2]));
        }
        w->current_flags = 0;
    }
    u32 ebytes = 0;
    const PakEntity* ents = (const PakEntity*)pak_find(pak, size, PAK_LEVEL_ENTITIES, &ebytes);
    m->entity_count = 0;
    for (u32 i = 0; ents && i < ebytes / sizeof(PakEntity) && m->entity_count < MAX_ENTITIES; ++i) {
        Entity* e = &m->entity_defs[m->entity_count++];
        e->type = ents[i].type;
        e->pos = V3(ents[i].pos[0], ents[i].pos[1], ents[i].pos[2]);
        e->dir = normalize_or(V3(ents[i].dir[0], ents[i].dir[1], ents[i].dir[2]), V3(0, 1, 0));
        e->radius = ents[i].radius;
        e->value = ents[i].value;
    }    u32 kbytes = 0;
    const PakKinematic* kin = (const PakKinematic*)pak_find(pak, size, PAK_LEVEL_KINEMATIC, &kbytes);
    for (u32 i = 0; kin && i < kbytes / sizeof(PakKinematic) && m->kin.count < KIN_MAX_BODIES && m->count < MAP_MAX_BOXES; ++i) {
        const PakKinematic* pk = &kin[i];
        i32 ki = (i32)m->kin.count++;
        KinBody* k = &m->kin.b[ki];
        *k = {};
        k->motion = pk->motion;
        k->center0 = V3(pk->center[0], pk->center[1], pk->center[2]);
        k->rot0 = quat_normalize({pk->rot[0], pk->rot[1], pk->rot[2], pk->rot[3]});
        k->half = V3(pk->half[0], pk->half[1], pk->half[2]);
        k->axis = normalize_or(V3(pk->axis[0], pk->axis[1], pk->axis[2]), V3(0, 1, 0));
        k->amplitude = pk->amplitude;
        k->period = pk->period;
        k->rate = pk->rate;
        k->pos = k->prev_pos = k->center0;
        k->rot = k->prev_rot = k->rot0;
        k->first_tri = w->count;
        w->current_body = ki;
        coll_add_box(w, k->center0, k->half, k->rot0);
        w->current_body = -1;
        add_box(m, k->center0, k->half, k->rot0, V3(pk->color[0], pk->color[1], pk->color[2]), pk->color[3]);
        m->boxes[m->count - 1].kin = ki;
    }    gravity_clear(&m->gravity);
    for (u32 i = 0; grav && i < gbytes / sizeof(PakGravity); ++i) {
        const PakGravity* g = &grav[i];
        GravityField* f = gravity_add(&m->gravity, g->shape, V3(g->center[0], g->center[1], g->center[2]), g->radius, g->strength, g->priority);
        if (!f) break;
        f->rot = quat_normalize({g->rot[0], g->rot[1], g->rot[2], g->rot[3]});
        f->half = V3(g->half[0], g->half[1], g->half[2]);
        f->length = g->length;
        f->blend = g->blend;
    }
    m->has_gravity = m->gravity.count > 0;
    if (w->dropped) {
        snprintf(why, why_cap, "%u collision triangles did not fit", w->dropped);
        return false;
    }
    return true;
}