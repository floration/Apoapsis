// level_sim.exe: flies every launch pad in a baked level with the game's own movement code, so
// a level can be checked without anyone playing it (used by the headless level-improvement loop).
//
//   level_sim.exe <level.pak> [seconds=12]
//
// For each launch pad: the player stands on it and is launched exactly as gameplay_step does,
// then sim_step runs with no input until the player has stood on ground for 0.5 s, respawned,
// or time ran out. Prints one line per pad: where it landed, the flight time, the gravity field
// it landed in (bake order of the level's apo_gravity empties), peak height, and how long it
// spent outside every field (more than void_time_s respawns the player).
// Also drops the player at the spawn and checks it settles.

#include "platform/win32_include.h"

#include "core/core_cfg.cpp"
#include "core/core_log.cpp"
#include "game/entities.cpp"
#include "game/player_move.cpp"
#include "game/test_map.cpp"
#include "physics/collision.cpp"
#include "physics/gravity.cpp"
#include "platform/win32_files.cpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

static void stdout_sink(LogLevel level, const char* message) {
    printf("%s%s\n", level == LOG_ERROR ? "ERROR " : level == LOG_WARN ? "WARN  " : "", message);
}
static void assert_handler(const char* expr, const char* file, int line) {
    printf("ASSERT %s (%s:%d)\n", expr, file, line);
    ExitProcess(3);
}

static TestMap g_map;
static CollWorld g_world;

static MoveTuning tuning() {  // tuning/movement.cfg values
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
    m.body_up_slew_rad_per_s = 4;
    m.slide_exit_speed = 4;
    m.slide_accel = 6;
    m.eye_below_top = 0.12f;
    m.crouch_view_speed = 6;
    m.ground_snap_distance = 0.4f;
    m.overbounce = 1.001f;
    m.collision_skin = 0.001f;
    m.void_height = -50;
    m.snap_full_speed = 8;
    m.snap_zero_speed = 16;
    m.void_time_s = 1.0f;
    return m;
}

struct Flight {
    bool landed, respawned;
    f32 time, void_time, furthest;
    i32 field;
    vec3 at;
};

// Launches from `pad` with velocity `vel` and runs the sim until standing 0.5 s, a respawn or `seconds`.
static Flight fly(const Entity& pad, vec3 vel, const MoveTuning& m, const GravityWorld* grav, f32 seconds) {
    static GameplayState play;
    gameplay_reset(&play, g_map.entity_defs, g_map.entity_count, g_map.spawn_pos, g_map.spawn_yaw);
    SimWorld world = {&g_world, grav, g_map.spawn_pos, g_map.spawn_yaw, g_map.kin.count ? &g_map.kin : nullptr, &play};
    const f32 dt = 1.0f / m.tick_rate_hz;
    PlayerState s = {};
    GravitySample g0 = gravity_at(pad.pos, &m, grav);
    player_spawn(&s, pad.pos + normalize_or(-g0.g, V3(0, 1, 0)) * 0.05f, 0, &m);
    player_orient_to_gravity(&s, &m, grav);  // standing on the pad, whichever way is up there
    s.vel = vel;  // as gameplay_step does
    s.flags &= ~(PF_GROUNDED | PF_SLIDING);
    s.flags |= PF_JUMPED;
    s.ground_body = -1;
    play.launch_cooldown = 1.0f;
    PlayerCmd c = {};
    Flight f = {};
    f32 stood = 0;
    for (f.time = 0; f.time < seconds; f.time += dt) {
        PlayerDebug dbg = {};
        sim_step(&s, &c, &m, &world, dt, &dbg);
        if (dbg.respawned) {
            f.respawned = true;
            break;
        }
        if (gravity_at(s.pos, &m, grav).in_void) f.void_time += dt;
        f.furthest = maxf(f.furthest, length(s.pos - pad.pos));
        stood = (s.flags & PF_GROUNDED) ? stood + dt : 0;
        if (stood > 0.5f) break;
    }
    f.landed = !f.respawned && stood > 0.5f;
    f.at = s.pos;
    f.field = gravity_at(s.pos, &m, grav).field;
    return f;
}

int main(int argc, char** argv) {
    log_set_sink(stdout_sink);
    core_set_assert_handler(assert_handler);
    if (argc < 2) {
        printf("usage: level_sim.exe <level.pak> [seconds]\n");
        return 2;
    }
    static u8 arena_mem[64 << 20];
    Arena arena;
    arena_init(&arena, arena_mem, sizeof(arena_mem));
    wchar_t path[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, argv[1], -1, path, MAX_PATH);
    FileData file;
    if (!win32_read_file(&arena, path, &file)) {
        printf("cannot read %s\n", argv[1]);
        return 1;
    }
    char why[160];
    if (!level_build(file.data, file.size, &g_map, &g_world, why, sizeof(why))) {
        printf("level_build failed: %s\n", why);
        return 1;
    }
    coll_build_bvh(&g_world);
    MoveTuning m = tuning();
    const f32 dt = 1.0f / m.tick_rate_hz;
    const GravityWorld* grav = g_map.has_gravity ? &g_map.gravity : nullptr;
    if (grav)
        for (u32 i = 0; i < grav->count; ++i)
            printf("field %u: centre %.1f %.1f %.1f\n", i, grav->fields[i].center.x, grav->fields[i].center.y,
                   grav->fields[i].center.z);

    // Spawn: does the player settle?
    {
        static GameplayState play;
        gameplay_reset(&play, g_map.entity_defs, g_map.entity_count, g_map.spawn_pos, g_map.spawn_yaw);
        SimWorld world = {&g_world, grav, g_map.spawn_pos, g_map.spawn_yaw, g_map.kin.count ? &g_map.kin : nullptr, &play};
        PlayerState s = {};
        player_spawn(&s, g_map.spawn_pos, g_map.spawn_yaw, &m);
        PlayerCmd c = {};
        u32 grounded = 0, respawns = 0;
        for (u32 i = 0; i < (u32)(2.0f / dt); ++i) {
            PlayerDebug dbg = {};
            sim_step(&s, &c, &m, &world, dt, &dbg);
            respawns += dbg.respawned;
            grounded = (s.flags & PF_GROUNDED) ? grounded + 1 : 0;
        }
        printf("spawn: %s at %.1f %.1f %.1f%s\n", grounded > 500 ? "settles" : "DOES NOT SETTLE", s.pos.x, s.pos.y,
               s.pos.z, respawns ? " (RESPAWNED)" : "");
    }

    if (argc > 3 && strcmp(argv[2], "trace") == 0) {
        // level_sim.exe <pak> trace <entity index>: prints the pad's flight every 0.25 s.
        const Entity& pad = g_map.entity_defs[atoi(argv[3])];
        for (f32 t = 0.25f; t <= 6.0f; t += 0.25f) {
            Flight f = fly(pad, pad.dir * pad.value, m, grav, t);
            printf("t %.2f pos %.1f %.1f %.1f field %d%s%s\n", t, f.at.x, f.at.y, f.at.z, f.field,
                   f.landed ? " LANDED" : "", f.respawned ? " RESPAWNED" : "");
            if (f.landed || f.respawned) break;
        }
        return 0;
    }
    if (argc > 4 && strcmp(argv[2], "tune") == 0) {
        // level_sim.exe <pak> tune <entity index> <target field>: searches launch speed and lift
        // (how much of the pad's "up" is added to the aim at the target field's centre) for the
        // flight closest to [seconds] (default 2.2 s: a readable arc, not a cannon shot) that lands in
        // the target field and still lands there at +/-2 m/s.
        // The target may list several fields ("1,2": a body made of more than one field); the aim
        // is at their average centre and landing in any of them counts.
        u32 idx = (u32)atoi(argv[3]);
        u32 targets = 0;
        vec3 aim = {};
        u32 aim_n = 0;
        for (const char* c = argv[4]; *c;) {
            i32 fi = atoi(c);
            if (fi >= 0 && fi < 32) {
                targets |= 1u << fi;
                aim += grav->fields[fi].center;
                aim_n += 1;
            }
            while (*c && *c != ',') ++c;
            if (*c == ',') ++c;
        }
        i32 target = atoi(argv[4]);
        f32 want = argc > 5 ? (f32)atof(argv[5]) : 2.2f;
        const Entity& pad = g_map.entity_defs[idx];
        vec3 up = normalize_or(-gravity_at(pad.pos, &m, grav).g, V3(0, 1, 0));
        vec3 to = normalize_or(aim * (1.0f / (f32)(aim_n ? aim_n : 1)) - pad.pos, up);
        f32 best_t = 1e9f, best_v = 0, best_lift = 0;
        vec3 best_dir = {};
        for (f32 lift = 0.0f; lift <= 1.61f; lift += 0.1f) {
            vec3 dir = normalize_or(to + up * lift, up);
            if (dot(dir, up) < 0.05f) continue;  // must leave the surface
            for (f32 v = 16.0f; v <= 45.0f; v += 1.0f) {
                bool good = true;
                f32 t_mid = 0;
                for (int k = -1; k <= 1 && good; ++k) {
                    Flight f = fly(pad, dir * (v + 2.0f * k), m, grav, 8.0f);
                    good = f.landed && f.field >= 0 && f.field < 32 && (targets >> f.field & 1u) && f.void_time < 0.5f;
                    if (k == 0) t_mid = f.time;
                }
                if (good && absf(t_mid - want) < absf(best_t - want)) best_t = t_mid, best_v = v, best_lift = lift, best_dir = dir;
            }
        }
        if (best_v == 0) {
            printf("tune pad %u -> field %d: NO ROBUST LAUNCH FOUND\n", idx, target);
            return 1;
        }
        printf("tune pad %u -> field %d: speed %.0f lift %.1f dir %.3f %.3f %.3f flight %.2f s\n", idx, target, best_v,
               best_lift, best_dir.x, best_dir.y, best_dir.z, best_t);
        return 0;
    }

    f32 seconds = argc > 2 ? (f32)atof(argv[2]) : 12.0f;
    u32 pads = 0, bad = 0;
    // Checkpoints: a respawn there must stand the player on ground, not inside it or in the air.
    for (u32 e = 0; e < g_map.entity_count; ++e) {
        const Entity& cp = g_map.entity_defs[e];
        if (cp.type != ENT_CHECKPOINT) continue;
        Entity still = cp;
        still.value = 0;
        Flight f = fly(still, V3(0, 0, 0), m, grav, 3.0f);
        bool ok = f.landed && length(f.at - cp.pos) < 2.5f;
        bad += ok ? 0 : 1;
        printf("checkpoint %u at %.1f %.1f %.1f: %s (%.1f m from it)\n", e, cp.pos.x, cp.pos.y, cp.pos.z,
               ok ? "stands" : f.respawned ? "RESPAWNED" : f.landed ? "SETTLES FAR AWAY" : "NEVER STANDS",
               length(f.at - cp.pos));
    }
    for (u32 e = 0; e < g_map.entity_count; ++e) {
        const Entity& pad = g_map.entity_defs[e];
        if (pad.type != ENT_LAUNCHPAD) continue;
        pads += 1;
        Flight f = fly(pad, pad.dir * pad.value, m, grav, seconds);
        bool ok = f.landed && length(f.at - pad.pos) > 8.0f;
        bad += ok ? 0 : 1;
        printf("pad %u at %.1f %.1f %.1f (%.0f m/s): %s after %.2f s at %.1f %.1f %.1f, field %d, %.0f m from pad, "
               "furthest %.0f m, %.2f s in the void\n",
               e, pad.pos.x, pad.pos.y, pad.pos.z, pad.value,
               f.respawned ? "RESPAWNED" : f.landed ? (ok ? "landed" : "LANDED BACK NEAR THE PAD") : "STILL FLYING",
               f.time, f.at.x, f.at.y, f.at.z, f.field, length(f.at - pad.pos), f.furthest, f.void_time);
    }
    printf("%u pads, %u problem(s)\n", pads, bad);
    return bad ? 1 : 0;
}
