#pragma once
// The keys of tuning/movement.cfg and tuning/powerups.cfg, shared by the game (hot reload) and the
// tools (level_sim), so both always run the same movement.

#include "core/core_cfg.h"
#include "game/player_move.h"

#define MOVE_TUNING_KEYS 45
#define POWER_TUNING_KEYS 34

// The MoveTuning keys of its tuning file. Returns the count (at most `cap`, which should be 45).
inline u32 move_tuning_bindings(MoveTuning* m, CfgBinding* out, u32 cap) {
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
    u32 n = 0;
    for (; n < cap && n < sizeof(b) / sizeof(b[0]); ++n) out[n] = b[n];
    return n;
}

// The PowerTuning keys of its tuning file. Returns the count (at most `cap`, which should be 34).
inline u32 power_tuning_bindings(PowerTuning* t, CfgBinding* out, u32 cap) {
    const CfgBinding b[] = {
        {"rocket_speed", &t->rocket_speed},
        {"rocket_life", &t->rocket_life},
        {"rocket_radius", &t->rocket_radius},
        {"blast_radius", &t->blast_radius},
        {"blast_impulse", &t->blast_impulse},
        {"blast_cooldown", &t->blast_cooldown},
        {"grapple_range", &t->grapple_range},
        {"grapple_aim_slack", &t->grapple_aim_slack},
        {"grapple_min_length", &t->grapple_min_length},
        {"grapple_reel_speed", &t->grapple_reel_speed},
        {"grapple_stiffness", &t->grapple_stiffness},
        {"skates_friction_scale", &t->skates_friction_scale},
        {"skates_slide_friction_scale", &t->skates_slide_friction_scale},
        {"coil_charge_time", &t->coil_charge_time},
        {"coil_charge_boost", &t->coil_charge_boost},
        {"coil_hop_bonus", &t->coil_hop_bonus},
        {"hover_fuel", &t->hover_fuel},
        {"hover_accel", &t->hover_accel},
        {"hover_max_up", &t->hover_max_up},
        {"hover_refuel", &t->hover_refuel},
        {"hover_air_accel_scale", &t->hover_air_accel_scale},
        {"hover_delay", &t->hover_delay},
        {"phase_time", &t->phase_time},
        {"roll_friction", &t->roll_friction},
        {"roll_accel", &t->roll_accel},
        {"roll_wish_speed", &t->roll_wish_speed},
        {"roll_steer_cap", &t->roll_steer_cap},
        {"roll_bounce", &t->roll_bounce},
        {"roll_bounce_min", &t->roll_bounce_min},
        {"overdrive_time", &t->overdrive_time},
        {"overdrive_speed_scale", &t->overdrive_speed_scale},
        {"overdrive_friction_scale", &t->overdrive_friction_scale},
        {"overdrive_air_cap_scale", &t->overdrive_air_cap_scale},
        {"water_drag", &t->water_drag},
    };
    u32 n = 0;
    for (; n < cap && n < sizeof(b) / sizeof(b[0]); ++n) out[n] = b[n];
    return n;
}
