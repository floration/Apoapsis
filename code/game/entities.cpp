// Gameplay entities (M5). See entities.h. gameplay_step runs inside sim_step, after the move.

#include "game/entities.h"

void bosses_reset(BossWorld* bw, const Entity* defs, u32 count);  // game/bosses.cpp
void trial_reset(TrialState* t, const Entity* defs, u32 count);    // game/trials.cpp

#include <cstring>

#include "game/player_move.h"

void gameplay_reset(GameplayState* g, const Entity* defs, u32 count, vec3 spawn_pos, f32 spawn_yaw) {
    memset(g, 0, sizeof(*g));
    g->health = g->max_health = 3;
    g->checkpoint_pos = spawn_pos;
    g->checkpoint_yaw = spawn_yaw;
    g->checkpoint_index = -1;
    g->entities.clear();
    for (u32 i = 0; i < count; ++i) {
        if (defs[i].type >= ENT_TYPE_COUNT) continue;
        Entity e = defs[i];
        e.home = e.pos;  // enemies wander from here
        e.vel = V3(0, 0, 0);
        e.timer = 0.0f;
        e.state = ENEMY_ACTIVE;
        g->entities.add(e);
        if (defs[i].type == ENT_SHARD) g->shards_total += 1;
        if (defs[i].type == ENT_CORE) g->cores_total += 1;
    }
    bosses_reset(&g->bosses, defs, count);
    trial_reset(&g->trial, defs, count);
}

// Distance from a point to the player's capsule axis.
static f32 capsule_distance(const PlayerState* p, f32 radius, vec3 q) {
    Capsule c = player_capsule(p, radius);
    vec3 ab = c.p1 - c.p0;
    f32 t = clampf(dot(q - c.p0, ab) / maxf(dot(ab, ab), 1e-9f), 0.0f, 1.0f);
    return length(q - (c.p0 + ab * t));
}

void gameplay_step(GameplayState* g, PlayerState* p, const MoveTuning* m, f32 dt) {
    g->events = 0;
    g->invulnerable = maxf(g->invulnerable - dt, 0.0f);
    g->launch_cooldown = maxf(g->launch_cooldown - dt, 0.0f);
    g->warp_cooldown = maxf(g->warp_cooldown - dt, 0.0f);
    f32 r = m->capsule_radius;
    for (u32 i = 0; i < MAX_ENTITIES; ++i) {
        if (!g->entities.alive[i]) continue;
        Entity* e = &g->entities.items[i];
        if (capsule_distance(p, r, e->pos) > r + e->radius) continue;
        switch (e->type) {
            case ENT_SHARD:
                g->shards += 1;
                if (g->health < g->max_health) g->health += 1;
                g->entities.remove(g->entities.handle_of(i));
                g->events |= EV_SHARD;
                break;
            case ENT_CORE:
                if (e->state != CORE_SAVED) g->cores += 1;
                g->entities.remove(g->entities.handle_of(i));
                g->events |= EV_CORE;
                break;
            case ENT_HEALTHUP:
                g->max_health = 6;
                g->health = g->max_health;
                g->entities.remove(g->entities.handle_of(i));
                g->events |= EV_HEALTHUP;
                break;
            case ENT_CHECKPOINT:
                if (g->checkpoint_index != (i32)i) {
                    g->checkpoint_index = (i32)i;
                    g->checkpoint_pos = e->pos + e->dir * 0.05f;
                    g->checkpoint_yaw = p->yaw;
                    g->events |= EV_CHECKPOINT;
                }
                break;
            case ENT_LAUNCHPAD:
                if (g->launch_cooldown <= 0.0f) {
                    p->vel = e->dir * e->value;
                    p->flags &= ~(PF_GROUNDED | PF_SLIDING);
                    p->flags |= PF_JUMPED;
                    p->ground_body = -1;
                    g->launch_cooldown = 0.5f;
                    g->events |= EV_LAUNCH;
                }
                break;
            case ENT_WARP:
                if (g->warp_cooldown <= 0.0f) {
                    u32 need = warp_cores(e->value), level = warp_level(e->value);
                    g->warp_need = need;
                    g->warp_to = level == WARP_NO_LEVEL ? -1 : (i32)level;
                    g->events |= g->cores_saved >= need ? EV_WARP : EV_WARP_LOCKED;
                    g->warp_cooldown = 1.0f;
                }
                break;
            case ENT_POWERUP:
                power_give(g, (u32)e->value, m);  // the pickup stays: come back for it after losing it
                break;
            case ENT_HAZARD:
                if (g->invulnerable <= 0.0f && !power_hazard_immune(&g->power)) {
                    g->invulnerable = 1.0f;
                    g->events |= EV_HURT;
                    vec3 away = normalize_or(reject_from(p->pos - e->pos, p->up), V3(0, 0, 0));
                    p->vel = away * 8.0f + p->up * 7.0f;
                    p->flags &= ~(PF_GROUNDED | PF_SLIDING);
                    p->flags |= PF_JUMPED;
                    p->ground_body = -1;
                    if (g->health > 0) g->health -= 1;
                }
                break;
        }
    }
}
