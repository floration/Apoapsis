#pragma once
// Gameplay entities and state (M5, handoff "Entities" and "Player state").
//
// Entities live in fixed-size pools addressed by generation-checked handles (no generic ECS):
// a handle to a removed entity simply stops resolving. Behaviour is plain functions.
//
// The whole gameplay state (health, counts, checkpoint, and the entity pool itself) is part of
// the deterministic simulation: sim_step updates it from the player's movement, and replays
// record its starting value, so a replay that collects shards or gets launched stays exact.

#include <cstring>

#include "core/core_math.h"
#include "game/powerups.h"
#include "game/bosses.h"
#include "game/trials.h"

// --- generic pool --------------------------------------------------------------------------------

struct EntityHandle {
    u16 index;
    u16 gen;  // 0 is never a live generation, so a zeroed handle is invalid
};

template <typename T, u32 N>
struct Pool {
    T items[N];
    u16 gen[N];
    u8 alive[N];
    u32 live;

    void clear() {
        for (u32 i = 0; i < N; ++i) {
            gen[i] = (u16)(gen[i] + 1);
            if (gen[i] == 0) gen[i] = 1;
            alive[i] = 0;
        }
        live = 0;
    }
    EntityHandle add(const T& value) {
        for (u32 i = 0; i < N; ++i) {
            if (alive[i]) continue;
            alive[i] = 1;
            if (gen[i] == 0) gen[i] = 1;
            items[i] = value;
            live += 1;
            return {(u16)i, gen[i]};
        }
        return {0, 0};
    }
    T* get(EntityHandle h) { return h.gen && h.index < N && alive[h.index] && gen[h.index] == h.gen ? &items[h.index] : nullptr; }
    const T* get(EntityHandle h) const {
        return h.gen && h.index < N && alive[h.index] && gen[h.index] == h.gen ? &items[h.index] : nullptr;
    }
    void remove(EntityHandle h) {
        if (!get(h)) return;
        alive[h.index] = 0;
        gen[h.index] = (u16)(gen[h.index] + 1);
        if (gen[h.index] == 0) gen[h.index] = 1;
        live -= 1;
    }
    EntityHandle handle_of(u32 i) const { return {(u16)i, gen[i]}; }
};

// --- level entities ------------------------------------------------------------------------------

enum EntityType : u32 {
    ENT_SHARD = 0,    // restores a health pip, counts toward the level's bonus Core
    ENT_CORE,         // the main collectible
    ENT_CHECKPOINT,   // touching it moves the respawn point here
    ENT_HAZARD,       // touching it costs a pip and knocks you back
    ENT_LAUNCHPAD,    // launches you along `dir` at `value` m/s
    ENT_HEALTHUP,     // raises max health to 6 and refills it
    ENT_WALKER,       // enemy: patrols the ground around its home, following gravity (game/enemies.cpp)
    ENT_FLYER,        // enemy: hovers near its home and chases you when you come close
    ENT_BOSS,         // boss marker: value = BossKind, radius = arena size (game/bosses.cpp)
    ENT_GOAL,         // speed-challenge finish gate: value = gold par seconds (game/trials.cpp)
    ENT_POWERUP,      // equips the powerup in value (PowerKind; Blender: apo_power = "blast" ...)
    ENT_ANCHOR,       // grapple anchor: the Grapple Line snaps to it from radius m off the aim line
    ENT_WARP,         // hub dome door to another level: value = warp_value(level index, Cores needed)
    ENT_TYPE_COUNT,
};

struct Entity {
    u32 type;
    vec3 pos;
    vec3 dir;    // launch direction / "up" for drawing
    f32 radius;  // trigger radius (added to the capsule radius)
    f32 value;   // launch speed
    // Enemies (moving entities):
    vec3 home;   // where it was placed
    vec3 vel;    // m/s; for walkers the walking direction
    f32 timer;   // stun time left, or time to the next turn
    u32 state;   // EnemyState
};

enum EnemyState : u32 {
    ENEMY_ACTIVE = 0,
    ENEMY_STUNNED,  // spun: harmless for a few seconds, and defeated by touching it
};

#define MAX_ENTITIES 512

enum GameplayEvent : u32 {
    EV_SHARD = 1u << 0,
    EV_CORE = 1u << 1,
    EV_CHECKPOINT = 1u << 2,
    EV_HURT = 1u << 3,
    EV_DOWN = 1u << 4,      // health ran out: back to the checkpoint with full health
    EV_LAUNCH = 1u << 5,
    EV_HEALTHUP = 1u << 6,
    EV_FELL = 1u << 7,      // fell into the void (costs a pip)
    EV_STOMP = 1u << 8,     // defeated an enemy (stomp, ground pound, or kicking a stunned one)
    EV_STUN = 1u << 9,      // stunned an enemy with the spin
    EV_WARP = 1u << 10,     // stepped into an open warp: the game switches to level warp_to
    EV_WARP_LOCKED = 1u << 11,  // stepped into a warp that needs more Cores (warp_need)
};

struct GameplayState {
    u32 health, max_health;
    u32 shards, shards_total;
    u32 cores, cores_total;
    u32 deaths;
    vec3 checkpoint_pos;
    f32 checkpoint_yaw;
    i32 checkpoint_index;  // pool index of the active checkpoint, -1 for the level spawn
    f32 invulnerable;      // seconds left after a hit
    f32 launch_cooldown;
    u32 events;            // GameplayEvent bits raised this tick (for sound, HUD)
    PowerState power;      // equipped powerup, rockets, grapple (game/powerups.cpp)
    u32 cores_saved;       // Cores in the save slot, for warp gating (set by the game, not by the sim)
    i32 warp_to;           // level index of the last EV_WARP (-1: the target level does not exist)
    u32 warp_need;         // Cores the last touched warp needs
    f32 warp_cooldown;
    Pool<Entity, MAX_ENTITIES> entities;
    BossWorld bosses;  // boss state, projectiles, gravity override (game/bosses.cpp)
    TrialState trial;  // speed-challenge run timer and medal (game/trials.cpp)
};

void gameplay_reset(GameplayState* g, const Entity* defs, u32 count, vec3 spawn_pos, f32 spawn_yaw);
inline const char* entity_type_name(u32 type) {
    static const char* names[ENT_TYPE_COUNT] = {"shard", "core", "checkpoint", "hazard", "launchpad", "healthup", "walker", "flyer", "boss", "goal", "powerup", "anchor", "warp"};
    return type < ENT_TYPE_COUNT ? names[type] : "?";
}

inline u32 entity_type_from_name(const char* name) {  // ENT_TYPE_COUNT if unknown
    for (u32 i = 0; name && i < ENT_TYPE_COUNT; ++i)
        if (strcmp(name, entity_type_name(i)) == 0) return i;
    return ENT_TYPE_COUNT;
}

// Warps keep two small integers in Entity::value (the .pak entity has one number): the target's index
// in assets/levels/levels.txt (255 = unknown) and the Cores needed to open it.
inline f32 warp_value(u32 level_index, u32 cores) { return (f32)((cores & 0xFFFFu) * 256u + (level_index & 0xFFu)); }
inline u32 warp_level(f32 value) { return (u32)value & 0xFFu; }
inline u32 warp_cores(f32 value) { return (u32)value >> 8; }
#define WARP_NO_LEVEL 255u

// Core entities already collected in an earlier visit (state = CORE_SAVED) can be collected again
// but count for nothing; they are drawn as ghosts.
#define CORE_SAVED 1u

inline f32 entity_default_radius(u32 type) {
    const f32 r[ENT_TYPE_COUNT] = {0.6f, 1.0f, 1.2f, 0.8f, 1.5f, 0.7f, 0.6f, 0.5f, 20.0f, 2.5f, 0.9f, 2.5f, 2.0f};
    return type < ENT_TYPE_COUNT ? r[type] : 1.0f;
}
