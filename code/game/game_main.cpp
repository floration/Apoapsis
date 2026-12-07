// game.dll unity build. All gameplay lives here and is hot reloaded by the exe (T-009).
// The state lives in GameMemory, which the exe owns, so it survives a reload.
//
// M0 content: a free-fly first-person camera, a spinning lit cube and debug-draw samples.

#include "core/core_cfg.cpp"
#include "core/core_log.cpp"

#include <cstring>

#include "core/core_cfg.h"
#include "game/game_api.h"

// Bump when GameState changes layout; a reload with a different layout re-initialises state.
#define GAME_STATE_LAYOUT 2u

// Virtual-key codes used by the game (from WinUser.h; game.dll does not include windows.h).
enum : u32 {
    KEY_LBUTTON = 0x01,
    KEY_SHIFT = 0x10,
    KEY_CONTROL = 0x11,
    KEY_SPACE = 0x20,
};

struct DemoTuning {
    f32 cube_spin_deg_per_s;
    f32 cube_wobble_deg_per_s;
    f32 cube_size;
    f32 cube_height;
    f32 cube_r, cube_g, cube_b;
    f32 sun_yaw_deg, sun_pitch_deg;
    f32 sun_intensity;
    f32 ambient_intensity;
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
};

// Starting values from the handoff spec; not used until T-011 but loaded and hot reloaded now.
struct MovementTuning {
    f32 tick_rate_hz;
    f32 run_wish_speed, crouch_wish_speed;
    f32 ground_accel, ground_friction, stop_speed;
    f32 air_accel, air_wish_speed_cap;
    f32 default_gravity, jump_velocity;
    f32 jump_buffer_s, coyote_time_s;
    f32 walkable_slope_deg, step_height;
    f32 slide_entry_speed, slide_friction;
    f32 capsule_height, capsule_radius, capsule_crouch_height;
    f32 body_up_slew_rad_per_s;
};

struct GameState {
    u32 layout_version;
    u32 load_count;
    u64 ticks;

    f32 cube_angle, cube_angle_prev;
    f32 wobble_angle, wobble_angle_prev;

    vec3 cam_pos, cam_pos_prev;
    vec3 cam_vel;
    f32 yaw, yaw_prev;
    f32 pitch, pitch_prev;
    f32 pad_yaw_rate, pad_pitch_rate;
    f32 tick_dt;  // rad/s from the right stick, used to extrapolate the render aim

    DemoTuning demo;
    CameraTuning cam;
    MovementTuning move;
    u32 tuning_events;
    char last_tuning_file[32];
    char last_tuning_status[160];
};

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

// Fallbacks only so the first frame is sane if a tuning file is missing; the real values
// live in tuning/*.cfg and a warning is logged for any key a file does not set.
static void set_fallback_tuning(GameState* s) {
    s->demo = {45, 20, 1.5f, 1.25f, 0.95f, 0.55f, 0.25f, 35, 50, 1.0f, 0.35f};
    s->cam = {100, 0.05f, 2.0f, 0.022f, 8, 3, 12, 180, 89};
}

static void init_state(GameState* s) {
    memset(s, 0, sizeof(*s));
    s->layout_version = GAME_STATE_LAYOUT;
    set_fallback_tuning(s);
    s->cam_pos = s->cam_pos_prev = V3(0, 2.0f, 5.0f);
    s->pitch = s->pitch_prev = deg_to_rad(-12);
}

static quat camera_rotation(f32 yaw, f32 pitch) {
    return quat_axis_angle(V3(0, 1, 0), yaw) * quat_axis_angle(V3(1, 0, 0), pitch);
}

static void on_load(GameMemory* memory, const EngineApi* engine) {
    g_engine = engine;
    log_set_sink(game_log_sink);
    core_set_assert_handler(game_assert_handler);
    GameState* s = get_state(memory);
    if (s->layout_version != GAME_STATE_LAYOUT) {
        if (s->layout_version != 0) LOGW("game state layout changed (%u -> %u); resetting state", s->layout_version, GAME_STATE_LAYOUT);
        init_state(s);
    }
    s->load_count += 1;
    LOGI("game.dll loaded (load #%u, tick %llu, state %u bytes)", s->load_count, (unsigned long long)s->ticks,
         (u32)sizeof(GameState));
}

static void apply_tuning(GameState* s, const char* file, const char* text, u64 len, const CfgBinding* b, u32 n) {
    CfgApplyResult r = cfg_apply(text, len, b, n);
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
    if (strcmp(file, "demo.cfg") == 0) {
        DemoTuning* d = &s->demo;
        const CfgBinding b[] = {
            {"cube_spin_deg_per_s", &d->cube_spin_deg_per_s}, {"cube_wobble_deg_per_s", &d->cube_wobble_deg_per_s},
            {"cube_size", &d->cube_size},                     {"cube_height", &d->cube_height},
            {"cube_r", &d->cube_r},                           {"cube_g", &d->cube_g},
            {"cube_b", &d->cube_b},                           {"sun_yaw_deg", &d->sun_yaw_deg},
            {"sun_pitch_deg", &d->sun_pitch_deg},             {"sun_intensity", &d->sun_intensity},
            {"ambient_intensity", &d->ambient_intensity},
        };
        apply_tuning(s, file, text, len, b, ARRAY_COUNT(b));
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
        };
        apply_tuning(s, file, text, len, b, ARRAY_COUNT(b));
        c->fov_deg = clampf(c->fov_deg, 60.0f, 140.0f);
        c->near_z = maxf(c->near_z, 0.001f);
        c->pitch_limit_deg = clampf(c->pitch_limit_deg, 0.0f, 89.9f);
    } else if (strcmp(file, "movement.cfg") == 0) {
        MovementTuning* m = &s->move;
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
        };
        apply_tuning(s, file, text, len, b, ARRAY_COUNT(b));
    } else {
        LOGW("tuning: no handler for %s", file);
    }
}

static void tick(GameMemory* memory, const TickInput* in) {
    GameState* s = get_state(memory);
    f32 dt = in->dt;
    s->tick_dt = dt;
    s->ticks += 1;

    s->cube_angle_prev = s->cube_angle;
    s->wobble_angle_prev = s->wobble_angle;
    s->cube_angle = std::fmod(s->cube_angle + deg_to_rad(s->demo.cube_spin_deg_per_s) * dt, TAU32);
    s->wobble_angle = std::fmod(s->wobble_angle + deg_to_rad(s->demo.cube_wobble_deg_per_s) * dt, TAU32);

    // Free-fly camera: mouse and right stick look, WASD / left stick move.
    s->cam_pos_prev = s->cam_pos;
    s->yaw_prev = s->yaw;
    s->pitch_prev = s->pitch;
    const CameraTuning& c = s->cam;
    if (in->mouse_captured) {
        f32 rad_per_count = deg_to_rad(c.mouse_deg_per_count * c.mouse_sensitivity);
        s->yaw -= in->mouse_dx * rad_per_count;
        s->pitch -= in->mouse_dy * rad_per_count;
    }
    s->pad_yaw_rate = s->pad_pitch_rate = 0.0f;
    if (in->pad.connected) {
        s->pad_yaw_rate = -in->pad.right_stick.x * deg_to_rad(c.pad_look_deg_per_s);
        s->pad_pitch_rate = in->pad.right_stick.y * deg_to_rad(c.pad_look_deg_per_s);
        s->yaw += s->pad_yaw_rate * dt;
        s->pitch += s->pad_pitch_rate * dt;
    }
    f32 limit = deg_to_rad(c.pitch_limit_deg);
    s->pitch = clampf(s->pitch, -limit, limit);

    quat rot = camera_rotation(s->yaw, s->pitch);
    vec3 forward = quat_rotate(rot, V3(0, 0, -1));
    vec3 right = quat_rotate(rot, V3(1, 0, 0));
    vec3 wish = V3(0, 0, 0);
    if (in->key_down['W']) wish += forward;
    if (in->key_down['S']) wish -= forward;
    if (in->key_down['D']) wish += right;
    if (in->key_down['A']) wish -= right;
    if (in->key_down[KEY_SPACE]) wish += V3(0, 1, 0);
    if (in->key_down[KEY_CONTROL]) wish -= V3(0, 1, 0);
    if (in->pad.connected) {
        wish += forward * in->pad.left_stick.y + right * in->pad.left_stick.x;
        wish += V3(0, 1, 0) * (in->pad.right_trigger - in->pad.left_trigger);
    }
    f32 wish_len = length(wish);
    if (wish_len > 1.0f) wish = wish / wish_len;
    bool fast = in->key_down[KEY_SHIFT] || (in->pad.buttons & PAD_LEFT_THUMB);
    f32 speed = c.fly_speed * (fast ? c.fly_fast_multiplier : 1.0f);
    vec3 target_vel = wish * speed;
    // Exponential approach to the target velocity keeps the fly cam smooth.
    f32 k = 1.0f - std::exp(-c.fly_accel * dt);
    s->cam_vel = lerp(s->cam_vel, target_vel, k);
    s->cam_pos += s->cam_vel * dt;

    // A gameplay snapshot every 5 seconds of simulation, for the session log.
    u64 ticks_per_5s = (u64)(5.0f / dt + 0.5f);
    if (ticks_per_5s && s->ticks % ticks_per_5s == 0) {
        LOGI("game: tick %llu  cam pos %.2f %.2f %.2f  speed %.2f m/s  yaw %.1f pitch %.1f deg  pad %s",
             (unsigned long long)s->ticks, s->cam_pos.x, s->cam_pos.y, s->cam_pos.z, length(s->cam_vel),
             rad_to_deg(s->yaw), rad_to_deg(s->pitch), in->pad.connected ? "connected" : "none");
    }
}

static void frame(GameMemory* memory, const FrameInput* in, RenderFrame* out) {
    GameState* s = get_state(memory);
    const EngineApi* e = g_engine;
    f32 a = in->alpha;
    const DemoTuning& d = s->demo;

    // Interpolate between the previous and latest tick states.
    out->camera_pos = lerp(s->cam_pos_prev, s->cam_pos, a);
    // Aim: the latest tick's yaw/pitch (not interpolated: that would show it a tick late), with
    // stick look extrapolated over the part of a tick since then. The engine adds mouse motion
    // that is newer than the tick right before it records the view.
    f32 since_tick = a * s->tick_dt;
    f32 limit = deg_to_rad(s->cam.pitch_limit_deg);
    out->camera_basis = quat_identity();
    out->camera_yaw = s->yaw + s->pad_yaw_rate * since_tick;
    out->camera_pitch = clampf(s->pitch + s->pad_pitch_rate * since_tick, -limit, limit);
    out->look_rad_per_count = deg_to_rad(s->cam.mouse_deg_per_count * s->cam.mouse_sensitivity);
    out->pitch_limit_rad = limit;
    out->camera_rot = camera_rotation(out->camera_yaw, out->camera_pitch);
    out->fov_x_deg = s->cam.fov_deg;
    out->near_z = s->cam.near_z;
    f32 sy = deg_to_rad(d.sun_yaw_deg), sp = deg_to_rad(d.sun_pitch_deg);
    out->sun_dir = V3(std::cos(sp) * std::sin(sy), std::sin(sp), std::cos(sp) * std::cos(sy));
    out->sun_color = V3(1.0f, 0.95f, 0.85f) * d.sun_intensity;
    out->ambient_color = V3(0.35f, 0.42f, 0.6f) * d.ambient_intensity;
    out->clear_color = V3(0.015f, 0.018f, 0.035f);

    // Unwrap angles across the 2*pi wrap before interpolating.
    f32 spin_prev = s->cube_angle_prev, spin = s->cube_angle;
    if (spin < spin_prev) spin += TAU32;
    f32 wob_prev = s->wobble_angle_prev, wob = s->wobble_angle;
    if (wob < wob_prev) wob += TAU32;
    f32 spin_a = lerpf(spin_prev, spin, a);
    f32 wob_a = lerpf(wob_prev, wob, a);
    quat cube_rot = quat_axis_angle(V3(0, 1, 0), spin_a) * quat_axis_angle(V3(1, 0, 0), 0.4f * std::sin(wob_a));
    vec3 cube_pos = V3(0, d.cube_height, 0);
    out->mesh_count = 0;
    DrawMesh* cube = &out->meshes[out->mesh_count++];
    cube->mesh = MESH_CUBE;
    cube->model = mat4_trs(cube_pos, cube_rot, V3(d.cube_size, d.cube_size, d.cube_size));
    cube->color = V4(d.cube_r, d.cube_g, d.cube_b, 1);

    // Debug draw samples (T-008): grid, axes, a wire box around the cube, a sphere "planetoid"
    // with gravity arrows, and a capsule the size of the player.
    e->draw_grid(V3(0, 0, 0), 10.0f, 1.0f, V4(0.4f, 0.45f, 0.55f, 0.35f));
    e->draw_arrow(V3(0, 0.01f, 0), V3(1.5f, 0.01f, 0), V4(1, 0.2f, 0.2f, 1));
    e->draw_arrow(V3(0, 0.01f, 0), V3(0, 1.5f, 0), V4(0.2f, 1, 0.2f, 1));
    e->draw_arrow(V3(0, 0.01f, 0), V3(0, 0.01f, 1.5f), V4(0.3f, 0.5f, 1, 1));
    f32 half = d.cube_size * 0.5f + 0.05f;
    e->draw_box(cube_pos, V3(half, half, half), cube_rot, V4(1, 0.85f, 0.3f, 0.6f));

    vec3 planet = V3(4.0f, 1.5f, -1.0f);
    f32 planet_r = 1.0f;
    e->draw_sphere(planet, planet_r, V4(0.3f, 0.9f, 1.0f, 0.9f));
    for (u32 i = 0; i < 8; ++i) {
        f32 ang = (f32)i * (TAU32 / 8.0f) + spin_a * 0.25f;
        vec3 dir = V3(std::cos(ang), 0.35f * std::sin(ang * 2.0f), std::sin(ang));
        dir = normalize_or_zero(dir);
        e->draw_arrow(planet + dir * (planet_r + 0.9f), planet + dir * (planet_r + 0.15f), V4(0.3f, 0.9f, 1.0f, 0.7f));
    }

    f32 cap_r = s->move.capsule_radius > 0 ? s->move.capsule_radius : 0.35f;
    f32 cap_h = s->move.capsule_height > 0 ? s->move.capsule_height : 1.8f;
    vec3 cap_base = V3(-3.5f, 0, 0.5f);
    e->draw_capsule(cap_base + V3(0, cap_r, 0), cap_base + V3(0, cap_h - cap_r, 0), cap_r, V4(1, 0.5f, 0.9f, 0.9f));
    e->draw_arrow(cap_base + V3(0, cap_h * 0.5f, 0), cap_base + V3(1.2f, cap_h * 0.5f, 0), V4(1, 1, 0.3f, 0.9f));

    // HUD text below the engine's lines.
    char text[1024];
    f32 x = 12.0f * (in->text_line_height / 16.0f);
    f32 y = in->hud_top + in->text_line_height * 0.5f;
    f32 speed = length(s->cam_vel);
    str_format(text, sizeof(text),
               "game.dll  load #%u (hot reloads %u)  tick %llu  state %u B\n"
               "camera  pos %.2f %.2f %.2f  speed %.2f m/s  fov %.0f\n"
               "cube  spin %.0f deg/s  angle %.0f deg\n"
               "tuning  %u events, last %s: %s\n"
               "movement.cfg  run %.1f m/s  gravity %.1f m/s^2  jump %.1f m/s  air cap %.2f m/s",
               s->load_count, in->reload_count, (unsigned long long)s->ticks, (u32)sizeof(GameState),
               out->camera_pos.x, out->camera_pos.y, out->camera_pos.z, speed, s->cam.fov_deg,
               d.cube_spin_deg_per_s, rad_to_deg(spin_a > TAU32 ? spin_a - TAU32 : spin_a), s->tuning_events,
               s->last_tuning_file[0] ? s->last_tuning_file : "-", s->last_tuning_status, s->move.run_wish_speed,
               s->move.default_gravity, s->move.jump_velocity, s->move.air_wish_speed_cap);
    e->draw_text(x, y, V4(0.85f, 0.9f, 1.0f, 1), text);

    if (!in->mouse_captured) {
        const char* hint = "Click the window to capture the mouse";
        f32 w = (f32)strlen(hint) * in->text_line_height * 0.55f;
        e->draw_text((in->screen_width - w) * 0.5f, in->screen_height * 0.5f + 40.0f, V4(1, 1, 1, 0.8f), hint);
    }
}

extern "C" __declspec(dllexport) void game_get_exports(GameExports* out) {
    out->api_version = GAME_API_VERSION;
    out->on_load = on_load;
    out->on_tuning = on_tuning;
    out->tick = tick;
    out->frame = frame;
}
