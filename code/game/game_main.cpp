// game.dll unity build. All gameplay lives here and is hot reloaded by the exe (T-009).
// The state lives in GameMemory, which the exe owns, so it survives a reload.
//
// M1: first-person FPS movement on the flat test map (T-010..T-012), with a speedometer, a
// debug overlay, a noclip fly camera and input replays.

#include "core/core_cfg.cpp"
#include "core/core_log.cpp"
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

#include <cstring>

#include "core/core_cfg.h"
#include "game/game_api.h"
#include "game/save.h"
#include "game/ui.h"
#include "game/console.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

#ifndef APO_GIT_HASH
#define APO_GIT_HASH "unknown"
#endif
#ifndef APO_BUILD_CONFIG
#define APO_BUILD_CONFIG "?"
#endif

// Bump when GameState changes layout; a reload with a different layout re-initialises state.
#define GAME_STATE_LAYOUT 16u

// Virtual-key codes used by the game (from WinUser.h; game.dll does not include windows.h).
enum : u32 {
    KEY_SHIFT = 0x10,
    KEY_CONTROL = 0x11,
    KEY_SPACE = 0x20,
    KEY_F4 = 0x73,
    KEY_F7 = 0x76,
    KEY_F9 = 0x78,
};

struct SceneTuning {
    f32 sun_yaw_deg, sun_pitch_deg;
    f32 sun_intensity;
    f32 ambient_intensity;
    f32 checker;  // multiplier on every surface's checker pattern
    f32 atmosphere;  // planet atmosphere glow strength (0 = off)
    f32 atmosphere_scale;  // shell radius / planet radius
    f32 bloom_strength, bloom_threshold, exposure;
};

struct CameraTuning {
    f32 fov_deg;
    f32 near_z;
    f32 mouse_sensitivity;
    f32 mouse_deg_per_count;
    f32 fly_speed;
    f32 fly_fast_multiplier;
    f32 fly_accel;
    f32 pad_look_deg_per_s;
    f32 pitch_limit_deg;
    // Comfort and controller options (M6).
    f32 mouse_invert_y, pad_invert_y;  // 1 inverts
    f32 pad_look_exponent;             // stick response curve (1 linear, 2 finer aim near centre)
    f32 fov_kick;                      // extra FOV degrees per m/s above 10 m/s (0 = off)
    f32 fov_kick_max;
    f32 gravity_indicator;             // 1 shows a small arrow for which way is down
    f32 rumble;                        // controller rumble strength 0..1
};

enum GameMode : u32 {
    MODE_PLAY = 0,
    MODE_NOCLIP,
    MODE_REPLAY,
};

enum MenuId : u32 {
    MENU_NONE = 0,
    MENU_TITLE,
    MENU_PAUSE,
    MENU_SETTINGS,
    MENU_BINDS,
    MENU_LEVELS,
    MENU_ERASE,
    MENU_ERASE_CONFIRM,
};

struct GameState {
    u32 layout_version;
    u32 load_count;
    u64 ticks;

    SceneTuning scene;
    CameraTuning cam;
    MoveTuning move;
    u32 tuning_events;
    char last_tuning_file[32];
    char last_tuning_status[160];

    u32 map_id;  // MapId
    TestMap map;
    CollWorld world;
    SimWorld sim;

    u32 mode;
    PlayerState player;
    PlayerDebug dbg;
    vec3 eye_prev, eye;
    f32 look_yaw, look_pitch;
    f32 pad_yaw_rate, pad_pitch_rate;
    f32 tick_dt;
    vec3 fly_vel;
    bool overlay;

    // Stats for the HUD.
    f32 max_speed;
    f32 speed_ref;      // tangential speed 0.1 s ago, for the speedometer colour
    u32 speed_ref_tick;
    f32 last_takeoff_speed, last_hop_gain;
    u32 hop_chain;      // consecutive hops without friction
    u32 landed_tick;
    u32 respawns_seen;
    f32 fov_now;  // smoothed FOV kick

    // Debug tools: console, speed graph, replay scrubber.
    ConsoleState console;
    CfgBinding* tuning_capture;  // apply_tuning copies bindings here instead of applying (console)
    u32 tuning_capture_cap, tuning_capture_count;
    bool tuning_partial;         // a one-line set from the console: missing keys are expected
    bool god;
    u32 console_key;             // a key the console wants pressed next tick (R / N)
    f32 speed_hist[250];         // tangential speed every 20 ms (5 s)
    u32 speed_hist_pos;
    bool play_paused;
    f32 play_speed, play_accum;

    // Speed challenges: best times, the best run's ghost, and the run being recorded.
    TrialBook trial_book;
    u32 trial_book_loaded;
    char level_name[32];
    u32 ghost_valid;
    Ghost ghost_best;
    Ghost ghost_rec;
    char trial_msg[96];
    f32 trial_msg_time;

    // Movement sounds: one-shots stay in the audio scene briefly (the mixer then plays them to the end).
    struct PendingSound {
        u32 id, sound;
        vec3 pos;
        f32 gain, pitch, age;
    } sfx[16];
    u32 sfx_serial;
    f32 step_dist;
    u32 step_count;
    f32 wind_gain, slide_gain;
    f32 hover_gain, roll_gain;  // powerup loops
    struct BlastFx {
        vec3 pos;
        f32 radius, age;  // radius 0: unused
    } blast_fx[4];
    u32 blast_fx_next;
    bool fire_held;  // for the right trigger's press edge

    GameplayState gameplay;  // health, pickups, checkpoint (part of the deterministic sim)
    char banner[64];         // big centre message (CORE GET!, CHECKPOINT...)
    f32 banner_time;

    // Blender levels in play order, from assets/levels/levels.txt (MAP_GARDEN plays entry level_index).
    char level_names[48][24];
    u32 level_count;
    u32 level_index;
    char level_file[48];   // "levels/<name>.pak" of the current list entry
    u64 level_time;        // asset_time of the loaded level, to reload it when it is re-baked
    f32 level_poll;

    // Menus, settings and save slots (game/menus.cpp).
    u32 menu;               // MenuId; MENU_NONE while playing (the simulation is frozen in a menu)
    u32 menu_back;          // where the settings menu goes back to
    i32 focus[8];           // focused row per menu
    u32 ui_keys;            // UiKey presses gathered by the ticks since the last frame
    u32 captured_vk;        // a key pressed while waiting for a binding (0 = none yet)
    i32 binding_action;     // -1: not waiting for a key
    u32 binding_slot;
    u32 erase_slot;
    f32 last_mouse_x, last_mouse_y;
    Settings settings;
    bool settings_loaded, settings_dirty;
    u8 request_capture, request_quit, request_fullscreen;
    i8 request_tearless;
    u8 request_msaa;        // 0: no change
    i8 request_shadows;     // -1: no change
    SaveSlot slot;          // the slot being played
    i32 slot_index;         // -1: none chosen yet
    SaveSlot slot_info[SAVE_SLOTS];  // what the title screen shows
    f32 hub_timer;          // after a Core: seconds until the trip back to the hub
    f32 cfg_body_slew, cfg_bloom;    // movement.cfg / scene.cfg values the comfort settings scale

    // Replays: `rec` always records the current run; `play` is what is being played back.
    Replay rec;
    Replay play;
    ReplayPlayback pb;
    bool rec_on;
    char replay_msg[200];
    u64 replay_msg_tick;
};

// game/menus.cpp (included further down).
static void settings_apply(GameState* s);
static void settings_camera_cfg_changed(GameState* s);
static void progress_apply(GameState* s);

static const EngineApi* g_engine;

static void game_log_sink(LogLevel level, const char* message) {
    if (g_engine) g_engine->log(level, message);
}

static void game_assert_handler(const char* expr, const char* file, int line) {
    if (g_engine) g_engine->assert_failed(expr, file, line);
}

static GameState* get_state(GameMemory* memory) {
    APO_ASSERT(memory->storage_size >= sizeof(GameState));
    return (GameState*)memory->storage;
}

// Scratch space after GameState for loading replay files.
static u8* scratch_area(GameMemory* memory, u64* size) {
    u64 offset = align_up_u64(sizeof(GameState), 64);
    *size = memory->storage_size > offset ? memory->storage_size - offset : 0;
    return (u8*)memory->storage + offset;
}

static const char* build_tag() { return APO_GIT_HASH " " APO_BUILD_CONFIG; }

// Fallbacks only so the first frame is sane if a tuning file is missing; the real values live
// in tuning/*.cfg and a warning is logged for any key a file does not set.
static void set_fallback_tuning(GameState* s) {
    s->scene = {35, 50, 1.0f, 0.35f, 1.0f, 1.2f, 1.12f, 0.08f, 1.0f, 1.0f};
    s->cam = {120, 0.05f, 2.0f, 0.022f, 8, 3, 12, 180, 89, 0, 0, 1.6f, 0, 15, 1, 0.6f};
    MoveTuning& m = s->move;
    m = {};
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
}

static void set_replay_msg(GameState* s, const char* msg) {
    str_format(s->replay_msg, sizeof(s->replay_msg), "%s", msg);
    s->replay_msg_tick = s->ticks;
    LOGI("replay: %s", msg);
}

static void start_recording(GameState* s) {
    replay_begin(&s->rec, &s->player, &s->move, s->tick_dt > 0 ? s->tick_dt : 0.001f, s->sim.spawn_pos,
                 s->sim.spawn_yaw, build_tag(), &s->gameplay);
    s->rec.h.map_id = s->map_id;
    s->rec_on = true;
}

static void spawn_player(GameState* s) {
    player_spawn(&s->player, s->sim.spawn_pos, s->sim.spawn_yaw, &s->move);
    s->look_yaw = s->player.yaw;
    s->look_pitch = 0;
    s->eye = s->eye_prev = player_eye(&s->player);
    s->max_speed = 0;
    s->hop_chain = 0;
}

static void init_state(GameState* s) {
    memset(s, 0, sizeof(*s));
    s->layout_version = GAME_STATE_LAYOUT;
    set_fallback_tuning(s);
    s->tick_dt = 0.001f;
    s->map_id = MAP_GARDEN;  // start in World 1; M cycles flat -> planets -> orbit -> garden
    s->menu = MENU_TITLE;    // the title screen (skipped when the settings say so; see menus.cpp)
    s->slot_index = -1;
    s->binding_action = -1;
    s->request_tearless = -1;
    s->request_shadows = -1;
    settings_default(&s->settings);
    s->cfg_body_slew = s->move.body_up_slew_rad_per_s;
    s->cfg_bloom = s->scene.bloom_strength;
}

// Loads a baked level (.pak from bake.exe) into the map, the collision world and a GPU mesh.
static GameMemory* g_memory;
static bool load_level(GameState* s, const char* path) {
    u64 cap = 0;
    u8* buf = scratch_area(g_memory, &cap);
    u64 size = g_engine->read_asset ? g_engine->read_asset(path, buf, cap) : 0;
    if (!size) {
        LOGW("level %s: not found under assets\\ (run build.bat to bake assets_src\\levels)", path);
        return false;
    }
    char why[160];
    if (!level_build(buf, size, &s->map, &s->world, why, sizeof(why))) {
        LOGW("level %s: %s", path, why);
        return false;
    }
    u32 vbytes = 0, ibytes = 0;
    const PakVertex* verts = (const PakVertex*)pak_find(buf, size, PAK_LEVEL_VERTICES, &vbytes);
    const u32* idx = (const u32*)pak_find(buf, size, PAK_LEVEL_INDICES, &ibytes);
    s->level_time = g_engine->asset_time ? g_engine->asset_time(path) : 0;
    s->map.level_mesh = g_engine->create_mesh ? g_engine->create_mesh(path, (const f32*)verts, vbytes / sizeof(PakVertex), idx, ibytes / 4)
                                              : MESH_INVALID;
    if (s->map.level_mesh == MESH_INVALID) LOGW("level %s: the render mesh could not be created", path);
    return true;
}

// Reads assets/levels/levels.txt: one level name per line (the .pak name without extension), in
// play order; '#' starts a comment. Falls back to just "garden".
static void load_level_list(GameState* s) {
    s->level_count = 0;
    u64 cap = 0;
    u8* buf = scratch_area(g_memory, &cap);
    u64 size = g_engine->read_asset ? g_engine->read_asset("levels/levels.txt", buf, cap - 1) : 0;
    buf[size] = 0;
    for (char* c = (char*)buf; *c && s->level_count < ARRAY_COUNT(s->level_names);) {
        while (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n') ++c;
        char* name = c;
        u32 n = 0;
        while (*c && *c != '\n' && *c != '\r' && *c != '#' && *c != ' ' && *c != '\t') ++c, ++n;
        if (n && n < sizeof(s->level_names[0])) {
            memcpy(s->level_names[s->level_count], name, n);
            s->level_names[s->level_count][n] = 0;
            s->level_count += 1;
        }
        while (*c && *c != '\n') ++c;
    }
    if (!s->level_count) {
        str_format(s->level_names[0], sizeof(s->level_names[0]), "garden");
        s->level_count = 1;
    }
    if (s->level_index >= s->level_count) s->level_index = 0;
}

// Maps that come from Blender (baked .pak files); null for the built-in test maps.
// --- speed challenges: best times file, ghosts ---------------------------------------------------

static const char* level_short_name(GameState* s) {
    if (s->map_id == MAP_GARDEN && s->level_count) return s->level_names[s->level_index];
    switch (s->map_id) {
        case MAP_FLAT: return "flat";
        case MAP_PLANETS: return "planets";
        case MAP_ORBIT: return "orbit";
        case MAP_GARDEN: return "garden";
        case MAP_BOSSES: return "bosses";
    }
    return "level";
}

// Best times live in the save slot (menus.cpp): slot_write serializes the book into it.
static void slot_write(GameState* s);
static void trials_save_book(GameState* s) { slot_write(s); }

// Called after each map build: the best-times file (once) and this level's ghost.
static void trials_level_loaded(GameState* s) {
    str_format(s->level_name, sizeof(s->level_name), "%s", level_short_name(s));
    u64 cap = 0;
    u8* buf = scratch_area(g_memory, &cap);
    // The best-times book comes from the save slot (start_slot in menus.cpp).

    s->ghost_valid = 0;
    s->ghost_rec.h.count = 0;
    if (!s->gameplay.trial.has_goal) return;
    char name[64];
    str_format(name, sizeof(name), "ghost_%s.ghost", s->level_name);
    u64 n = g_engine->read_file ? g_engine->read_file(name, buf, cap) : 0;
    if (n && ghost_load(&s->ghost_best, buf, n) && strcmp(s->ghost_best.h.level, s->level_name) == 0) {
        s->ghost_valid = 1;
        LOGI("ghost for %s: %.3f s%s", s->level_name, s->ghost_best.h.ticks * s->ghost_best.h.tick_s,
             strcmp(s->ghost_best.h.build, build_tag()) == 0 ? "" : " (from another build: positions only)");
    }
}

// Per tick (after the sim): record the run's samples, and handle a finish.
static void trials_after_tick(GameState* s, f32 dt) {
    const TrialState* t = &s->gameplay.trial;
    Ghost* rec = &s->ghost_rec;
    if (t->events & TRIAL_EV_START) {
        memset(&rec->h, 0, sizeof(rec->h));
        rec->h.magic = GHOST_MAGIC;
        rec->h.version = GHOST_VERSION;
        rec->h.every = GHOST_EVERY;
        rec->h.tick_s = dt;
    }
    if (t->running && (t->ticks - 1) % GHOST_EVERY == 0 && rec->h.count < GHOST_MAX_SAMPLES) {
        GhostSample* g = &rec->samples[rec->h.count++];
        g->pos = s->player.pos;
        g->up = s->player.body_up;
        g->height = s->player.height;
    }
    if (!(t->events & TRIAL_EV_FINISH)) return;
    f32 secs = (f32)t->ticks * dt;
    const TrialRecord* before = trial_book_find(&s->trial_book, s->level_name);
    f32 old_best = before && before->best_ticks ? (f32)before->best_ticks * before->tick_s : 0.0f;
    bool best = trial_book_submit(&s->trial_book, s->level_name, t->ticks, dt, t->medal);
    trials_save_book(s);
    if (best) {
        rec->h.ticks = t->ticks;
        str_format(rec->h.build, sizeof(rec->h.build), "%s", build_tag());
        str_format(rec->h.level, sizeof(rec->h.level), "%s", s->level_name);
        memcpy(&s->ghost_best.h, &rec->h, sizeof(GhostHeader));
        memcpy(s->ghost_best.samples, rec->samples, (u64)rec->h.count * sizeof(GhostSample));
        s->ghost_valid = 1;
        char name[64];
        str_format(name, sizeof(name), "ghost_%s.ghost", s->level_name);
        const void* parts[2] = {&rec->h, rec->samples};
        u64 sizes[2] = {sizeof(GhostHeader), (u64)rec->h.count * sizeof(GhostSample)};
        if (g_engine->write_file) g_engine->write_file(name, parts, sizes, 2);
        // The exact replay of the run (inputs since the start), trusted by this build only.
        replay_set_end(&s->rec, &s->player);
        str_format(name, sizeof(name), "ghost_%s.rep", s->level_name);
        const void* rparts[3] = {&s->rec.h, s->rec.cmds, s->rec.checks};
        u64 rsizes[3] = {sizeof(ReplayHeader), (u64)s->rec.h.tick_count * sizeof(PlayerCmd), (u64)s->rec.h.check_count * sizeof(vec3)};
        if (s->rec_on && g_engine->write_file) g_engine->write_file(name, rparts, rsizes, 3);
    }
    if (best && old_best > 0.0f)
        str_format(s->trial_msg, sizeof(s->trial_msg), "%s  %.3f s  NEW BEST (was %.3f)", medal_name(t->medal), secs, old_best);
    else if (best)
        str_format(s->trial_msg, sizeof(s->trial_msg), "%s  %.3f s  FIRST CLEAR", medal_name(t->medal), secs);
    else
        str_format(s->trial_msg, sizeof(s->trial_msg), "%s  %.3f s  (best %.3f)", medal_name(t->medal), secs, old_best);
    s->trial_msg_time = 6.0f;
    LOGI("speed challenge %s: %.3f s, %s%s", s->level_name, secs, medal_name(t->medal), best ? ", new best" : "");
}

static const char* level_path(GameState* s) {
    if (s->map_id == MAP_ORBIT) return "levels/orbit.pak";
    if (s->map_id == MAP_BOSSES) return "levels/bosses.pak";
    if (s->map_id != MAP_GARDEN) return nullptr;
    str_format(s->level_file, sizeof(s->level_file), "levels/%s.pak", s->level_names[s->level_index]);
    return s->level_file;
}

static const char* current_map_name(GameState* s) {
    return s->map_id == MAP_GARDEN ? s->level_names[s->level_index] : map_name(s->map_id);
}

static void build_world(GameState* s) {
    if (!s->level_count) load_level_list(s);
    if (s->map_id == MAP_BOSSES && !load_level(s, level_path(s))) {
        LOGW("falling back to the orbit level");
        s->map_id = MAP_ORBIT;
    }
    if (s->map_id == MAP_GARDEN && !load_level(s, level_path(s))) {
        LOGW("falling back to the orbit level");
        s->map_id = MAP_ORBIT;
    }
    if (s->map_id == MAP_ORBIT && !load_level(s, level_path(s))) {
        LOGW("falling back to the planetoid map");
        s->map_id = MAP_PLANETS;
    }
    if (!level_path(s)) map_build(s->map_id, &s->map, &s->world);
    coll_build_bvh(&s->world);
    gameplay_reset(&s->gameplay, s->map.entity_defs, s->map.entity_count, s->map.spawn_pos, s->map.spawn_yaw);
    s->sim.play = &s->gameplay;
    s->sim.coll = &s->world;
    s->sim.grav = s->map.has_gravity ? &s->map.gravity : nullptr;
    s->sim.kin = s->map.kin.count ? &s->map.kin : nullptr;
    s->sim.spawn_pos = s->map.spawn_pos;
    s->sim.spawn_yaw = s->map.spawn_yaw;
    progress_apply(s);  // Cores found on earlier visits, warp gating (menus.cpp)
    trials_level_loaded(s);
    LOGI("map %s: %u pieces, %u collision triangles, %u gravity fields%s", current_map_name(s), s->map.count, s->world.count, s->map.has_gravity ? s->map.gravity.count : 0,
         s->world.dropped ? " (SOME DROPPED: raise COLL_MAX_TRIS)" : "");
}

static void on_load(GameMemory* memory, const EngineApi* engine) {
    g_engine = engine;
    log_set_sink(game_log_sink);
    core_set_assert_handler(game_assert_handler);
    g_memory = memory;
    GameState* s = get_state(memory);
    bool fresh = s->layout_version != GAME_STATE_LAYOUT;
    if (fresh) {
        if (s->layout_version != 0) LOGW("game state layout changed (%u -> %u); resetting state", s->layout_version, GAME_STATE_LAYOUT);
        init_state(s);
    }
    s->load_count += 1;
    // The map is code: rebuild it on every load so map edits hot reload too.
    build_world(s);
    if (fresh) {
        spawn_player(s);
        start_recording(s);
    }
    LOGI("game.dll loaded (load #%u, tick %llu, state %.1f MB)", s->load_count, (unsigned long long)s->ticks,
         (f64)sizeof(GameState) / (1024.0 * 1024.0));
}

static void apply_tuning(GameState* s, const char* file, const char* text, u64 len, const CfgBinding* b, u32 n) {
    if (s->tuning_capture) {  // the console is listing bindings
        for (u32 i = 0; i < n && s->tuning_capture_count < s->tuning_capture_cap; ++i) s->tuning_capture[s->tuning_capture_count++] = b[i];
        return;
    }
    CfgApplyResult r = cfg_apply(text, len, b, n);
    if (s->tuning_partial && !r.unknown_keys && !r.bad_values && !r.bad_lines) r.first_problem[0] = 0;
    s->tuning_events += 1;
    str_format(s->last_tuning_file, sizeof(s->last_tuning_file), "%s", file);
    if (r.first_problem[0]) {
        LOGW("tuning %s: %u applied; problem: %s", file, r.applied, r.first_problem);
        str_format(s->last_tuning_status, sizeof(s->last_tuning_status), "%u values, problem: %s", r.applied,
                   r.first_problem);
    } else {
        LOGI("tuning %s: %u values applied", file, r.applied);
        str_format(s->last_tuning_status, sizeof(s->last_tuning_status), "%u values", r.applied);
    }
}

static void on_tuning(GameMemory* memory, const char* file, const char* text, u64 len) {
    GameState* s = get_state(memory);
    if (strcmp(file, "scene.cfg") == 0) {
        SceneTuning* d = &s->scene;
        const CfgBinding b[] = {
            {"sun_yaw_deg", &d->sun_yaw_deg},     {"sun_pitch_deg", &d->sun_pitch_deg},
            {"sun_intensity", &d->sun_intensity}, {"ambient_intensity", &d->ambient_intensity},
            {"checker", &d->checker},
            {"atmosphere", &d->atmosphere},
            {"atmosphere_scale", &d->atmosphere_scale},
            {"bloom_strength", &d->bloom_strength},
            {"bloom_threshold", &d->bloom_threshold},
            {"exposure", &d->exposure},
        };
        apply_tuning(s, file, text, len, b, ARRAY_COUNT(b));
        s->cfg_bloom = d->bloom_strength;
        settings_apply(s);
    } else if (strcmp(file, "camera.cfg") == 0) {
        CameraTuning* c = &s->cam;
        const CfgBinding b[] = {
            {"fov_deg", &c->fov_deg},
            {"near_z", &c->near_z},
            {"mouse_sensitivity", &c->mouse_sensitivity},
            {"mouse_deg_per_count", &c->mouse_deg_per_count},
            {"fly_speed", &c->fly_speed},
            {"fly_fast_multiplier", &c->fly_fast_multiplier},
            {"fly_accel", &c->fly_accel},
            {"pad_look_deg_per_s", &c->pad_look_deg_per_s},
            {"pitch_limit_deg", &c->pitch_limit_deg},
            {"mouse_invert_y", &c->mouse_invert_y},
            {"pad_invert_y", &c->pad_invert_y},
            {"pad_look_exponent", &c->pad_look_exponent},
            {"fov_kick", &c->fov_kick},
            {"fov_kick_max", &c->fov_kick_max},
            {"gravity_indicator", &c->gravity_indicator},
            {"rumble", &c->rumble},
        };
        apply_tuning(s, file, text, len, b, ARRAY_COUNT(b));
        c->fov_deg = clampf(c->fov_deg, 60.0f, 140.0f);
        c->near_z = maxf(c->near_z, 0.001f);
        c->pitch_limit_deg = clampf(c->pitch_limit_deg, 0.0f, 89.9f);
        settings_camera_cfg_changed(s);  // a hand edit of camera.cfg wins over the saved settings
    } else if (strcmp(file, "movement.cfg") == 0) {
        MoveTuning* m = &s->move;
        const CfgBinding b[] = {
            {"tick_rate_hz", &m->tick_rate_hz},
            {"run_wish_speed", &m->run_wish_speed},
            {"crouch_wish_speed", &m->crouch_wish_speed},
            {"ground_accel", &m->ground_accel},
            {"ground_friction", &m->ground_friction},
            {"stop_speed", &m->stop_speed},
            {"air_accel", &m->air_accel},
            {"air_wish_speed_cap", &m->air_wish_speed_cap},
            {"default_gravity", &m->default_gravity},
            {"jump_velocity", &m->jump_velocity},
            {"jump_buffer_s", &m->jump_buffer_s},
            {"coyote_time_s", &m->coyote_time_s},
            {"walkable_slope_deg", &m->walkable_slope_deg},
            {"step_height", &m->step_height},
            {"slide_entry_speed", &m->slide_entry_speed},
            {"slide_friction", &m->slide_friction},
            {"capsule_height", &m->capsule_height},
            {"capsule_radius", &m->capsule_radius},
            {"capsule_crouch_height", &m->capsule_crouch_height},
            {"body_up_slew_rad_per_s", &m->body_up_slew_rad_per_s},
            {"slide_exit_speed", &m->slide_exit_speed},
            {"slide_accel", &m->slide_accel},
            {"eye_below_top", &m->eye_below_top},
            {"crouch_view_speed", &m->crouch_view_speed},
            {"ground_snap_distance", &m->ground_snap_distance},
            {"overbounce", &m->overbounce},
            {"collision_skin", &m->collision_skin},
            {"auto_hop", &m->auto_hop},
            {"wheel_jump", &m->wheel_jump},
            {"void_height", &m->void_height},
            {"snap_full_speed", &m->snap_full_speed},
            {"snap_zero_speed", &m->snap_zero_speed},
            {"void_time_s", &m->void_time_s},
            {"spin_duration", &m->spin_duration},
            {"spin_cooldown", &m->spin_cooldown},
            {"spin_boost", &m->spin_boost},
            {"pound_hang", &m->pound_hang},
            {"pound_speed", &m->pound_speed},
            {"pound_bounce", &m->pound_bounce},
            {"wallrun_time", &m->wallrun_time},
            {"wallrun_min_speed", &m->wallrun_min_speed},
            {"wallrun_gravity", &m->wallrun_gravity},
            {"wall_jump_out", &m->wall_jump_out},
            {"wall_jump_up", &m->wall_jump_up},
            {"mantle_reach", &m->mantle_reach},
        };
        apply_tuning(s, file, text, len, b, ARRAY_COUNT(b));
        m->capsule_radius = clampf(m->capsule_radius, 0.05f, 2.0f);
        m->capsule_height = maxf(m->capsule_height, 2.0f * m->capsule_radius);
        m->collision_skin = clampf(m->collision_skin, 0.0001f, 0.05f);
        m->overbounce = clampf(m->overbounce, 1.0f, 2.0f);
        s->cfg_body_slew = m->body_up_slew_rad_per_s;
        settings_apply(s);  // comfort settings scale some movement values
        // A recording is only exact with the tuning it started with.
        if (s->mode == MODE_PLAY) start_recording(s);
    } else if (strcmp(file, "powerups.cfg") == 0) {
        PowerTuning* t = &s->move.power;
        const CfgBinding b[] = {
            {"rocket_speed", &t->rocket_speed}, {"rocket_life", &t->rocket_life}, {"rocket_radius", &t->rocket_radius},
            {"blast_radius", &t->blast_radius}, {"blast_impulse", &t->blast_impulse}, {"blast_cooldown", &t->blast_cooldown},
            {"grapple_range", &t->grapple_range}, {"grapple_aim_slack", &t->grapple_aim_slack},
            {"grapple_min_length", &t->grapple_min_length}, {"grapple_reel_speed", &t->grapple_reel_speed},
            {"grapple_stiffness", &t->grapple_stiffness},
            {"skates_friction_scale", &t->skates_friction_scale}, {"skates_slide_friction_scale", &t->skates_slide_friction_scale},
            {"coil_charge_time", &t->coil_charge_time}, {"coil_charge_boost", &t->coil_charge_boost}, {"coil_hop_bonus", &t->coil_hop_bonus},
            {"hover_fuel", &t->hover_fuel}, {"hover_accel", &t->hover_accel}, {"hover_max_up", &t->hover_max_up},
            {"hover_refuel", &t->hover_refuel}, {"hover_air_accel_scale", &t->hover_air_accel_scale}, {"hover_delay", &t->hover_delay},
            {"phase_time", &t->phase_time},
            {"roll_friction", &t->roll_friction}, {"roll_accel", &t->roll_accel}, {"roll_wish_speed", &t->roll_wish_speed},
            {"roll_steer_cap", &t->roll_steer_cap}, {"roll_bounce", &t->roll_bounce}, {"roll_bounce_min", &t->roll_bounce_min},
            {"overdrive_time", &t->overdrive_time}, {"overdrive_speed_scale", &t->overdrive_speed_scale},
            {"overdrive_friction_scale", &t->overdrive_friction_scale}, {"overdrive_air_cap_scale", &t->overdrive_air_cap_scale},
            {"water_drag", &t->water_drag},
        };
        apply_tuning(s, file, text, len, b, ARRAY_COUNT(b));
        t->blast_radius = maxf(t->blast_radius, 0.1f);
        t->rocket_radius = clampf(t->rocket_radius, 0.02f, 1.0f);
        if (s->mode == MODE_PLAY) start_recording(s);  // replays carry this tuning (inside MoveTuning)
    } else {
        LOGW("tuning: no handler for %s", file);
    }
}

// ---------------------------------------------------------------------------------------------
// Tick

static f32 wrap_angle(f32 a) {
    while (a > PI32) a -= TAU32;
    while (a <= -PI32) a += TAU32;
    return a;
}

static void update_look(GameState* s, const TickInput* in, f32 dt) {
    const CameraTuning& c = s->cam;
    if (in->mouse_captured) {
        f32 rad_per_count = deg_to_rad(c.mouse_deg_per_count * c.mouse_sensitivity);
        s->look_yaw -= in->mouse_dx * rad_per_count;
        s->look_pitch -= in->mouse_dy * rad_per_count * (c.mouse_invert_y > 0.5f ? -1.0f : 1.0f);
    }
    s->pad_yaw_rate = s->pad_pitch_rate = 0.0f;
    if (in->pad.connected) {
        // Response curve: magnitude^exponent keeps the direction, so small deflections aim finely.
        vec2 st = in->pad.right_stick;
        f32 mag = length(st);
        f32 curved = mag > 0.0f ? std::pow(minf(mag, 1.0f), maxf(c.pad_look_exponent, 0.2f)) / mag : 0.0f;
        s->pad_yaw_rate = -st.x * curved * deg_to_rad(c.pad_look_deg_per_s);
        s->pad_pitch_rate = st.y * curved * deg_to_rad(c.pad_look_deg_per_s) * (c.pad_invert_y > 0.5f ? -1.0f : 1.0f);
        s->look_yaw += s->pad_yaw_rate * dt;
        s->look_pitch += s->pad_pitch_rate * dt;
    }
    f32 limit = deg_to_rad(c.pitch_limit_deg);
    s->look_pitch = clampf(s->look_pitch, -limit, limit);
    s->look_yaw = wrap_angle(s->look_yaw);
}

// Key bindings (settings menu): mouse buttons only count while the game has the mouse.
static bool vk_is_mouse(u32 vk) { return vk == 0x01 || vk == 0x02 || vk == 0x04 || vk == 0x05 || vk == 0x06; }
static bool action_down(const GameState* s, const TickInput* in, u32 a) {
    for (u32 k = 0; k < 2; ++k) {
        u32 vk = s->settings.binds[a][k];
        if (vk && vk < 256 && in->key_down[vk] && (!vk_is_mouse(vk) || in->mouse_captured)) return true;
    }
    return false;
}
static bool action_pressed(const GameState* s, const TickInput* in, u32 a) {
    for (u32 k = 0; k < 2; ++k) {
        u32 vk = s->settings.binds[a][k];
        if (vk && vk < 256 && in->key_pressed[vk] && (!vk_is_mouse(vk) || in->mouse_captured)) return true;
    }
    return false;
}

static PlayerCmd build_cmd(GameState* s, const TickInput* in) {
    PlayerCmd cmd = {};
    cmd.yaw = s->look_yaw;
    cmd.pitch = s->look_pitch;
    f32 fwd = 0, side = 0;
    if (action_down(s, in, ACT_FORWARD)) fwd += 1;
    if (action_down(s, in, ACT_BACK)) fwd -= 1;
    if (action_down(s, in, ACT_RIGHT)) side += 1;
    if (action_down(s, in, ACT_LEFT)) side -= 1;
    if (in->pad.connected) {
        fwd += in->pad.left_stick.y;
        side += in->pad.left_stick.x;
    }
    cmd.move_fwd = clampf(fwd, -1, 1);
    cmd.move_side = clampf(side, -1, 1);
    if (action_down(s, in, ACT_JUMP) || (in->pad.buttons & PAD_A)) cmd.buttons |= BTN_JUMP;
    if (action_down(s, in, ACT_CROUCH) || (in->pad.buttons & PAD_B)) cmd.buttons |= BTN_CROUCH;
    if (action_pressed(s, in, ACT_JUMP) || (in->pad.pressed & PAD_A)) cmd.pressed |= BTN_JUMP;
    if (s->move.wheel_jump > 0.5f && in->mouse_wheel != 0.0f && in->mouse_captured) cmd.pressed |= BTN_JUMP;
    if (action_pressed(s, in, ACT_CROUCH) || (in->pad.pressed & PAD_B)) cmd.pressed |= BTN_CROUCH;
    if (action_pressed(s, in, ACT_RESPAWN) || (in->pad.pressed & PAD_Y)) cmd.pressed |= BTN_RESPAWN;
    if (action_pressed(s, in, ACT_SPIN) || (in->pad.pressed & PAD_X)) cmd.pressed |= BTN_SPIN;
    if (action_pressed(s, in, ACT_POUND) || (in->pad.pressed & PAD_RIGHT_SHOULDER)) cmd.pressed |= BTN_POUND;
    // Powerup use: its binding (left mouse / F by default) or the right trigger.
    bool fire = action_down(s, in, ACT_USE) || in->pad.right_trigger > 0.5f;
    if (fire) cmd.buttons |= BTN_FIRE;
    if (fire && !s->fire_held) cmd.pressed |= BTN_FIRE;
    s->fire_held = fire;
    return cmd;
}

static void tick_noclip(GameState* s, const TickInput* in, f32 dt) {
    const CameraTuning& c = s->cam;
    quat rot = quat_axis_angle(V3(0, 1, 0), s->look_yaw) * quat_axis_angle(V3(1, 0, 0), s->look_pitch);
    vec3 forward = quat_rotate(rot, V3(0, 0, -1));
    vec3 right = quat_rotate(rot, V3(1, 0, 0));
    vec3 wish = V3(0, 0, 0);
    if (in->key_down['W']) wish += forward;
    if (in->key_down['S']) wish -= forward;
    if (in->key_down['D']) wish += right;
    if (in->key_down['A']) wish -= right;
    if (in->key_down[KEY_SPACE]) wish += V3(0, 1, 0);
    if (in->key_down[KEY_CONTROL] || in->key_down['C']) wish -= V3(0, 1, 0);
    if (in->pad.connected) {
        wish += forward * in->pad.left_stick.y + right * in->pad.left_stick.x;
        wish += V3(0, 1, 0) * (in->pad.right_trigger - in->pad.left_trigger);
    }
    f32 wish_len = length(wish);
    if (wish_len > 1.0f) wish = wish / wish_len;
    bool fast = in->key_down[KEY_SHIFT] || (in->pad.buttons & PAD_LEFT_THUMB);
    vec3 target = wish * (c.fly_speed * (fast ? c.fly_fast_multiplier : 1.0f));
    s->fly_vel = lerp(s->fly_vel, target, 1.0f - std::exp(-c.fly_accel * dt));
    s->eye += s->fly_vel * dt;
}

static void finish_playback(GameState* s, bool stopped_early) {
    char msg[200];
    if (stopped_early) {
        str_format(msg, sizeof(msg), "playback stopped at %.2f of %.2f s%s", s->pb.index * s->play.h.dt,
                   s->play.h.tick_count * s->play.h.dt, s->pb.mismatch_tick ? " (it had already DIVERGED)" : "");
    } else if (s->pb.mismatch_tick == 0 && (!s->pb.end_checked || s->pb.end_matches)) {
        str_format(msg, sizeof(msg), "replay EXACT: %u ticks (%.2f s), every check%s matched bit for bit", s->pb.index,
                   s->pb.index * s->play.h.dt, s->pb.end_checked ? " and the end state" : "");
    } else {
        str_format(msg, sizeof(msg), "replay DIVERGED: first mismatch at tick %u of %u%s", s->pb.mismatch_tick,
                   s->play.h.tick_count, s->pb.end_checked && !s->pb.end_matches ? ", end state differs" : "");
    }
    if (strstr(msg, "DIVERGED")) LOGW("%s", msg);
    set_replay_msg(s, msg);
    s->mode = MODE_PLAY;
    s->look_yaw = s->player.yaw;
    s->look_pitch = s->player.pitch;
    start_recording(s);
}

static void save_replay(GameState* s) {
    replay_set_end(&s->rec, &s->player);
    const void* parts[3] = {&s->rec.h, s->rec.cmds, s->rec.checks};
    u64 sizes[3] = {sizeof(ReplayHeader), (u64)s->rec.h.tick_count * sizeof(PlayerCmd),
                    (u64)s->rec.h.check_count * sizeof(vec3)};
    char msg[200];
    if (g_engine->write_file("last.rep", parts, sizes, 3)) {
        str_format(msg, sizeof(msg), "saved replays\\last.rep (%.2f s, %u ticks, %.1f KB)",
                   s->rec.h.tick_count * s->rec.h.dt, s->rec.h.tick_count,
                   (f64)replay_serialized_size(&s->rec) / 1024.0);
    } else {
        str_format(msg, sizeof(msg), "could not write replays\\last.rep");
    }
    set_replay_msg(s, msg);
}

// Seeks playback to 	arget ticks: back to the start, then re-simulate (deterministic).
static void replay_seek(GameState* s, u32 target) {
    if (target > s->play.h.tick_count) target = s->play.h.tick_count;
    s->pb = {};
    s->player = s->play.h.start;
    if (s->play.h.has_gameplay) memcpy(&s->gameplay, &s->play.h.gameplay, sizeof(GameplayState));
    while (s->pb.index < target && replay_step(&s->play, &s->pb, &s->player, &s->sim, nullptr)) {
    }
    s->eye = s->eye_prev = player_eye(&s->player);
}

static void begin_playback(GameState* s) {
    s->play_paused = false;
    s->play_speed = 1.0f;
    s->play_accum = 0.0f;
    if (s->play.h.map_id != s->map_id && s->play.h.map_id < MAP_COUNT) {
        s->map_id = s->play.h.map_id;
        build_world(s);
    }
    s->pb = {};
    s->player = s->play.h.start;
    if (s->play.h.has_gameplay) memcpy(&s->gameplay, &s->play.h.gameplay, sizeof(GameplayState));
    s->eye = s->eye_prev = player_eye(&s->player);
    s->mode = MODE_REPLAY;
    s->rec_on = false;
    char msg[200];
    str_format(msg, sizeof(msg), "playing %.2f s (%u ticks, build %s)", s->play.h.tick_count * s->play.h.dt,
               s->play.h.tick_count, s->play.h.build);
    set_replay_msg(s, msg);
    if (strcmp(s->play.h.build, build_tag()) != 0)
        LOGW("replay was made by build '%s', this is '%s': it may not be exact", s->play.h.build, build_tag());
}

// While airborne, when gravity turns the view frame (jumping into another field, onto a rail),
// keep looking where you were looking: re-express the old world-space look direction in the new
// frame. The horizon still rolls toward the new up, but the view does not swing around (owner
// feedback: the camera rotation felt bad). On the ground the view follows the surface as before,
// so walking around a planet still looks along the ground.
static void keep_look_direction(GameState* s, quat frame_before) {
    quat now = s->player.frame;
    bool airborne = !(s->player.flags & PF_GROUNDED);
    if (!airborne || dot(frame_before, now) > 0.9999999f || s->player.respawns != s->respawns_seen) {
        s->respawns_seen = s->player.respawns;
        return;
    }
    quat old_view = frame_before * quat_axis_angle(V3(0, 1, 0), s->look_yaw) * quat_axis_angle(V3(1, 0, 0), s->look_pitch);
    vec3 look = quat_rotate(old_view, V3(0, 0, -1));
    vec3 local = quat_rotate(quat_conjugate(now), look);
    f32 limit = deg_to_rad(s->cam.pitch_limit_deg);
    s->look_pitch = clampf(std::asin(clampf(local.y, -1.0f, 1.0f)), -limit, limit);
    if (absf(local.y) < 0.9999f) s->look_yaw = wrap_angle(std::atan2(-local.x, -local.z));
}

static void queue_sound(GameState* s, u32 sound, vec3 pos, f32 gain, f32 pitch) {
    GameState::PendingSound* best = &s->sfx[0];
    for (u32 i = 0; i < ARRAY_COUNT(s->sfx); ++i)
        if (s->sfx[i].id == 0 || s->sfx[i].age > best->age) best = &s->sfx[i];
    best->id = 1000 + (s->sfx_serial++ % 100000);
    best->sound = sound;
    best->pos = pos;
    best->gain = gain;
    best->pitch = pitch;
    best->age = 0.0f;
}

// Jump, landing (louder the harder you hit), footsteps by distance, and a chime on bunny hops.
static void movement_sound_events(GameState* s, f32 dt, f32 vup_before, bool grounded_before, u32 chain_before) {
    const PlayerState& p = s->player;
    u32 ev = s->gameplay.events;
    auto banner = [&](const char* text) {
        str_format(s->banner, sizeof(s->banner), "%s", text);
        s->banner_time = 2.0f;
    };
    vec3 head = p.pos + p.up * p.eye;
    if (ev & EV_SHARD) queue_sound(s, SOUND_PICKUP, head, 0.45f, 1.0f + 0.03f * (f32)(s->gameplay.shards % 8));
    if (ev & EV_CORE) {
        queue_sound(s, SOUND_CORE, head, 0.7f, 1.0f);
        banner("CORE GET!");
        LOGI("core collected (%u/%u)", s->gameplay.cores, s->gameplay.cores_total);
    }
    if (ev & EV_HEALTHUP) {
        queue_sound(s, SOUND_CORE, head, 0.5f, 1.5f);
        banner("HEALTH UP: 6 pips");
    }
    if (ev & EV_CHECKPOINT) {
        queue_sound(s, SOUND_CHECKPOINT, head, 0.5f, 1.0f);
        banner("CHECKPOINT");
    }
    if (ev & EV_LAUNCH) queue_sound(s, SOUND_LAUNCH, p.pos, 0.6f, 1.0f);
    if (ev & EV_STOMP) {
        queue_sound(s, SOUND_LAND, p.pos, 0.8f, 1.5f);
        queue_sound(s, SOUND_PICKUP, head, 0.3f, 0.7f);
    }
    if (ev & EV_STUN) queue_sound(s, SOUND_HURT, head, 0.35f, 1.9f);
    if (s->gameplay.trial.events & TRIAL_EV_START) queue_sound(s, SOUND_CHECKPOINT, head, 0.4f, 1.6f);
    if (s->gameplay.trial.events & TRIAL_EV_FINISH) queue_sound(s, SOUND_CORE, head, 0.8f, 1.1f);
    for (u32 i = 0; i < s->gameplay.bosses.count; ++i) {
        const BossState* b = &s->gameplay.bosses.bosses[i];
        u32 be = b->events;
        if (!be) continue;
        if (be & BEV_TELL) queue_sound(s, SOUND_CHECKPOINT, b->pos, 0.8f, 0.5f);
        if (be & BEV_ATTACK) queue_sound(s, SOUND_LAUNCH, b->pos, 0.7f, 0.6f);
        if (be & BEV_FLIP) {
            queue_sound(s, SOUND_LAUNCH, head, 0.7f, 0.4f);
            banner("GRAVITY FLIP!");
        }
        if (be & BEV_DEFLECT) queue_sound(s, SOUND_PICKUP, head, 0.5f, 0.6f);
        if (be & BEV_HIT) queue_sound(s, SOUND_LAND, b->pos, 1.0f, 0.5f);
        if (be & BEV_PHASE) {
            char text[64];
            str_format(text, sizeof(text), "%s: PHASE %u", boss_display_name(b->kind), b->phase);
            banner(text);
        }
        if (be & BEV_DEFEATED) {
            queue_sound(s, SOUND_CORE, head, 0.8f, 0.8f);
            char text[64];
            str_format(text, sizeof(text), "%s DEFEATED", boss_display_name(b->kind));
            banner(text);
            LOGI("boss defeated: %s", boss_display_name(b->kind));
        }
    }
    if ((ev & (EV_HURT | EV_FELL)) && g_engine->rumble) g_engine->rumble(0.8f * s->cam.rumble, 0.6f * s->cam.rumble, 0.25f);
    if ((ev & EV_STOMP) && g_engine->rumble) g_engine->rumble(0.3f * s->cam.rumble, 0.5f * s->cam.rumble, 0.1f);
    if (ev & EV_HURT) {
        queue_sound(s, SOUND_HURT, head, 0.6f, 1.0f);
        banner("OUCH");
    }
    if (ev & EV_FELL) {
        queue_sound(s, SOUND_HURT, head, 0.5f, 0.8f);
        banner("FELL INTO THE VOID: -1 pip");
    }
    if (ev & EV_DOWN) {
        banner("DOWN! Back to the checkpoint");
        LOGI("down: health ran out (deaths %u)", s->gameplay.deaths);
    }
    if (s->dbg.respawned) return;
    if (s->dbg.jumped) queue_sound(s, SOUND_JUMP, p.pos, 0.5f, 0.95f + 0.02f * (f32)(p.jumps % 5));
    if (s->dbg.spun) queue_sound(s, SOUND_LAUNCH, p.pos + p.up, 0.35f, 2.2f);
    if (s->dbg.wall_jumped) queue_sound(s, SOUND_JUMP, p.pos, 0.55f, 1.25f);
    if (s->dbg.mantled) queue_sound(s, SOUND_STEP, p.pos, 0.5f, 0.8f);
    if (s->dbg.pound_landed) {
        queue_sound(s, SOUND_LAND, p.pos, 1.0f, 0.7f);
        if (g_engine->rumble) g_engine->rumble(0.9f * s->cam.rumble, 0.3f * s->cam.rumble, 0.18f);
    }
    if (s->dbg.jumped && s->hop_chain > chain_before && chain_before > 0 && s->last_hop_gain > 0.0f)
        queue_sound(s, SOUND_HOP, p.pos + p.up * 1.0f, 0.22f, 1.0f + 0.04f * (f32)(s->hop_chain < 10 ? s->hop_chain : 10));
    if (s->dbg.landed && !grounded_before) {
        f32 impact = -vup_before;
        if (impact > 1.5f) {
            f32 g = clampf(impact / 14.0f, 0.15f, 1.0f);
            queue_sound(s, SOUND_LAND, p.pos, g, 1.1f - 0.2f * g);
            if (g > 0.4f && g_engine->rumble) g_engine->rumble(0.5f * g * s->cam.rumble, 0.2f * g * s->cam.rumble, 0.12f);
        }
        s->step_dist = 0.0f;
    }
    f32 speed = length(reject_from(p.vel, p.ground_normal));
    if ((p.flags & PF_GROUNDED) && !(p.flags & PF_SLIDING) && speed > 1.0f) {
        s->step_dist += speed * dt;
        f32 stride = (p.flags & PF_CROUCHED) ? 1.2f : 2.0f;
        if (s->step_dist >= stride) {
            s->step_dist -= stride;
            s->step_count += 1;
            queue_sound(s, SOUND_STEP, p.pos, 0.3f * minf(speed / 8.0f, 1.2f), (s->step_count & 1) ? 0.92f : 1.06f);
        }
    }
}

// Pending one-shots plus the wind and slide loops, into this frame's audio scene.
static void add_movement_sounds(GameState* s, const FrameInput* in, RenderFrame* out) {
    const PlayerState& p = s->player;
    for (u32 i = 0; i < ARRAY_COUNT(s->sfx); ++i) {
        GameState::PendingSound* q = &s->sfx[i];
        if (q->id == 0) continue;
        q->age += in->frame_dt;
        if (q->age > 0.08f) {  // long enough for the mixer to pick it up; it then plays to the end
            q->id = 0;
            continue;
        }
        if (out->emitter_count >= RENDER_MAX_EMITTERS) break;
        SoundEmitter* e = &out->emitters[out->emitter_count++];
        e->id = q->id;
        e->sound = q->sound;
        e->pos = q->pos;
        e->vel = V3(0, 0, 0);
        e->gain = q->gain;
        e->pitch = q->pitch;
    }
    if (s->mode == MODE_NOCLIP) return;
    f32 speed = length(p.vel);
    bool air = !(p.flags & PF_GROUNDED);
    f32 wind_target = clampf((speed - 6.0f) / 24.0f, 0.0f, 1.0f) * 0.7f + (air ? 0.08f : 0.0f);
    f32 slide_target = (p.flags & PF_SLIDING) ? 0.45f * clampf(speed / 12.0f, 0.3f, 1.3f) : 0.0f;
    f32 k = 1.0f - std::exp(-in->frame_dt * 8.0f);
    s->wind_gain += (wind_target - s->wind_gain) * k;
    s->slide_gain += (slide_target - s->slide_gain) * k;
    vec3 eye = lerp(s->eye_prev, s->eye, in->alpha);
    vec3 dir = speed > 0.5f ? p.vel / speed : quat_rotate(p.frame, V3(0, 0, -1));
    if (s->wind_gain > 0.002f && out->emitter_count < RENDER_MAX_EMITTERS) {
        SoundEmitter* e = &out->emitters[out->emitter_count++];
        *e = {50, SOUND_WIND, eye + dir * 3.0f, p.vel, s->wind_gain, 0.8f + minf(speed, 60.0f) / 40.0f};
    }
    if (s->slide_gain > 0.002f && out->emitter_count < RENDER_MAX_EMITTERS) {
        SoundEmitter* e = &out->emitters[out->emitter_count++];
        *e = {51, SOUND_SLIDE, p.pos, p.vel, s->slide_gain, 0.8f + minf(speed, 30.0f) / 30.0f};
    }
}

#include "game/powerups_view.cpp"
#include "game/menus.cpp"
#include "game/console.cpp"

static void tick(GameMemory* memory, const TickInput* in_raw) {
    GameState* s = get_state(memory);
    // The console swallows the keyboard and mouse while it is open.
    static TickInput blank;
    const TickInput* in = in_raw;
    if (console_tick(memory, s, &s->console, in_raw) || s->console_key) {
        blank = *in_raw;
        memset(blank.key_down, 0, sizeof(blank.key_down));
        memset(blank.key_pressed, 0, sizeof(blank.key_pressed));
        memset(blank.key_released, 0, sizeof(blank.key_released));
        blank.mouse_dx = blank.mouse_dy = blank.mouse_wheel = 0.0f;
        if (s->console_key) {
            blank.key_pressed[s->console_key] = 1;
            s->console_key = 0;
        }
        in = &blank;
    }
    if (s->god) s->gameplay.invulnerable = maxf(s->gameplay.invulnerable, 0.5f);
    f32 dt = in->dt;
    s->ticks += 1;
    if (dt != s->tick_dt) {
        s->tick_dt = dt;
        if (s->mode == MODE_PLAY) start_recording(s);  // a recording has one tick length
    }
    s->eye_prev = s->eye;
    if (menus_tick(s, in)) return;  // a menu is up: it gets the keys, the world stays still

    // Game hotkeys.
    if (in->key_pressed[KEY_F4]) s->overlay = !s->overlay;
    // Boss arenas: keys 1-6 warp to the checkpoint nearest each boss (restarts the recording).
    if (s->map_id == MAP_BOSSES && s->mode == MODE_PLAY) {
        for (u32 k = 0; k < 6 && k < s->gameplay.bosses.count; ++k) {
            if (!in->key_pressed['1' + k]) continue;
            const BossState* b = &s->gameplay.bosses.bosses[k];
            i32 best = -1;
            f32 best_d = 1e30f;
            for (u32 i = 0; i < MAX_ENTITIES; ++i) {
                if (!s->gameplay.entities.alive[i] || s->gameplay.entities.items[i].type != ENT_CHECKPOINT) continue;
                f32 d = length(s->gameplay.entities.items[i].pos - b->home);
                if (d < best_d) {
                    best_d = d;
                    best = (i32)i;
                }
            }
            if (best < 0) break;
            const Entity* cp = &s->gameplay.entities.items[best];
            s->gameplay.checkpoint_index = best;
            s->gameplay.checkpoint_pos = cp->pos + cp->dir * 0.05f;
            player_spawn(&s->player, s->gameplay.checkpoint_pos, s->player.yaw, &s->move);
            s->look_pitch = 0;
            s->eye = s->eye_prev = player_eye(&s->player);
            start_recording(s);
            LOGI("warped to the %s arena", boss_display_name(b->kind));
        }
    }
    if (in->key_pressed['M'] && s->mode != MODE_REPLAY) {
        // M: the next level in levels.txt, then the test maps, then back to the first level.
        load_level_list(s);
        if (s->map_id == MAP_GARDEN && s->level_index + 1 < s->level_count) {
            s->level_index += 1;
        } else {
            s->map_id = (s->map_id + 1) % MAP_COUNT;
            s->level_index = 0;
        }
        build_world(s);
        s->mode = MODE_PLAY;
        spawn_player(s);
        start_recording(s);
        LOGI("switched to %s", current_map_name(s));
    }
    if (in->key_pressed['N'] && s->mode != MODE_REPLAY) {
        if (s->mode == MODE_NOCLIP) {
            // Drop the player where the fly camera is.
            s->player.pos = s->eye - s->player.up * s->player.eye;
            s->player.vel = s->fly_vel;
            s->player.flags &= ~(PF_GROUNDED | PF_SLIDING);
            s->mode = MODE_PLAY;
            start_recording(s);
            LOGI("noclip off at %.2f %.2f %.2f", s->player.pos.x, s->player.pos.y, s->player.pos.z);
        } else {
            s->mode = MODE_NOCLIP;
            s->fly_vel = s->player.vel;
            s->rec_on = false;
            LOGI("noclip on");
        }
    }
    if (in->key_pressed[KEY_F7] && s->mode == MODE_PLAY && s->rec_on) save_replay(s);
    if (in->key_pressed[KEY_F9]) {
        if (s->mode == MODE_REPLAY) {
            finish_playback(s, true);
        } else if (in->key_down[KEY_SHIFT]) {
            u64 cap = 0;
            u8* buf = scratch_area(memory, &cap);
            u64 size = g_engine->read_file("last.rep", buf, cap);
            char why[160];
            if (!size) {
                set_replay_msg(s, "no replays\\last.rep to play (F7 saves one)");
            } else if (!replay_load(&s->play, buf, size, why, sizeof(why))) {
                char msg[200];
                str_format(msg, sizeof(msg), "replays\\last.rep unusable: %s", why);
                set_replay_msg(s, msg);
            } else {
                begin_playback(s);
            }
        } else if (s->mode == MODE_PLAY && s->rec.h.tick_count > 0) {
            replay_set_end(&s->rec, &s->player);
            memcpy(&s->play.h, &s->rec.h, sizeof(ReplayHeader));
            memcpy(s->play.cmds, s->rec.cmds, (u64)s->rec.h.tick_count * sizeof(PlayerCmd));
            memcpy(s->play.checks, s->rec.checks, (u64)s->rec.h.check_count * sizeof(vec3));
            begin_playback(s);
        }
    }

    f32 vup_before = dot(s->player.vel, s->player.up);
    bool grounded_before = (s->player.flags & PF_GROUNDED) != 0;
    u32 chain_before = s->hop_chain;
    if (s->mode == MODE_REPLAY) {
        // Replay scrubber: Space pause, Left/Right -/+2 s, Up/Down speed, , and . step while paused.
        const u32 KEY_LEFT = 0x25, KEY_UP = 0x26, KEY_RIGHT = 0x27, KEY_DOWN = 0x28, KEY_COMMA = 0xBC, KEY_PERIOD = 0xBE;
        if (in->key_pressed[KEY_SPACE]) s->play_paused = !s->play_paused;
        if (in->key_pressed[KEY_UP]) s->play_speed = minf(s->play_speed * 2.0f, 8.0f);
        if (in->key_pressed[KEY_DOWN]) s->play_speed = maxf(s->play_speed * 0.5f, 0.25f);
        i64 two_s = (i64)(2.0f / s->play.h.dt);
        i64 target = -1;
        if (in->key_pressed[KEY_LEFT]) target = (i64)s->pb.index - two_s;
        if (in->key_pressed[KEY_RIGHT]) target = (i64)s->pb.index + two_s;
        if (s->play_paused && in->key_pressed[KEY_COMMA]) target = (i64)s->pb.index - 1;
        u32 steps = 0;
        if (target >= 0 || in->key_pressed[KEY_LEFT]) {
            replay_seek(s, (u32)(target < 0 ? 0 : target));
        } else if (s->play_paused) {
            steps = in->key_pressed[KEY_PERIOD] ? 1u : 0u;
        } else {
            s->play_accum += s->play_speed;
            steps = (u32)s->play_accum;
            s->play_accum -= (f32)steps;
        }
        for (u32 k = 0; k < steps && s->mode == MODE_REPLAY; ++k) {
            if (!replay_step(&s->play, &s->pb, &s->player, &s->sim, &s->dbg) || s->pb.index >= s->play.h.tick_count)
                finish_playback(s, false);
        }
    } else if (s->mode == MODE_NOCLIP) {
        update_look(s, in, dt);
        tick_noclip(s, in, dt);
    } else {
        update_look(s, in, dt);
        PlayerCmd cmd = build_cmd(s, in);
        bool was_grounded = (s->player.flags & PF_GROUNDED) != 0;
        quat frame_before = s->player.frame;
        sim_step(&s->player, &cmd, &s->move, &s->sim, dt, &s->dbg);
        keep_look_direction(s, frame_before);
        if (s->dbg.respawned) {
            s->look_yaw = s->player.yaw;
            s->look_pitch = s->player.pitch;
            s->max_speed = 0;
            LOGI("respawn (%s)", (cmd.pressed & BTN_RESPAWN) ? "R" : "fell into the void");
            start_recording(s);
        } else if (s->rec_on && !replay_add(&s->rec, &cmd, &s->player)) {
            LOGI("replay buffer full (%u ticks); recording restarts", REPLAY_MAX_TICKS);
            start_recording(s);
        }
        // Hop stats: a hop is a jump on the tick right after landing (no friction lost). The
        // gain is the speed difference between consecutive take-offs in a chain of hops.
        if (s->dbg.landed) s->landed_tick = s->player.ticks;
        if (s->dbg.jumped) {
            f32 sp = player_tangent_speed(&s->player);
            bool hop = was_grounded && s->player.ticks - s->landed_tick <= 1 && s->hop_chain > 0;
            s->last_hop_gain = hop ? sp - s->last_takeoff_speed : 0.0f;
            s->hop_chain = hop ? s->hop_chain + 1 : 1;
            s->last_takeoff_speed = sp;
        } else if ((s->player.flags & PF_GROUNDED) && s->player.ticks - s->landed_tick > 1) {
            s->hop_chain = 0;
        }
    }
    if (s->mode != MODE_NOCLIP) s->eye = player_eye(&s->player);
    if (s->mode != MODE_NOCLIP) movement_sound_events(s, dt, vup_before, grounded_before, chain_before);
    if (s->mode != MODE_NOCLIP) power_sound_events(s);
    if (s->mode == MODE_PLAY) trials_after_tick(s, dt);
    progress_tick(s, dt);  // Cores into the save slot, warps, the trip back to the hub

    f32 speed = player_tangent_speed(&s->player);
    if (speed > s->max_speed) s->max_speed = speed;
    if (s->ticks % 20 == 0) s->speed_hist[s->speed_hist_pos++ % ARRAY_COUNT(s->speed_hist)] = speed;
    u32 ref_ticks = (u32)(0.1f / dt + 0.5f);
    if (s->ticks - s->speed_ref_tick >= ref_ticks) {
        s->speed_ref = speed;
        s->speed_ref_tick = (u32)s->ticks;
    }

    // A gameplay snapshot every 5 seconds of simulation, for the session log.
    u64 ticks_per_5s = (u64)(5.0f / dt + 0.5f);
    if (ticks_per_5s && s->ticks % ticks_per_5s == 0) {
        const PlayerState& p = s->player;
        LOGI("game: tick %llu  %s  pos %.2f %.2f %.2f  speed %.2f m/s (max %.2f)  vy %.2f  %s%s%s  jumps %u  rec %.1f s",
             (unsigned long long)s->ticks, s->mode == MODE_NOCLIP ? "noclip" : s->mode == MODE_REPLAY ? "replay" : "play",
             p.pos.x, p.pos.y, p.pos.z, speed, s->max_speed, dot(p.vel, p.up),
             (p.flags & PF_GROUNDED) ? "ground" : "air", (p.flags & PF_CROUCHED) ? " crouch" : "",
             (p.flags & PF_SLIDING) ? " slide" : "", p.jumps, s->rec.h.tick_count * s->rec.h.dt);
    }
}

// ---------------------------------------------------------------------------------------------
// Frame

static const char* state_name(const PlayerState* p) {
    if (p->flags & PF_SLIDING) return "SLIDE";
    bool g = (p->flags & PF_GROUNDED) != 0, c = (p->flags & PF_CROUCHED) != 0;
    if (g) return c ? "CROUCH" : "GROUND";
    return c ? "AIR (crouched)" : "AIR";
}

// Placeholder 3D sounds so the HRTF and Doppler can be heard (M3 audio):
//   - a buzzing "comet" orbiting 12 m around a point 28 m ahead of spawn at 40 m/s: stand
//     outside its orbit and its pitch rises as it comes toward you and drops as it leaves;
//   - a beeping beacon to the right of spawn, still, for judging direction (turn, flip gravity);
//   - a hum on every moving platform, carrying its velocity.
static void add_emitter(RenderFrame* out, u32 id, u32 sound, vec3 pos, vec3 vel, f32 gain) {
    if (out->emitter_count >= RENDER_MAX_EMITTERS) return;
    SoundEmitter* e = &out->emitters[out->emitter_count++];
    e->id = id;
    e->sound = sound;
    e->pos = pos;
    e->vel = vel;
    e->gain = gain;
    e->pitch = 1.0f;
}

static void add_marker(RenderFrame* out, vec3 pos, f32 radius, vec3 color) {
    if (out->mesh_count >= RENDER_MAX_MESHES) return;
    DrawMesh* d = &out->meshes[out->mesh_count++];
    d->mesh = MESH_SPHERE;
    d->model = mat4_trs(pos, quat_identity(), V3(radius, radius, radius));
    d->color = V4(color, 0.0f);
}

static void add_test_sounds(GameState* s, f32 alpha, RenderFrame* out) {
    const PlayerState& p = s->player;
    out->listener_vel = s->mode == MODE_NOCLIP ? s->fly_vel : p.vel;

    f64 t = ((f64)s->ticks + (f64)alpha) * (f64)s->tick_dt;
    vec3 fwd = V3(-std::sin(s->map.spawn_yaw), 0, -std::cos(s->map.spawn_yaw));
    vec3 right = V3(std::cos(s->map.spawn_yaw), 0, -std::sin(s->map.spawn_yaw));
    vec3 up = V3(0, 1, 0);

    const f32 radius = 12.0f, speed = 40.0f;
    f32 w = speed / radius;
    f32 ang = (f32)std::fmod((f64)w * t, 6.283185307179586);
    vec3 center = s->map.spawn_pos + fwd * 28.0f + up * 6.0f;
    vec3 radial = right * std::cos(ang) + fwd * std::sin(ang);
    vec3 tangent = right * -std::sin(ang) + fwd * std::cos(ang);
    vec3 comet = center + radial * radius;
    add_emitter(out, 1, SOUND_WHINE, comet, tangent * speed, 1.0f);
    add_marker(out, comet, 0.45f, V3(1.0f, 0.45f, 0.15f));

    vec3 beacon = s->map.spawn_pos + right * 7.0f + fwd * 3.0f + up * 1.5f;
    add_emitter(out, 2, SOUND_BEACON, beacon, V3(0, 0, 0), 0.8f);
    add_marker(out, beacon, 0.25f, V3(0.3f, 1.0f, 0.5f));

    for (u32 i = 0; i < s->map.kin.count; ++i) {
        const KinBody* k = &s->map.kin.b[i];
        add_emitter(out, 100 + i, SOUND_HUM, k->pos, k->lin_vel, 0.7f);
    }
}

#include "game/bosses_draw.cpp"

// Live level editing: when the level's .pak changes on disk (re-exported from Blender and
// re-baked), reload it in place. The player keeps position and velocity.
static void poll_level_reload(GameState* s, f32 frame_dt) {
    if (!level_path(s) || !g_engine->asset_time || s->mode == MODE_REPLAY) return;
    s->level_poll += frame_dt;
    if (s->level_poll < 0.25f) return;
    s->level_poll = 0.0f;
    u64 t = g_engine->asset_time(level_path(s));
    if (!t || t == s->level_time) return;
    PlayerState keep = s->player;
    // Keep the run's progress across a live edit: what was collected stays collected, and
    // health and the checkpoint carry over. Entities match by type and position.
    static Entity old_defs[MAX_ENTITIES];
    static GameplayState old_play;
    u32 old_count = s->map.entity_count < MAX_ENTITIES ? s->map.entity_count : MAX_ENTITIES;
    memcpy(old_defs, s->map.entity_defs, sizeof(Entity) * old_count);
    old_play = s->gameplay;
    build_world(s);
    s->player = keep;
    GameplayState* g = &s->gameplay;
    for (u32 i = 0; i < MAX_ENTITIES; ++i) {
        if (!g->entities.alive[i]) continue;
        const Entity& e = g->entities.items[i];
        if (e.type != ENT_SHARD && e.type != ENT_CORE && e.type != ENT_HEALTHUP) continue;
        bool existed = false, still_there = false;
        for (u32 j = 0; j < old_count && !existed; ++j)
            existed = old_defs[j].type == e.type && length(old_defs[j].pos - e.pos) < 0.3f;
        for (u32 j = 0; existed && j < MAX_ENTITIES && !still_there; ++j)
            still_there = old_play.entities.alive[j] && old_play.entities.items[j].type == e.type &&
                          length(old_play.entities.items[j].pos - e.pos) < 0.3f;
        if (!existed || still_there) continue;
        g->entities.alive[i] = 0;  // collected before the edit
        g->entities.live -= 1;
        if (e.type == ENT_SHARD) g->shards += 1;
        if (e.type == ENT_CORE) g->cores += 1;
    }
    g->health = old_play.health;
    g->max_health = old_play.max_health;
    g->deaths = old_play.deaths;
    g->checkpoint_pos = old_play.checkpoint_pos;
    g->checkpoint_yaw = old_play.checkpoint_yaw;
    g->checkpoint_index = -1;
    g->power = old_play.power;  // keep the equipped powerup; entity indices changed, so drop the rope
    g->power.grappling = 0;
    s->player.ground_body = -1;
    s->player.flags &= ~PF_GROUNDED;
    if (s->mode == MODE_PLAY) start_recording(s);
    LOGI("level reloaded (re-baked on disk)");
}

static void frame(GameMemory* memory, const FrameInput* in, RenderFrame* out) {
    GameState* s = get_state(memory);
    menus_frame_begin(s, in, out);
    poll_level_reload(s, in->frame_dt);
    const EngineApi* e = g_engine;
    f32 a = in->alpha;
    const PlayerState& p = s->player;

    out->camera_pos = lerp(s->eye_prev, s->eye, a);
    f32 limit = deg_to_rad(s->cam.pitch_limit_deg);
    out->camera_basis = s->mode == MODE_NOCLIP ? quat_identity() : p.frame;
    if (s->mode == MODE_REPLAY) {
        out->camera_yaw = p.yaw;
        out->camera_pitch = p.pitch;
        out->look_rad_per_count = 0;  // the replay owns the view
    } else {
        // The latest tick's aim plus stick look extrapolated since then; the engine adds mouse
        // motion newer than the tick right before it records the view (late latch).
        f32 since_tick = a * s->tick_dt;
        out->camera_yaw = s->look_yaw + s->pad_yaw_rate * since_tick;
        out->camera_pitch = clampf(s->look_pitch + s->pad_pitch_rate * since_tick, -limit, limit);
        out->look_rad_per_count = deg_to_rad(s->cam.mouse_deg_per_count * s->cam.mouse_sensitivity);
    }
    out->pitch_limit_rad = limit;
    out->camera_rot = out->camera_basis * quat_axis_angle(V3(0, 1, 0), out->camera_yaw) *
                      quat_axis_angle(V3(1, 0, 0), out->camera_pitch);
    {
        // Optional speed FOV kick (comfort option, off by default).
        f32 sp = player_tangent_speed(&s->player);
        f32 kick = clampf((sp - 10.0f) * s->cam.fov_kick, 0.0f, s->cam.fov_kick_max);
        s->fov_now += (kick - s->fov_now) * minf(in->frame_dt * 6.0f, 1.0f);
        out->fov_x_deg = minf(s->cam.fov_deg + s->fov_now, 150.0f);
        out->look_pitch_sign = s->cam.mouse_invert_y > 0.5f ? -1.0f : 1.0f;
    }
    out->near_z = s->cam.near_z;
    const SceneTuning& sc = s->scene;
    f32 sy = deg_to_rad(sc.sun_yaw_deg), sp = deg_to_rad(sc.sun_pitch_deg);
    out->sun_dir = V3(std::cos(sp) * std::sin(sy), std::sin(sp), std::cos(sp) * std::cos(sy));
    out->sun_color = V3(1.0f, 0.95f, 0.85f) * sc.sun_intensity;
    out->ambient_color = V3(0.35f, 0.42f, 0.6f) * sc.ambient_intensity;
    out->clear_color = V3(0.015f, 0.018f, 0.035f);
    out->bloom_strength = sc.bloom_strength;
    out->bloom_threshold = sc.bloom_threshold;
    out->exposure = sc.exposure;

    out->mesh_count = 0;
    for (u32 i = 0; s->map.level_mesh != MESH_INVALID && i < s->map.submesh_count && out->mesh_count < RENDER_MAX_MESHES; ++i) {
        const PakSubmesh* sm = &s->map.submeshes[i];
        DrawMesh* d = &out->meshes[out->mesh_count++];
        d->mesh = s->map.level_mesh;
        d->first_index = sm->first_index;
        d->index_count = sm->index_count;
        d->model = mat4_identity();
        d->color = power_surface_color(s, sm->flags, V4(sm->color[0], sm->color[1], sm->color[2], sm->color[3] * sc.checker));
    }
    for (u32 i = 0; i < s->map.count && out->mesh_count < RENDER_MAX_MESHES; ++i) {
        const MapBox* b = &s->map.boxes[i];
        DrawMesh* d = &out->meshes[out->mesh_count++];
        d->mesh = b->mesh;
        d->model = mat4_trs(b->center, b->rot, b->mesh == MESH_CUBE ? b->half * 2.0f : b->half);
        if (b->kin >= 0 && (u32)b->kin < s->map.kin.count) {
            const KinBody* k = &s->map.kin.b[b->kin];
            d->model = mat4_trs(k->pos, k->rot, b->half * 2.0f);
        }
        vec4 c = power_surface_color(s, b->coll_flags, test_map_color(b, &s->move));
        c.w *= sc.checker;
        d->color = c;
        if (b->mesh == MESH_SPHERE && sc.atmosphere > 0.0f && out->mesh_count < RENDER_MAX_MESHES) {
            DrawMesh* atmo = &out->meshes[out->mesh_count++];
            atmo->mesh = MESH_ATMOSPHERE;
            atmo->model = mat4_trs(b->center, b->rot, b->half * sc.atmosphere_scale);
            vec3 tint = lerp(V3(b->color.x, b->color.y, b->color.z), V3(0.55f, 0.75f, 1.0f), 0.5f);
            atmo->color = V4(tint, sc.atmosphere);
        }
    }

    add_test_sounds(s, a, out);
    add_movement_sounds(s, in, out);
    if (s->mode != MODE_NOCLIP) power_loop_sounds(s, in, out);

    // Gameplay entities (placeholder shapes; the art pass replaces them).
    {
        f32 t = (f32)((f64)s->ticks * (f64)s->tick_dt);
        const GameplayState& g = s->gameplay;
        for (u32 i = 0; i < MAX_ENTITIES && out->mesh_count + 3 < RENDER_MAX_MESHES; ++i) {
            if (!g.entities.alive[i]) continue;
            const Entity& en = g.entities.items[i];
            quat up_rot = quat_from_to(V3(0, 1, 0), en.dir);
            DrawMesh* d = &out->meshes[out->mesh_count++];
            switch (en.type) {
                case ENT_SHARD: {
                    quat spin = up_rot * quat_axis_angle(V3(0, 1, 0), t * 2.5f + (f32)i) * quat_axis_angle(V3(1, 0, 0), 0.785f);
                    d->mesh = MESH_CUBE;
                    d->model = mat4_trs(en.pos + en.dir * (0.1f * std::sin(t * 3.0f + (f32)i)), spin, V3(0.32f, 0.32f, 0.32f));
                    d->color = V4(1.6f, 1.3f, 0.3f, 0);  // above 1: it blooms
                    break;
                }
                case ENT_CORE: {
                    d->mesh = MESH_SPHERE;
                    vec3 at = en.pos + en.dir * (0.25f * std::sin(t * 1.5f));
                    d->model = mat4_trs(at, quat_identity(), V3(0.55f, 0.55f, 0.55f));
                    bool found_before = en.state == CORE_SAVED;  // a ghost: collected on an earlier visit
                    d->color = found_before ? V4(0.45f, 0.5f, 0.75f, 0) : V4(2.2f, 1.7f, 0.5f, 0);
                    DrawMesh* glow = &out->meshes[out->mesh_count++];
                    glow->mesh = MESH_ATMOSPHERE;
                    glow->model = mat4_trs(at, quat_identity(), V3(1.1f, 1.1f, 1.1f));
                    glow->color = found_before ? V4(0.4f, 0.5f, 0.9f, 0.7f) : V4(1.0f, 0.8f, 0.3f, 2.0f);
                    break;
                }
                case ENT_HEALTHUP: {
                    d->mesh = MESH_CUBE;
                    d->model = mat4_trs(en.pos, up_rot * quat_axis_angle(V3(0, 1, 0), t * 1.5f), V3(0.45f, 0.45f, 0.45f));
                    d->color = V4(1.6f, 0.4f, 0.9f, 0);
                    break;
                }
                case ENT_CHECKPOINT: {
                    bool active = g.checkpoint_index == (i32)i;
                    d->mesh = MESH_CUBE;
                    d->model = mat4_trs(en.pos + en.dir * 0.8f, up_rot, V3(0.12f, 1.6f, 0.12f));
                    d->color = V4(0.7f, 0.7f, 0.75f, 0);
                    DrawMesh* flag = &out->meshes[out->mesh_count++];
                    flag->mesh = MESH_SPHERE;
                    flag->model = mat4_trs(en.pos + en.dir * 1.7f, quat_identity(), V3(0.28f, 0.28f, 0.28f));
                    flag->color = active ? V4(0.4f, 2.0f, 0.6f, 0) : V4(0.5f, 0.5f, 0.55f, 0);
                    break;
                }
                case ENT_HAZARD: {
                    d->mesh = MESH_SPHERE;
                    f32 pulse = 1.0f + 0.06f * std::sin(t * 6.0f + (f32)i);
                    d->model = mat4_trs(en.pos, quat_identity(), V3(1, 1, 1) * (en.radius * 0.85f * pulse));
                    d->color = V4(1.4f, 0.15f, 0.1f, 0);
                    break;
                }
                case ENT_LAUNCHPAD: {
                    d->mesh = MESH_TORUS;
                    d->model = mat4_trs(en.pos, up_rot * quat_axis_angle(V3(0, 1, 0), t * 2.0f), V3(1.2f, 1.2f, 1.2f));
                    d->color = V4(0.4f, 1.4f, 2.0f, 0);
                    break;
                }
                case ENT_WALKER:
                case ENT_FLYER: {
                    bool stunned = en.state == ENEMY_STUNNED;
                    bool walker = en.type == ENT_WALKER;
                    vec3 heading = normalize_or(reject_from(en.vel, en.dir), quat_rotate(up_rot, V3(0, 0, 1)));
                    f32 squash = stunned ? 0.6f : 1.0f + 0.08f * std::sin(t * 9.0f + (f32)i);
                    vec3 body = en.pos + (walker ? en.dir * 0.0f : V3(0, 0, 0));
                    d->mesh = MESH_SPHERE;
                    d->model = mat4_trs(body, up_rot, V3(en.radius, en.radius * squash, en.radius));
                    d->color = stunned ? V4(0.5f, 0.5f, 0.55f, 0) : (walker ? V4(0.75f, 0.3f, 0.9f, 0) : V4(0.2f, 0.85f, 0.8f, 0));
                    // Eyes, looking where it goes (they glow so enemies read at a distance).
                    vec3 side = normalize_or_zero(cross(en.dir, heading));
                    for (i32 k = -1; k <= 1; k += 2) {
                        if (out->mesh_count >= RENDER_MAX_MESHES) break;
                        DrawMesh* eye = &out->meshes[out->mesh_count++];
                        eye->mesh = MESH_SPHERE;
                        vec3 at = body + heading * (en.radius * 0.8f) + side * (0.22f * (f32)k) + en.dir * (en.radius * 0.25f);
                        eye->model = mat4_trs(at, quat_identity(), V3(0.1f, 0.1f, 0.1f));
                        eye->color = stunned ? V4(0.3f, 0.3f, 0.3f, 0) : V4(2.0f, 1.8f, 1.2f, 0);
                    }
                    if (!walker && out->mesh_count < RENDER_MAX_MESHES) {
                        DrawMesh* ring = &out->meshes[out->mesh_count++];
                        ring->mesh = MESH_TORUS;
                        ring->model = mat4_trs(body, up_rot * quat_axis_angle(V3(0, 1, 0), t * 4.0f), V3(0.8f, 0.8f, 0.8f));
                        ring->color = V4(0.3f, 1.4f, 1.3f, 0);
                    }
                    break;
                }
                default: out->mesh_count -= 1; break;
            }
        }
    }
    power_draw(s, in, out, (f32)((f64)s->ticks * (f64)s->tick_dt));
    // Goal gates and the best run's ghost (a translucent glowing runner).
    for (u32 i = 0; i < MAX_ENTITIES && out->mesh_count < RENDER_MAX_MESHES; ++i) {
        if (!s->gameplay.entities.alive[i] || s->gameplay.entities.items[i].type != ENT_GOAL) continue;
        const Entity* gate = &s->gameplay.entities.items[i];
        quat rot = quat_from_to(V3(0, 1, 0), gate->dir);
        boss_draw_mesh(out, MESH_TORUS, gate->pos, rot, V3(1, 1, 1) * gate->radius, V4(2.4f, 1.9f, 0.4f, 0));
        boss_draw_mesh(out, MESH_ATMOSPHERE, gate->pos, quat_identity(), V3(1, 1, 1) * gate->radius * 1.2f, V4(1.0f, 0.8f, 0.2f, 1.2f));
    }
    if (s->ghost_valid && s->gameplay.trial.has_goal) {
        GhostSample gs;
        u32 at = s->gameplay.trial.running ? s->gameplay.trial.ticks : 0;
        if (ghost_pose(&s->ghost_best, at, &gs)) {
            for (u32 k = 0; k < 3; ++k) {
                f32 h = (0.25f + 0.35f * (f32)k) * gs.height;
                boss_draw_mesh(out, MESH_ATMOSPHERE, gs.pos + gs.up * h, quat_identity(), V3(0.45f, 0.45f, 0.45f), V4(0.4f, 0.9f, 1.0f, 1.6f));
            }
        }
    }
    // Gravity indicator (comfort option): a small arrow low in the view pointing the way down.
    if (s->cam.gravity_indicator > 0.5f && s->mode != MODE_NOCLIP) {
        vec3 eye = out->camera_pos;
        quat view = out->camera_rot;
        vec3 vf = quat_rotate(view, V3(0, 0, -1)), vr = quat_rotate(view, V3(1, 0, 0)), vu = quat_rotate(view, V3(0, 1, 0));
        vec3 base = eye + vf * 0.6f + vr * 0.32f - vu * 0.16f;
        vec3 down = -s->player.up;
        bool in_void = s->player.void_time > 0.0f;
        vec4 col = in_void ? V4(1.0f, 0.4f, 0.3f, 0.9f) : V4(0.5f, 0.9f, 1.0f, 0.8f);
        e->draw_arrow(base - down * 0.035f, base + down * 0.035f, col);
        e->draw_sphere(base, 0.012f, col);
    }
    draw_bosses(s, e, out, (f32)((f64)s->ticks * (f64)s->tick_dt));

    // Debug overlay: contacts and normals of the last tick, ground normal, velocity.
    if (s->overlay) {
        for (u32 i = 0; i < s->dbg.contact_count; ++i) {
            e->draw_sphere(s->dbg.contact_pos[i], 0.03f, V4(1, 0.3f, 0.3f, 1));
            e->draw_arrow(s->dbg.contact_pos[i], s->dbg.contact_pos[i] + s->dbg.contact_normal[i] * 0.5f,
                          V4(1, 0.3f, 0.3f, 1));
        }
        vec3 feet = p.pos;
        if (p.flags & PF_GROUNDED) e->draw_arrow(feet, feet + p.ground_normal * 0.6f, V4(0.3f, 1, 0.4f, 1));
        e->draw_arrow(feet + p.up * 0.05f, feet + p.up * 0.05f + p.vel * 0.2f, V4(1, 0.9f, 0.2f, 1));
        // Speed graph (last 5 s) as text bars, bottom left.
        {
            const u32 COLS = 50, ROWS = 6;
            f32 top = 1.0f;
            for (u32 i = 0; i < ARRAY_COUNT(s->speed_hist); ++i) top = maxf(top, s->speed_hist[i]);
            f32 lh2 = in->text_line_height;
            f32 gx = 12.0f * (lh2 / 16.0f), gy = in->screen_height - lh2 * (ROWS + 9.0f);
            for (u32 row = 0; row < ROWS; ++row) {
                char bars[64];
                for (u32 col = 0; col < COLS; ++col) {
                    u32 idx = (s->speed_hist_pos + ARRAY_COUNT(s->speed_hist) - COLS * 5 + col * 5) % ARRAY_COUNT(s->speed_hist);
                    f32 level = s->speed_hist[idx] / top * (f32)ROWS;
                    bars[col] = level >= (f32)(ROWS - row) ? '#' : (level >= (f32)(ROWS - row) - 0.5f ? '.' : ' ');
                }
                bars[COLS] = 0;
                e->draw_text(gx, gy + lh2 * (f32)row, V4(0.5f, 1.0f, 0.6f, 0.8f), bars);
            }
            char label[64];
            str_format(label, sizeof(label), "speed, last 5 s (top %.1f m/s)", top);
            e->draw_text(gx, gy + lh2 * (f32)ROWS, V4(0.5f, 1.0f, 0.6f, 0.8f), label);
        }
        // Gravity: field shapes and the pull where you stand.
        if (s->map.has_gravity) {
            for (u32 i = 0; i < s->map.gravity.count; ++i) {
                const GravityField* gf = &s->map.gravity.fields[i];
                if (gf->shape == GRAV_POINT || gf->shape == GRAV_INV_SPHERE) e->draw_sphere(gf->center, gf->radius, V4(0.3f, 0.9f, 1.0f, 0.25f));
            }
        }
        e->draw_arrow(feet + p.body_up * 1.0f, feet + p.body_up * 1.0f - p.up * 0.8f, V4(0.3f, 0.9f, 1.0f, 1));
        e->draw_capsule(feet + p.up * s->move.capsule_radius, feet + p.up * (p.height - s->move.capsule_radius),
                        s->move.capsule_radius, V4(1, 0.5f, 0.9f, 0.5f));
    }

    // Crosshair and speedometer.
    f32 lh = in->text_line_height;
    f32 cw = lh * 0.55f;
    f32 cx = in->screen_width * 0.5f, cy = in->screen_height * 0.5f;
    if ((in->mouse_captured || s->mode == MODE_REPLAY) && s->settings.crosshair && !s->menu) e->draw_text(cx - cw * 0.5f, cy - lh * 0.5f, V4(1, 1, 1, 0.85f), "+");
    f32 speed = player_tangent_speed(&p);
    char text[1024];
    str_format(text, sizeof(text), "%6.2f m/s", speed);
    vec4 sc_col = speed > s->speed_ref + 0.02f ? V4(0.45f, 1.0f, 0.5f, 1) : speed < s->speed_ref - 0.02f ? V4(1, 0.55f, 0.45f, 1) : V4(1, 1, 1, 1);
    e->draw_text(cx - cw * 5.0f, cy + lh * 3.0f, sc_col, text);
    str_format(text, sizeof(text), "%s  hop %+.2f  chain %u", state_name(&p), s->last_hop_gain, s->hop_chain);
    if (s->settings.show_debug) e->draw_text(cx - cw * (f32)strlen(text) * 0.5f, cy + lh * 4.2f, V4(0.8f, 0.85f, 0.95f, 0.9f), text);
    // Gameplay HUD: health pips, shards, cores; and the banner for pickups and hits.
    {
        const GameplayState& g = s->gameplay;
        char pips[16];
        u32 k = 0;
        for (u32 i = 0; i < g.max_health && k < sizeof(pips) - 1; ++i) pips[k++] = i < g.health ? '#' : '-';
        pips[k] = 0;
        str_format(text, sizeof(text), "HEALTH [%s]   SHARDS %u/%u   CORES %u/%u", pips, g.shards, g.shards_total, g.cores,
                   g.cores_total);
        vec4 col = g.health <= 1 ? V4(1, 0.4f, 0.35f, 1) : V4(1, 1, 1, 0.95f);
        if (g.invulnerable > 0.0f && std::fmod(g.invulnerable, 0.2f) < 0.1f) col.w = 0.35f;
        e->draw_text(cx - cw * (f32)strlen(text) * 0.5f, in->screen_height - lh * 3.0f, col, text);
        power_hud(s, in, cx, cw, lh);
        i32 bi = boss_active_index(&s->gameplay, s->player.pos);
        if (bi >= 0) {
            const BossState* b = &g.bosses.bosses[bi];
            char bar[16];
            u32 n = 0;
            for (u32 q = 0; q < 3; ++q) bar[n++] = q < 4 - b->phase ? '#' : '-';
            bar[n] = 0;
            str_format(text, sizeof(text), "%s  [%s]", boss_display_name(b->kind), bar);
            e->draw_text(cx - cw * (f32)strlen(text) * 0.5f, lh * 1.5f + in->hud_top, V4(1, 0.55f, 0.5f, 1), text);
        }
        const TrialState& tr = g.trial;
        if (tr.has_goal) {
            f32 secs = (f32)tr.ticks * s->tick_dt;
            const TrialRecord* rec = trial_book_find(&s->trial_book, s->level_name);
            char best[48] = "best --";
            if (rec && rec->best_ticks) str_format(best, sizeof(best), "best %.3f (%s)", rec->best_ticks * rec->tick_s, medal_name(rec->medal));
            str_format(text, sizeof(text), "%s %.3f   gold %.1f  silver %.1f  bronze %.1f   %s%s", tr.finished ? "FINISH" : "TIME", secs,
                       trial_medal_time(MEDAL_GOLD, tr.gold_s), trial_medal_time(MEDAL_SILVER, tr.gold_s),
                       trial_medal_time(MEDAL_BRONZE, tr.gold_s), best, s->ghost_valid ? "   ghost on" : "");
            e->draw_text(cx - cw * (f32)strlen(text) * 0.5f, in->hud_top + lh * 4.5f, tr.finished ? V4(1, 0.9f, 0.4f, 1) : V4(1, 1, 1, 0.95f), text);
            s->trial_msg_time = maxf(s->trial_msg_time - in->frame_dt, 0.0f);
            if (s->trial_msg_time > 0.0f) {
                e->draw_text(cx - cw * (f32)strlen(s->trial_msg) * 0.5f, cy - lh * 6.0f, V4(1, 0.9f, 0.4f, minf(s->trial_msg_time, 1.0f)), s->trial_msg);
                const char* hint = "R to run again";
                e->draw_text(cx - cw * (f32)strlen(hint) * 0.5f, cy - lh * 5.0f, V4(1, 1, 1, minf(s->trial_msg_time, 1.0f) * 0.8f), hint);
            }
        }
        s->banner_time = maxf(s->banner_time - in->frame_dt, 0.0f);
        if (s->banner_time > 0.0f && s->banner[0]) {
            f32 alpha = minf(s->banner_time, 1.0f);
            e->draw_text(cx - cw * (f32)strlen(s->banner) * 0.5f, cy - lh * 4.0f, V4(1, 0.95f, 0.6f, alpha), s->banner);
        }
    }

    // HUD text below the engine's lines.
    f32 x = 12.0f * (lh / 16.0f);
    f32 y = in->hud_top + lh * 0.5f;
    const char* mode = s->mode == MODE_NOCLIP ? "NOCLIP (N to drop in)" : s->mode == MODE_REPLAY ? "REPLAY (F9 stops)" : "play";
    char rec[160];
    if (s->mode == MODE_REPLAY)
        str_format(rec, sizeof(rec), "replay %.2f / %.2f s%s", s->pb.index * s->play.h.dt,
                   s->play.h.tick_count * s->play.h.dt, s->pb.mismatch_tick ? "  DIVERGED" : "  matching");
    else
        str_format(rec, sizeof(rec), "recording %.1f s", s->rec_on ? s->rec.h.tick_count * s->rec.h.dt : 0.0f);
    str_format(text, sizeof(text),
               "%s  |  %s  |  %s  |  speed %.2f m/s  max %.2f  vertical %+.2f  |  jumps %u  respawns %u\n"
               "pos %.2f %.2f %.2f  |  %s  |  game.dll load #%u  state %.1f MB  |  tuning %u events, last %s: %s\n"
               "` console  F4 overlay+speed graph  WASD move  Space/wheel jump  Ctrl/C crouch (slide at speed)  E/RMB spin  Q ground pound  LMB/F/RT powerup  R respawn  N noclip  "
               "F7 save replay  F9 instant replay  Shift+F9 play saved  M switch map  Esc menu",
               current_map_name(s), mode, state_name(&p), speed, s->max_speed, dot(p.vel, p.up), p.jumps, p.respawns, p.pos.x, p.pos.y,
               p.pos.z, rec, s->load_count, (f64)sizeof(GameState) / (1024.0 * 1024.0), s->tuning_events,
               s->last_tuning_file[0] ? s->last_tuning_file : "-", s->last_tuning_status);
    if (s->settings.show_debug) e->draw_text(x, y, V4(0.85f, 0.9f, 1.0f, 1), text);
    if (s->replay_msg[0] && (s->ticks - s->replay_msg_tick) * s->tick_dt < 8.0f) {
        bool bad = strstr(s->replay_msg, "DIVERGED") || strstr(s->replay_msg, "could not") || strstr(s->replay_msg, "unusable");
        e->draw_text(x, y + lh * 3.2f, bad ? V4(1, 0.4f, 0.35f, 1) : V4(0.45f, 1.0f, 0.5f, 1), s->replay_msg);
    }

    console_draw(&s->console, e, in);
    if (s->mode == MODE_REPLAY) {
        char hint[128];
        str_format(hint, sizeof(hint), "REPLAY %s x%.2g   Space pause  Left/Right -/+2 s  Up/Down speed  , . step  F9 stop", s->play_paused ? "paused" : "playing", (f64)s->play_speed);
        e->draw_text(cx - cw * (f32)strlen(hint) * 0.5f, in->screen_height - lh * 4.5f, V4(0.6f, 0.9f, 1, 0.9f), hint);
    }
    if (!in->mouse_captured && s->mode != MODE_REPLAY && !s->menu) {
        const char* hint = "Click the window to capture the mouse";
        f32 w = (f32)strlen(hint) * cw;
        e->draw_text((in->screen_width - w) * 0.5f, cy + 40.0f, V4(1, 1, 1, 0.8f), hint);
    }
    warp_hud(s, in, cx, cw, lh);
    menus_frame_end(s, in, out);
}

extern "C" __declspec(dllexport) void game_get_exports(GameExports* out) {
    out->api_version = GAME_API_VERSION;
    out->on_load = on_load;
    out->on_tuning = on_tuning;
    out->tick = tick;
    out->frame = frame;
}
