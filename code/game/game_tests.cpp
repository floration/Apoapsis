// Headless tests for collision (T-010), movement (T-011) and replays (T-012). Part of the exe's
// test suite (apoapsis.exe --test after every build, and on every launch while playing).
//
// The values below are fixed test fixtures (the spec's first-pass numbers), not gameplay tuning:
// they keep the tests meaningful when tuning/movement.cfg changes.

#include "game/entities.cpp"
#include "game/enemies.cpp"
#include "game/powerups.cpp"
#include "game/bosses.cpp"
#include "game/trials.cpp"
#include "game/player_move.cpp"
#include "game/replay.cpp"
#include "game/test_map.cpp"
#include "physics/collision.cpp"
#include "physics/gravity.cpp"

#include <algorithm>
#include <cstring>

#include "core/core_test.h"
#include "core/mesh_gen.h"

static const f32 TICK = 0.001f;

static MoveTuning test_tuning() {
    MoveTuning m = {};
    m.tick_rate_hz = 1000;
    m.run_wish_speed = 8;
    m.crouch_wish_speed = 3;
    m.ground_accel = 10;
    m.ground_friction = 6;
    m.stop_speed = 2;
    m.air_accel = 12;
    m.air_wish_speed_cap = 0.6f;
    m.default_gravity = 25;
    m.jump_velocity = 8.5f;
    m.jump_buffer_s = 0.1f;
    m.coyote_time_s = 0.08f;
    m.walkable_slope_deg = 50;
    m.step_height = 0.4f;
    m.slide_entry_speed = 9;
    m.slide_friction = 0.8f;
    m.capsule_height = 1.8f;
    m.capsule_radius = 0.35f;
    m.capsule_crouch_height = 1.0f;
    m.body_up_slew_rad_per_s = 8;
    m.slide_exit_speed = 4;
    m.slide_accel = 6;
    m.eye_below_top = 0.12f;
    m.crouch_view_speed = 6;
    m.ground_snap_distance = 0.4f;
    m.overbounce = 1.001f;
    m.collision_skin = 0.001f;
    m.auto_hop = 0;
    m.wheel_jump = 1;
    m.void_height = -50;
    m.snap_full_speed = 8;
    m.snap_zero_speed = 16;
    m.void_time_s = 1.0f;
    m.spin_duration = 0.35f;
    m.spin_cooldown = 0.45f;
    m.spin_boost = 6.0f;
    m.pound_hang = 0.12f;
    m.pound_speed = 30.0f;
    m.pound_bounce = 1.4f;
    m.wallrun_time = 1.2f;
    m.wallrun_min_speed = 5.0f;
    m.wallrun_gravity = 0.15f;
    m.wall_jump_out = 7.0f;
    m.wall_jump_up = 8.0f;
    m.mantle_reach = 0.6f;
    m.power = power_default_tuning();
    return m;
}

// Large; tests run one at a time.
static CollWorld g_tw;
static TestMap g_tmap;
static Replay g_trec, g_tplay;
static u8 g_tbuf[1u << 20];

static void world_floor(CollWorld* w) {
    coll_clear(w);
    coll_add_box(w, V3(0, -0.5f, 0), V3(200, 0.5f, 200), quat_identity());
}

// Yaw that makes "forward" point along +X.
static const f32 YAW_PLUS_X = -PI32 * 0.5f;

static PlayerCmd cmd_none(f32 yaw = 0) {
    PlayerCmd c = {};
    c.yaw = yaw;
    return c;
}

static void tick_n(PlayerState* s, PlayerCmd cmd, u32 n, const MoveTuning* m, const CollWorld* w) {
    for (u32 i = 0; i < n; ++i) {
        player_tick(s, &cmd, m, w, nullptr, TICK, nullptr);
        cmd.pressed = 0;
    }
}

static PlayerState spawn_settled(vec3 pos, f32 yaw, const MoveTuning* m, const CollWorld* w) {
    PlayerState s = {};
    player_spawn(&s, pos, yaw, m);
    tick_n(&s, cmd_none(yaw), 200, m, w);
    return s;
}

static bool penetrating(const PlayerState* s, const MoveTuning* m, const CollWorld* w) {
    static u32 cand[COLL_MAX_CANDIDATES];
    Capsule c = player_capsule(s, m->capsule_radius);
    vec3 r = V3(1, 1, 1) * (c.r + 0.1f);
    u32 n = coll_gather(w, V3(minf(c.p0.x, c.p1.x), minf(c.p0.y, c.p1.y), minf(c.p0.z, c.p1.z)) - r,
                        V3(maxf(c.p0.x, c.p1.x), maxf(c.p0.y, c.p1.y), maxf(c.p0.z, c.p1.z)) + r, cand,
                        COLL_MAX_CANDIDATES);
    vec3 push;
    f32 depth;
    return coll_capsule_overlap(w, cand, n, c, 2.0f * m->collision_skin + 1e-4f, &push, &depth);
}

static u32 all_tris(const CollWorld* w, u32* out) {
    for (u32 i = 0; i < w->count; ++i) out[i] = i;
    return w->count;
}

// --- collision ---------------------------------------------------------------------------------

static void test_closest_point_triangle(TestContext* t) {
    TestRng rng = {7};
    for (u32 iter = 0; iter < 200; ++iter) {
        vec3 a = rng_unit(&rng) * 2.0f, b = rng_unit(&rng) * 2.0f, c = rng_unit(&rng) * 2.0f;
        vec3 p = rng_unit(&rng) * 3.0f;
        vec3 q = closest_point_on_triangle(p, a, b, c);
        f32 d = length(p - q);
        f32 best = 1e30f;
        for (u32 i = 0; i <= 40; ++i)
            for (u32 j = 0; i + j <= 40; ++j) {
                f32 u = (f32)i / 40.0f, v = (f32)j / 40.0f;
                best = minf(best, length(p - (a + (b - a) * u + (c - a) * v)));
            }
        TEST_CHECK(t, d <= best + 1e-4f);
    }
}

static void test_segment_triangle(TestContext* t) {
    TestRng rng = {11};
    CollWorld* w = &g_tw;
    for (u32 iter = 0; iter < 200; ++iter) {
        coll_clear(w);
        if (!coll_add_tri(w, rng_unit(&rng) * 2.0f, rng_unit(&rng) * 2.0f, rng_unit(&rng) * 2.0f)) continue;
        vec3 p = rng_unit(&rng) * 2.5f, q = rng_unit(&rng) * 2.5f;
        vec3 cs, ct;
        f32 d = sqrtf32(closest_points_segment_triangle(p, q, &w->tris[0], &cs, &ct));
        TEST_NEAR(t, length(cs - ct), d, 1e-4);
        f32 sampled = 1e30f;
        for (u32 i = 0; i <= 200; ++i) {
            vec3 x = lerp(p, q, (f32)i / 200.0f);
            sampled = minf(sampled, length(x - closest_point_on_triangle(x, w->tris[0].a, w->tris[0].b, w->tris[0].c)));
        }
        TEST_CHECK(t, d <= sampled + 1e-4f);
        TEST_CHECK(t, d >= sampled - length(q - p) / 200.0f - 1e-4f);
    }
}

static void test_sweep_basic(TestContext* t) {
    CollWorld* w = &g_tw;
    world_floor(w);
    coll_add_box(w, V3(3, 1, 0), V3(0.5f, 1, 2), quat_identity());  // wall face at x = 2.5
    static u32 cand[64];
    u32 n = all_tris(w, cand);
    f32 r = 0.35f;
    // Straight down onto the floor: the bottom sphere touches after 0.5 of the motion.
    Capsule c = {V3(0, 1 + r, 0), V3(0, 2, 0), r};
    SweepHit h = coll_sweep_capsule(w, cand, n, c, V3(0, -2, 0));
    TEST_CHECK(t, h.hit && !h.start_solid);
    TEST_NEAR(t, h.t, 0.5, 1e-4);
    TEST_NEAR(t, h.normal.y, 1.0, 1e-4);
    // Sideways into the wall.
    c = {V3(0, 0.5f, 0), V3(0, 1.5f, 0), r};
    h = coll_sweep_capsule(w, cand, n, c, V3(4, 0, 0));
    TEST_CHECK(t, h.hit);
    TEST_NEAR(t, h.t, (2.5 - r) / 4.0, 1e-4);
    TEST_NEAR(t, h.normal.x, -1.0, 1e-4);
    // Parallel just above the floor: no hit.
    c = {V3(0, r + 0.001f, -5), V3(0, 1.5f, -5), r};
    h = coll_sweep_capsule(w, cand, n, c, V3(0, 0, -10));
    TEST_CHECK(t, !h.hit);
    // Toward a vertical edge of the wall box diagonally: the normal points away from the edge.
    c = {V3(1.5f, 0.6f, 3.5f), V3(1.5f, 1.2f, 3.5f), r};
    h = coll_sweep_capsule(w, cand, n, c, V3(2, 0, -3));  // aimed straight at the edge (2.5, z = 2)
    TEST_CHECK(t, h.hit);
    vec3 at = c.p0 + V3(2, 0, -3) * h.t;
    TEST_NEAR(t, length(V3(at.x - 2.5f, 0, at.z - 2.0f)), r, 1e-3);
    TEST_CHECK(t, h.normal.x < -0.5f && h.normal.z > 0.5f);
    // Starting inside and moving further in: blocked at t = 0. Moving out: free.
    c = {V3(0, r - 0.05f, 0), V3(0, 1.5f, 0), r};
    h = coll_sweep_capsule(w, cand, n, c, V3(0, -1, 0));
    TEST_CHECK(t, h.hit && h.start_solid && h.t == 0.0f);
    h = coll_sweep_capsule(w, cand, n, c, V3(0, 1, 0));
    TEST_CHECK(t, !h.hit);
}

// Property test: the sweep's time of impact against a single random triangle matches dense
// sampling of the true distance along the motion.
static void test_sweep_vs_sampling(TestContext* t) {
    TestRng rng = {1234};
    CollWorld* w = &g_tw;
    u32 cand[1] = {0};
    u32 checked = 0;
    const u32 STEPS = 400;
    for (u32 iter = 0; iter < 400; ++iter) {
        coll_clear(w);
        if (!coll_add_tri(w, rng_unit(&rng) * 2.0f, rng_unit(&rng) * 2.0f, rng_unit(&rng) * 2.0f)) continue;
        const CollTri* tri = &w->tris[0];
        f32 r = rng_f32(&rng, 0.1f, 0.6f);
        vec3 p0 = rng_unit(&rng) * 3.0f;
        vec3 axis = rng_unit(&rng) * rng_f32(&rng, 0.0f, 1.5f);
        vec3 d = -p0 * rng_f32(&rng, 0.5f, 2.0f) + rng_unit(&rng) * 1.5f;
        Capsule c = {p0, p0 + axis, r};
        vec3 cs, ct;
        auto dist_at = [&](f32 tt) {
            return sqrtf32(closest_points_segment_triangle(c.p0 + d * tt, c.p1 + d * tt, tri, &cs, &ct));
        };
        if (dist_at(0) < r + 0.01f) continue;
        checked += 1;
        SweepHit h = coll_sweep_capsule(w, cand, 1, c, d);
        f32 first_inside = 2.0f;
        for (u32 i = 0; i <= STEPS; ++i) {
            f32 tt = (f32)i / (f32)STEPS;
            if (dist_at(tt) < r - 1e-4f) {
                first_inside = tt;
                break;
            }
        }
        if (h.hit) {
            TEST_NEAR(t, dist_at(h.t), r, 2e-3);
            TEST_CHECK(t, first_inside >= h.t - 1e-4f);
            if (first_inside <= 1.0f) TEST_CHECK(t, first_inside <= h.t + 1.0f / (f32)STEPS + 1e-4f);
        } else {
            TEST_CHECK(t, first_inside > 1.0f);
        }
    }
    TEST_CHECK(t, checked > 200);
}

// --- movement ----------------------------------------------------------------------------------

static void test_run_and_stop(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    PlayerState s = spawn_settled(V3(0, 0.02f, 0), YAW_PLUS_X, &m, &g_tw);
    TEST_CHECK(t, (s.flags & PF_GROUNDED) != 0);
    TEST_NEAR(t, s.pos.y, m.collision_skin, 1e-4);
    PlayerCmd run = cmd_none(YAW_PLUS_X);
    run.move_fwd = 1;
    f32 top = 0;
    for (u32 i = 0; i < 1000; ++i) {
        player_tick(&s, &run, &m, &g_tw, nullptr, TICK, nullptr);
        top = maxf(top, player_tangent_speed(&s));
        if (!(s.flags & PF_GROUNDED)) break;
    }
    TEST_CHECK(t, (s.flags & PF_GROUNDED) != 0);
    TEST_NEAR(t, player_tangent_speed(&s), 8.0, 0.01);
    TEST_CHECK(t, top <= 8.0f + 1e-3f);
    TEST_CHECK(t, s.vel.x > 7.9f);
    f32 x0 = s.pos.x;
    tick_n(&s, cmd_none(YAW_PLUS_X), 1500, &m, &g_tw);
    TEST_CHECK(t, player_tangent_speed(&s) < 1e-4f);
    TEST_CHECK(t, s.pos.x - x0 > 0.5f && s.pos.x - x0 < 3.0f);
    TEST_NEAR(t, s.pos.y, m.collision_skin, 1e-4);
}

static void test_jump_height(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    PlayerState s = spawn_settled(V3(0, 0.02f, 0), 0, &m, &g_tw);
    PlayerCmd c = cmd_none();
    c.pressed = BTN_JUMP;
    f32 y0 = s.pos.y, apex = 0;
    u32 air_ticks = 0;
    bool left = false;
    for (u32 i = 0; i < 2000; ++i) {
        player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
        c.pressed = 0;
        apex = maxf(apex, s.pos.y - y0);
        if (!(s.flags & PF_GROUNDED)) {
            left = true;
            air_ticks += 1;
        } else if (left) {
            break;
        }
    }
    f32 expect = m.jump_velocity * m.jump_velocity / (2.0f * m.default_gravity);
    TEST_CHECK(t, left);
    TEST_NEAR(t, apex, expect, 0.01);
    TEST_NEAR(t, air_ticks * TICK, 2.0f * m.jump_velocity / m.default_gravity, 0.01);
    TEST_CHECK(t, s.jumps == 1 && (s.flags & PF_GROUNDED));
}

// Optimal air-strafing gains speed; holding forward in the air does not.
static void test_air_strafe(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    PlayerState s = {};
    player_spawn(&s, V3(0, 50, 0), 0, &m);
    s.vel = V3(0, 0, -8);
    PlayerCmd c = cmd_none();
    c.move_side = 1;
    for (u32 i = 0; i < 1000; ++i) {
        vec3 hv = V3(s.vel.x, 0, s.vel.z);
        f32 sp = length(hv);
        f32 add = m.air_accel * m.run_wish_speed * TICK;
        f32 cos_th = clampf((m.air_wish_speed_cap - add) / sp, -1.0f, 1.0f);
        f32 th = std::acos(cos_th);
        vec3 v = hv / sp;
        vec3 rt = V3(-v.z, 0, v.x);  // velocity turned 90 degrees to the right
        vec3 wd = v * std::cos(th) + rt * std::sin(th);
        c.yaw = std::atan2(-wd.z, wd.x);  // right(yaw) = (cos yaw, 0, -sin yaw) = wd
        player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
    }
    TEST_CHECK(t, !(s.flags & PF_GROUNDED));
    TEST_CHECK(t, player_tangent_speed(&s) > 9.0f);

    player_spawn(&s, V3(0, 50, 0), 0, &m);
    s.vel = V3(0, 0, -8);
    c = cmd_none(0);
    c.move_fwd = 1;
    tick_n(&s, c, 1000, &m, &g_tw);
    TEST_NEAR(t, player_tangent_speed(&s), 8.0, 1e-3);
}

// Bunny hop: a jump buffered before landing keeps all horizontal speed; jumping late loses some.
static f32 hop_series(const MoveTuning* m, i32 press_offset_ticks, u32 hops) {
    PlayerState s = spawn_settled(V3(0, 0.02f, 0), 0, m, &g_tw);
    s.vel = V3(10, 0, 0);
    PlayerCmd c = cmd_none();
    c.pressed = BTN_JUMP;
    player_tick(&s, &c, m, &g_tw, nullptr, TICK, nullptr);
    u32 done = 0;
    i32 since_land = -1;
    for (u32 i = 0; i < 20000 && done < hops; ++i) {
        c.pressed = 0;
        bool falling = !(s.flags & PF_GROUNDED) && s.vel.y < 0 && s.pos.y < 0.15f;
        if (press_offset_ticks < 0 && falling) c.pressed = BTN_JUMP;
        if (press_offset_ticks >= 0 && since_land == press_offset_ticks) c.pressed = BTN_JUMP;
        bool was_air = !(s.flags & PF_GROUNDED);
        player_tick(&s, &c, m, &g_tw, nullptr, TICK, nullptr);
        if (was_air && (s.flags & PF_GROUNDED)) since_land = 0;
        else if (since_land >= 0) since_land += 1;
        if (c.pressed && (s.flags & PF_JUMPED)) {
            done += 1;
            since_land = -1;
        }
    }
    return player_tangent_speed(&s);
}

static void test_bunny_hop(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    TEST_NEAR(t, hop_series(&m, -1, 5), 10.0, 1e-3);
    TEST_CHECK(t, hop_series(&m, 50, 5) < 9.0f);
}

// Ticks until the player lands after dropping from `height`, pressing jump at tick `press_at`.
static void drop_and_press(const MoveTuning* m, i32 press_at, u32* land_tick, u32* jumps_after) {
    PlayerState s = {};
    player_spawn(&s, V3(0, 2.0f, 0), 0, m);
    PlayerCmd c = cmd_none();
    *land_tick = 0;
    for (u32 i = 0; i < 1000; ++i) {
        c.pressed = (i32)i == press_at ? BTN_JUMP : 0;
        bool was_air = !(s.flags & PF_GROUNDED);
        player_tick(&s, &c, m, &g_tw, nullptr, TICK, nullptr);
        if (was_air && (s.flags & PF_GROUNDED) && !*land_tick) *land_tick = i;
        if (*land_tick && i == *land_tick + 20) break;
    }
    *jumps_after = s.jumps;
}

static void test_jump_buffer(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    u32 land, jumps;
    drop_and_press(&m, -1, &land, &jumps);
    TEST_CHECK(t, land > 100 && jumps == 0);
    drop_and_press(&m, (i32)land - 80, &land, &jumps);
    TEST_CHECK(t, jumps == 1);
    drop_and_press(&m, (i32)land - 150, &land, &jumps);
    TEST_CHECK(t, jumps == 0);
}

// Walking off a 3 m ledge: a jump shortly after leaving it still counts (coyote time).
// press_at < 0 is a dry run that reports the last tick the player stood on the ledge.
static u32 ledge_jump(const MoveTuning* m, i32 press_at, u32* last_on_ledge) {
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(0, 1.5f, 0), V3(1, 1.5f, 5), quat_identity());
    PlayerState s = spawn_settled(V3(0, 3.02f, 0), YAW_PLUS_X, m, &g_tw);
    PlayerCmd c = cmd_none(YAW_PLUS_X);
    c.move_fwd = 1;
    for (u32 i = 0; i < 1000; ++i) {
        c.pressed = (i32)i == press_at ? BTN_JUMP : 0;
        player_tick(&s, &c, m, &g_tw, nullptr, TICK, nullptr);
        if (press_at < 0 && (s.flags & PF_GROUNDED) && s.pos.y > 2.5f) *last_on_ledge = i;
    }
    return s.jumps;
}

static void test_coyote_time(TestContext* t) {
    MoveTuning m = test_tuning();
    u32 last = 0;
    TEST_CHECK(t, ledge_jump(&m, -1, &last) == 0);
    TEST_CHECK(t, last > 0);
    TEST_CHECK(t, ledge_jump(&m, (i32)last + 50, &last) == 1);
    TEST_CHECK(t, ledge_jump(&m, (i32)last + 120, &last) == 0);
}

static f32 walk_into_step(const MoveTuning* m, f32 step_h, f32* x_out) {
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(2, step_h * 0.5f, 0), V3(1, step_h * 0.5f, 2), quat_identity());
    PlayerState s = spawn_settled(V3(0, 0.02f, 0), YAW_PLUS_X, m, &g_tw);
    PlayerCmd c = cmd_none(YAW_PLUS_X);
    c.move_fwd = 1;
    tick_n(&s, c, 400, m, &g_tw);
    *x_out = s.pos.x;
    return s.pos.y;
}

static void test_step_up(TestContext* t) {
    MoveTuning m = test_tuning();
    f32 x;
    TEST_NEAR(t, walk_into_step(&m, 0.3f, &x), 0.3 + m.collision_skin, 0.01);
    TEST_CHECK(t, x > 1.5f);
    TEST_NEAR(t, walk_into_step(&m, 0.4f, &x), 0.4 + m.collision_skin, 0.01);
    TEST_CHECK(t, walk_into_step(&m, 0.5f, &x) < 0.05f);
    TEST_CHECK(t, x < 1.0f - m.capsule_radius + 0.01f);
}

static void add_ramp(CollWorld* w, f32 deg) {
    f32 th = deg_to_rad(deg);
    vec3 n = V3(0, std::cos(th), std::sin(th));
    coll_add_box(w, V3(0, 0, 0) - n * 0.5f, V3(5, 0.5f, 20), quat_from_to(V3(0, 1, 0), n));
}

static void test_slopes(TestContext* t) {
    MoveTuning m = test_tuning();
    coll_clear(&g_tw);
    add_ramp(&g_tw, 30);
    PlayerState s = spawn_settled(V3(0, 0.3f, 0), 0, &m, &g_tw);
    tick_n(&s, cmd_none(), 600, &m, &g_tw);  // let the landing slide settle
    TEST_CHECK(t, (s.flags & PF_GROUNDED) != 0);
    vec3 p0 = s.pos;
    tick_n(&s, cmd_none(), 2000, &m, &g_tw);
    TEST_CHECK(t, (s.flags & PF_GROUNDED) != 0);
    TEST_CHECK(t, length(s.pos - p0) < 0.01f);
    // Walking up it stays grounded.
    PlayerCmd up = cmd_none(0);  // forward = -Z, uphill
    up.move_fwd = 1;
    tick_n(&s, up, 500, &m, &g_tw);
    TEST_CHECK(t, (s.flags & PF_GROUNDED) && s.pos.y > p0.y + 1.0f);

    coll_clear(&g_tw);
    add_ramp(&g_tw, 60);
    player_spawn(&s, V3(0, 1.0f, 0), 0, &m);
    tick_n(&s, cmd_none(), 1000, &m, &g_tw);
    TEST_CHECK(t, !(s.flags & PF_GROUNDED));
    TEST_CHECK(t, s.pos.y < -1.0f && s.pos.z > 0.5f);  // slid down the steep face
    TEST_CHECK(t, !penetrating(&s, &m, &g_tw));
}

static void test_walls_and_corners(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(2.5f, 1.5f, 0), V3(0.5f, 1.5f, 20), quat_identity());  // wall face at x = 2
    PlayerState s = spawn_settled(V3(0, 0.02f, 0), 0, &m, &g_tw);
    PlayerCmd c = cmd_none(-PI32 * 0.25f);  // forward = 45 degrees between -Z and +X
    c.move_fwd = 1;
    for (u32 i = 0; i < 1000; ++i) {
        player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
        TEST_CHECK(t, s.pos.x <= 2.0f - m.capsule_radius + 1e-3f);
    }
    TEST_CHECK(t, s.pos.z < -3.0f);
    TEST_CHECK(t, (s.flags & PF_GROUNDED) != 0);

    // A 60 degree V corner: walking into it stops cleanly, no jitter, no penetration.
    world_floor(&g_tw);
    vec3 apex = V3(0, 1.5f, -5);
    f32 a = deg_to_rad(30);
    coll_add_box(&g_tw, apex + V3(std::sin(a), 0, std::cos(a)) * 4.0f, V3(0.25f, 1.5f, 4), quat_axis_angle(V3(0, 1, 0), a));
    coll_add_box(&g_tw, apex + V3(-std::sin(a), 0, std::cos(a)) * 4.0f, V3(0.25f, 1.5f, 4), quat_axis_angle(V3(0, 1, 0), -a));
    s = spawn_settled(V3(0, 0.02f, 2), 0, &m, &g_tw);
    c = cmd_none(0);
    c.move_fwd = 1;
    tick_n(&s, c, 2000, &m, &g_tw);
    vec3 p1 = s.pos;
    tick_n(&s, c, 200, &m, &g_tw);
    TEST_CHECK(t, length(s.pos - p1) < 1e-3f);
    TEST_CHECK(t, !penetrating(&s, &m, &g_tw));
    TEST_CHECK(t, s.pos.z < 0.0f);
}

static void test_crouch_tunnel(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(6, 1.55f, 0), V3(4, 0.25f, 3), quat_identity());  // roof 1.3 m up, x = 2..10
    PlayerState s = spawn_settled(V3(0, 0.02f, 0), YAW_PLUS_X, &m, &g_tw);
    PlayerCmd c = cmd_none(YAW_PLUS_X);
    c.move_fwd = 1;
    c.buttons = BTN_CROUCH;
    c.pressed = BTN_CROUCH;
    f32 top = 0;
    for (u32 i = 0; i < 1500; ++i) {
        player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
        c.pressed = 0;
        top = maxf(top, player_tangent_speed(&s));
    }
    TEST_CHECK(t, top <= m.crouch_wish_speed + 1e-3f);
    TEST_CHECK(t, s.pos.x > 3.0f && s.pos.x < 8.0f);  // inside the tunnel
    c.buttons = 0;  // try to stand under the roof
    tick_n(&s, c, 100, &m, &g_tw);
    TEST_CHECK(t, (s.flags & PF_CROUCHED) && s.height == m.capsule_crouch_height);
    tick_n(&s, c, 2000, &m, &g_tw);  // walk out the far side and stand up
    TEST_CHECK(t, s.pos.x > 10.5f);
    TEST_CHECK(t, !(s.flags & PF_CROUCHED) && s.height == m.capsule_height);
    TEST_CHECK(t, !penetrating(&s, &m, &g_tw));
}

static f32 jump_at_ledge(const MoveTuning* m, bool crouch_jump) {
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(2.5f, 0.85f, 0), V3(1.5f, 0.85f, 3), quat_identity());  // 1.7 m ledge, face at x = 1
    PlayerState s = spawn_settled(V3(-0.5f, 0.02f, 0), YAW_PLUS_X, m, &g_tw);
    s.vel = V3(3, 0, 0);
    PlayerCmd c = cmd_none(YAW_PLUS_X);
    c.move_fwd = 1;
    c.pressed = BTN_JUMP;
    for (u32 i = 0; i < 1500; ++i) {
        if (crouch_jump && i == 60) {
            c.buttons |= BTN_CROUCH;
            c.pressed |= BTN_CROUCH;
        }
        player_tick(&s, &c, m, &g_tw, nullptr, TICK, nullptr);
        c.pressed = 0;
    }
    return s.pos.y;
}

static void test_crouch_jump(TestContext* t) {
    MoveTuning m = test_tuning();
    TEST_CHECK(t, jump_at_ledge(&m, false) < 0.1f);
    TEST_NEAR(t, jump_at_ledge(&m, true), 1.7 + m.collision_skin, 0.01);
}

static void test_slide(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    PlayerState s = spawn_settled(V3(0, 0.02f, 0), YAW_PLUS_X, &m, &g_tw);
    s.vel = V3(12, 0, 0);
    PlayerCmd c = cmd_none(YAW_PLUS_X);
    c.buttons = c.pressed = BTN_CROUCH;
    player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
    TEST_CHECK(t, (s.flags & PF_SLIDING) != 0);
    c.pressed = 0;
    tick_n(&s, c, 499, &m, &g_tw);
    TEST_CHECK(t, (s.flags & PF_SLIDING) != 0);
    TEST_NEAR(t, player_tangent_speed(&s), 12.0 * std::exp(-0.8 * 0.5), 0.05);
    // Slide-hop keeps the speed.
    f32 before = player_tangent_speed(&s);
    c.pressed = BTN_JUMP;
    player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
    TEST_CHECK(t, !(s.flags & PF_GROUNDED) && !(s.flags & PF_SLIDING));
    TEST_CHECK(t, player_tangent_speed(&s) >= before - 1e-3f);
    // Below the entry speed, crouch is just a crouch.
    s = spawn_settled(V3(0, 0.02f, 0), YAW_PLUS_X, &m, &g_tw);
    s.vel = V3(6, 0, 0);
    c.pressed = BTN_CROUCH;
    player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
    TEST_CHECK(t, (s.flags & PF_CROUCHED) && !(s.flags & PF_SLIDING));
    // Sliding down a 30 degree slope speeds up (gravity along it beats slide friction).
    coll_clear(&g_tw);
    add_ramp(&g_tw, 30);
    s = spawn_settled(V3(0, 3.3f, -5), 0, &m, &g_tw);
    f32 th = deg_to_rad(30);
    s.vel = V3(0, -std::sin(th), std::cos(th)) * 10.0f;  // downhill is +Z
    c = cmd_none(0);
    c.buttons = c.pressed = BTN_CROUCH;
    player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
    c.pressed = 0;
    tick_n(&s, c, 500, &m, &g_tw);
    TEST_CHECK(t, (s.flags & PF_SLIDING) != 0);
    TEST_CHECK(t, length(s.vel) > 11.0f);
}

static void test_surf(TestContext* t) {
    MoveTuning m = test_tuning();
    coll_clear(&g_tw);
    f32 th = deg_to_rad(60);
    vec3 n = V3(std::sin(th), std::cos(th), 0);  // face toward +X and up
    coll_add_box(&g_tw, -n * 0.5f, V3(20, 0.5f, 40), quat_from_to(V3(0, 1, 0), n));
    PlayerState s = {};
    player_spawn(&s, V3(1.5f, 1.0f, 10), 0, &m);
    s.vel = V3(-2, 0, -12);
    PlayerCmd c = cmd_none(0);
    c.move_side = -1;  // hold into the ramp
    f32 z0 = s.pos.z;
    for (u32 i = 0; i < 500; ++i) {
        player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
        TEST_CHECK(t, !(s.flags & PF_GROUNDED));
    }
    TEST_CHECK(t, s.vel.z < -11.5f);
    TEST_CHECK(t, z0 - s.pos.z > 5.5f);
    TEST_CHECK(t, !penetrating(&s, &m, &g_tw));
}

static void test_no_tunnelling(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(5, 2, 0), V3(0.025f, 2, 5), quat_identity());  // 5 cm wall
    PlayerState s = spawn_settled(V3(0, 0.02f, 0), YAW_PLUS_X, &m, &g_tw);
    s.vel = V3(300, 0, 0);
    tick_n(&s, cmd_none(YAW_PLUS_X), 1000, &m, &g_tw);
    TEST_CHECK(t, s.pos.x < 5.0f - 0.025f - m.capsule_radius + 1e-3f);
    s.vel = V3(300, 40, 0);
    PlayerCmd c = cmd_none(YAW_PLUS_X);
    tick_n(&s, c, 1000, &m, &g_tw);
    TEST_CHECK(t, s.pos.x < 5.0f);
}

// --- map, robustness, replays ------------------------------------------------------------------

// Drops the player at random spots over the test map and runs random inputs: the capsule must
// never end a tick inside geometry, and nothing may go NaN.
static void test_map_stress(TestContext* t) {
    MoveTuning m = test_tuning();
    test_map_build(&g_tmap, &g_tw);
    TEST_CHECK(t, g_tw.dropped == 0 && g_tmap.count > 50);
    SimWorld world = {&g_tw, nullptr, g_tmap.spawn_pos, g_tmap.spawn_yaw};
    TestRng rng = {99};
    u32 bad = 0, nan = 0;
    for (u32 run = 0; run < 24; ++run) {
        PlayerState s = {};
        player_spawn(&s, V3(rng_f32(&rng, -60, 100), rng_f32(&rng, 0.5f, 14), rng_f32(&rng, -60, 35)), 0, &m);
        if (penetrating(&s, &m, &g_tw)) continue;  // spawned inside something
        PlayerCmd c = {};
        for (u32 i = 0; i < 1500; ++i) {
            if (i % 150 == 0) {
                c.yaw = rng_f32(&rng, -PI32, PI32);
                c.move_fwd = rng_f32(&rng, -1, 1);
                c.move_side = rng_f32(&rng, -1, 1);
                c.buttons = (rng_next(&rng) & 3) == 0 ? BTN_CROUCH : 0;
                c.pressed = (rng_next(&rng) & 1) ? BTN_JUMP : 0;
                if (rng_next(&rng) % 4 == 0) s.vel += V3(rng_f32(&rng, -15, 15), 0, rng_f32(&rng, -15, 15));
            } else {
                c.pressed = 0;
            }
            sim_step(&s, &c, &m, &world, TICK, nullptr);
            if (!std::isfinite(s.pos.x) || !std::isfinite(s.vel.x)) nan += 1;
            if (penetrating(&s, &m, &g_tw)) bad += 1;
        }
    }
    TEST_CHECK(t, nan == 0);
    TEST_CHECK(t, bad == 0);
}

// A scripted run over the test map: strafe-jumps with sweeping yaw, crouches and slides.
static PlayerCmd scripted_cmd(u32 i) {
    PlayerCmd c = {};
    c.yaw = 0.8f * std::sin((f32)i * 0.003f);
    c.pitch = 0.2f * std::sin((f32)i * 0.001f);
    c.move_fwd = (i / 700) % 3 == 2 ? 0.0f : 1.0f;
    c.move_side = std::sin((f32)i * 0.003f) > 0 ? 1.0f : -1.0f;
    if (i % 400 == 10) c.pressed |= BTN_JUMP;
    if ((i / 900) % 2 == 1) c.buttons |= BTN_CROUCH;
    if (i % 900 == 0 && (i / 900) % 2 == 1) c.pressed |= BTN_CROUCH;
    return c;
}

static void test_replay_exact(TestContext* t) {
    MoveTuning m = test_tuning();
    test_map_build(&g_tmap, &g_tw);
    SimWorld world = {&g_tw, nullptr, g_tmap.spawn_pos, g_tmap.spawn_yaw};
    PlayerState s = {};
    player_spawn(&s, g_tmap.spawn_pos, g_tmap.spawn_yaw, &m);
    replay_begin(&g_trec, &s, &m, TICK, world.spawn_pos, world.spawn_yaw, "test");
    for (u32 i = 0; i < 4000; ++i) {
        PlayerCmd c = scripted_cmd(i);
        sim_step(&s, &c, &m, &world, TICK, nullptr);
        TEST_CHECK(t, replay_add(&g_trec, &c, &s));
    }
    replay_set_end(&g_trec, &s);
    TEST_CHECK(t, s.jumps > 3 && length(s.pos - g_tmap.spawn_pos) > 5.0f);

    PlayerState out;
    ReplayPlayback pb;
    TEST_CHECK(t, replay_run(&g_trec, &g_tw, nullptr, &out, &pb));
    TEST_CHECK(t, pb.end_checked && pb.end_matches && pb.mismatch_tick == 0);
    TEST_CHECK(t, memcmp(&out, &s, sizeof(PlayerState)) == 0);

    // Round trip through the file format.
    u64 size = replay_serialized_size(&g_trec);
    TEST_CHECK(t, size <= sizeof(g_tbuf));
    u8* at = g_tbuf;
    memcpy(at, &g_trec.h, sizeof(ReplayHeader));
    at += sizeof(ReplayHeader);
    memcpy(at, g_trec.cmds, g_trec.h.tick_count * sizeof(PlayerCmd));
    at += g_trec.h.tick_count * sizeof(PlayerCmd);
    memcpy(at, g_trec.checks, g_trec.h.check_count * sizeof(vec3));
    char why[160];
    TEST_CHECK(t, replay_load(&g_tplay, g_tbuf, size, why, sizeof(why)));
    TEST_CHECK(t, replay_run(&g_tplay, &g_tw, nullptr, &out, &pb));
    TEST_CHECK(t, !replay_load(&g_tplay, g_tbuf, size - 1, why, sizeof(why)));

    // A changed command must be detected as a divergence.
    g_tplay.cmds[1000].move_side = -g_tplay.cmds[1000].move_side;
    g_tplay.cmds[1000].yaw += 0.5f;
    TEST_CHECK(t, !replay_run(&g_tplay, &g_tw, nullptr, &out, &pb));
    TEST_CHECK(t, pb.mismatch_tick > 1000 && pb.mismatch_tick <= 1008 + REPLAY_CHECK_EVERY);
}

// --- gravity (M2) ------------------------------------------------------------------------------

static void test_gravity_fields(TestContext* t) {
    static GravityWorld gw;
    gravity_clear(&gw);
    gravity_add(&gw, GRAV_POINT, V3(0, 0, 0), 10, 20, 0)->blend = 2;
    GravitySample s = gravity_sample(&gw, V3(5, 0, 0));
    TEST_CHECK(t, !s.in_void && s.field == 0);
    TEST_NEAR(t, s.g.x, -20.0, 1e-4);
    TEST_CHECK(t, gravity_sample(&gw, V3(11, 0, 0)).in_void);
    // Equal priority blends by depth; higher priority wins outright.
    gravity_add(&gw, GRAV_POINT, V3(16, 0, 0), 10, 20, 0)->blend = 2;
    s = gravity_sample(&gw, V3(8, 0, 0));
    TEST_NEAR(t, s.g.x, 0.0, 1e-3);  // halfway: equal and opposite
    GravityField* d = gravity_add(&gw, GRAV_DIRECTIONAL, V3(8, 0, 0), 0, 30, 5);
    d->half = V3(1, 1, 1);
    d->blend = 0;  // hard edge: fully overrides
    s = gravity_sample(&gw, V3(8, 0, 0));
    TEST_NEAR(t, s.g.y, -30.0, 1e-4);
    TEST_CHECK(t, s.field == 2);

    gravity_clear(&gw);
    gravity_add(&gw, GRAV_INV_SPHERE, V3(0, 0, 0), 10, 20, 0);
    TEST_NEAR(t, gravity_sample(&gw, V3(0, 5, 0)).g.y, 20.0, 1e-4);  // pulled outward
    gravity_clear(&gw);
    GravityField* f = gravity_add(&gw, GRAV_ROUNDED_BOX, V3(0, 0, 0), 5, 20, 0);
    f->half = V3(2, 2, 2);
    s = gravity_sample(&gw, V3(3, 3, 0));  // past an edge: pulled diagonally toward it
    TEST_NEAR(t, s.g.x, s.g.y, 1e-4);
    TEST_CHECK(t, s.g.x < -10.0f && absf(s.g.z) < 1e-4f);
    gravity_clear(&gw);
    f = gravity_add(&gw, GRAV_LINE, V3(0, 0, 0), 5, 20, 0);
    f->length = 10;
    s = gravity_sample(&gw, V3(0, 7, 3));
    TEST_NEAR(t, s.g.z, -20.0, 1e-4);
    TEST_NEAR(t, s.g.y, 0.0, 1e-4);
    gravity_clear(&gw);
    f = gravity_add(&gw, GRAV_RING, V3(0, 0, 0), 4, 20, 0);
    f->length = 10;
    s = gravity_sample(&gw, V3(12, 0, 0));
    TEST_NEAR(t, s.g.x, -20.0, 1e-4);
}

// Walking straight on a round planet follows a great circle, stays grounded and comes back.
static void test_planet_walk(TestContext* t) {
    MoveTuning m = test_tuning();
    planet_map_build(&g_tmap, &g_tw);
    const GravityWorld* gw = &g_tmap.gravity;
    vec3 a = V3(0, -8, -34);
    f32 R = 10.0f;
    PlayerState s = {};
    player_spawn(&s, a + V3(0, R + 0.02f, 0), 0, &m);
    PlayerCmd c = cmd_none(0);
    for (u32 i = 0; i < 300; ++i) player_tick(&s, &c, &m, &g_tw, gw, TICK, nullptr);
    TEST_CHECK(t, (s.flags & PF_GROUNDED) != 0);
    vec3 start = s.pos;
    c.move_fwd = 1;
    u32 air = 0;
    f32 worst = 0;
    f32 loop_s = TAU32 * R / m.run_wish_speed;
    u32 n = (u32)(loop_s / TICK) + 100;  // + the time to reach full speed, roughly
    f32 closest = 1e9f;
    for (u32 i = 0; i < n; ++i) {
        player_tick(&s, &c, &m, &g_tw, gw, TICK, nullptr);
        if (!(s.flags & PF_GROUNDED)) air += 1;
        worst = maxf(worst, absf(length(s.pos - a) - R));
        if (i > n / 2) closest = minf(closest, length(s.pos - start));
    }
    TEST_CHECK(t, air < 20);
    TEST_CHECK(t, worst < 0.05f);
    TEST_CHECK(t, closest < 1.0f);  // came back around
    TEST_CHECK(t, dot(s.body_up, s.up) > 0.99f);  // the eased slew trails a turning up by ~rate/k
    TEST_CHECK(t, !penetrating(&s, &m, &g_tw));
}

// From the start platform, run and jump off the far edge: planet A's gravity catches you.
static void test_planet_transfer(TestContext* t) {
    MoveTuning m = test_tuning();
    planet_map_build(&g_tmap, &g_tw);
    SimWorld world = {&g_tw, &g_tmap.gravity, g_tmap.spawn_pos, g_tmap.spawn_yaw};
    PlayerState s = {};
    player_spawn(&s, g_tmap.spawn_pos, 0, &m);
    PlayerCmd c = cmd_none(0);
    c.move_fwd = 1;
    bool landed_on_a = false;
    for (u32 i = 0; i < 6000 && !landed_on_a; ++i) {
        c.pressed = (i == 700) ? BTN_JUMP : 0;
        sim_step(&s, &c, &m, &world, TICK, nullptr);
        if ((s.flags & PF_GROUNDED) && absf(length(s.pos - V3(0, -8, -34)) - 10.0f) < 0.05f) landed_on_a = true;
    }
    TEST_CHECK(t, landed_on_a);
    TEST_CHECK(t, s.respawns == 0);
}

// Standing on a moving platform carries you; jumping off keeps its velocity.
static void test_platforms(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    static KinSet ks;
    ks.count = 0;
    KinBody* k = &ks.b[ks.count++];
    *k = {};
    k->motion = KIN_SLIDE;
    k->center0 = V3(0, 1, 0);
    k->rot0 = quat_identity();
    k->half = V3(2, 0.25f, 2);
    k->axis = V3(1, 0, 0);
    k->amplitude = 4;
    k->period = 8;
    k->first_tri = g_tw.count;
    g_tw.current_body = 0;
    coll_add_box(&g_tw, k->center0, k->half, k->rot0);
    g_tw.current_body = -1;
    SimWorld world = {&g_tw, nullptr, V3(0, 1.27f, 0), 0, &ks};
    PlayerState s = {};
    player_spawn(&s, V3(0, 1.27f, 0), 0, &m);
    PlayerCmd c = cmd_none();
    f32 max_dx = 0, offset = 0;
    for (u32 i = 0; i < 2000; ++i) {
        sim_step(&s, &c, &m, &world, TICK, nullptr);
        if (i == 500) offset = s.pos.x - k->pos.x;  // landing on it while it moves slides you a little first
        if (i > 500) {
            TEST_CHECK(t, (s.flags & PF_GROUNDED) && s.ground_body == 0);
            max_dx = maxf(max_dx, absf(s.pos.x - k->pos.x - offset));
        }
    }
    TEST_CHECK(t, max_dx < 0.01f);  // rode along without sliding off
    TEST_CHECK(t, s.pos.x > 2.0f);   // the platform moved it a long way
    // Jump at peak platform speed (it is moving +x at 2*pi*4/8 = 3.14 m/s around t = 8 s).
    for (u32 i = 0; i < 6000 && !(absf(k->lin_vel.x) > 3.1f && k->lin_vel.x > 0); ++i) sim_step(&s, &c, &m, &world, TICK, nullptr);
    c.pressed = BTN_JUMP;
    sim_step(&s, &c, &m, &world, TICK, nullptr);
    TEST_CHECK(t, !(s.flags & PF_GROUNDED) && s.vel.x > 3.0f);
}
// The gravity rail: drop onto the pipe and run along it.
static void test_gravity_rail(TestContext* t) {
    MoveTuning m = test_tuning();
    planet_map_build(&g_tmap, &g_tw);
    const GravityField* rail = nullptr;
    for (u32 i = 0; i < g_tmap.gravity.count; ++i)
        if (g_tmap.gravity.fields[i].shape == GRAV_SPLINE) rail = &g_tmap.gravity.fields[i];
    TEST_CHECK(t, rail != nullptr);
    if (!rail) return;
    vec3 mid = gravity_spline_point(&g_tmap.gravity, rail, 0.5f);
    vec3 tan = normalize_or_zero(gravity_spline_point(&g_tmap.gravity, rail, 0.55f) - gravity_spline_point(&g_tmap.gravity, rail, 0.45f));
    SimWorld world = {&g_tw, &g_tmap.gravity, g_tmap.spawn_pos, g_tmap.spawn_yaw, &g_tmap.kin};
    PlayerState s = {};
    player_spawn(&s, mid + V3(0, 2.5f, 0), std::atan2(-tan.x, -tan.z), &m);
    PlayerCmd c = cmd_none(s.yaw);
    for (u32 i = 0; i < 1000; ++i) sim_step(&s, &c, &m, &world, TICK, nullptr);
    TEST_CHECK(t, (s.flags & PF_GROUNDED) != 0);
    vec3 p0 = s.pos;
    c.move_fwd = 1;
    u32 grounded = 0;
    for (u32 i = 0; i < 1000; ++i) {
        sim_step(&s, &c, &m, &world, TICK, nullptr);
        if (s.flags & PF_GROUNDED) grounded += 1;
    }
    TEST_CHECK(t, grounded > 950);
    TEST_CHECK(t, length(s.pos - p0) > 4.0f);
    TEST_CHECK(t, s.respawns == 0);
}
// The BVH broadphase finds exactly the triangles the linear scan finds.
static void test_bvh_gather(TestContext* t) {
    planet_map_build(&g_tmap, &g_tw);
    static u32 a[COLL_MAX_CANDIDATES], b[COLL_MAX_CANDIDATES];
    TestRng rng = {77};
    u32 checked = 0;
    for (u32 iter = 0; iter < 300; ++iter) {
        vec3 c = V3(rng_f32(&rng, -70, 40), rng_f32(&rng, -20, 20), rng_f32(&rng, -110, 15));
        vec3 e = V3(rng_f32(&rng, 2, 15), rng_f32(&rng, 2, 15), rng_f32(&rng, 2, 15));
        g_tw.bvh_built = false;
        u32 na = coll_gather(&g_tw, c - e, c + e, a, COLL_MAX_CANDIDATES);
        coll_build_bvh(&g_tw);
        u32 nb = coll_gather(&g_tw, c - e, c + e, b, COLL_MAX_CANDIDATES);
        if (na >= COLL_MAX_CANDIDATES) continue;  // truncated: the two orders keep different subsets
        TEST_CHECK(t, na == nb);
        std::sort(a, a + na);
        std::sort(b, b + nb);
        TEST_CHECK(t, na != nb || memcmp(a, b, na * sizeof(u32)) == 0);
        if (na) checked += 1;
    }
    TEST_CHECK(t, checked > 50);
    TEST_CHECK(t, g_tw.bvh_built && g_tw.dyn_count == 36);  // three moving platforms
}
// Gameplay: pickups heal and count, hazards hurt with invulnerability frames, the void costs a pip
// and respawns at the checkpoint, running out of health respawns with full health, launch pads launch.
static void test_gameplay(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    static GameplayState g;
    Entity defs[] = {
        {ENT_SHARD, V3(3, 1, 0), V3(0, 1, 0), 0.6f, 0},
        {ENT_CHECKPOINT, V3(6, 0, 0), V3(0, 1, 0), 1.2f, 0},
        {ENT_HAZARD, V3(10, 1, 0), V3(0, 1, 0), 0.8f, 0},
        {ENT_LAUNCHPAD, V3(0, 0, -10), V3(0, 1, 0), 1.5f, 20},
        {ENT_CORE, V3(-5, 1, 0), V3(0, 1, 0), 1.0f, 0},
    };
    gameplay_reset(&g, defs, ARRAY_COUNT(defs), V3(0, 0.02f, 0), 0);
    TEST_CHECK(t, g.health == 3 && g.shards_total == 1 && g.cores_total == 1 && g.entities.live == 5);
    SimWorld world = {&g_tw, nullptr, V3(0, 0.02f, 0), 0, nullptr, &g};
    PlayerState s = {};
    player_spawn(&s, V3(0, 0.02f, 0), YAW_PLUS_X, &m);
    g.health = 2;
    PlayerCmd c = cmd_none(YAW_PLUS_X);
    c.move_fwd = 1;
    u32 got_shard = 0, got_checkpoint = 0, hurt = 0;
    for (u32 i = 0; i < 3000; ++i) {
        sim_step(&s, &c, &m, &world, TICK, nullptr);
        if (g.events & EV_SHARD) got_shard++;
        if (g.events & EV_CHECKPOINT) got_checkpoint++;
        if (g.events & EV_HURT) hurt++;
    }
    TEST_CHECK(t, got_shard == 1 && g.shards == 1 && g.entities.live == 4);
    TEST_CHECK(t, got_checkpoint == 1 && g.checkpoint_index >= 0);
    TEST_CHECK(t, hurt == 1);              // knocked back, and invulnerable long enough not to be hit twice
    TEST_CHECK(t, g.health == 2);          // healed to 3 by the shard, then hurt once
    PlayerCmd idle = cmd_none();
    // Fall into the void: -1 pip, back at the checkpoint.
    s.pos = V3(50, -60, 0);
    sim_step(&s, &idle, &m, &world, TICK, nullptr);
    TEST_CHECK(t, g.health == 1 && length(s.pos - V3(6, 0.05f, 0)) < 0.2f);
    // Out of health: back at the checkpoint with full health.
    s.pos = V3(50, -60, 0);
    sim_step(&s, &idle, &m, &world, TICK, nullptr);
    TEST_CHECK(t, g.health == 3 && g.deaths == 1 && (g.events & EV_DOWN));
    // Launch pad.
    player_spawn(&s, V3(0, 0.02f, -10), 0, &m);
    sim_step(&s, &idle, &m, &world, TICK, nullptr);
    TEST_CHECK(t, (g.events & EV_LAUNCH) && s.vel.y > 19.0f && !(s.flags & PF_GROUNDED));
}
// Techniques: spin boost once per airtime, ground pound slam and bounce, wall-run, wall-jump, mantle.
static void test_techniques(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    // Spin in the air: one upward boost, the second spin does not boost again.
    PlayerState s = {};
    player_spawn(&s, V3(0, 5, 0), 0, &m);
    PlayerCmd c = cmd_none();
    tick_n(&s, c, 200, &m, &g_tw);
    TEST_CHECK(t, s.vel.y < -1.0f);
    c.pressed = BTN_SPIN;
    player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
    TEST_NEAR(t, s.vel.y, m.spin_boost - m.default_gravity * TICK, 0.05);
    tick_n(&s, cmd_none(), 600, &m, &g_tw);
    f32 vy = s.vel.y;
    c.pressed = BTN_SPIN;
    player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
    TEST_CHECK(t, s.vel.y < vy);  // no second boost
    // Ground pound: hang, slam, bounce when jump is held.
    player_spawn(&s, V3(0, 8, 0), 0, &m);
    tick_n(&s, cmd_none(), 50, &m, &g_tw);
    c = cmd_none();
    c.pressed = BTN_POUND;
    player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
    TEST_CHECK(t, (s.flags & PF_POUND) && length(s.vel) < 1e-3f);
    tick_n(&s, cmd_none(), 200, &m, &g_tw);
    TEST_NEAR(t, s.vel.y, -m.pound_speed, 0.01);
    c = cmd_none();
    c.buttons = BTN_JUMP;
    bool bounced = false;
    for (u32 i = 0; i < 1000 && !bounced; ++i) {
        PlayerDebug d;
        player_tick(&s, &c, &m, &g_tw, nullptr, TICK, &d);
        if (d.pound_landed) bounced = s.vel.y > m.jump_velocity * m.pound_bounce * 0.95f;
    }
    TEST_CHECK(t, bounced);
    // Wall-run along a wall at x = 2 (face toward -x), then wall-jump off it.
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(2.5f, 5, -20), V3(0.5f, 5, 30), quat_identity());
    player_spawn(&s, V3(2.0f - 0.36f, 2.0f, 0), 0, &m);
    s.vel = V3(0.5f, 0, -9);
    c = cmd_none(0);
    c.move_fwd = 1;
    f32 y0 = s.pos.y;
    u32 running = 0;
    for (u32 i = 0; i < 600; ++i) {
        player_tick(&s, &c, &m, &g_tw, nullptr, TICK, nullptr);
        if (s.flags & PF_WALLRUN) running++;
    }
    TEST_CHECK(t, running > 500);
    TEST_CHECK(t, y0 - s.pos.y < 0.5f * m.default_gravity * 0.36f);  // fell much less than free fall
    c.pressed = BTN_JUMP;
    PlayerDebug d;
    player_tick(&s, &c, &m, &g_tw, nullptr, TICK, &d);
    TEST_CHECK(t, d.wall_jumped && s.vel.x < -6.0f && s.vel.y > 7.0f && s.vel.z < -5.0f);
    // Mantle: jump at a 2.2 m ledge while holding forward and climb onto it.
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(2.5f, 1.1f, 0), V3(1.5f, 1.1f, 3), quat_identity());  // face at x = 1
    s = spawn_settled(V3(0.4f, 0.02f, 0), YAW_PLUS_X, &m, &g_tw);
    c = cmd_none(YAW_PLUS_X);
    c.move_fwd = 1;
    c.pressed = BTN_JUMP;
    bool mantled = false;
    for (u32 i = 0; i < 1500; ++i) {
        player_tick(&s, &c, &m, &g_tw, nullptr, TICK, &d);
        c.pressed = 0;
        mantled = mantled || d.mantled;
        if (mantled) c.move_fwd = 0;  // stay on top
    }
    TEST_CHECK(t, mantled);
    TEST_NEAR(t, s.pos.y, 2.2 + m.collision_skin, 0.02);
}
// Enemies: walkers keep to the ground (flat and round), spin stuns, stomps and pounds defeat
// (dropping a shard), side contact hurts, flyers chase.
static Entity test_enemy(u32 type, vec3 pos) {
    Entity e = {};
    e.type = type;
    e.pos = pos;
    e.dir = V3(0, 1, 0);
    e.radius = entity_default_radius(type);
    return e;
}

static void test_enemies(TestContext* t) {
    MoveTuning m = test_tuning();
    static GameplayState g;
    PlayerState s = {};
    PlayerCmd idle = cmd_none();
    // A walker on flat ground stays on it and near home.
    world_floor(&g_tw);
    Entity w1 = test_enemy(ENT_WALKER, V3(0, 0.62f, 0));
    gameplay_reset(&g, &w1, 1, V3(50, 0.02f, 50), 0);
    SimWorld world = {&g_tw, nullptr, V3(50, 0.02f, 50), 0, nullptr, &g};
    player_spawn(&s, V3(50, 0.02f, 50), 0, &m);
    f32 far_from_home = 0, worst_height = 0;
    for (u32 i = 0; i < 20000; ++i) {
        sim_step(&s, &idle, &m, &world, TICK, nullptr);
        const Entity* e = &g.entities.items[0];
        far_from_home = maxf(far_from_home, length(e->pos - e->home));
        worst_height = maxf(worst_height, absf(e->pos.y - e->radius));
    }
    TEST_CHECK(t, g.entities.live == 1 && far_from_home > 3.0f && far_from_home < 9.0f);
    TEST_CHECK(t, worst_height < 0.05f);
    // A walker on planet A follows its surface.
    planet_map_build(&g_tmap, &g_tw);
    coll_build_bvh(&g_tw);
    vec3 a = V3(0, -8, -34);
    Entity w2 = test_enemy(ENT_WALKER, a + V3(0, 10.62f, 0));
    gameplay_reset(&g, &w2, 1, V3(0, 0.02f, 0), 0);
    SimWorld pw = {&g_tw, &g_tmap.gravity, V3(0, 0.02f, 0), 0, nullptr, &g};
    player_spawn(&s, V3(0, 0.02f, 0), 0, &m);
    f32 worst_r = 0, moved = 0;
    for (u32 i = 0; i < 10000; ++i) {
        sim_step(&s, &idle, &m, &pw, TICK, nullptr);
        const Entity* e = &g.entities.items[0];
        worst_r = maxf(worst_r, absf(length(e->pos - a) - 10.6f));
        moved = maxf(moved, length(e->pos - e->home));
    }
    TEST_CHECK(t, worst_r < 0.1f && moved > 3.0f);

    // Combat on flat ground.
    world_floor(&g_tw);
    Entity defs[] = {test_enemy(ENT_WALKER, V3(0, 0.62f, -3)), test_enemy(ENT_WALKER, V3(20, 0.62f, 0))};
    gameplay_reset(&g, defs, 2, V3(0, 0.02f, 0), 0);
    g.entities.items[0].vel = g.entities.items[1].vel = V3(0, 0, 0);
    // Spin next to the first: stunned. Touching it then defeats it and drops a shard.
    player_spawn(&s, V3(0, 0.02f, -1.4f), 0, &m);
    tick_n(&s, idle, 50, &m, &g_tw);
    PlayerCmd spin = cmd_none();
    spin.pressed = BTN_SPIN;
    sim_step(&s, &spin, &m, &world, TICK, nullptr);
    TEST_CHECK(t, (g.events & EV_STUN) && g.entities.items[0].state == ENEMY_STUNNED);
    PlayerCmd walk = cmd_none(0);
    walk.move_fwd = 1;
    u32 stomps = 0;
    for (u32 i = 0; i < 800; ++i) {
        sim_step(&s, &walk, &m, &world, TICK, nullptr);
        if (g.events & EV_STOMP) stomps++;
    }
    TEST_CHECK(t, stomps == 1 && g.shards_total == 1 && g.health == 3);
    // Walking into an active walker from the side hurts.
    gameplay_reset(&g, &defs[1], 1, V3(0, 0.02f, 0), 0);
    player_spawn(&s, V3(17, 0.02f, 0), YAW_PLUS_X, &m);
    walk.yaw = YAW_PLUS_X;
    u32 hurt = 0;
    for (u32 i = 0; i < 1500 && !hurt; ++i) {
        g.entities.items[0].pos = g.entities.items[0].home;  // hold it still
        sim_step(&s, &walk, &m, &world, TICK, nullptr);
        if (g.events & EV_HURT) hurt++;
    }
    TEST_CHECK(t, hurt == 1 && g.health == 2);
    // Falling onto one from above is a stomp: defeated, and you bounce up.
    gameplay_reset(&g, &defs[1], 1, V3(0, 0.02f, 0), 0);
    player_spawn(&s, V3(20, 3, 0), 0, &m);
    bool stomped = false;
    for (u32 i = 0; i < 1500 && !stomped; ++i) {
        g.entities.items[0].pos = g.entities.items[0].home;  // hold it still
        sim_step(&s, &idle, &m, &world, TICK, nullptr);
        stomped = (g.events & EV_STOMP) != 0;
    }
    TEST_CHECK(t, stomped && s.vel.y > 8.0f && g.health == 3);
    // A ground pound landing next to one defeats it.
    gameplay_reset(&g, &defs[1], 1, V3(0, 0.02f, 0), 0);
    player_spawn(&s, V3(18.2f, 4, 0), 0, &m);
    PlayerCmd pound = cmd_none();
    pound.pressed = BTN_POUND;
    sim_step(&s, &pound, &m, &world, TICK, nullptr);
    bool pounded = false;
    for (u32 i = 0; i < 1500 && !pounded; ++i) {
        g.entities.items[0].pos = g.entities.items[0].home;  // hold it still
        sim_step(&s, &idle, &m, &world, TICK, nullptr);
        pounded = (g.events & EV_STOMP) != 0;
    }
    TEST_CHECK(t, pounded && g.entities.live == 1);  // the enemy is gone; its shard remains
    // A flyer chases the player when close.
    Entity fl = test_enemy(ENT_FLYER, V3(0, 3, -8));
    gameplay_reset(&g, &fl, 1, V3(0, 0.02f, 0), 0);
    player_spawn(&s, V3(0, 0.02f, 0), 0, &m);
    for (u32 i = 0; i < 1000; ++i) sim_step(&s, &idle, &m, &world, TICK, nullptr);
    TEST_CHECK(t, g.entities.items[0].pos.z > -6.0f || (g.events & EV_HURT) || g.health < 3);
}
// Bosses: each one is driven headlessly to defeat using its intended weakness, checking the tells,
// phases and the Core it drops. The player is placed directly; bosses_step runs on its own.
static void boss_world_sphere(CollWorld* w, GravityWorld* gw, vec3 c, f32 r) {
    static vec3 ico[ICOSPHERE_VERTS];
    coll_clear(w);
    u32 n = icosphere_build(ICOSPHERE_SUBDIV, ico);
    for (u32 i = 0; i + 2 < n; i += 3) coll_add_tri(w, c + ico[i] * r, c + ico[i + 1] * r, c + ico[i + 2] * r);
    coll_build_bvh(w);
    gravity_clear(gw);
    gravity_add(gw, GRAV_POINT, c, r + 25.0f, 25.0f, 0);
}

static PlayerState boss_player(const MoveTuning* m, vec3 feet, vec3 up) {
    PlayerState p = {};
    player_spawn(&p, feet, 0, m);
    p.up = p.body_up = up;
    p.frame = quat_from_to(V3(0, 1, 0), up);
    p.flags |= PF_GROUNDED;
    return p;
}

static u32 boss_run(GameplayState* g, PlayerState* p, const MoveTuning* m, const SimWorld* w, f32 seconds) {
    u32 ev = 0;
    for (u32 i = 0; i < (u32)(seconds / TICK); ++i) {
        g->events = 0;
        p->spin_time = maxf(p->spin_time - TICK, 0.0f);
        bosses_step(g, p, m, w, TICK);
        ev |= g->bosses.bosses[0].events;
    }
    return ev;
}

static Entity boss_def(u32 kind, vec3 pos, vec3 axis, f32 arena) {
    Entity e = {};
    e.type = ENT_BOSS;
    e.pos = pos;
    e.dir = axis;
    e.radius = arena;
    e.value = (f32)kind;
    return e;
}

static void test_bosses(TestContext* t) {
    MoveTuning m = test_tuning();
    static GameplayState g;
    static GravityWorld gw;
    vec3 up = V3(0, 1, 0);

    // STRIDER: hit its back while it is crouched (wind-up or dizzy), three times.
    {
        vec3 c = V3(0, 0, 0);
        boss_world_sphere(&g_tw, &gw, c, 14.0f);
        SimWorld w = {&g_tw, &gw, V3(0, 14.05f, 0), 0, nullptr, &g};
        Entity d = boss_def(BOSS_STRIDER, V3(0, 16.0f, 0), up, 20.0f);
        gameplay_reset(&g, &d, 1, w.spawn_pos, 0);
        TEST_CHECK(t, g.bosses.count == 1 && g.bosses.bosses[0].phase == 1);
        PlayerState p = boss_player(&m, V3(0, 14.05f, 10) * (14.05f / length(V3(0, 14.05f, 10))), up);
        u32 tells = 0, hits = 0;
        for (u32 round = 0; round < 3; ++round) {
            for (u32 i = 0; i < 20000 && !strider_crouched(&g.bosses.bosses[0]); ++i) {
                g.health = 3;
                u32 e0 = boss_run(&g, &p, &m, &w, TICK);
                if (e0 & BEV_TELL) tells++;
            }
            vec3 center;
            f32 r;
            strider_body(&g.bosses.bosses[0], &center, &r);
            const BossState* b = &g.bosses.bosses[0];
            p = boss_player(&m, center + b->up * (r + 0.3f), b->up);
            p.flags &= ~PF_GROUNDED;
            p.vel = -b->up * 3.0f;
            if (boss_run(&g, &p, &m, &w, TICK) & BEV_HIT) hits++;
            p = boss_player(&m, c + normalize_or(c - center, up) * 14.05f, up);  // get clear
            boss_run(&g, &p, &m, &w, 2.6f);
        }
        TEST_CHECK(t, tells >= 1 && hits == 3);
        TEST_CHECK(t, g.bosses.bosses[0].phase == 4 && g.cores_total == 1);
    }

    // LANTERN: the beam hurts; during the overheat the spin hits its core.
    {
        vec3 c = V3(0, 0, 0);
        coll_clear(&g_tw);
        gravity_clear(&gw);
        gravity_add(&gw, GRAV_RING, c, 15.0f, 25.0f, 0)->length = 14.0f;
        SimWorld w = {&g_tw, &gw, V3(0, 0, 0), 0, nullptr, &g};
        Entity d = boss_def(BOSS_LANTERN, c, up, 14.0f);
        gameplay_reset(&g, &d, 1, V3(0, 0, 0), 0);
        BossState* b = &g.bosses.bosses[0];
        // Stand on top of the tube where the beam will pass: it hurts.
        vec3 tt, bb;
        basis_from_normal(up, &tt, &bb);
        f32 pa = b->angle + 0.4f;
        vec3 spot = c + (tt * std::cos(pa) + bb * std::sin(pa)) * 14.0f + up * 4.25f;
        PlayerState p = boss_player(&m, spot, up);
        g.health = 3;
        boss_run(&g, &p, &m, &w, 1.5f);
        TEST_CHECK(t, g.health < 3);
        u32 hits = 0;
        for (u32 round = 0; round < 3; ++round) {
            p = boss_player(&m, c + up * 30.0f, up);  // out of the beam
            for (u32 i = 0; i < 40000 && g.bosses.bosses[0].action != LA_OVERHEAT; ++i) boss_run(&g, &p, &m, &w, TICK);
            p = boss_player(&m, lantern_turret(b) + tt * 1.2f, up);
            p.spin_time = 0.3f;
            if (boss_run(&g, &p, &m, &w, 0.05f) & BEV_HIT) hits++;
            p = boss_player(&m, c + up * 30.0f, up);
            boss_run(&g, &p, &m, &w, 5.0f);
        }
        TEST_CHECK(t, hits == 3 && b->phase == 4);
    }

    // BURROWER: spin its head while it is out, then stomp it.
    {
        vec3 c = V3(0, 0, 0);
        boss_world_sphere(&g_tw, &gw, c, 16.0f);
        SimWorld w = {&g_tw, &gw, V3(0, 16.05f, 0), 0, nullptr, &g};
        Entity d = boss_def(BOSS_BURROWER, c, up, 16.0f);
        gameplay_reset(&g, &d, 1, w.spawn_pos, 0);
        BossState* b = &g.bosses.bosses[0];
        PlayerState p = boss_player(&m, V3(0, 16.05f, 0), up);
        u32 hits = 0;
        for (u32 round = 0; round < 3; ++round) {
            for (u32 i = 0; i < 40000 && !(b->action == BU_ARC && b->t > 1.0f); ++i) boss_run(&g, &p, &m, &w, TICK);
            p = boss_player(&m, b->pos - b->up * 1.0f, b->up);
            p.spin_time = 0.3f;
            boss_run(&g, &p, &m, &w, TICK);
            TEST_CHECK(t, b->action == BU_STUNNED);
            p = boss_player(&m, b->pos + b->up * 0.5f, b->up);
            p.flags &= ~PF_GROUNDED;
            p.vel = -b->up * 2.0f;
            if (boss_run(&g, &p, &m, &w, TICK) & BEV_HIT) hits++;
            p = boss_player(&m, b->pos + b->up * 30.0f, up);
            boss_run(&g, &p, &m, &w, 3.0f);
            p = boss_player(&m, V3(0, 16.05f, 0), up);
        }
        TEST_CHECK(t, hits == 3 && b->phase == 4);
    }

    // INVERTER: gravity flips; bombs batted back with the spin damage the ship.
    {
        vec3 c = V3(0, 0, 0);
        coll_clear(&g_tw);
        gravity_clear(&gw);
        SimWorld w = {&g_tw, &gw, V3(0, -8, 0), 0, nullptr, &g};
        Entity d = boss_def(BOSS_INVERTER, c, up, 16.0f);
        gameplay_reset(&g, &d, 1, w.spawn_pos, 0);
        BossState* b = &g.bosses.bosses[0];
        PlayerState p = boss_player(&m, V3(0, -8, 0), up);
        g.health = 99;
        boss_run(&g, &p, &m, &w, 0.1f);
        vec3 target0 = g.bosses.grav_target;
        u32 ev = boss_run(&g, &p, &m, &w, 9.0f);
        TEST_CHECK(t, (ev & BEV_FLIP) && length(g.bosses.grav_target - target0) > 10.0f);
        u32 hits = 0;
        for (u32 i = 0; i < 200000 && b->phase <= 3; ++i) {
            g.health = 99;
            // Stand under the newest bomb and spin as it arrives.
            p.spin_time = 0.0f;
            for (u32 k = 0; k < g.bosses.projectile_count; ++k) {
                Projectile* pr = &g.bosses.projectiles[k];
                if (pr->kind == PROJ_BOMB && !pr->deflected) {
                    p = boss_player(&m, pr->pos - up * 1.0f, up);
                    p.spin_time = 0.2f;
                    break;
                }
            }
            if (boss_run(&g, &p, &m, &w, TICK) & BEV_HIT) hits++;
        }
        TEST_CHECK(t, hits == 3 && b->phase == 4);
    }

    // ADMIRAL: rides its hull; stomp it three times; it changes hull each phase.
    {
        coll_clear(&g_tw);
        static KinSet ks;
        ks.count = 0;
        for (u32 i = 0; i < 3; ++i) {
            KinBody* k = &ks.b[ks.count++];
            *k = {};
            k->motion = KIN_SLIDE;
            k->center0 = V3(0, 0, -10.0f + 10.0f * (f32)i);
            k->rot0 = quat_identity();
            k->half = V3(7, 0.6f, 3);
            k->axis = V3(1, 0, 0);
            k->amplitude = 6;
            k->period = 7;
            k->first_tri = g_tw.count;
            g_tw.current_body = (i32)i;
            coll_add_box(&g_tw, k->center0, k->half, k->rot0);
            g_tw.current_body = -1;
        }
        gravity_clear(&gw);
        SimWorld w = {&g_tw, nullptr, V3(0, 1, -20), 0, &ks, &g};
        Entity d = boss_def(BOSS_ADMIRAL, V3(0, 0.6f, 10), up, 20.0f);
        gameplay_reset(&g, &d, 1, w.spawn_pos, 0);
        BossState* b = &g.bosses.bosses[0];
        PlayerState p = boss_player(&m, V3(0, 1, -20), up);
        u32 hits = 0, hull_changes = 0;
        for (u32 round = 0; round < 3; ++round) {
            for (u32 i = 0; i < 3000; ++i) {  // longer than the post-hit invulnerability
                kin_update(&ks, &g_tw, (f32)(round * 3000 + i) * TICK, TICK);
                g.health = 99;
                boss_run(&g, &p, &m, &w, TICK);
            }
            u32 hull = b->hull;
            p = boss_player(&m, b->pos + up * 1.8f, up);
            p.flags &= ~PF_GROUNDED;
            p.vel = -up * 2.0f;
            if (boss_run(&g, &p, &m, &w, TICK) & BEV_HIT) hits++;
            boss_run(&g, &p, &m, &w, TICK);
            if (b->hull != hull) hull_changes++;
            p = boss_player(&m, V3(0, 1, -20), up);
        }
        TEST_CHECK(t, hits == 3 && b->phase == 4 && hull_changes >= 2);
    }

    // HEART: beam then overheat (spin the eye), bombs batted back, then stomp the sunken eye.
    {
        vec3 c = V3(0, 0, 0);
        boss_world_sphere(&g_tw, &gw, c, 12.0f);
        SimWorld w = {&g_tw, &gw, V3(0, -12.05f, 0), 0, nullptr, &g};
        Entity d = boss_def(BOSS_HEART, c, up, 12.0f);
        gameplay_reset(&g, &d, 1, w.spawn_pos, 0);
        BossState* b = &g.bosses.bosses[0];
        PlayerState p = boss_player(&m, V3(0, -12.05f, 0), -up);
        for (u32 i = 0; i < 40000 && b->action != 1; ++i) {
            g.health = 99;
            boss_run(&g, &p, &m, &w, TICK);
        }
        p = boss_player(&m, b->pos + up * 0.5f, up);
        p.spin_time = 0.3f;
        TEST_CHECK(t, (boss_run(&g, &p, &m, &w, TICK) & BEV_HIT) && b->phase == 2);
        p = boss_player(&m, V3(0, -12.05f, 0), -up);
        for (u32 i = 0; i < 100000 && b->phase == 2; ++i) {
            g.health = 99;
            p.spin_time = 0.0f;
            for (u32 k = 0; k < g.bosses.projectile_count; ++k) {
                Projectile* pr = &g.bosses.projectiles[k];
                if (pr->kind == PROJ_BOMB && !pr->deflected && pr->life < 6.6f) {
                    p = boss_player(&m, pr->pos + up * 0.5f, up);
                    p.spin_time = 0.2f;
                    break;
                }
            }
            boss_run(&g, &p, &m, &w, TICK);
        }
        TEST_CHECK(t, b->phase == 3);
        p = boss_player(&m, V3(0, -12.05f, 0), -up);
        for (u32 i = 0; i < 40000 && b->action != 1; ++i) {
            g.health = 99;
            boss_run(&g, &p, &m, &w, TICK);
        }
        boss_run(&g, &p, &m, &w, TICK);  // the eye sinks on the next tick
        p = boss_player(&m, b->pos + up * 0.4f, up);
        p.flags &= ~PF_GROUNDED;
        p.vel = -up * 2.0f;
        boss_run(&g, &p, &m, &w, TICK);
        TEST_CHECK(t, b->phase == 4 && g.cores_total == 1);
    }
}
// Speed challenges: the clock starts on the first move, stops at the goal with the right medal,
// R restarts the run; the best-times book and ghosts round-trip.
static void test_trials(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    static GameplayState g;
    Entity goal = {};
    goal.type = ENT_GOAL;
    goal.pos = V3(20, 1, 0);
    goal.dir = V3(-1, 0, 0);
    goal.radius = 2.5f;
    goal.value = 3.0f;  // gold par
    gameplay_reset(&g, &goal, 1, V3(0, 0.02f, 0), 0);
    TEST_CHECK(t, g.trial.has_goal && !g.trial.running && g.trial.gold_s == 3.0f);
    SimWorld world = {&g_tw, nullptr, V3(0, 0.02f, 0), 0, nullptr, &g};
    PlayerState s = {};
    player_spawn(&s, V3(0, 0.02f, 0), YAW_PLUS_X, &m);
    PlayerCmd idle = cmd_none(YAW_PLUS_X);
    for (u32 i = 0; i < 500; ++i) sim_step(&s, &idle, &m, &world, TICK, nullptr);
    TEST_CHECK(t, !g.trial.running && g.trial.ticks == 0);  // standing still: no clock
    PlayerCmd run = idle;
    run.move_fwd = 1;
    u32 started = 0, finished = 0;
    for (u32 i = 0; i < 6000 && !g.trial.finished; ++i) {
        sim_step(&s, &run, &m, &world, TICK, nullptr);
        if (g.trial.events & TRIAL_EV_START) started++;
        if (g.trial.events & TRIAL_EV_FINISH) finished++;
    }
    f32 secs = (f32)g.trial.ticks * TICK;
    TEST_CHECK(t, started == 1 && finished == 1 && secs > 2.0f && secs < 3.0f);  // ~17 m at up to 8 m/s
    TEST_CHECK(t, g.trial.medal == trial_medal(secs, 3.0f) && g.trial.medal >= MEDAL_GOLD);
    TEST_CHECK(t, trial_medal(3.4f, 3.0f) == MEDAL_SILVER && trial_medal(4.4f, 3.0f) == MEDAL_BRONZE &&
                  trial_medal(5.0f, 3.0f) == MEDAL_NONE && trial_medal(2.5f, 3.0f) == MEDAL_DEV);
    // R restarts: back at the start, clock reset.
    PlayerCmd r = idle;
    r.pressed = BTN_RESPAWN;
    sim_step(&s, &r, &m, &world, TICK, nullptr);
    TEST_CHECK(t, !g.trial.finished && !g.trial.running && g.trial.ticks == 0 && length(s.pos - V3(0, 0.02f, 0)) < 0.1f);

    // Book: submit, best only improves, serialise round trip.
    static TrialBook book, copy;
    book.count = 0;
    TEST_CHECK(t, trial_book_submit(&book, "orbit", 25000, TICK, MEDAL_SILVER));
    TEST_CHECK(t, !trial_book_submit(&book, "orbit", 26000, TICK, MEDAL_BRONZE));
    TEST_CHECK(t, trial_book_submit(&book, "orbit", 21000, TICK, MEDAL_GOLD));
    TEST_CHECK(t, trial_book_submit(&book, "garden", 90000, TICK, MEDAL_NONE));
    static u8 buf[sizeof(TrialBook) + 64];
    u32 n = trial_book_serialize(&book, buf, sizeof(buf));
    TEST_CHECK(t, n > 0 && trial_book_deserialize(&copy, buf, n));
    const TrialRecord* rec = trial_book_find(&copy, "orbit");
    TEST_CHECK(t, copy.count == 2 && rec && rec->best_ticks == 21000 && rec->medal == MEDAL_GOLD && rec->runs == 3);
    TEST_CHECK(t, !trial_book_deserialize(&copy, buf, n - 1));

    // Ghost: interpolates its samples and ends at its run time; file round trip.
    static Ghost gh, gl;
    memset(&gh.h, 0, sizeof(gh.h));
    gh.h.magic = GHOST_MAGIC;
    gh.h.version = GHOST_VERSION;
    gh.h.every = GHOST_EVERY;
    gh.h.tick_s = TICK;
    for (u32 i = 0; i < 100; ++i) gh.samples[gh.h.count++] = {V3((f32)i, 0, 0), V3(0, 1, 0), 1.8f};
    gh.h.ticks = 99 * GHOST_EVERY;
    GhostSample at;
    TEST_CHECK(t, ghost_pose(&gh, 4, &at) && absf(at.pos.x - 0.5f) < 1e-4f);
    TEST_CHECK(t, !ghost_pose(&gh, gh.h.ticks, &at));
    static u8 gbuf[sizeof(GhostHeader) + 100 * sizeof(GhostSample)];
    memcpy(gbuf, &gh.h, sizeof(GhostHeader));
    memcpy(gbuf + sizeof(GhostHeader), gh.samples, 100 * sizeof(GhostSample));
    TEST_CHECK(t, ghost_load(&gl, gbuf, sizeof(gbuf)) && gl.h.count == 100 && gl.samples[42].pos.x == 42.0f);
}
#include "game/powerups_tests.cpp"
#include "game/menus_tests.cpp"

static const TestCase g_game_tests[] = {
    {"save.blob", test_save_blob},
    {"save.progress", test_save_progress},
    {"game.warps", test_warps},
    {"ui.widgets", test_ui_widgets},
    {"power.pickup", test_power_pickup},
    {"power.blast", test_power_blast},
    {"power.grapple", test_power_grapple},
    {"power.skates", test_power_skates},
    {"power.coil", test_power_coil},
    {"power.hover", test_power_hover},
    {"power.phase", test_power_phase},
    {"power.shell", test_power_shell},
    {"power.overdrive", test_power_overdrive},
    {"power.replay", test_power_replay},
    {"game.trials", test_trials},
    {"game.bosses", test_bosses},
    {"game.enemies", test_enemies},
    {"move.techniques", test_techniques},
    {"game.gameplay", test_gameplay},
    {"coll.bvh_gather", test_bvh_gather},
    {"grav.rail", test_gravity_rail},
    {"kin.platforms", test_platforms},
    {"grav.fields", test_gravity_fields},
    {"grav.planet_walk", test_planet_walk},
    {"grav.planet_transfer", test_planet_transfer},
    {"coll.closest_point_triangle", test_closest_point_triangle},
    {"coll.segment_triangle", test_segment_triangle},
    {"coll.sweep_basic", test_sweep_basic},
    {"coll.sweep_vs_sampling", test_sweep_vs_sampling},
    {"move.run_and_stop", test_run_and_stop},
    {"move.jump_height", test_jump_height},
    {"move.air_strafe", test_air_strafe},
    {"move.bunny_hop", test_bunny_hop},
    {"move.jump_buffer", test_jump_buffer},
    {"move.coyote_time", test_coyote_time},
    {"move.step_up", test_step_up},
    {"move.slopes", test_slopes},
    {"move.walls_and_corners", test_walls_and_corners},
    {"move.crouch_tunnel", test_crouch_tunnel},
    {"move.crouch_jump", test_crouch_jump},
    {"move.slide", test_slide},
    {"move.surf", test_surf},
    {"move.no_tunnelling", test_no_tunnelling},
    {"map.stress", test_map_stress},
    {"replay.exact", test_replay_exact},
};
