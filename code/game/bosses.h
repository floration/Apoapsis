#pragma once
// Bosses (handoff "Bosses"): one per world plus the finale, each with three phases and a clear
// tell before every attack. Original designs:
//
//   STRIDER   (World 1) a giant walker that chases you around a small planetoid. Its weak spot
//             is on its back; it crouches (in reach) while winding up a charge and while dizzy
//             after one. Phase 2 adds shockwave stomps to jump over, phase 3 fires orbs.
//   BURROWER  (World 2) a drill worm in a hollow planet: it bursts out of the shell (the ground
//             glows first), arcs and dives back in. Spin its head while it is out to stun it,
//             then stomp it. From phase 2 it also arcs through the hollow inside.
//   LANTERN   (World 3) an ice turret on a ring world sweeping a freezing beam around the ring:
//             outrun it (surf, hop). After each lap it overheats and its core opens: hit it.
//             Phase 2 has two beams, phase 3 reverses direction (with a flicker first).
//   INVERTER  (World 4) a ship hovering between two planetoids that flips which one is "down"
//             (a siren first). It drops bombs; spin to bat them back into it.
//   ADMIRAL   (World 5) a commander riding the moving hulls of a fleet, firing orb volleys;
//             reach it across the hulls and stomp it. It moves to another hull each phase.
//   HEART     (Finale) the Lantern's beam, then the Inverter's bombs, then the Strider's
//             shockwaves around a core on a planetoid: everything in sequence.
//
// Boss state, projectiles and the gravity override live in BossWorld inside GameplayState, so
// bosses are part of the deterministic simulation and replays stay exact.

#include "core/core_math.h"

enum BossKind : u32 {
    BOSS_STRIDER = 0,
    BOSS_BURROWER,
    BOSS_LANTERN,
    BOSS_INVERTER,
    BOSS_ADMIRAL,
    BOSS_HEART,
    BOSS_KIND_COUNT,
};

enum BossEvent : u32 {
    BEV_TELL = 1u << 0,     // an attack is about to start (sound cue)
    BEV_HIT = 1u << 1,      // the boss took a hit
    BEV_PHASE = 1u << 2,    // a new phase began
    BEV_DEFEATED = 1u << 3,
    BEV_ATTACK = 1u << 4,   // an attack fired (charge, shockwave, volley, beam lap, flip)
    BEV_DEFLECT = 1u << 5,  // the player batted a projectile back
    BEV_FLIP = 1u << 6,     // gravity flipped (Inverter, Heart)
};

enum ProjectileKind : u32 {
    PROJ_ORB = 0,  // flies straight; the spin bats it back
    PROJ_BOMB,     // falls with gravity; the spin bats it back up
    PROJ_RING,     // a shockwave expanding along the ground from `pos` (radius in `size`)
};

struct Projectile {
    u32 kind;
    vec3 pos, vel, up;
    f32 size;  // radius (orb, bomb) or ring radius (ring)
    f32 life;
    u32 deflected;
    i32 boss;  // owner
};

struct BossState {
    u32 kind;
    u32 active;     // spawned from the level
    u32 phase;      // 1..3; 4 = defeated
    u32 action;     // per-kind state machine
    f32 t;          // time in the current action
    f32 invuln;     // after a hit
    f32 cooldown;   // between attacks
    vec3 home;      // where the boss empty was
    vec3 axis;      // the empty's up axis
    f32 arena;      // apo_radius: planet / ring radius, or flip distance
    vec3 pos, vel, facing, up;
    f32 angle, speed, angle2;  // beams, arcs
    vec3 arc_dir, arc_axis;    // Burrower arc frame
    u32 inside;                 // Burrower arc goes through the hollow inside
    u32 stunned;
    u32 events;                 // BossEvent bits this tick
    u32 rng;
    u32 hull;                   // Admiral: kinematic body it rides
    vec3 hull_offset;
    u32 gravity_side;           // Inverter / Heart: which planetoid is down
};

#define MAX_BOSSES 8
#define MAX_PROJECTILES 64

struct BossWorld {
    u32 count;
    BossState bosses[MAX_BOSSES];
    Projectile projectiles[MAX_PROJECTILES];
    u32 projectile_count;
    // Gravity override (Inverter, Heart): inside `radius` of `center`, gravity pulls toward
    // `target` at `strength`.
    u32 grav_override;
    vec3 grav_center, grav_target;
    f32 grav_radius, grav_strength;
};

inline const char* boss_kind_name(u32 kind) {
    static const char* names[BOSS_KIND_COUNT] = {"strider", "burrower", "lantern", "inverter", "admiral", "heart"};
    return kind < BOSS_KIND_COUNT ? names[kind] : "?";
}
inline const char* boss_display_name(u32 kind) {
    static const char* names[BOSS_KIND_COUNT] = {"STRIDER", "BURROWER", "FROST LANTERN", "INVERTER", "ADMIRAL", "HEART OF APOAPSIS"};
    return kind < BOSS_KIND_COUNT ? names[kind] : "?";
}
inline u32 boss_kind_from_name(const char* name) {
    for (u32 i = 0; name && i < BOSS_KIND_COUNT; ++i)
        if (strcmp(name, boss_kind_name(i)) == 0) return i;
    return BOSS_KIND_COUNT;
}
