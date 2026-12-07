// Enemies (handoff "Entities", M5): walkers and flyers. Part of the deterministic sim: called
// from sim_step after the player has moved, so replays stay exact.
//
//   walker  patrols the ground near its home at walking pace, following the local gravity (it
//           walks around planetoids), turning at edges and every few seconds;
//   flyer   hovers near its home and chases the player when they come close.
//
// Combat (the handoff's "Spin ... stuns enemies"): the spin stuns any enemy within reach for a
// few seconds; landing on an enemy from above (a stomp), a ground pound landing near it, or
// touching a stunned one defeats it, bounces you up and drops a shard. Touching an active enemy
// any other way costs a pip and knocks you back, like a hazard.
//
// Enemies are spheres for collision with the player and use the level only to find the ground.

#include "game/entities.h"
#include "game/player_move.h"

// Tuning (placeholders; enemies get their own .cfg once there are more kinds).
static const f32 WALKER_SPEED = 2.5f;
static const f32 WALKER_LEASH = 8.0f;      // turns back beyond this distance from home
static const f32 WALKER_TURN_EVERY = 3.5f;
static const f32 FLYER_SPEED = 3.5f;
static const f32 FLYER_NOTICE = 12.0f;     // starts chasing within this distance
static const f32 FLYER_LEASH = 18.0f;
static const f32 STUN_TIME = 3.0f;
static const f32 SPIN_REACH = 1.3f;        // the spin's reach beyond the capsule
static const f32 POUND_REACH = 2.5f;       // a ground pound landing defeats enemies this close
static const f32 STOMP_BOUNCE = 9.0f;

static vec3 enemy_up(const SimWorld* w, vec3 p, vec3 fallback) {
    if (!w->grav) return V3(0, 1, 0);
    GravitySample s = gravity_sample(w->grav, p);
    return s.in_void ? fallback : normalize_or(-s.g, fallback);
}

// Moves a walker along the ground: step along its heading, then drop onto the ground found by a
// short sweep along -up. Returns false (and leaves it in place) when there is no ground ahead.
static bool walker_move(const SimWorld* w, Entity* e, vec3 up, f32 dt) {
    static u32 cand[COLL_MAX_CANDIDATES];
    vec3 next = e->pos + e->vel * dt;
    f32 r = e->radius;
    vec3 probe_from = next + up * (r + 0.5f);
    vec3 d = -up * 1.6f;
    vec3 a = probe_from, b = probe_from + d;
    vec3 ext = V3(r, r, r) + V3(0.1f, 0.1f, 0.1f);
    vec3 lo = V3(minf(a.x, b.x), minf(a.y, b.y), minf(a.z, b.z)) - ext;
    vec3 hi = V3(maxf(a.x, b.x), maxf(a.y, b.y), maxf(a.z, b.z)) + ext;
    u32 n = coll_gather(w->coll, lo, hi, cand, COLL_MAX_CANDIDATES);
    Capsule c = {probe_from, probe_from, r};
    SweepHit h = coll_sweep_capsule(w->coll, cand, n, c, d);
    if (!h.hit || h.start_solid || dot(h.normal, up) < 0.6f) return false;
    e->pos = probe_from + d * h.t + h.normal * 0.01f;
    return true;
}

static void hurt_player(GameplayState* g, PlayerState* p, vec3 from) {
    if (g->invulnerable > 0.0f || power_hazard_immune(&g->power)) return;
    g->invulnerable = 1.0f;
    g->events |= EV_HURT;
    vec3 away = normalize_or(reject_from(p->pos - from, p->up), V3(0, 0, 0));
    p->vel = away * 8.0f + p->up * 7.0f;
    p->flags &= ~(PF_GROUNDED | PF_SLIDING | PF_WALLRUN);
    p->flags |= PF_JUMPED;
    p->ground_body = -1;
    if (g->health > 0) g->health -= 1;
}

static void defeat_enemy(GameplayState* g, PlayerState* p, u32 index, bool bounce) {
    Entity e = g->entities.items[index];
    g->entities.remove(g->entities.handle_of(index));
    g->events |= EV_STOMP;
    // It drops a shard where it was.
    Entity shard = {};
    shard.type = ENT_SHARD;
    shard.pos = e.pos;
    shard.dir = e.dir;
    shard.radius = entity_default_radius(ENT_SHARD);
    shard.home = e.pos;
    if (g->entities.add(shard).gen) g->shards_total += 1;
    if (bounce) {
        f32 v_up = dot(p->vel, p->up);
        p->vel += p->up * (STOMP_BOUNCE - v_up);
        p->flags &= ~(PF_GROUNDED | PF_SLIDING | PF_POUND);
        p->flags |= PF_JUMPED;
        p->ground_body = -1;
    }
}

void enemies_step(GameplayState* g, PlayerState* p, const MoveTuning* m, const SimWorld* w, f32 dt) {
    f32 pr = m->capsule_radius;
    Capsule pc = player_capsule(p, pr);
    vec3 player_mid = (pc.p0 + pc.p1) * 0.5f;
    // A ground pound that has just landed (PF_POUND cleared, pound_time still running).
    bool pound_landed = !(p->flags & PF_POUND) && p->pound_time > 0.0f;
    if (pound_landed) p->pound_time = 0.0f;
    bool spinning = p->spin_time > 0.0f;

    for (u32 i = 0; i < MAX_ENTITIES; ++i) {
        if (!g->entities.alive[i]) continue;
        Entity* e = &g->entities.items[i];
        if (e->type != ENT_WALKER && e->type != ENT_FLYER) continue;
        vec3 up = enemy_up(w, e->pos, e->dir);
        e->dir = up;

        // Movement.
        if (e->state == ENEMY_STUNNED) {
            e->timer -= dt;
            if (e->timer <= 0.0f) e->state = ENEMY_ACTIVE;
        } else if (e->type == ENT_WALKER) {
            vec3 heading = normalize_or_zero(reject_from(e->vel, up));
            if (length_sq(heading) < 0.5f) {  // first tick: pick a heading from the home position
                vec3 t, b;
                basis_from_normal(up, &t, &b);
                heading = t;
                e->timer = WALKER_TURN_EVERY;
            }
            e->timer -= dt;
            vec3 to_home = reject_from(e->home - e->pos, up);
            if (length(to_home) > WALKER_LEASH && dot(heading, to_home) < 0.0f) {
                heading = normalize_or(to_home, heading);
            } else if (e->timer <= 0.0f) {
                heading = normalize_or_zero(cross(up, heading));  // a quarter turn
                e->timer = WALKER_TURN_EVERY;
            }
            e->vel = heading * WALKER_SPEED;
            if (!walker_move(w, e, up, dt)) e->vel = -e->vel;  // no ground ahead: turn around
        } else {  // flyer
            vec3 to_player = player_mid - e->pos;
            bool chase = length(to_player) < FLYER_NOTICE && length(player_mid - e->home) < FLYER_LEASH;
            vec3 target = chase ? player_mid : e->home;
            vec3 want = target - e->pos;
            f32 dist = length(want);
            vec3 v = dist > 0.05f ? want * (minf(FLYER_SPEED, dist * 2.0f) / dist) : V3(0, 0, 0);
            e->vel = lerp(e->vel, v, minf(dt * 3.0f, 1.0f));
            e->pos += e->vel * dt;
        }

        // Combat.
        vec3 axis = pc.p1 - pc.p0;
        f32 t = clampf(dot(e->pos - pc.p0, axis) / maxf(dot(axis, axis), 1e-9f), 0.0f, 1.0f);
        f32 dist = length(e->pos - (pc.p0 + axis * t)) - pr;  // from the capsule's surface
        if (spinning && e->state == ENEMY_ACTIVE && dist <= e->radius + SPIN_REACH) {
            e->state = ENEMY_STUNNED;
            e->timer = STUN_TIME;
            e->vel = V3(0, 0, 0);
            e->pos += normalize_or_zero(reject_from(e->pos - player_mid, up)) * 0.6f;
            g->events |= EV_STUN;
            continue;
        }
        // Blast Launcher explosions defeat enemies inside the blast (game/powerups.cpp).
        bool blasted = false;
        for (u32 b = 0; b < g->power.blast_count && !blasted; ++b)
            blasted = length(e->pos - g->power.blasts[b].pos) <= g->power.blasts[b].radius + e->radius;
        if (blasted) {
            defeat_enemy(g, p, i, false);
            continue;
        }
        if (pound_landed && dist <= e->radius + POUND_REACH) {
            defeat_enemy(g, p, i, false);
            continue;
        }
        if (dist > e->radius) continue;
        bool above = dot(p->pos - e->pos, up) > e->radius * 0.3f && dot(p->vel, up) < 1.0f;
        // Overdrive and a fast Shell Roll plough through enemies.
        bool ram = g->power.kind == POWER_OVERDRIVE || (g->power.rolling && length(p->vel) > 8.0f);
        if (above || ram || e->state == ENEMY_STUNNED || (p->flags & PF_POUND)) {
            defeat_enemy(g, p, i, above || !ram);
        } else {
            hurt_player(g, p, e->pos);
        }
    }
}
