// Bosses (handoff "Bosses"). See bosses.h for the designs. Runs inside sim_step after enemies,
// reusing the enemy helpers (ground snapping, hurting the player). Deterministic: the only
// randomness is a per-boss LCG seeded from the level.

#include "game/bosses.h"
#include "game/entities.h"
#include "game/player_move.h"

// --- helpers -------------------------------------------------------------------------------------

static f32 boss_rand(BossState* b) {
    b->rng = b->rng * 1664525u + 1013904223u;
    return (f32)(b->rng >> 8) / 16777216.0f;
}

struct PlayerView {
    Capsule c;
    vec3 mid, feet, up, vel;
    f32 r;
    bool spinning, pounding, pound_landed, grounded;
};

static f32 player_distance(const PlayerView& pv, vec3 q) {
    vec3 ab = pv.c.p1 - pv.c.p0;
    f32 t = clampf(dot(q - pv.c.p0, ab) / maxf(dot(ab, ab), 1e-9f), 0.0f, 1.0f);
    return length(q - (pv.c.p0 + ab * t)) - pv.r;  // from the capsule's surface
}

static void boss_spawn_projectile(BossWorld* bw, u32 kind, vec3 pos, vec3 vel, vec3 up, f32 size, f32 life, i32 boss) {
    if (bw->projectile_count >= MAX_PROJECTILES) return;
    Projectile* pr = &bw->projectiles[bw->projectile_count++];
    *pr = {};
    pr->kind = kind;
    pr->pos = pos;
    pr->vel = vel;
    pr->up = up;
    pr->size = size;
    pr->life = life;
    pr->boss = boss;
}

static void bounce_player(PlayerState* p, vec3 away, f32 up_speed, f32 out_speed) {
    p->vel = reject_from(normalize_or_zero(away), p->up) * out_speed + p->up * up_speed;
    p->flags &= ~(PF_GROUNDED | PF_SLIDING | PF_POUND | PF_WALLRUN);
    p->flags |= PF_JUMPED;
    p->ground_body = -1;
}

static void boss_hit(GameplayState* g, u32 index) {
    BossWorld* bw = &g->bosses;
    BossState* b = &bw->bosses[index];
    if (b->invuln > 0.0f || b->phase > 3) return;
    b->invuln = 2.5f;
    b->phase += 1;
    b->action = 0;
    b->t = 0.0f;
    b->stunned = 0;
    b->events |= BEV_HIT;
    // Its projectiles vanish so the next phase starts clean.
    for (u32 i = 0; i < bw->projectile_count;)
        if (bw->projectiles[i].boss == (i32)index) bw->projectiles[i] = bw->projectiles[--bw->projectile_count];
        else ++i;
    if (b->phase > 3) {
        b->events |= BEV_DEFEATED;
        Entity core = {};
        core.type = ENT_CORE;
        core.pos = b->pos + b->up * 2.5f;
        core.dir = b->up;
        core.radius = entity_default_radius(ENT_CORE);
        core.home = core.pos;
        if (g->entities.add(core).gen) g->cores_total += 1;
    } else {
        b->events |= BEV_PHASE;
    }
}

// The spin bats orbs and bombs back toward their owner; a deflected one that reaches its owner
// counts as a hit for the bosses that are beaten that way.
static void step_projectiles(GameplayState* g, PlayerState* p, const PlayerView& pv, const SimWorld* w, f32 dt) {
    BossWorld* bw = &g->bosses;
    for (u32 i = 0; i < bw->projectile_count;) {
        Projectile* pr = &bw->projectiles[i];
        bool remove = false;
        pr->life -= dt;
        BossState* owner = pr->boss >= 0 ? &bw->bosses[pr->boss] : nullptr;
        if (pr->kind == PROJ_RING) {
            pr->size += pr->vel.x * dt;
            vec3 rel = reject_from(pv.feet - pr->pos, pr->up);
            f32 height = absf(dot(pv.feet - pr->pos, pr->up));
            if (pv.grounded && height < 1.5f && absf(length(rel) - pr->size) < 0.7f) {
                hurt_player(g, p, pr->pos);
            }
        } else {
            if (pr->kind == PROJ_BOMB && !pr->deflected) {
                vec3 grav = V3(0, -25, 0);
                if (bw->grav_override && length(pr->pos - bw->grav_center) < bw->grav_radius)
                    grav = normalize_or_zero(bw->grav_target - pr->pos) * bw->grav_strength;
                else if (w->grav) grav = gravity_sample(w->grav, pr->pos).g;
                pr->vel += grav * dt;
            }
            pr->pos += pr->vel * dt;
            if (!pr->deflected && player_distance(pv, pr->pos) < pr->size) {
                if (pv.spinning && owner) {
                    pr->deflected = 1;
                    pr->vel = normalize_or(owner->pos - pr->pos, pv.up) * 30.0f;
                    pr->life = 3.0f;
                    owner->events |= BEV_DEFLECT;
                } else {
                    hurt_player(g, p, pr->pos);
                    remove = true;
                }
            }
            if (pr->deflected && owner && length(owner->pos - pr->pos) < 2.8f) {
                bool counts = owner->kind == BOSS_INVERTER || (owner->kind == BOSS_HEART && owner->phase == 2);
                if (counts && owner->invuln <= 0.0f && owner->phase <= 3) {
                    boss_hit(g, (u32)pr->boss);  // also clears this boss's projectiles (this one included)
                    return;
                }
                remove = true;
            }
        }
        if (pr->life <= 0.0f) remove = true;
        if (remove) bw->projectiles[i] = bw->projectiles[--bw->projectile_count];
        else ++i;
    }
}

// Landing on a point from above (falling, or ground-pounding) within `radius`.
static bool stomped(const PlayerView& pv, vec3 point, vec3 up, f32 radius) {
    vec3 rel = pv.feet - point;
    f32 h = dot(rel, up);
    f32 side = length(reject_from(rel, up));
    return side < radius && h > -0.4f && h < 1.2f && (dot(pv.vel, up) < 1.0f || pv.pounding);
}

static vec3 any_perpendicular(vec3 n) {
    vec3 t, b;
    basis_from_normal(normalize_or(n, V3(0, 1, 0)), &t, &b);
    return t;
}

// Angle of a point around an axis through `center`, measured in the (t, b) basis of the axis.
static f32 angle_around(vec3 center, vec3 axis, vec3 q) {
    vec3 t, b;
    basis_from_normal(axis, &t, &b);
    vec3 rel = q - center;
    return std::atan2(dot(rel, b), dot(rel, t));
}

static f32 angle_diff(f32 a, f32 b) {
    f32 d = std::fmod(a - b, TAU32);
    if (d > PI32) d -= TAU32;
    if (d < -PI32) d += TAU32;
    return d;
}

// --- STRIDER ---------------------------------------------------------------------------------------

enum StriderAction : u32 { ST_CHASE = 0, ST_TELL, ST_CHARGE, ST_DIZZY, ST_STOMP_TELL, ST_STOMP };
static const f32 STRIDER_R = 2.0f, STRIDER_CROUCH_R = 1.15f;

static bool strider_crouched(const BossState* b) {
    return b->action == ST_TELL || b->action == ST_DIZZY || b->action == ST_STOMP_TELL;
}

// Body sphere: the crouch lowers it so its back comes within jumping reach.
static void strider_body(const BossState* b, vec3* center, f32* radius) {
    vec3 ground = b->pos - b->up * STRIDER_R;
    *radius = strider_crouched(b) ? STRIDER_CROUCH_R : STRIDER_R;
    *center = ground + b->up * *radius;
}

static void strider_step(GameplayState* g, u32 index, PlayerState* p, const PlayerView& pv, const SimWorld* w, f32 dt) {
    BossState* b = &g->bosses.bosses[index];
    b->up = enemy_up(w, b->pos, b->up);
    f32 base = 3.0f + 1.5f * (f32)(b->phase - 1);
    vec3 to_player = normalize_or(reject_from(pv.mid - b->pos, b->up), b->facing);
    f32 speed = 0.0f;
    b->t += dt;
    switch (b->action) {
        case ST_CHASE:
            b->facing = normalize_or(lerp(b->facing, to_player, minf(dt * 2.0f, 1.0f)), to_player);
            speed = base;
            if (b->t > 3.0f - 0.5f * (f32)(b->phase - 1)) {
                b->action = ST_TELL;
                b->t = 0.0f;
                b->events |= BEV_TELL;
            }
            break;
        case ST_TELL:
            b->facing = to_player;
            if (b->t > 0.9f) {
                b->action = ST_CHARGE;
                b->t = 0.0f;
                b->events |= BEV_ATTACK;
            }
            break;
        case ST_CHARGE:
            speed = base * 3.0f;
            if (b->t > 1.6f) {
                b->action = ST_DIZZY;
                b->t = 0.0f;
            }
            break;
        case ST_DIZZY:
            if (b->t > 2.2f) {
                b->action = b->phase >= 2 ? ST_STOMP_TELL : ST_CHASE;
                b->t = 0.0f;
                if (b->action == ST_STOMP_TELL) b->events |= BEV_TELL;
            }
            break;
        case ST_STOMP_TELL:
            if (b->t > 0.6f) {
                b->action = ST_STOMP;
                b->t = 0.0f;
            }
            break;
        case ST_STOMP: {
            vec3 ground = b->pos - b->up * STRIDER_R;
            boss_spawn_projectile(&g->bosses, PROJ_RING, ground, V3(11.0f, 0, 0), b->up, STRIDER_R, 2.2f, (i32)index);
            if (b->phase >= 3) {
                for (i32 k = -1; k <= 1; ++k) {
                    vec3 side = normalize_or_zero(cross(b->up, to_player));
                    vec3 dir = normalize_or(pv.mid - b->pos + side * (3.0f * (f32)k), to_player);
                    boss_spawn_projectile(&g->bosses, PROJ_ORB, b->pos + b->up * 1.5f, dir * 12.0f, b->up, 0.5f, 5.0f, (i32)index);
                }
            }
            b->events |= BEV_ATTACK;
            b->action = ST_CHASE;
            b->t = 0.0f;
            break;
        }
    }
    if (speed > 0.0f) {
        Entity tmp = {};
        tmp.pos = b->pos;
        tmp.radius = STRIDER_R;
        tmp.vel = b->facing * speed;
        if (walker_move(w, &tmp, b->up, dt)) b->pos = tmp.pos;
        else if (b->action == ST_CHARGE) {  // ran out of ground: stop the charge, dizzy
            b->action = ST_DIZZY;
            b->t = 0.0f;
        }
    }
    // Combat.
    vec3 center;
    f32 radius;
    strider_body(b, &center, &radius);
    vec3 back = center + b->up * radius;
    if (b->invuln <= 0.0f && stomped(pv, back, b->up, radius * 0.8f)) {
        boss_hit(g, index);
        bounce_player(p, pv.mid - center, 13.0f, 7.0f);
    } else if (player_distance(pv, center) < radius) {
        hurt_player(g, p, center);
    }
}

// --- LANTERN -----------------------------------------------------------------------------------

enum LanternAction : u32 { LA_SWEEP = 0, LA_OVERHEAT, LA_FLICKER };

static vec3 lantern_turret(const BossState* b) {
    vec3 t = any_perpendicular(b->axis);
    f32 tube = b->arena * 0.3f;
    return b->home + t * b->arena + b->axis * (tube + 0.9f);
}

static void lantern_step(GameplayState* g, u32 index, PlayerState* p, const PlayerView& pv, f32 dt) {
    BossState* b = &g->bosses.bosses[index];
    b->up = b->axis;
    b->pos = lantern_turret(b);
    f32 dir = b->speed >= 0.0f ? 1.0f : -1.0f;
    f32 omega = 0.45f + 0.1f * (f32)(b->phase - 1);
    b->t += dt;
    if (b->action == LA_SWEEP) {
        b->angle += dir * omega * dt;
        b->angle2 += omega * dt;
        f32 tube = b->arena * 0.3f;
        f32 pa = angle_around(b->home, b->axis, pv.mid);
        vec3 rel = pv.mid - b->home;
        f32 ring_dist = absf(length(reject_from(rel, b->axis)) - b->arena);
        bool near_ring = ring_dist < tube + 3.0f && absf(dot(rel, b->axis)) < tube + 3.0f;
        u32 beams = b->phase >= 2 ? 2u : 1u;
        for (u32 k = 0; k < beams && near_ring; ++k) {
            f32 a = b->angle + PI32 * (f32)k;
            if (absf(angle_diff(pa, a)) < 0.09f) hurt_player(g, p, b->home + reject_from(rel, b->axis));
        }
        if (b->angle2 >= TAU32) {  // a full lap: overheat
            b->action = LA_OVERHEAT;
            b->t = 0.0f;
            b->angle2 = 0.0f;
            b->events |= BEV_ATTACK;
        } else if (b->phase >= 3 && b->angle2 > PI32 && b->cooldown <= 0.0f) {
            b->action = LA_FLICKER;  // about to reverse
            b->t = 0.0f;
            b->cooldown = 99.0f;
            b->events |= BEV_TELL;
        }
    } else if (b->action == LA_FLICKER) {
        if (b->t > 1.0f) {
            b->speed = -b->speed;
            if (b->speed == 0.0f) b->speed = -1.0f;
            b->action = LA_SWEEP;
            b->t = 0.0f;
        }
    } else {  // overheated: the core opens
        bool hit = player_distance(pv, b->pos) < 1.6f && (pv.spinning || pv.pounding || pv.pound_landed ||
                                                           stomped(pv, b->pos, b->up, 1.6f));
        if (hit && b->invuln <= 0.0f) {
            boss_hit(g, index);
            bounce_player(p, pv.mid - b->pos, 10.0f, 9.0f);
        }
        if (b->t > 4.5f) {
            b->action = LA_SWEEP;
            b->t = 0.0f;
            b->cooldown = 0.0f;
            b->events |= BEV_TELL;
        }
    }
    if (b->speed == 0.0f) b->speed = 1.0f;
}

// --- BURROWER ------------------------------------------------------------------------------------

enum BurrowerAction : u32 { BU_WAIT = 0, BU_TELL, BU_ARC, BU_STUNNED };
static const f32 BURROWER_HEIGHT = 6.0f, BURROWER_SPAN = 1.1f;
#define BURROWER_SEGMENTS 7

static vec3 burrower_point(const BossState* b, f32 s) {
    f32 a = (s - 0.5f) * BURROWER_SPAN;
    vec3 dir = quat_rotate(quat_axis_angle(b->arc_axis, a), b->arc_dir);
    f32 h = BURROWER_HEIGHT * std::sin(PI32 * clampf(s, 0.0f, 1.0f));
    // Outside arcs rise from the outer surface (arena); inside ones from the inner surface, one metre in.
    return b->home + dir * (b->inside ? b->arena - 1.0f - h : b->arena + h);
}

static f32 burrower_duration(const BossState* b) { return 3.2f - 0.6f * (f32)(b->phase - 1); }

static void burrower_step(GameplayState* g, u32 index, PlayerState* p, const PlayerView& pv, f32 dt) {
    BossState* b = &g->bosses.bosses[index];
    b->t += dt;
    switch (b->action) {
        case BU_WAIT:
            if (b->t > 1.5f) {
                // Burst out near the player: aim the arc so it passes close to them.
                vec3 to_player = normalize_or(pv.mid - b->home, b->axis);
                vec3 side = normalize_or(any_perpendicular(to_player) + to_player * 0.0f, b->axis);
                f32 twist = boss_rand(b) * TAU32;
                vec3 tangent = quat_rotate(quat_axis_angle(to_player, twist), side);
                b->arc_axis = normalize_or(cross(to_player, tangent), b->axis);
                b->arc_dir = quat_rotate(quat_axis_angle(b->arc_axis, -BURROWER_SPAN * 0.25f), to_player);
                b->inside = b->phase >= 2 ? (u32)(length(pv.mid - b->home) < b->arena) : 0u;
                b->action = BU_TELL;
                b->t = 0.0f;
                b->events |= BEV_TELL;
            }
            break;
        case BU_TELL:
            b->pos = burrower_point(b, 0.0f);
            if (b->t > 1.2f) {
                b->action = BU_ARC;
                b->t = 0.0f;
                b->events |= BEV_ATTACK;
            }
            break;
        case BU_ARC: {
            f32 s = b->t / burrower_duration(b);
            b->angle = s;
            b->pos = burrower_point(b, s);
            b->up = normalize_or(b->pos - b->home, b->axis);
            if (b->inside) b->up = -b->up;
            bool exposed = std::sin(PI32 * clampf(s, 0.0f, 1.0f)) > 0.15f;
            if (exposed && pv.spinning && player_distance(pv, b->pos) < 2.2f) {
                b->action = BU_STUNNED;
                b->t = 0.0f;
                b->stunned = 1;
                vec3 dir = normalize_or(b->pos - b->home, b->axis);
                b->pos = b->home + dir * (b->inside ? b->arena - 1.9f : b->arena + 0.9f);  // drops to the ground
                b->events |= BEV_TELL;
                break;
            }
            for (u32 k = 0; k < BURROWER_SEGMENTS; ++k) {
                f32 sk = s - 0.06f * (f32)k;
                if (sk <= 0.0f || sk >= 1.0f) continue;
                if (player_distance(pv, burrower_point(b, sk)) < 1.0f) {
                    hurt_player(g, p, burrower_point(b, sk));
                    break;
                }
            }
            if (s >= 1.0f + 0.06f * BURROWER_SEGMENTS) {
                b->action = BU_WAIT;
                b->t = 0.0f;
            }
            break;
        }
        case BU_STUNNED: {
            vec3 ground_up = normalize_or(b->pos - b->home, b->axis);
            if (b->inside) ground_up = -ground_up;
            b->up = ground_up;
            if (b->invuln <= 0.0f && (stomped(pv, b->pos, ground_up, 1.5f) ||
                                       (pv.pound_landed && player_distance(pv, b->pos) < 2.5f))) {
                boss_hit(g, index);
                bounce_player(p, pv.mid - b->pos, 11.0f, 6.0f);
            } else if (b->t > 3.5f) {
                b->action = BU_WAIT;
                b->t = 0.0f;
                b->stunned = 0;
            }
            break;
        }
    }
}

// --- INVERTER --------------------------------------------------------------------------------------

enum InverterAction : u32 { IN_CALM = 0, IN_SIREN };

static void inverter_gravity(BossWorld* bw, const BossState* b) {
    bw->grav_override = 1;
    bw->grav_center = b->home;
    bw->grav_radius = b->arena * 2.0f + 25.0f;
    bw->grav_target = b->home + b->axis * (b->gravity_side ? b->arena : -b->arena);
    bw->grav_strength = 25.0f;
}

static void inverter_step(GameplayState* g, u32 index, PlayerState* p, const PlayerView& pv, f32 dt) {
    (void)p;
    BossState* b = &g->bosses.bosses[index];
    b->t += dt;
    b->angle += dt * 0.35f;
    vec3 t = any_perpendicular(b->axis), bb = cross(b->axis, t);
    b->pos = b->home + (t * std::cos(b->angle) + bb * std::sin(b->angle)) * 6.0f + b->axis * (0.8f * std::sin(b->angle * 2.3f));
    b->up = b->axis;
    f32 flip_every = 9.0f - 2.0f * (f32)(b->phase - 1);
    if (b->action == IN_CALM && b->t > flip_every - 1.5f) {
        b->action = IN_SIREN;
        b->events |= BEV_TELL;
    } else if (b->action == IN_SIREN && b->t > flip_every) {
        b->gravity_side ^= 1u;
        b->action = IN_CALM;
        b->t = 0.0f;
        b->events |= BEV_FLIP;
    }
    inverter_gravity(&g->bosses, b);
    b->cooldown -= dt;
    if (b->cooldown <= 0.0f) {
        b->cooldown = 2.6f - 0.5f * (f32)(b->phase - 1);
        u32 n = b->phase;
        for (u32 k = 0; k < n; ++k) {
            vec3 aim = normalize_or(pv.mid - b->pos, -b->axis);
            vec3 jitter = (t * (boss_rand(b) - 0.5f) + bb * (boss_rand(b) - 0.5f)) * 0.5f;
            boss_spawn_projectile(&g->bosses, PROJ_BOMB, b->pos - b->axis * 1.5f, (aim + jitter) * 7.0f, b->axis, 0.6f, 7.0f, (i32)index);
        }
        b->events |= BEV_ATTACK;
    }
}

// --- ADMIRAL ---------------------------------------------------------------------------------------

enum AdmiralAction : u32 { AD_PATROL = 0, AD_TELL };

static void admiral_place(BossState* b, const KinSet* kin) {
    if (!kin || b->hull >= kin->count) {
        b->pos = b->home;
        return;
    }
    const KinBody* k = &kin->b[b->hull];
    b->pos = k->pos + quat_rotate(k->rot, b->hull_offset);
    b->up = quat_rotate(k->rot, V3(0, 1, 0));
}

static void admiral_step(GameplayState* g, u32 index, PlayerState* p, const PlayerView& pv, const SimWorld* w, f32 dt) {
    BossState* b = &g->bosses.bosses[index];
    if ((u32)b->angle2 != b->phase) {  // a new phase: move to the next hull
        bool first = b->angle2 == 0.0f;
        b->angle2 = (f32)b->phase;
        if (!first && w->kin && w->kin->count) {
            b->hull = (b->hull + 1) % w->kin->count;
            b->hull_offset = V3(0, w->kin->b[b->hull].half.y, 0);  // stands on top of it
        }
    }
    admiral_place(b, w->kin);
    b->t += dt;
    f32 every = 3.2f - 0.6f * (f32)(b->phase - 1);
    if (b->action == AD_PATROL && b->t > every - 0.8f) {
        b->action = AD_TELL;
        b->events |= BEV_TELL;
    } else if (b->action == AD_TELL && b->t > every) {
        u32 n = 1 + 2 * b->phase;
        vec3 aim = normalize_or(pv.mid - b->pos, b->facing);
        vec3 side = normalize_or(cross(b->up, aim), any_perpendicular(aim));
        for (u32 k = 0; k < n; ++k) {
            f32 spread = ((f32)k - (f32)(n - 1) * 0.5f) * 0.12f;
            vec3 dir = normalize_or(aim + side * spread, aim);
            boss_spawn_projectile(&g->bosses, PROJ_ORB, b->pos + b->up * 1.2f, dir * 14.0f, b->up, 0.45f, 5.0f, (i32)index);
        }
        b->facing = aim;
        b->action = AD_PATROL;
        b->t = 0.0f;
        b->events |= BEV_ATTACK;
    }
    if (b->invuln <= 0.0f && (stomped(pv, b->pos + b->up * 1.0f, b->up, 1.2f) ||
                               (pv.pound_landed && player_distance(pv, b->pos) < 2.5f))) {
        boss_hit(g, index);
        bounce_player(p, pv.mid - b->pos, 12.0f, 8.0f);
    } else if (player_distance(pv, b->pos + b->up * 0.6f) < 0.9f) {
        hurt_player(g, p, b->pos);
    }
}

// --- HEART -----------------------------------------------------------------------------------------

// Phase 1: the Lantern's beam around the core planet, the eye opens after each lap.
// Phase 2: the Inverter's bombs (bat them back into the eye) and gravity flips between the core
//          and an outer shell point.
// Phase 3: the Strider's shockwaves and orbs; the eye sinks after each ring: stomp it.
static void heart_step(GameplayState* g, u32 index, PlayerState* p, const PlayerView& pv, f32 dt) {
    BossState* b = &g->bosses.bosses[index];
    b->up = b->axis;
    vec3 eye_top = b->home + b->axis * (b->arena + 1.6f);
    b->pos = eye_top;
    b->t += dt;
    if (b->phase == 1) {
        // Reuse the lantern sweep, with the beam around the core.
        f32 omega = 0.5f;
        if (b->action == 0) {
            b->angle += omega * dt;
            b->angle2 += omega * dt;
            f32 pa = angle_around(b->home, b->axis, pv.mid);
            f32 h = absf(dot(pv.mid - b->home, b->axis));
            if (h < b->arena * 0.6f && absf(angle_diff(pa, b->angle)) < 0.1f) hurt_player(g, p, b->home);
            if (b->angle2 >= TAU32) {
                b->action = 1;
                b->t = 0.0f;
                b->angle2 = 0.0f;
                b->events |= BEV_ATTACK;
            }
        } else {
            bool hit = player_distance(pv, eye_top) < 1.8f && (pv.spinning || pv.pound_landed || stomped(pv, eye_top, b->up, 1.8f));
            if (hit && b->invuln <= 0.0f) {
                boss_hit(g, index);
                bounce_player(p, pv.mid - b->home, 12.0f, 6.0f);
            } else if (b->t > 4.5f) {
                b->action = 0;
                b->t = 0.0f;
                b->events |= BEV_TELL;
            }
        }
    } else if (b->phase == 2) {
        // Bombs to bat back, gravity flips toward an outer point and back.
        f32 flip_every = 7.0f;
        if (b->t > flip_every - 1.5f && b->action == 0) {
            b->action = 1;
            b->events |= BEV_TELL;
        }
        if (b->t > flip_every) {
            b->gravity_side ^= 1u;
            b->action = 0;
            b->t = 0.0f;
            b->events |= BEV_FLIP;
        }
        if (b->gravity_side) {
            BossWorld* bw = &g->bosses;
            bw->grav_override = 1;
            bw->grav_center = b->home;
            bw->grav_radius = b->arena + 30.0f;
            bw->grav_target = b->home + b->axis * (b->arena + 22.0f);
            bw->grav_strength = 20.0f;
        }
        b->cooldown -= dt;
        if (b->cooldown <= 0.0f) {
            b->cooldown = 2.0f;
            vec3 aim = normalize_or(pv.mid - eye_top, -b->axis);
            boss_spawn_projectile(&g->bosses, PROJ_BOMB, eye_top + aim * 1.5f, aim * 8.0f, b->axis, 0.6f, 7.0f, (i32)index);
            b->events |= BEV_ATTACK;
        }
    } else if (b->phase == 3) {
        // Shockwave rings from the eye's base, then the eye sinks into reach for a moment.
        bool sunk = b->action == 1;
        vec3 eye = sunk ? b->home + b->axis * (b->arena + 0.4f) : eye_top;
        b->pos = eye;
        if (b->action == 0 && b->t > 3.0f) {
            boss_spawn_projectile(&g->bosses, PROJ_RING, b->home + b->axis * b->arena, V3(9.0f, 0, 0), b->axis, 1.5f, 2.6f, (i32)index);
            vec3 aim = normalize_or(pv.mid - eye, b->axis);
            boss_spawn_projectile(&g->bosses, PROJ_ORB, eye + aim, aim * 12.0f, b->axis, 0.5f, 5.0f, (i32)index);
            b->action = 1;
            b->t = 0.0f;
            b->events |= BEV_ATTACK;
        } else if (b->action == 1) {
            if (b->invuln <= 0.0f && (stomped(pv, eye, b->up, 1.6f) || (pv.pound_landed && player_distance(pv, eye) < 2.5f))) {
                boss_hit(g, index);
                bounce_player(p, pv.mid - b->home, 13.0f, 6.0f);
            } else if (b->t > 2.5f) {
                b->action = 0;
                b->t = 0.0f;
                b->events |= BEV_TELL;
            }
        }
    }
}

// --- entry points ----------------------------------------------------------------------------------

void bosses_reset(BossWorld* bw, const Entity* defs, u32 count) {
    memset(bw, 0, sizeof(*bw));
    for (u32 i = 0; i < count && bw->count < MAX_BOSSES; ++i) {
        if (defs[i].type != ENT_BOSS) continue;
        BossState* b = &bw->bosses[bw->count++];
        b->kind = (u32)defs[i].value < BOSS_KIND_COUNT ? (u32)defs[i].value : BOSS_STRIDER;
        b->active = 1;
        b->phase = 1;
        b->home = defs[i].pos;
        b->axis = normalize_or(defs[i].dir, V3(0, 1, 0));
        b->arena = defs[i].radius;
        b->pos = b->home;
        b->up = b->axis;
        b->facing = any_perpendicular(b->axis);
        b->speed = 1.0f;
        b->angle = PI32;  // beams start opposite the turret
        b->rng = 0x9E3779B9u * (i + 1);
        b->hull = 0xFFFFFFFFu;
    }
}

void bosses_step(GameplayState* g, PlayerState* p, const MoveTuning* m, const SimWorld* w, f32 dt) {
    BossWorld* bw = &g->bosses;
    bw->grav_override = 0;
    PlayerView pv;
    pv.r = m->capsule_radius;
    pv.c = player_capsule(p, pv.r);
    pv.mid = (pv.c.p0 + pv.c.p1) * 0.5f;
    pv.feet = p->pos;
    pv.up = p->up;
    pv.vel = p->vel;
    pv.spinning = p->spin_time > 0.0f;
    pv.pounding = (p->flags & PF_POUND) != 0;
    pv.pound_landed = !(p->flags & PF_POUND) && p->pound_time > 0.0f;  // (enemies_step also clears this)
    pv.grounded = (p->flags & PF_GROUNDED) != 0;
    for (u32 i = 0; i < bw->count; ++i) {
        BossState* b = &bw->bosses[i];
        b->events = 0;
        if (!b->active || b->phase > 3) {
            b->events = 0;
            continue;
        }
        b->invuln = maxf(b->invuln - dt, 0.0f);
        // Engaged only while the player is near its arena.
        f32 engage = b->kind == BOSS_INVERTER ? b->arena * 2.0f + 25.0f : b->arena + 30.0f;
        if (b->kind == BOSS_STRIDER || b->kind == BOSS_ADMIRAL) engage = 45.0f;
        if (b->kind == BOSS_ADMIRAL && b->hull == 0xFFFFFFFFu) {
            // Ride the moving hull nearest to where it was placed.
            b->hull = 0;
            f32 best = 1e30f;
            for (u32 k = 0; w->kin && k < w->kin->count; ++k) {
                f32 d = length(w->kin->b[k].center0 - b->home);
                if (d < best) {
                    best = d;
                    b->hull = k;
                }
            }
            if (w->kin && w->kin->count) {
                const KinBody* kb = &w->kin->b[b->hull];
                b->hull_offset = quat_rotate(quat_conjugate(kb->rot0), b->home - kb->center0);
            }
        }
        bool engaged = length(pv.mid - (b->kind == BOSS_STRIDER || b->kind == BOSS_ADMIRAL ? b->pos : b->home)) < engage;
        if (!engaged) {
            if (b->kind == BOSS_ADMIRAL) admiral_place(b, w->kin);
            b->events = 0;
            continue;
        }
        switch (b->kind) {
            case BOSS_STRIDER: strider_step(g, i, p, pv, w, dt); break;
            case BOSS_LANTERN: lantern_step(g, i, p, pv, dt); break;
            case BOSS_BURROWER: burrower_step(g, i, p, pv, dt); break;
            case BOSS_INVERTER: inverter_step(g, i, p, pv, dt); break;
            case BOSS_ADMIRAL: admiral_step(g, i, p, pv, w, dt); break;
            case BOSS_HEART: heart_step(g, i, p, pv, dt); break;
        }
    }
    step_projectiles(g, p, pv, w, dt);
}

// The boss the player is fighting (nearest engaged, undefeated), or -1. For the HUD.
i32 boss_active_index(const GameplayState* g, vec3 player) {
    const BossWorld* bw = &g->bosses;
    i32 best = -1;
    f32 best_d = 1e30f;
    for (u32 i = 0; i < bw->count; ++i) {
        const BossState* b = &bw->bosses[i];
        if (!b->active || b->phase > 3) continue;
        f32 d = length(player - (b->kind == BOSS_STRIDER || b->kind == BOSS_ADMIRAL ? b->pos : b->home));
        f32 engage = b->kind == BOSS_INVERTER ? b->arena * 2.0f + 25.0f : b->kind == BOSS_STRIDER || b->kind == BOSS_ADMIRAL ? 45.0f : b->arena + 30.0f;
        if (d < engage && d < best_d) {
            best_d = d;
            best = (i32)i;
        }
    }
    return best;
}
