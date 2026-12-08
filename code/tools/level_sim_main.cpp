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
#include "game/enemies.cpp"
#include "game/powerups.cpp"
#include "game/bosses.cpp"
#include "game/trials.cpp"
#include "game/player_move.cpp"
#include "game/test_map.cpp"
#include "physics/collision.cpp"
#include "physics/gravity.cpp"
#include "platform/win32_files.cpp"
#include "game/tuning_bindings.h"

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

// Fallbacks for a missing tuning file; load_tuning then applies tuning/movement.cfg and
// tuning/powerups.cfg with the game's own key tables, so the checks run the game's movement.
static MoveTuning tuning() {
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
    m.power = power_default_tuning();
    return m;
}

// Reads tuning/<file> from the working directory, else from the repository the exe was built in
// (build\<config>\level_sim.exe). Returns false when neither exists.
static bool read_tuning_file(Arena* arena, const char* file, FileData* out) {
    wchar_t path[MAX_PATH];
    wchar_t wfile[64];
    MultiByteToWideChar(CP_UTF8, 0, file, -1, wfile, 64);
    wsprintfW(path, L"tuning\\%s", wfile);
    if (win32_read_file(arena, path, out)) return true;
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;
    while (n > 0 && exe[n - 1] != L'\\') --n;
    exe[n] = 0;
    wsprintfW(path, L"%s..\\..\\tuning\\%s", exe, wfile);
    return win32_read_file(arena, path, out);
}

static void load_tuning(Arena* arena, MoveTuning* m) {
    CfgBinding b[MOVE_TUNING_KEYS > POWER_TUNING_KEYS ? MOVE_TUNING_KEYS : POWER_TUNING_KEYS];
    const char* files[2] = {"movement.cfg", "powerups.cfg"};
    for (u32 f = 0; f < 2; ++f) {
        u64 mark = arena->used;
        FileData data;
        if (!read_tuning_file(arena, files[f], &data)) {
            printf("tuning/%s not found: using built-in values\n", files[f]);
            continue;
        }
        u32 n = f == 0 ? move_tuning_bindings(m, b, MOVE_TUNING_KEYS) : power_tuning_bindings(&m->power, b, POWER_TUNING_KEYS);
        CfgApplyResult r = cfg_apply((const char*)data.data, data.size, b, n);
        printf("tuning/%s: %u values%s%s\n", files[f], r.applied, r.first_problem[0] ? ", problem: " : "", r.first_problem);
        arena->used = mark;
    }
}

struct Flight {
    bool landed, respawned;
    f32 time, void_time, furthest;
    i32 field;
    vec3 at;
};

// Launches from `pad` with velocity `vel` and runs the sim until standing 0.5 s, a respawn or `seconds`.
static Flight fly(const Entity& pad, vec3 vel, const MoveTuning& m, const GravityWorld* grav, f32 seconds,
                  bool no_enemies = true) {  // flights check the level, not enemy luck
    static GameplayState play;
    // Without enemies the check is about the level itself (a walker bumping the player is not a
    // badly placed checkpoint).
    static Entity defs[MAX_ENTITIES];
    u32 n = 0;
    for (u32 e = 0; e < g_map.entity_count && n < MAX_ENTITIES; ++e) {
        u32 t = g_map.entity_defs[e].type;
        if (no_enemies && (t == ENT_WALKER || t == ENT_FLYER || t == ENT_BOSS)) continue;
        defs[n++] = g_map.entity_defs[e];
    }
    gameplay_reset(&play, defs, n, g_map.spawn_pos, g_map.spawn_yaw);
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

struct Tuned {
    bool ok;
    f32 speed, lift, time;
    vec3 dir;
};

// Searches launch speed and lift (how much of the pad's "up" is added to the aim at `aim`) for
// the flight closest to `want` seconds that lands in one of the `targets` fields (bit mask) and
// still lands there at +/-2 m/s.
static Tuned tune_pad(const Entity& pad, vec3 aim, u32 targets, f32 want, const MoveTuning& m,
                      const GravityWorld* grav) {
    vec3 up = normalize_or(-gravity_at(pad.pos, &m, grav).g, V3(0, 1, 0));
    vec3 to = normalize_or(aim - pad.pos, up);
    Tuned best = {};
    best.time = 1e9f;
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
            if (good && absf(t_mid - want) < absf(best.time - want)) best = {true, v, lift, t_mid, dir};
        }
    }
    return best;
}

// Whether `p` is inside closed solid geometry: an odd number of crossings along each of three
// rays (they must all agree, so a ray grazing an edge cannot fool it). Phase walls and water
// do not count (the player passes through them). `surface` gets the distance to the nearest
// solid triangle.
static bool ray_hits_tri(vec3 o, vec3 d, const CollTri* t) {
    vec3 e1 = t->b - t->a, e2 = t->c - t->a;
    vec3 pv = cross(d, e2);
    f32 det = dot(e1, pv);
    if (absf(det) < 1e-12f) return false;
    f32 inv = 1.0f / det;
    vec3 tv = o - t->a;
    f32 u = dot(tv, pv) * inv;
    if (u < 0.0f || u > 1.0f) return false;
    vec3 qv = cross(tv, e1);
    f32 v = dot(d, qv) * inv;
    if (v < 0.0f || u + v > 1.0f) return false;
    return dot(e2, qv) * inv > 0.0f;
}

static bool point_in_solid(vec3 p, f32* surface) {
    static const vec3 dirs[3] = {{0.5774f, 0.5774f, 0.5774f}, {-0.7071f, 0.1f, 0.7f}, {0.13f, -0.98f, 0.15f}};
    u32 odd = 0;
    f32 nearest = 1e30f;
    for (u32 i = 0; i < g_world.count; ++i) {
        const CollTri* t = &g_world.tris[i];
        if (t->flags & (COLL_PHASE | COLL_WATER)) continue;
        nearest = minf(nearest, length(p - closest_point_on_triangle(p, t->a, t->b, t->c)));
    }
    for (u32 k = 0; k < 3; ++k) {
        u32 crossings = 0;
        for (u32 i = 0; i < g_world.count; ++i) {
            const CollTri* t = &g_world.tris[i];
            if (!(t->flags & (COLL_PHASE | COLL_WATER)) && ray_hits_tri(p, dirs[k], t)) crossings += 1;
        }
        odd += crossings & 1u;
    }
    *surface = nearest;
    return odd == 3;
}

// Index of the gravity field whose centre is nearest `p`.
static i32 nearest_field(const GravityWorld* grav, vec3 p) {
    i32 best = -1;
    f32 d = 1e30f;
    for (u32 i = 0; grav && i < grav->count; ++i) {
        f32 di = length(grav->fields[i].center - p);
        if (di < d) d = di, best = (i32)i;
    }
    return best;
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
    load_tuning(&arena, &m);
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
        // level_sim.exe <pak> tune <entity index> <field[,field]> [seconds]: see tune_pad. Several
        // fields make one target (a body made of more than one field); the aim is their average centre.
        u32 idx = (u32)atoi(argv[3]);
        u32 targets = 0, aim_n = 0;
        vec3 aim = {};
        for (const char* c = argv[4]; *c;) {
            i32 fi = atoi(c);
            if (fi >= 0 && fi < 32 && grav && (u32)fi < grav->count) {
                targets |= 1u << fi;
                aim += grav->fields[fi].center;
                aim_n += 1;
            }
            while (*c && *c != ',') ++c;
            if (*c == ',') ++c;
        }
        f32 want = argc > 5 ? (f32)atof(argv[5]) : 2.2f;
        Tuned t = tune_pad(g_map.entity_defs[idx], aim * (1.0f / (f32)(aim_n ? aim_n : 1)), targets, want, m, grav);
        if (!t.ok) {
            printf("tune pad %u -> %s: NO ROBUST LAUNCH FOUND\n", idx, argv[4]);
            return 1;
        }
        printf("tune pad %u -> %s: speed %.0f lift %.1f dir %.3f %.3f %.3f flight %.2f s\n", idx, argv[4], t.speed, t.lift,
               t.dir.x, t.dir.y, t.dir.z, t.time);
        return 0;
    }
    if (argc > 4 && strcmp(argv[2], "autotune") == 0) {
        // level_sim.exe <pak> autotune <pads.txt> <out.txt>: pads.txt has one line per pad,
        //   <name> <pad x y z> <target x y z> [<target2 x y z> ...]   (game coordinates)
        // naming each pad by its position and its target body by the centre(s) of its gravity
        // field(s). Writes "<name> <speed> <dx dy dz>" per pad (or "<name> FAILED") to out.txt.
        FILE* in = fopen(argv[3], "rb");
        FILE* out = fopen(argv[4], "wb");
        if (!in || !out) {
            printf("cannot open %s or %s\n", argv[3], argv[4]);
            return 2;
        }
        char line[512];
        u32 failed = 0;
        while (fgets(line, sizeof(line), in)) {
            char name[64];
            f32 v[30];
            int consumed = 0;
            if (sscanf(line, "%63s%n", name, &consumed) != 1 || name[0] == '#') continue;
            const char* c = line + consumed;
            u32 n = 0;
            while (n < 30) {
                int used = 0;
                if (sscanf(c, "%f%n", &v[n], &used) != 1) break;
                c += used;
                n += 1;
            }
            if (n < 6) continue;
            vec3 pos = V3(v[0], v[1], v[2]);
            // Optional "aim x y z" after the targets: where to aim when it is not the field centre
            // (a ring's tube; its field centre is the empty middle).
            f32 ax, ay, az;
            bool has_aim = sscanf(c, " aim %f %f %f", &ax, &ay, &az) == 3;
            i32 pad_idx = -1;
            f32 pd = 1e30f;
            for (u32 e = 0; e < g_map.entity_count; ++e) {
                if (g_map.entity_defs[e].type != ENT_LAUNCHPAD) continue;
                f32 d = length(g_map.entity_defs[e].pos - pos);
                if (d < pd) pd = d, pad_idx = (i32)e;
            }
            u32 targets = 0;
            vec3 aim = {};
            u32 aim_n = 0;
            for (u32 k = 3; k + 2 < n; k += 3) {
                vec3 t = V3(v[k], v[k + 1], v[k + 2]);
                i32 fi = nearest_field(grav, t);
                if (fi >= 0 && fi < 32) targets |= 1u << fi;
                for (u32 j = 0; grav && j < grav->count && j < 32; ++j)  // fields sharing that centre (a shell's inner and outer)
                    if (fi >= 0 && length(grav->fields[j].center - grav->fields[fi].center) < 0.5f) targets |= 1u << j;
                aim += t;
                aim_n += 1;
            }
            Tuned t = {};
            if (pad_idx >= 0 && pd < 1.0f && targets)
                t = tune_pad(g_map.entity_defs[pad_idx], has_aim ? V3(ax, ay, az) : aim * (1.0f / (f32)aim_n), targets, 2.2f, m, grav);
            if (t.ok) {
                fprintf(out, "%s %.0f %.4f %.4f %.4f\n", name, t.speed, t.dir.x, t.dir.y, t.dir.z);
                printf("autotune %s: speed %.0f lift %.1f flight %.2f s\n", name, t.speed, t.lift, t.time);
            } else {
                fprintf(out, "%s FAILED\n", name);
                printf("autotune %s: NO ROBUST LAUNCH FOUND%s\n", name, pad_idx < 0 || pd >= 1.0f ? " (pad not found)" : "");
                failed += 1;
            }
        }
        fclose(in);
        fclose(out);
        return failed ? 1 : 0;
    }

    f32 seconds = argc > 2 ? (f32)atof(argv[2]) : 12.0f;
    u32 pads = 0, bad = 0;
    // Checkpoints: a respawn there must stand the player on ground, not inside it or in the air.
    for (u32 e = 0; e < g_map.entity_count; ++e) {
        const Entity& cp = g_map.entity_defs[e];
        if (cp.type != ENT_CHECKPOINT) continue;
        Entity still = cp;
        still.value = 0;
        Flight f = fly(still, V3(0, 0, 0), m, grav, 3.0f, true);
        bool ok = f.landed && length(f.at - cp.pos) < 2.5f;
        bad += ok ? 0 : 1;
        printf("checkpoint %u at %.1f %.1f %.1f: %s (%.1f m from it)\n", e, cp.pos.x, cp.pos.y, cp.pos.z,
               ok ? "stands" : f.respawned ? "RESPAWNED" : f.landed ? "SETTLES FAR AWAY" : "NEVER STANDS",
               length(f.at - cp.pos));
    }
    // Pickups and triggers: one buried in solid geometry deeper than the player can reach is
    // impossible to collect; one in the void is only reachable mid-flight (reported, not a problem).
    u32 buried = 0, in_void = 0;
    for (u32 e = 0; e < g_map.entity_count; ++e) {
        const Entity& en = g_map.entity_defs[e];
        bool pickup = en.type == ENT_SHARD || en.type == ENT_CORE || en.type == ENT_HEALTHUP || en.type == ENT_POWERUP ||
                      en.type == ENT_CHECKPOINT || en.type == ENT_WARP || en.type == ENT_GOAL;
        if (!pickup) continue;
        f32 surface = 0.0f;
        bool inside = point_in_solid(en.pos, &surface);
        f32 reach = m.capsule_radius + en.radius;
        if (inside && surface > reach) {
            buried += 1;
            printf("%s %u at %.1f %.1f %.1f: BURIED %.2f m inside solid geometry (reach %.2f m)\n", entity_type_name(en.type),
                   e, en.pos.x, en.pos.y, en.pos.z, surface, reach);
        }
        if (grav && gravity_at(en.pos, &m, grav).in_void) {
            in_void += 1;
            printf("%s %u at %.1f %.1f %.1f: in the void (only reachable in flight)\n", entity_type_name(en.type), e, en.pos.x,
                   en.pos.y, en.pos.z);
        }
    }
    bad += buried;
    printf("pickups: %u buried, %u in the void\n", buried, in_void);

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
