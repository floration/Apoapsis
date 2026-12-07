#pragma once
// Powerups (handoff "Powerups"). Each one changes how momentum works:
//
//   blast     Blast Launcher: slow rockets whose blast knocks back the player (rocket jumps) and
//             is published for enemies to react to (PowerState::blasts).
//   grapple   Grapple Line: hook an anchor (apo_entity "anchor") or any surface; the rope only
//             pulls, so gravity swings you round it (slingshots around planetoids).
//   skates    Frost Skates: near-zero ground and slide friction; water (apo_water meshes) is ice.
//   coil      Coil Boots: crouch on the ground to charge a bigger jump; each consecutive bunny hop
//             adds speed.
//   hover     Hover Pack: hold jump in the air for thrust; fuel refills on the ground.
//   phase     Phase Cloak (timed): pass through phase walls (apo_phase meshes); hazards ignore you.
//   shell     Shell Roll: fire toggles a rolling ball; slopes build speed, walls bounce you off.
//   overdrive Overdrive (timed): invincible, faster, much less friction.
//
// One powerup is equipped at a time (a new pickup replaces it); the timed ones run out. Being
// downed (health 0) drops it. `unlocked` remembers every kind ever picked up, for the save file.
//
// All of it is part of the deterministic simulation: the state lives in GameplayState (which
// replays record) and the tuning in MoveTuning (which replays record too). sim_step calls
// power_pre before the movement tick (it may change the command, the tuning and which triangle
// kinds are solid) and power_post after it (rockets, grapple rope, hover thrust, bounces).

#include <cstring>

#include "core/core_math.h"

enum PowerKind : u32 {
    POWER_NONE = 0,
    POWER_BLAST,
    POWER_GRAPPLE,
    POWER_SKATES,
    POWER_COIL,
    POWER_HOVER,
    POWER_PHASE,
    POWER_SHELL,
    POWER_OVERDRIVE,
    POWER_COUNT,
};

// Names used by Blender (apo_power) and the log.
inline const char* power_name(u32 kind) {
    static const char* names[POWER_COUNT] = {"none", "blast", "grapple", "skates", "coil", "hover", "phase", "shell", "overdrive"};
    return kind < POWER_COUNT ? names[kind] : "?";
}
inline const char* power_title(u32 kind) {
    static const char* titles[POWER_COUNT] = {"",           "BLAST LAUNCHER", "GRAPPLE LINE", "FROST SKATES", "COIL BOOTS",
                                              "HOVER PACK", "PHASE CLOAK",    "SHELL ROLL",   "OVERDRIVE"};
    return kind < POWER_COUNT ? titles[kind] : "";
}
inline u32 power_kind_from_name(const char* name) {  // POWER_NONE if unknown
    for (u32 i = 1; name && i < POWER_COUNT; ++i)
        if (strcmp(name, power_name(i)) == 0) return i;
    return POWER_NONE;
}
inline const char* power_name_list() { return "blast, grapple, skates, coil, hover, phase, shell, overdrive"; }

// tuning/powerups.cfg (stored inside MoveTuning so replays carry it). All f32.
struct PowerTuning {
    f32 rocket_speed, rocket_life, rocket_radius;        // blast launcher projectile
    f32 blast_radius, blast_impulse, blast_cooldown;     // knockback at the centre, falling to 0 at the edge
    f32 grapple_range, grapple_aim_slack;                // anchors within aim_slack m of the aim line (+5% of distance) snap
    f32 grapple_min_length, grapple_reel_speed, grapple_stiffness;
    f32 skates_friction_scale, skates_slide_friction_scale;
    f32 coil_charge_time, coil_charge_boost, coil_hop_bonus;  // full charge: jump x (1 + boost); +bonus m/s per chained hop
    f32 hover_fuel, hover_accel, hover_max_up, hover_refuel, hover_air_accel_scale, hover_delay;
    f32 phase_time;
    f32 roll_friction, roll_accel, roll_wish_speed, roll_steer_cap, roll_bounce, roll_bounce_min;
    f32 overdrive_time, overdrive_speed_scale, overdrive_friction_scale, overdrive_air_cap_scale;
    f32 water_drag;                                      // 1/s while in unfrozen water
};

inline PowerTuning power_default_tuning() {
    PowerTuning t;
    t.rocket_speed = 22.0f;
    t.rocket_life = 4.0f;
    t.rocket_radius = 0.2f;
    t.blast_radius = 3.5f;
    t.blast_impulse = 15.0f;
    t.blast_cooldown = 0.8f;
    t.grapple_range = 32.0f;
    t.grapple_aim_slack = 2.5f;
    t.grapple_min_length = 2.0f;
    t.grapple_reel_speed = 8.0f;
    t.grapple_stiffness = 10.0f;
    t.skates_friction_scale = 0.04f;
    t.skates_slide_friction_scale = 0.1f;
    t.coil_charge_time = 0.8f;
    t.coil_charge_boost = 1.0f;
    t.coil_hop_bonus = 1.2f;
    t.hover_fuel = 1.6f;
    t.hover_accel = 45.0f;
    t.hover_max_up = 4.0f;
    t.hover_refuel = 1.2f;
    t.hover_air_accel_scale = 2.0f;
    t.hover_delay = 0.15f;
    t.phase_time = 10.0f;
    t.roll_friction = 0.15f;
    t.roll_accel = 10.0f;
    t.roll_wish_speed = 14.0f;
    t.roll_steer_cap = 6.0f;
    t.roll_bounce = 0.8f;
    t.roll_bounce_min = 3.0f;
    t.overdrive_time = 6.0f;
    t.overdrive_speed_scale = 1.6f;
    t.overdrive_friction_scale = 0.35f;
    t.overdrive_air_cap_scale = 2.0f;
    t.water_drag = 2.5f;
    return t;
}

// Events raised this tick (PowerState::events), for sounds and the HUD.
enum PowerEvent : u32 {
    PEV_PICKUP = 1u << 0,   // equipped (or refreshed) a powerup
    PEV_FIRE = 1u << 1,     // rocket fired
    PEV_BLAST = 1u << 2,    // rocket exploded (see blasts[])
    PEV_HOOK = 1u << 3,     // grapple attached
    PEV_UNHOOK = 1u << 4,
    PEV_MISS = 1u << 5,     // grapple found nothing in range
    PEV_COIL = 1u << 6,     // charged jump
    PEV_HOP = 1u << 7,      // coil hop bonus
    PEV_BOUNCE = 1u << 8,   // shell bounced off a wall
    PEV_ROLL = 1u << 9,     // shell toggled (rolling says which way)
    PEV_EXPIRE = 1u << 10,  // a timed powerup ran out
    PEV_SPLASH = 1u << 11,  // entered water
    PEV_LOST = 1u << 12,    // dropped when downed
};

#define POWER_MAX_ROCKETS 8
#define POWER_MAX_BLASTS 4

struct Rocket {
    vec3 pos, vel;
    f32 life;
    u32 alive;
};

struct Blast {
    vec3 pos;
    f32 radius;
};

struct PowerState {
    u32 kind;        // PowerKind equipped
    u32 unlocked;    // bit (1 << kind) for every kind ever picked up
    u32 events;      // PowerEvent bits this tick
    f32 timer;       // seconds left (phase, overdrive)
    f32 fuel;        // hover
    f32 cooldown;    // blast launcher
    f32 charge;      // coil, 0..1
    f32 charge_grace;
    u32 coil_pending;
    u32 hop_chain;
    u32 ground_ticks, ground_ticks_pre;
    u32 rolling;     // shell
    u32 hovering;
    u32 grappling;
    vec3 anchor;
    f32 rope;
    i32 anchor_entity;  // pool index of the anchor entity hooked, -1 for a surface
    u32 in_water;
    vec3 vel_pre;       // velocity before the movement tick (shell bounces)
    u32 rocket_serial;
    Rocket rockets[POWER_MAX_ROCKETS];
    u32 blast_count;    // explosions this tick, for enemies (knockback/damage) and effects
    Blast blasts[POWER_MAX_BLASTS];
};

struct PlayerState;
struct PlayerCmd;
struct MoveTuning;
struct SimWorld;
struct PlayerDebug;
struct GameplayState;
struct CollWorld;

// Triangle kinds (CollFlag) the player passes through with this power state.
u32 power_coll_skip(const PowerState* ps);
bool power_hazard_immune(const PowerState* ps);
void power_give(GameplayState* g, u32 kind, const MoveTuning* m);
void power_drop(GameplayState* g);  // downed: lose the equipped powerup
// Before the movement tick: may edit the command (shell forces crouch) and fills `eff`, the
// tuning the tick runs with.
void power_pre(GameplayState* g, PlayerState* p, PlayerCmd* cmd, const MoveTuning* base, MoveTuning* eff, f32 dt);
// After the movement tick (and before pickups).
void power_post(GameplayState* g, PlayerState* p, const PlayerCmd* cmd, const MoveTuning* m, const SimWorld* world,
                const PlayerDebug* dbg, f32 dt);
// Where the player aims from and toward (eye, unit direction).
void power_aim(const PlayerState* p, f32 yaw, f32 pitch, vec3* eye, vec3* dir);
// First solid hit along a ray (march in chunks; `skip` as power_coll_skip). False if none.
bool power_raycast(const CollWorld* w, vec3 from, vec3 dir, f32 max_dist, u32 skip, f32* dist, vec3* normal);
