// Powerups (handoff "Powerups"). See powerups.h. power_pre and power_post run inside sim_step,
// around the movement tick, so everything here is deterministic and replays stay exact.

#include "game/powerups.h"

#include <cmath>

#include "game/entities.h"
#include "game/player_move.h"

static bool power_timed(u32 kind) { return kind == POWER_PHASE || kind == POWER_OVERDRIVE; }

u32 power_coll_skip(const PowerState* ps) {
    u32 skip = 0;
    if (ps->kind != POWER_SKATES) skip |= COLL_WATER;  // water is only solid when frozen
    if (ps->kind == POWER_PHASE) skip |= COLL_PHASE;
    return skip;
}

bool power_hazard_immune(const PowerState* ps) { return ps->kind == POWER_OVERDRIVE || ps->kind == POWER_PHASE; }

static void power_unhook(PowerState* ps) {
    if (!ps->grappling) return;
    ps->grappling = 0;
    ps->events |= PEV_UNHOOK;
}

static void power_clear_kind(PowerState* ps) {
    power_unhook(ps);
    ps->kind = POWER_NONE;
    ps->timer = 0.0f;
    ps->rolling = 0;
    ps->hovering = 0;
    ps->charge = 0.0f;
    ps->hop_chain = 0;
}

void power_give(GameplayState* g, u32 kind, const MoveTuning* m) {
    PowerState* ps = &g->power;
    if (kind == POWER_NONE || kind >= POWER_COUNT) return;
    const PowerTuning& t = m->power;
    f32 full = kind == POWER_PHASE ? t.phase_time : kind == POWER_OVERDRIVE ? t.overdrive_time : 0.0f;
    if (ps->kind == kind) {
        // Standing on the pickup you already have: only a timed one is topped up, and only when
        // it has run down a little (so this does not fire every tick).
        if (!power_timed(kind) || ps->timer > full - 0.5f) return;
        ps->timer = full;
        ps->events |= PEV_PICKUP;
        return;
    }
    power_clear_kind(ps);
    ps->kind = kind;
    ps->unlocked |= 1u << kind;
    ps->timer = full;
    ps->fuel = t.hover_fuel;
    ps->cooldown = 0.0f;
    ps->events |= PEV_PICKUP;
}

void power_drop(GameplayState* g) {
    if (g->power.kind == POWER_NONE) return;
    power_clear_kind(&g->power);
    g->power.events |= PEV_LOST;
}

void power_aim(const PlayerState* p, f32 yaw, f32 pitch, vec3* eye, vec3* dir) {
    quat view = p->frame * quat_axis_angle(V3(0, 1, 0), yaw) * quat_axis_angle(V3(1, 0, 0), pitch);
    *eye = player_eye(p);
    *dir = normalize_or(quat_rotate(view, V3(0, 0, -1)), V3(0, 0, -1));
}

bool power_raycast(const CollWorld* w, vec3 from, vec3 dir, f32 max_dist, u32 skip, f32* dist, vec3* normal) {
    const f32 CHUNK = 6.0f, R = 0.05f;
    u32 cand[COLL_MAX_CANDIDATES];
    for (f32 done = 0.0f; done < max_dist; done += CHUNK) {
        f32 len = minf(CHUNK, max_dist - done);
        vec3 a = from + dir * done, b = a + dir * len;
        vec3 ext = V3(R + 0.01f, R + 0.01f, R + 0.01f);
        vec3 lo = V3(minf(a.x, b.x), minf(a.y, b.y), minf(a.z, b.z)) - ext;
        vec3 hi = V3(maxf(a.x, b.x), maxf(a.y, b.y), maxf(a.z, b.z)) + ext;
        u32 n = coll_filter(w, cand, coll_gather(w, lo, hi, cand, COLL_MAX_CANDIDATES), skip);
        if (!n) continue;
        SweepHit h = coll_sweep_capsule(w, cand, n, {a, a, R}, dir * len);
        if (h.hit || h.start_solid) {
            *dist = done + len * h.t;
            *normal = h.normal;
            return true;
        }
    }
    return false;
}

static void unground(PlayerState* p) {
    p->flags &= ~(PF_GROUNDED | PF_SLIDING | PF_WALLRUN);
    p->flags |= PF_JUMPED;
    p->ground_body = -1;
}

// --- before the movement tick -------------------------------------------------------------------

void power_pre(GameplayState* g, PlayerState* p, PlayerCmd* cmd, const MoveTuning* base, MoveTuning* eff, f32 dt) {
    PowerState* ps = &g->power;
    const PowerTuning& t = base->power;
    *eff = *base;
    ps->events = 0;
    ps->blast_count = 0;
    ps->vel_pre = p->vel;
    ps->ground_ticks_pre = ps->ground_ticks;
    bool grounded = (p->flags & PF_GROUNDED) != 0;
    switch (ps->kind) {
        case POWER_SKATES:
            eff->ground_friction *= t.skates_friction_scale;
            eff->slide_friction *= t.skates_slide_friction_scale;
            eff->slide_exit_speed *= 0.5f;
            break;
        case POWER_COIL: {
            bool crouch = (cmd->buttons & BTN_CROUCH) != 0;
            if (grounded && crouch && !(p->flags & PF_SLIDING)) {
                ps->charge = minf(ps->charge + dt / maxf(t.coil_charge_time, 0.01f), 1.0f);
                ps->charge_grace = 0.25f;  // a jump shortly after letting go of crouch still uses it
            } else if (grounded) {
                ps->charge_grace -= dt;
                if (ps->charge_grace <= 0.0f) ps->charge = 0.0f;
            }
            bool jumping = (cmd->pressed & BTN_JUMP) || p->jump_buffer > 0.0f;
            ps->coil_pending = grounded && jumping && ps->charge > 0.05f;
            if (ps->coil_pending) eff->jump_velocity *= 1.0f + t.coil_charge_boost * ps->charge;
            break;
        }
        case POWER_HOVER:
            if (ps->hovering) eff->air_accel *= t.hover_air_accel_scale;
            break;
        case POWER_SHELL:
            if (cmd->pressed & BTN_FIRE) {
                ps->rolling = !ps->rolling;
                ps->events |= PEV_ROLL;
            }
            if (ps->rolling) {
                // A ball: always crouched (ball-sized capsule) and always sliding, so slopes add
                // speed (the slide's gravity term) and the low friction keeps it.
                cmd->buttons |= BTN_CROUCH;
                eff->capsule_crouch_height = 2.0f * base->capsule_radius;
                eff->slide_entry_speed = 0.0f;
                eff->slide_exit_speed = -1.0f;
                eff->slide_friction = t.roll_friction;
                eff->slide_accel = t.roll_accel;
                eff->crouch_wish_speed = t.roll_wish_speed;
                if (grounded) eff->air_wish_speed_cap = t.roll_steer_cap;  // the slide steers with this cap
                if (grounded && !(p->flags & PF_SLIDING) && (p->flags & PF_CROUCHED)) p->flags |= PF_SLIDING;
            }
            break;
        case POWER_OVERDRIVE:
            eff->run_wish_speed *= t.overdrive_speed_scale;
            eff->ground_accel *= t.overdrive_speed_scale;
            eff->ground_friction *= t.overdrive_friction_scale;
            eff->air_wish_speed_cap *= t.overdrive_air_cap_scale;
            break;
        default: break;
    }
}

// --- after the movement tick --------------------------------------------------------------------

static void explode(GameplayState* g, PlayerState* p, const MoveTuning* m, vec3 at) {
    PowerState* ps = &g->power;
    const PowerTuning& t = m->power;
    ps->events |= PEV_BLAST;
    if (ps->blast_count < POWER_MAX_BLASTS) ps->blasts[ps->blast_count++] = {at, t.blast_radius};
    // Knockback on the player: strongest at the centre, along the line from the blast to the
    // middle of the capsule. No self-damage: rocket jumps are a movement tool.
    vec3 mid = p->pos + p->up * (p->height * 0.5f);
    vec3 d = mid - at;
    f32 dist = length(d);
    if (dist >= t.blast_radius) return;
    vec3 dir = dist > 1e-4f ? d / dist : p->up;
    f32 k = 1.0f - dist / t.blast_radius;
    p->vel += dir * (t.blast_impulse * k);
    if (dot(dir, p->up) > 0.1f) unground(p);
}

static void step_rockets(GameplayState* g, PlayerState* p, const MoveTuning* m, const SimWorld* w, u32 skip, f32 dt) {
    PowerState* ps = &g->power;
    const PowerTuning& t = m->power;
    u32 cand[256];
    for (u32 i = 0; i < POWER_MAX_ROCKETS; ++i) {
        Rocket* r = &ps->rockets[i];
        if (!r->alive) continue;
        r->life -= dt;
        vec3 d = r->vel * dt;
        vec3 a = r->pos, b = r->pos + d;
        f32 e = t.rocket_radius + 0.01f;
        vec3 lo = V3(minf(a.x, b.x) - e, minf(a.y, b.y) - e, minf(a.z, b.z) - e);
        vec3 hi = V3(maxf(a.x, b.x) + e, maxf(a.y, b.y) + e, maxf(a.z, b.z) + e);
        u32 n = w->coll ? coll_filter(w->coll, cand, coll_gather(w->coll, lo, hi, cand, ARRAY_COUNT(cand)), skip) : 0;
        SweepHit h = n ? coll_sweep_capsule(w->coll, cand, n, {a, a, t.rocket_radius}, d) : SweepHit{};
        bool hit_enemy = false;
        for (u32 k = 0; k < MAX_ENTITIES && !hit_enemy; ++k) {
            if (!g->entities.alive[k]) continue;
            const Entity& en = g->entities.items[k];
            if (en.type != ENT_WALKER && en.type != ENT_FLYER) continue;
            hit_enemy = length(en.pos - b) <= en.radius + t.rocket_radius;
        }
        if (h.hit || h.start_solid) {
            r->alive = 0;
            explode(g, p, m, a + d * h.t + h.normal * t.rocket_radius);
        } else if (hit_enemy || r->life <= 0.0f) {
            r->alive = 0;
            explode(g, p, m, b);
        } else {
            r->pos = b;
        }
    }
}

static void fire_rocket(PowerState* ps, const PlayerState* p, const PlayerCmd* cmd, const MoveTuning* m) {
    const PowerTuning& t = m->power;
    vec3 eye, aim;
    power_aim(p, cmd->yaw, cmd->pitch, &eye, &aim);
    u32 slot = ps->rocket_serial++ % POWER_MAX_ROCKETS;  // the oldest one is replaced when all are flying
    Rocket* r = &ps->rockets[slot];
    r->pos = eye + aim * 0.4f;
    r->vel = aim * t.rocket_speed;
    r->life = t.rocket_life;
    r->alive = 1;
    ps->cooldown = t.blast_cooldown;
    ps->events |= PEV_FIRE;
}

static void try_hook(GameplayState* g, const PlayerState* p, const PlayerCmd* cmd, const MoveTuning* m, const SimWorld* w, u32 skip) {
    PowerState* ps = &g->power;
    const PowerTuning& t = m->power;
    vec3 eye, aim;
    power_aim(p, cmd->yaw, cmd->pitch, &eye, &aim);
    f32 wall = t.grapple_range;
    vec3 n;
    bool hit = w->coll && power_raycast(w->coll, eye, aim, t.grapple_range, skip, &wall, &n);
    // Anchors near the aim line win over surfaces, as long as nothing solid is in front of them.
    i32 best = -1;
    f32 best_along = t.grapple_range;
    for (u32 i = 0; i < MAX_ENTITIES; ++i) {
        if (!g->entities.alive[i] || g->entities.items[i].type != ENT_ANCHOR) continue;
        const Entity& e = g->entities.items[i];
        vec3 v = e.pos - eye;
        f32 along = dot(v, aim);
        if (along <= 0.5f || along > best_along) continue;
        f32 off = length(v - aim * along);
        if (off > e.radius + along * 0.05f) continue;
        if (hit && wall < length(v) - 0.6f) continue;  // blocked
        best = (i32)i;
        best_along = along;
    }
    vec3 point;
    if (best >= 0) {
        point = g->entities.items[best].pos;
    } else if (hit) {
        point = eye + aim * wall;
    } else {
        ps->events |= PEV_MISS;
        return;
    }
    vec3 mid = p->pos + p->up * (p->height * 0.5f);
    ps->grappling = 1;
    ps->anchor = point;
    ps->anchor_entity = best;
    ps->rope = maxf(length(mid - point), t.grapple_min_length);
    ps->events |= PEV_HOOK;
}

// The rope only pulls: past its length, the outward part of the velocity is removed and a
// little inward speed corrects the stretch. Gravity does the rest, so the player swings.
static void rope_constraint(PowerState* ps, PlayerState* p, const PlayerCmd* cmd, const MoveTuning* m, f32 dt) {
    const PowerTuning& t = m->power;
    if (cmd->buttons & BTN_JUMP) ps->rope = maxf(ps->rope - t.grapple_reel_speed * dt, t.grapple_min_length);
    vec3 mid = p->pos + p->up * (p->height * 0.5f);
    vec3 d = mid - ps->anchor;
    f32 len = length(d);
    if (len <= ps->rope || len < 1e-4f) return;
    vec3 n = d / len;
    f32 vr = dot(p->vel, n);
    f32 target = -(len - ps->rope) * t.grapple_stiffness;
    if (vr > target) p->vel -= n * (vr - target);
    // A taut rope pulling up off the ground lifts you into the swing.
    if ((p->flags & PF_GROUNDED) && dot(-n, p->up) > 0.3f && dot(p->vel, p->up) > 0.0f) unground(p);
}

// Does the capsule (grown by margin) touch a triangle of this kind? Triangles are surfaces, so a
// capsule deep inside a closed volume touches nothing: the margin catches that for thin walls.
static bool overlaps_kind(const CollWorld* w, const PlayerState* p, const MoveTuning* m, u32 kind, f32 margin) {
    if (!w) return false;
    u32 cand[256];
    Capsule c = player_capsule(p, m->capsule_radius);
    c.r += margin;
    vec3 e = V3(c.r + 0.05f, c.r + 0.05f, c.r + 0.05f);
    vec3 lo = V3(minf(c.p0.x, c.p1.x), minf(c.p0.y, c.p1.y), minf(c.p0.z, c.p1.z)) - e;
    vec3 hi = V3(maxf(c.p0.x, c.p1.x), maxf(c.p0.y, c.p1.y), maxf(c.p0.z, c.p1.z)) + e;
    u32 n = coll_gather(w, lo, hi, cand, ARRAY_COUNT(cand));
    u32 k = 0;
    for (u32 i = 0; i < n; ++i)
        if (w->tris[cand[i]].flags & kind) cand[k++] = cand[i];
    vec3 push;
    f32 depth;
    return k && coll_capsule_overlap(w, cand, k, c, 0.0f, &push, &depth);
}

void power_post(GameplayState* g, PlayerState* p, const PlayerCmd* cmd, const MoveTuning* m, const SimWorld* w,
                const PlayerDebug* dbg, f32 dt) {
    PowerState* ps = &g->power;
    const PowerTuning& t = m->power;
    bool grounded = (p->flags & PF_GROUNDED) != 0;
    bool jumped = dbg && dbg->jumped;
    u32 skip = power_coll_skip(ps);
    ps->cooldown = maxf(ps->cooldown - dt, 0.0f);

    switch (ps->kind) {
        case POWER_BLAST:
            if ((cmd->buttons & BTN_FIRE) && ps->cooldown <= 0.0f) fire_rocket(ps, p, cmd, m);
            break;
        case POWER_GRAPPLE:
            if ((cmd->pressed & BTN_FIRE) && !ps->grappling) try_hook(g, p, cmd, m, w, skip);
            if (ps->grappling && (!(cmd->buttons & BTN_FIRE) ||
                                  (ps->anchor_entity >= 0 && !g->entities.alive[ps->anchor_entity]))) {
                power_unhook(ps);
            }
            if (ps->grappling) rope_constraint(ps, p, cmd, m, dt);
            break;
        case POWER_COIL:
            if (jumped && ps->coil_pending) {
                ps->events |= PEV_COIL;
                ps->charge = 0.0f;
            }
            ps->coil_pending = 0;
            // A bunny hop (a jump within two ticks of landing) chained onto the last one adds speed.
            if (jumped && ps->ground_ticks_pre >= 1 && ps->ground_ticks_pre <= 2) {
                vec3 tan = reject_from(p->vel, p->up);
                f32 sp = length(tan);
                if (sp > 1.0f) {
                    ps->hop_chain += 1;
                    if (ps->hop_chain >= 2) {
                        p->vel += tan * (t.coil_hop_bonus / sp);
                        ps->events |= PEV_HOP;
                    }
                }
            } else if (jumped || (grounded && ps->ground_ticks > 2)) {
                ps->hop_chain = jumped ? 1 : 0;
            }
            break;
        case POWER_HOVER: {
            ps->hovering = 0;
            if (grounded) {
                ps->fuel = minf(ps->fuel + t.hover_refuel * dt, t.hover_fuel);
            } else if ((cmd->buttons & BTN_JUMP) && p->air_time > t.hover_delay && ps->fuel > 0.0f && !(p->flags & PF_POUND)) {
                ps->hovering = 1;
                ps->fuel = maxf(ps->fuel - dt, 0.0f);
                f32 v_up = dot(p->vel, p->up);
                f32 add = minf(t.hover_accel * dt, maxf(t.hover_max_up - v_up, 0.0f));
                p->vel += p->up * add;
            }
            break;
        }
        case POWER_SHELL:
            if (ps->rolling && dbg) {
                // Bounce off walls: reflect the pre-tick velocity about the hardest-hit wall.
                vec3 v = ps->vel_pre;
                f32 worst = -t.roll_bounce_min;
                vec3 wall = V3(0, 0, 0);
                for (u32 i = 0; i < dbg->contact_count; ++i) {
                    vec3 n = dbg->contact_normal[i];
                    if (absf(dot(n, p->up)) > 0.6f) continue;
                    f32 into = dot(v, n);
                    if (into < worst) {
                        worst = into;
                        wall = n;
                    }
                }
                if (length_sq(wall) > 0.5f) {
                    vec3 bounced = v - wall * ((1.0f + t.roll_bounce) * dot(v, wall));
                    p->vel = reject_from(bounced, p->up) + p->up * dot(p->vel, p->up);
                    ps->events |= PEV_BOUNCE;
                }
            }
            break;
        default: break;
    }
    step_rockets(g, p, m, w, skip, dt);

    // Timed powerups. The cloak never ends inside a phase wall: it waits until you are out.
    if (power_timed(ps->kind)) {
        ps->timer -= dt;
        if (ps->timer <= 0.0f) {
            if (ps->kind == POWER_PHASE && overlaps_kind(w->coll, p, m, COLL_PHASE, 1.0f)) {
                ps->timer = 0.0f;
            } else {
                power_clear_kind(ps);
                ps->events |= PEV_EXPIRE;
            }
        }
    }

    // Unfrozen water: drag while the capsule touches the surface.
    bool wet = (skip & COLL_WATER) && overlaps_kind(w->coll, p, m, COLL_WATER, 0.0f);
    if (wet) {
        if (!ps->in_water) ps->events |= PEV_SPLASH;
        p->vel = p->vel * std::exp(-t.water_drag * dt);
    }
    ps->in_water = wet;
    ps->ground_ticks = grounded ? ps->ground_ticks + 1 : 0;
}
