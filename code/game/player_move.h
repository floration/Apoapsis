#pragma once
// Player movement (T-011): Quake/Source-style accelerate and friction in the player's local
// gravity frame, collide-and-slide with step-up, ground snap, jump buffer, coyote time, crouch,
// crouch-jump, slide and slide-hop.
//
// The simulation is a pure function of (PlayerState, PlayerCmd, MoveTuning, world, dt): no
// globals, no clock, no allocation. That is what makes input replays exact (T-012) and lets the
// headless tests drive it directly. Velocity is always stored in world space.

#include "physics/collision.h"
#include "physics/gravity.h"
#include "game/entities.h"
#include "physics/kinematic.h"

// Tuning, loaded from tuning/movement.cfg. All f32 so the cfg binder can fill it; flags are
// 0 or 1. Recorded verbatim into replays, so a replay plays with the values it was made with.
struct MoveTuning {
    f32 tick_rate_hz;  // informational only
    f32 run_wish_speed, crouch_wish_speed;
    f32 ground_accel, ground_friction, stop_speed;
    f32 air_accel, air_wish_speed_cap;
    f32 default_gravity, jump_velocity;
    f32 jump_buffer_s, coyote_time_s;
    f32 walkable_slope_deg, step_height;
    f32 slide_entry_speed, slide_friction;
    f32 capsule_height, capsule_radius, capsule_crouch_height;
    f32 body_up_slew_rad_per_s;
    // Added in M1.
    f32 slide_exit_speed;    // a slide ends below this speed
    f32 slide_accel;         // steering while sliding (air-strafe style, capped at air_wish_speed_cap)
    f32 eye_below_top;       // eye height = capsule height - this
    f32 crouch_view_speed;   // m/s the eye moves when crouching on the ground
    f32 ground_snap_distance;
    f32 overbounce;          // ClipVelocity overbounce (1.001 = Quake)
    f32 collision_skin;      // gap kept between the capsule and surfaces
    f32 auto_hop;            // 1: holding jump re-jumps on landing (accessibility; off by default)
    f32 wheel_jump;          // 1: mouse wheel counts as a jump press (for bunny hopping)
    f32 void_height;         // falling below this height respawns
    // Added in M2.
    f32 snap_full_speed;     // ground snap reaches its full distance up to this speed...
    f32 snap_zero_speed;     // ...and none from this speed on, so you launch off crests
    f32 void_time_s;         // seconds outside every gravity field before respawning
    // Techniques (M5).
    f32 spin_duration, spin_cooldown, spin_boost;        // spin: one upward boost per airtime
    f32 pound_hang, pound_speed, pound_bounce;           // ground pound: hang, slam speed, bounce (x jump)
    f32 wallrun_time, wallrun_min_speed, wallrun_gravity; // wall-run: max seconds, min speed, gravity scale
    f32 wall_jump_out, wall_jump_up;                      // wall-jump: off the wall, up
    f32 mantle_reach;                                     // mantle: ledge up to this far above the head
    // Powerups (tuning/powerups.cfg).
    PowerTuning power;
};

enum PlayerButton : u32 {
    BTN_JUMP = 1u << 0,
    BTN_CROUCH = 1u << 1,
    BTN_RESPAWN = 1u << 2,  // only meaningful in `pressed`
    BTN_SPIN = 1u << 3,
    BTN_POUND = 1u << 4,
    BTN_FIRE = 1u << 5,     // use the equipped powerup (game/powerups.h)
};

// One tick of player intent. This is what replays record (24 bytes per tick).
struct PlayerCmd {
    f32 yaw, pitch;   // absolute view angles, radians
    f32 move_fwd;     // -1..1
    f32 move_side;    // -1..1, +right
    u32 buttons;      // PlayerButton bits held
    u32 pressed;      // PlayerButton bits that went down this tick
};

enum PlayerFlag : u32 {
    PF_GROUNDED = 1u << 0,
    PF_CROUCHED = 1u << 1,
    PF_SLIDING = 1u << 2,
    PF_JUMPED = 1u << 3,  // left the ground by jumping (no coyote jump until landing again)
    PF_WALLRUN = 1u << 4,
    PF_POUND = 1u << 5,     // ground pound in progress
    PF_SPIN_USED = 1u << 6, // the spin's upward boost was used this airtime
};

// Every field is 4 bytes, so the struct has no padding and can be compared with memcmp.
struct PlayerState {
    vec3 pos;            // capsule bottom (the feet)
    vec3 vel;            // world space, m/s
    vec3 up;             // physics up (-normalize(gravity)); the capsule stands along it
    vec3 body_up;        // slews toward up at body_up_slew_rad_per_s; the camera stands on it
    quat frame;          // view frame, parallel transported as body_up turns (yaw/pitch are relative to it)
    vec3 ground_normal;  // valid while PF_GROUNDED
    f32 yaw, pitch;
    f32 height;          // current capsule height
    f32 eye;             // eye height above the feet (smoothed when crouching on the ground)
    f32 jump_buffer;     // seconds a jump press stays valid
    f32 air_time;        // seconds since last grounded
    f32 void_time;       // seconds outside every gravity field
    i32 ground_body;     // kinematic body we stand on, -1 for static ground or none (velocity is relative to it)
    vec3 wall_normal;    // last wall touched in the air
    f32 wall_age;        // seconds since that touch
    f32 wallrun_used;    // seconds of wall-run used this airtime
    f32 spin_time;       // > 0 while spinning
    f32 spin_cooldown;
    f32 pound_time;      // seconds into the current ground pound
    u32 flags;
    u32 jumps;
    u32 ticks;
    u32 respawns;
};

// Per-tick details for the debug overlay and tests. Not part of the simulation state.
#define PLAYER_DEBUG_CONTACTS 8
struct PlayerDebug {
    u32 contact_count;
    vec3 contact_pos[PLAYER_DEBUG_CONTACTS];
    vec3 contact_normal[PLAYER_DEBUG_CONTACTS];
    u32 candidates;
    bool stepped, snapped, landed, jumped, depenetrated, respawned;
    bool spun, pound_landed, wall_jumped, mantled;
    f32 land_speed;  // tangential speed on the landing tick
};

struct SimWorld {
    CollWorld* coll;           // non-const: moving platforms rewrite their triangles each tick
    const GravityWorld* grav;  // null: uniform default_gravity along -Y
    vec3 spawn_pos;
    f32 spawn_yaw;
    KinSet* kin;               // moving platforms (optional)
    GameplayState* play;       // health, pickups, checkpoints (optional; part of the deterministic sim)
    u32 coll_skip;             // CollFlag kinds the player passes through this tick (set by sim_step from the powerup)
};

// Gameplay after the move: pickups, hazards, launch pads (game/entities.cpp).
void gameplay_step(GameplayState* g, PlayerState* p, const MoveTuning* m, f32 dt);
// Enemies: movement and combat with the player (game/enemies.cpp).
void enemies_step(GameplayState* g, PlayerState* p, const MoveTuning* m, const SimWorld* world, f32 dt);
// Bosses: state machines, projectiles, gravity override (game/bosses.cpp).
void bosses_step(GameplayState* g, PlayerState* p, const MoveTuning* m, const SimWorld* world, f32 dt);
// Speed challenge: run clock and goal gates (game/trials.cpp).
void trial_step(GameplayState* g, PlayerState* p, const MoveTuning* m, const PlayerCmd* cmd, f32 dt);

void player_spawn(PlayerState* s, vec3 pos, f32 yaw, const MoveTuning* m);
// Turns a just-spawned player to stand along the gravity at its position (no-op in the void).
void player_orient_to_gravity(PlayerState* s, const MoveTuning* m, const GravityWorld* grav);
void player_tick(PlayerState* s, const PlayerCmd* cmd, const MoveTuning* m, const CollWorld* w,
                 const GravityWorld* grav, f32 dt, PlayerDebug* dbg);
void player_tick_world(PlayerState* s, const PlayerCmd* cmd, const MoveTuning* m, const SimWorld* world, f32 dt,
                       PlayerDebug* dbg);
// player_tick plus respawn (void or BTN_RESPAWN). The replay system steps this.
void sim_step(PlayerState* s, const PlayerCmd* cmd, const MoveTuning* m, const SimWorld* world, f32 dt,
              PlayerDebug* dbg);

Capsule player_capsule(const PlayerState* s, f32 radius);
vec3 player_eye(const PlayerState* s);
f32 player_tangent_speed(const PlayerState* s);
// Gravity at a point: the field sample, or default_gravity along -Y when there is no field world.
GravitySample gravity_at(vec3 p, const MoveTuning* m, const GravityWorld* grav);
