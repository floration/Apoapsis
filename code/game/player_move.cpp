// Player movement (T-011) on top of swept capsule collision (T-010). See player_move.h.
//
// One tick, in order:
//   1. Gather nearby triangles once (broadphase for every sweep this tick); push out of any
//      overlap left by floating-point error.
//   2. Read buttons: a jump press fills the jump buffer; crouch / uncrouch (in the air crouching
//      pulls the feet up, which is the crouch-jump); a crouch press at speed starts a slide.
//   3. On the ground: jump if one is buffered (skipping friction: that is the bunny hop),
//      otherwise friction then accelerate along the ground. Sliding uses slide friction, steers
//      like air-strafing and gains speed down slopes.
//      In the air: coyote-time jump, then air-accelerate (wish speed capped for the add limit
//      only, as in Quake, which is what makes air-strafing gain speed).
//   4. Gravity (half before, half after the move, exact for constant gravity) and the
//      collide-and-slide move, with a step-up attempt when a grounded move is blocked.
//   5. Ground check swept along -up, with ground snapping while walking.

#include "game/player_move.h"

#include <cmath>

static inline vec3 vmin3(vec3 a, vec3 b) { return V3(minf(a.x, b.x), minf(a.y, b.y), minf(a.z, b.z)); }
static inline vec3 vmax3(vec3 a, vec3 b) { return V3(maxf(a.x, b.x), maxf(a.y, b.y), maxf(a.z, b.z)); }

GravitySample gravity_at(vec3 p, const MoveTuning* m, const GravityWorld* grav) {
    if (grav) return gravity_sample(grav, p);
    GravitySample s = {};
    s.g = V3(0, -m->default_gravity, 0);
    s.field = -1;
    return s;
}

Capsule player_capsule(const PlayerState* s, f32 radius) {
    f32 h = maxf(s->height, 2.0f * radius);
    Capsule c;
    c.p0 = s->pos + s->up * radius;
    c.p1 = s->pos + s->up * (h - radius);
    c.r = radius;
    return c;
}

vec3 player_eye(const PlayerState* s) { return s->pos + s->body_up * s->eye; }

f32 player_tangent_speed(const PlayerState* s) { return length(reject_from(s->vel, s->up)); }

void player_spawn(PlayerState* s, vec3 pos, f32 yaw, const MoveTuning* m) {
    u32 respawns = s->respawns, jumps = s->jumps, ticks = s->ticks;
    *s = {};
    s->pos = pos;
    s->up = V3(0, 1, 0);  // the first tick samples the real gravity
    s->ground_body = -1;
    s->body_up = s->up;
    s->frame = quat_identity();
    s->ground_normal = s->up;
    s->yaw = yaw;
    s->height = m->capsule_height;
    s->eye = m->capsule_height - m->eye_below_top;
    s->respawns = respawns;
    s->jumps = jumps;
    s->ticks = ticks;
}

// ---------------------------------------------------------------------------------------------

struct MoveCtx {
    const CollWorld* w;
    const u32* cand;
    u32 n;
    f32 r, skin, walk_cos, overbounce;
    vec3 up;
    PlayerDebug* dbg;
    struct MoveHits* hits;  // walls touched this tick (for wall-run, wall-jump, mantle)
};

struct MoveHits {
    bool wall;
    vec3 wall_normal;
};

static Capsule capsule_at(const MoveCtx* c, vec3 pos, f32 height) {
    f32 h = maxf(height, 2.0f * c->r);
    return {pos + c->up * c->r, pos + c->up * (h - c->r), c->r};
}

static SweepHit sweep(const MoveCtx* c, vec3 pos, f32 height, vec3 d) {
    return coll_sweep_capsule(c->w, c->cand, c->n, capsule_at(c, pos, height), d);
}

// Moves to the contact and keeps `skin` of clearance from the surface. The clearance is taken
// by backing off along the motion where possible, so a snap straight down onto a slope does not
// also nudge the player sideways (which would make them creep downhill); only what cannot be
// backed off (grazing hits, tiny moves) is pushed out along the normal.
static vec3 move_to_hit(vec3 pos, vec3 d, const SweepHit& h, f32 skin) {
    if (!h.hit) return pos + d;
    vec3 p = pos + d * h.t;
    f32 len = length(d);
    if (len > 1e-9f) {
        vec3 dir = d / len;
        f32 into = -dot(dir, h.normal);
        if (into > 0.05f) {
            f32 back = minf(skin / into, len * h.t);
            p -= dir * back;
            skin -= back * into;
        }
    }
    if (skin > 0.0f) p += h.normal * skin;
    return p;
}

static bool overlaps(const MoveCtx* c, vec3 pos, f32 height) {
    vec3 push;
    f32 depth;
    return coll_capsule_overlap(c->w, c->cand, c->n, capsule_at(c, pos, height), 1e-4f, &push, &depth);
}

static void note_contact(const MoveCtx* c, const SweepHit& h) {
    if (c->hits && absf(dot(h.normal, c->up)) < 0.35f) {
        c->hits->wall = true;
        c->hits->wall_normal = h.normal;
    }
    PlayerDebug* d = c->dbg;
    if (!d || d->contact_count >= PLAYER_DEBUG_CONTACTS) return;
    d->contact_pos[d->contact_count] = h.point;
    d->contact_normal[d->contact_count] = h.normal;
    d->contact_count += 1;
}

// Quake ClipVelocity: remove the part of v going into the plane, with a small overbounce.
static vec3 clip_velocity(vec3 v, vec3 n, f32 overbounce) {
    f32 backoff = dot(v, n);
    backoff = backoff < 0.0f ? backoff * overbounce : backoff / overbounce;
    return v - n * backoff;
}

// Collide-and-slide (Quake 3 PM_SlideMove): up to 4 sweeps, clipping velocity against every
// plane touched this move and following the crease when two planes pinch it.
// `ground` (optional) is the plane we stand on; `flatten_walls` makes unwalkable surfaces act
// as vertical walls so walking into a steep slope never lifts the player.
static bool slide_move(const MoveCtx* c, vec3* pos, vec3* vel, f32 height, f32 dt, const vec3* ground,
                       bool flatten_walls) {
    const f32 INTO = 1e-4f;
    vec3 planes[8];
    u32 np = 0;
    if (ground) planes[np++] = *ground;
    vec3 primal = *vel;
    f32 time_left = dt;
    bool blocked = false;
    for (u32 bump = 0; bump < 4; ++bump) {
        vec3 d = *vel * time_left;
        if (length_sq(d) < 1e-16f) break;
        SweepHit h = sweep(c, *pos, height, d);
        *pos = move_to_hit(*pos, d, h, c->skin);
        if (!h.hit) break;
        blocked = true;
        note_contact(c, h);
        time_left -= time_left * h.t;

        vec3 n = h.normal;
        if (flatten_walls && dot(n, c->up) < c->walk_cos) {
            vec3 flat = reject_from(n, c->up);
            if (length_sq(flat) > 1e-6f) n = normalize_or_zero(flat);
        }
        if (np >= ARRAY_COUNT(planes)) {
            *vel = V3(0, 0, 0);
            break;
        }
        bool duplicate = false;
        for (u32 i = 0; i < np; ++i)
            if (dot(n, planes[i]) > 0.999f) duplicate = true;
        if (!duplicate) planes[np++] = n;

        // Find a plane we are moving into, clip against it, and make sure the result does not
        // go into any other plane; two planes pinching the velocity leave only their crease.
        for (u32 i = 0; i < np; ++i) {
            if (dot(*vel, planes[i]) >= INTO) continue;
            vec3 clip = clip_velocity(*vel, planes[i], c->overbounce);
            bool stop = false;
            for (u32 j = 0; j < np && !stop; ++j) {
                if (j == i || dot(clip, planes[j]) >= INTO) continue;
                clip = clip_velocity(clip, planes[j], c->overbounce);
                if (dot(clip, planes[i]) >= 0.0f) continue;
                vec3 dir = normalize_or_zero(cross(planes[i], planes[j]));
                clip = dir * dot(dir, *vel);
                for (u32 k = 0; k < np; ++k) {
                    if (k == i || k == j || dot(clip, planes[k]) >= INTO) continue;
                    stop = true;  // three planes: wedged in a corner
                    break;
                }
            }
            *vel = stop ? V3(0, 0, 0) : clip;
            break;
        }
        // Moving back against the original direction means we are bouncing in a sloped corner.
        if (dot(*vel, primal) <= 0.0f) {
            *vel = V3(0, 0, 0);
            break;
        }
    }
    return blocked;
}

// Grounded move with step-up. Slide first; if that lost most of the intended progress (a wall,
// or the side of a step), probe for a step: rise by step_height, look one capsule radius ahead
// and drop back down. If that lands on walkable ground above us, lift the capsule straight up
// by the step and slide again from there. Only the lift is instant; the eye eases up, so stairs
// glide instead of popping. (At 1000 Hz one tick moves millimetres, far less than a rounded
// capsule needs to get over an edge, which is why the probe looks a radius ahead instead of
// retrying the tick's own motion as Source does.)
static void step_slide_move(const MoveCtx* c, PlayerState* s, const MoveTuning* m, f32 dt, bool grounded) {
    vec3 start_pos = s->pos, start_vel = s->vel;
    vec3 ground = s->ground_normal;
    bool blocked = slide_move(c, &s->pos, &s->vel, s->height, dt, grounded ? &ground : nullptr, grounded);
    if (!grounded || !blocked || m->step_height <= 0.0f) return;

    vec3 want = reject_from(start_vel, c->up) * dt;
    f32 want_len = length(want);
    if (want_len < 1e-9f) return;
    f32 got = dot(reject_from(s->pos - start_pos, c->up), want / want_len);
    if (got > 0.5f * want_len) return;  // the slide kept most of its progress (a ramp, a glancing wall)

    vec3 up_d = c->up * m->step_height;
    SweepHit hu = sweep(c, start_pos, s->height, up_d);
    if (hu.start_solid) return;
    vec3 p = move_to_hit(start_pos, up_d, hu, c->skin);
    f32 raised = dot(p - start_pos, c->up);
    if (raised <= 2.0f * c->skin) return;
    vec3 fwd_d = want / want_len * (want_len + c->r);
    SweepHit hf = sweep(c, p, s->height, fwd_d);
    p = move_to_hit(p, fwd_d, hf, c->skin);
    vec3 down_d = -c->up * (raised + 2.0f * c->skin);
    SweepHit hd = sweep(c, p, s->height, down_d);
    if (!hd.hit || hd.start_solid || dot(hd.normal, c->up) < c->walk_cos) return;
    p = move_to_hit(p, down_d, hd, c->skin);
    f32 gain = dot(p - start_pos, c->up);
    if (gain <= 2.0f * c->skin || gain > raised + c->skin) return;
    if (dot(hd.point - start_pos, c->up) > m->step_height + c->skin) return;  // landed on an edge above step height

    // Lift and slide again with the tick's velocity.
    s->pos = start_pos + c->up * gain;
    s->vel = start_vel;
    s->eye -= gain;  // the view stays put and eases up (see the end of player_tick)
    vec3 flat_ground = c->up;
    slide_move(c, &s->pos, &s->vel, s->height, dt, &flat_ground, true);
    if (c->dbg) c->dbg->stepped = true;
}

static void accelerate(vec3* vel, vec3 wish_dir, f32 wish_speed, f32 cap, f32 accel, f32 dt) {
    f32 current = dot(*vel, wish_dir);
    f32 add = cap - current;
    if (add <= 0.0f) return;
    f32 amount = accel * wish_speed * dt;
    if (amount > add) amount = add;
    *vel += wish_dir * amount;
}

static void apply_friction(vec3* vel, f32 friction, f32 stop_speed, f32 dt) {
    f32 speed = length(*vel);
    if (speed < 1e-6f) {
        *vel = V3(0, 0, 0);
        return;
    }
    f32 drop = maxf(speed, stop_speed) * friction * dt;
    f32 new_speed = maxf(speed - drop, 0.0f);
    *vel = *vel * (new_speed / speed);
}

static void do_jump(PlayerState* s, const MoveTuning* m, PlayerDebug* dbg) {
    f32 v_up = dot(s->vel, s->up);
    // Keep upward speed from running up a ramp, drop any downward part, add the jump.
    s->vel += s->up * (m->jump_velocity - minf(v_up, 0.0f));
    s->flags &= ~(PF_GROUNDED | PF_SLIDING);
    s->flags |= PF_JUMPED;
    s->jump_buffer = 0.0f;
    s->jumps += 1;
    if (dbg) dbg->jumped = true;
}

// Speed along the ground while grounded (velocity lies in the ground plane), else tangential.
static f32 move_speed(const PlayerState* s) {
    if (s->flags & PF_GROUNDED) return length(reject_from(s->vel, s->ground_normal));
    return player_tangent_speed(s);
}

static bool try_uncrouch(const MoveCtx* c, PlayerState* s, f32 stand_h, bool grounded) {
    f32 dh = stand_h - s->height;
    if (dh <= 0.0f) {
        s->height = stand_h;
        return true;
    }
    if (!grounded) {
        // In the air, put the feet back down first (the reverse of the crouch-jump tuck).
        vec3 p = s->pos - c->up * dh;
        if (!overlaps(c, p, stand_h)) {
            s->pos = p;
            s->height = stand_h;
            s->eye += dh;
            return true;
        }
    }
    if (overlaps(c, s->pos, stand_h)) return false;
    s->height = stand_h;
    return true;
}

void player_tick(PlayerState* s, const PlayerCmd* cmd, const MoveTuning* m, const CollWorld* w,
                 const GravityWorld* grav, f32 dt, PlayerDebug* dbg) {
    SimWorld world = {};
    world.coll = (CollWorld*)w;
    world.grav = grav;
    player_tick_world(s, cmd, m, &world, dt, dbg);
}

void player_tick_world(PlayerState* s, const PlayerCmd* cmd, const MoveTuning* m, const SimWorld* world, f32 dt,
                       PlayerDebug* dbg) {
    const CollWorld* w = world->coll;
    const GravityWorld* grav = world->grav;
    const KinSet* kin = world->kin;
    if (dbg) *dbg = {};
    s->ticks += 1;
    bool grounded_start = (s->flags & PF_GROUNDED) != 0;
    i32 body_start = grounded_start && kin && s->ground_body >= 0 && (u32)s->ground_body < kin->count ? s->ground_body : -1;
    // Ride a moving platform: carry the feet and turn the view with it.
    if (body_start >= 0) {
        quat delta;
        s->pos = kin_carry(&kin->b[body_start], s->pos, &delta);
        s->frame = quat_normalize(delta * s->frame);
    }
    // Local frame: physics up from gravity at the capsule's centre. In the void there is no
    // gravity and up stays as it was (momentum carries you).
    GravitySample gs = gravity_at(s->pos + s->up * (s->height * 0.5f), m, grav);
    if (world->play && world->play->bosses.grav_override) {  // a boss is flipping gravity (Inverter, Heart)
        const BossWorld* bw = &world->play->bosses;
        vec3 center = s->pos + s->up * (s->height * 0.5f);
        if (length(center - bw->grav_center) < bw->grav_radius) {
            gs.g = normalize_or(bw->grav_target - center, -s->up) * bw->grav_strength;
            gs.in_void = false;
        }
    }
    vec3 g = gs.g;
    if (gs.in_void) {
        s->void_time += dt;
    } else {
        s->void_time = 0.0f;
        vec3 new_up = normalize_or(-g, s->up);
        // Rotate the ground state with the up change so it stays consistent.
        if (dot(new_up, s->up) < 0.9999999f) s->ground_normal = quat_rotate(quat_from_to(s->up, new_up), s->ground_normal);
        s->up = new_up;
    }
    vec3 up = s->up;
    // Body up slews toward physics up at a capped rate; the view frame is parallel transported
    // with it (minimal rotation), so the aim never snaps or rolls when fields change.
    {
        f32 cosang = clampf(dot(s->body_up, up), -1.0f, 1.0f);
        f32 ang = std::acos(cosang);
        // Eased, not linear: the turn starts and ends gently (exponential approach), never faster
        // than twice the rate, and finishes the last bit outright.
        f32 k = m->body_up_slew_rad_per_s;
        f32 max_step = minf(ang * (1.0f - std::exp(-k * dt)), 2.0f * k * dt);
        if (ang < 1e-3f) max_step = ang;
        vec3 next = up;
        if (ang > max_step && ang > 1e-6f) {
            vec3 axis = cross(s->body_up, up);
            if (length_sq(axis) < 1e-12f) {  // opposite: any perpendicular axis
                vec3 t, b;
                basis_from_normal(s->body_up, &t, &b);
                axis = t;
            }
            next = normalize_or(quat_rotate(quat_axis_angle(normalize_or_zero(axis), max_step), s->body_up), up);
        }
        s->frame = quat_normalize(quat_from_to(s->body_up, next) * s->frame);
        s->body_up = next;
    }
    f32 r = m->capsule_radius;
    f32 stand_h = maxf(m->capsule_height, 2.0f * r);
    f32 crouch_h = clampf(m->capsule_crouch_height, 2.0f * r, stand_h);
    if (s->height <= 0.0f) s->height = stand_h;

    // 1. Broadphase for the whole tick: everything this tick's moves could reach.
    u32 cand[COLL_MAX_CANDIDATES];
    f32 reach = length(s->vel) * dt + length(g) * dt * dt + m->step_height + m->ground_snap_distance + 0.25f;
    vec3 a = s->pos, b = s->pos + up * stand_h;
    vec3 ext = V3(r + reach, r + reach, r + reach);
    vec3 lo = vmin3(a, b) - ext, hi = vmax3(a, b) + ext;
    // Room for an in-air uncrouch that extends the feet downward.
    lo = vmin3(lo, a - up * (stand_h - crouch_h) - ext);
    MoveCtx c;
    c.w = w;
    c.cand = cand;
    c.n = coll_filter(w, cand, coll_gather(w, lo, hi, cand, COLL_MAX_CANDIDATES), world->coll_skip);
    c.r = r;
    c.skin = m->collision_skin;
    c.walk_cos = std::cos(deg_to_rad(m->walkable_slope_deg));
    c.overbounce = m->overbounce;
    c.up = up;
    c.dbg = dbg;
    MoveHits hits = {};
    c.hits = &hits;
    if (dbg) dbg->candidates = c.n;

    for (u32 i = 0; i < 4; ++i) {
        vec3 push;
        f32 depth;
        if (!coll_capsule_overlap(w, cand, c.n, capsule_at(&c, s->pos, s->height), 1e-4f, &push, &depth)) break;
        s->pos += push * (depth + c.skin);
        if (dbg) dbg->depenetrated = true;
    }

    // 2. Buttons.
    s->yaw = cmd->yaw;
    s->pitch = cmd->pitch;
    bool grounded = (s->flags & PF_GROUNDED) != 0;
    if (cmd->pressed & BTN_JUMP) s->jump_buffer = m->jump_buffer_s;
    if (m->auto_hop > 0.5f && (cmd->buttons & BTN_JUMP)) s->jump_buffer = maxf(s->jump_buffer, dt);

    bool want_crouch = (cmd->buttons & BTN_CROUCH) != 0;
    if (want_crouch && !(s->flags & PF_CROUCHED)) {
        f32 dh = s->height - crouch_h;
        if (!grounded) {
            s->pos += up * dh;  // tuck the feet up; the head stays where it is
            s->eye -= dh;
        }
        s->height = crouch_h;
        s->flags |= PF_CROUCHED;
        if (grounded && move_speed(s) >= m->slide_entry_speed) s->flags |= PF_SLIDING;
    } else if (!want_crouch && (s->flags & PF_CROUCHED)) {
        if (try_uncrouch(&c, s, stand_h, grounded)) s->flags &= ~(PF_CROUCHED | PF_SLIDING);
    }
    bool crouched = (s->flags & PF_CROUCHED) != 0;

    // Spin (one upward boost per airtime) and ground pound (air only).
    s->spin_time = maxf(s->spin_time - dt, 0.0f);
    s->spin_cooldown = maxf(s->spin_cooldown - dt, 0.0f);
    if ((cmd->pressed & BTN_SPIN) && s->spin_cooldown <= 0.0f && !(s->flags & PF_POUND)) {
        s->spin_time = m->spin_duration;
        s->spin_cooldown = m->spin_cooldown;
        if (!grounded && !(s->flags & PF_SPIN_USED)) {
            f32 v_up = dot(s->vel, up);
            if (v_up < m->spin_boost) s->vel += up * (m->spin_boost - v_up);
            s->flags |= PF_SPIN_USED;
        }
        if (dbg) dbg->spun = true;
    }
    if ((cmd->pressed & BTN_POUND) && !grounded && !(s->flags & PF_POUND)) {
        s->flags |= PF_POUND;
        s->flags &= ~PF_WALLRUN;
        s->pound_time = 0.0f;
    }

    // Wish direction in the tangent plane, from yaw in the view frame.
    quat yaw_q = s->frame * quat_axis_angle(V3(0, 1, 0), s->yaw);
    vec3 fwd = normalize_or_zero(reject_from(quat_rotate(yaw_q, V3(0, 0, -1)), up));
    vec3 right = normalize_or_zero(reject_from(quat_rotate(yaw_q, V3(1, 0, 0)), up));
    vec3 wish = fwd * cmd->move_fwd + right * cmd->move_side;
    f32 wish_len = length(wish);
    vec3 wish_dir = wish_len > 1e-6f ? wish / wish_len : V3(0, 0, 0);
    f32 wish_amount = minf(wish_len, 1.0f);
    f32 wish_speed = (crouched ? m->crouch_wish_speed : m->run_wish_speed) * wish_amount;

    // 3. Ground or air movement.
    bool airborne = !grounded;
    if (grounded) {
        if (s->jump_buffer > 0.0f) {
            do_jump(s, m, dbg);  // no friction on this tick: the bunny hop
            airborne = true;
        } else {
            vec3 n = s->ground_normal;
            vec3 ground_dir = normalize_or_zero(reject_from(wish_dir, n));
            if (s->flags & PF_SLIDING) {
                apply_friction(&s->vel, m->slide_friction, m->stop_speed, dt);
                accelerate(&s->vel, ground_dir, wish_speed, minf(wish_speed, m->air_wish_speed_cap), m->slide_accel, dt);
                s->vel += reject_from(g, n) * dt;  // slopes speed a slide up (or down)
            } else {
                apply_friction(&s->vel, m->ground_friction, m->stop_speed, dt);
                accelerate(&s->vel, ground_dir, wish_speed, wish_speed, m->ground_accel, dt);
            }
            // Keep the speed while following the ground's curve (a planet turns under you).
            f32 sp = length(s->vel);
            s->vel = normalize_or_zero(reject_from(s->vel, n)) * sp;
        }
    } else {
        bool near_wall = s->wall_age < 0.1f;
        if (s->jump_buffer > 0.0f && near_wall && !(s->flags & PF_POUND) && (s->flags & PF_JUMPED || s->air_time > m->coyote_time_s)) {
            // Wall-jump: keep the speed along the wall, kick off it and up.
            vec3 n = s->wall_normal;
            vec3 along = reject_from(reject_from(s->vel, up), n);
            s->vel = along + n * m->wall_jump_out + up * m->wall_jump_up;
            s->flags &= ~PF_WALLRUN;
            s->flags |= PF_JUMPED;
            s->jump_buffer = 0.0f;
            s->jumps += 1;
            s->wall_age = 1.0f;  // not the same wall again straight away
            if (dbg) dbg->wall_jumped = true;
        } else if (s->jump_buffer > 0.0f && !(s->flags & PF_JUMPED) && s->air_time <= m->coyote_time_s) {
            do_jump(s, m, dbg);
        }
        // Wall-run: in the air, holding forward along a wall fast enough.
        f32 along_speed = length(reject_from(reject_from(s->vel, up), s->wall_normal));
        bool can_run = s->wall_age < 0.05f && cmd->move_fwd > 0.1f && along_speed >= m->wallrun_min_speed &&
                       s->wallrun_used < m->wallrun_time && !(s->flags & PF_POUND);
        if (can_run) s->flags |= PF_WALLRUN;
        else s->flags &= ~PF_WALLRUN;
    }
    bool pounding = (s->flags & PF_POUND) != 0;
    bool wallrun = (s->flags & PF_WALLRUN) != 0;
    if (airborne && !pounding) accelerate(&s->vel, wish_dir, wish_speed, minf(wish_speed, m->air_wish_speed_cap), m->air_accel, dt);
    if (pounding) {
        // Hang for a moment, then slam straight down.
        s->pound_time += dt;
        s->vel = s->pound_time < m->pound_hang ? V3(0, 0, 0) : -up * m->pound_speed;
    }
    vec3 g_eff = pounding ? V3(0, 0, 0) : g;
    if (wallrun) {
        s->wallrun_used += dt;
        g_eff = g * m->wallrun_gravity;
        f32 v_up = dot(s->vel, up);
        if (v_up < -2.0f) s->vel -= up * (v_up + 2.0f);  // don't slide down the wall fast
        s->vel -= s->wall_normal * (2.0f * dt);          // lean into the wall to stay on it
    }

    // 4. Gravity and the move.
    if (airborne) s->vel += g_eff * (0.5f * dt);
    vec3 before_move = s->pos;
    step_slide_move(&c, s, m, dt, !airborne);
    if (airborne) s->vel += g_eff * (0.5f * dt);
    if (airborne && !hits.wall && s->wall_age < 0.2f) {
        // Still beside the wall? A short probe keeps a wall-run attached while moving parallel to it.
        SweepHit hp = sweep(&c, s->pos, s->height, -s->wall_normal * 0.06f);
        if (hp.hit && absf(dot(hp.normal, up)) < 0.35f) {
            hits.wall = true;
            hits.wall_normal = hp.normal;
        }
    }
    if (airborne && hits.wall) {
        s->wall_normal = hits.wall_normal;
        s->wall_age = 0.0f;
    } else {
        s->wall_age += dt;
    }
    // Mantle: in the air, pushing forward into a wall whose top is within reach above the head.
    if (airborne && !pounding && hits.wall && cmd->move_fwd > 0.1f && dot(-hits.wall_normal, fwd) > 0.5f &&
        dot(s->vel, up) > -8.0f) {
        vec3 into = normalize_or_zero(reject_from(-hits.wall_normal, up));
        f32 rise = s->height + m->mantle_reach;
        SweepHit hu = sweep(&c, s->pos, s->height, up * rise);
        if (!hu.hit && !hu.start_solid) {
            vec3 p = s->pos + up * rise;
            vec3 fd = into * (c.r + 0.35f);
            SweepHit hf = sweep(&c, p, s->height, fd);
            if (!hf.hit) {
                p += fd;
                vec3 dd = -up * (rise + 0.05f);
                SweepHit hd = sweep(&c, p, s->height, dd);
                if (hd.hit && !hd.start_solid && dot(hd.normal, up) >= c.walk_cos) {
                    vec3 land = move_to_hit(p, dd, hd, c.skin);
                    f32 gain = dot(land - before_move, up);
                    if (gain > m->step_height && gain <= rise) {
                        s->pos = land;
                        s->eye -= gain;  // the view climbs smoothly
                        s->vel = into * 3.0f;
                        s->flags &= ~(PF_WALLRUN | PF_JUMPED);
                        if (dbg) dbg->mantled = true;
                    }
                }
            }
        }
    }

    // 5. Ground check, swept along -up. While walking it reaches ground_snap_distance down so
    //    stairs and slopes keep you on the ground. The sweep always reaches at least a radius
    //    down, to find a "perch": an edge at foot level under the capsule's footprint. A round
    //    capsule bottom cannot rest on an edge until its centre passes it, so without this it
    //    would drop off every stair edge and ledge lip; with it the feet act like a flat disc,
    //    as in Quake's box player.
    bool can_snap = !airborne;
    // The snap shrinks as speed rises, so fast players launch off crests like ramps.
    f32 snap_k = 1.0f;
    if (m->snap_zero_speed > m->snap_full_speed)
        snap_k = clampf((m->snap_zero_speed - move_speed(s)) / (m->snap_zero_speed - m->snap_full_speed), 0.0f, 1.0f);
    f32 probe = 2.0f * c.skin + (can_snap ? m->ground_snap_distance * snap_k : 0.0f);
    f32 reach_down = maxf(probe, r + 2.0f * c.skin);
    vec3 down = -up * reach_down;
    SweepHit h = sweep(&c, s->pos, s->height, down);
    bool on_ground = false;
    vec3 before = s->pos;
    if (h.hit) {
        if (dot(h.normal, up) >= c.walk_cos) {
            if (reach_down * h.t <= probe && dot(s->vel, h.normal) <= 0.25f) {
                s->pos = move_to_hit(s->pos, down, h, c.skin);
                s->ground_normal = h.normal;
                on_ground = true;
            }
        } else {
            vec3 rel = h.point - s->pos;
            f32 dh = dot(rel, up);
            // An edge, not a steep face: the contact normal differs from the triangle's own normal.
            bool edge = h.tri >= 0 && absf(dot(h.normal, w->tris[h.tri].n)) < 0.999f;
            if (edge && length(reject_from(rel, up)) <= r && dh <= c.skin && dh >= -probe && dot(s->vel, up) <= 0.25f) {
                s->pos += up * (dh + c.skin);
                s->ground_normal = up;
                on_ground = true;
            }
        }
    }
    // Change of reference frame between platforms: velocity is kept relative to what we stand on.
    i32 body_now = on_ground && h.tri >= 0 ? w->tris[h.tri].body : -1;
    if (!kin) body_now = -1;
    if (body_now != body_start) {
        if (body_start >= 0) s->vel += kin_point_velocity(&kin->b[body_start], s->pos);  // keep it on jump-off
        if (body_now >= 0) s->vel -= kin_point_velocity(&kin->b[body_now], s->pos);
    }
    s->ground_body = body_now;
    if (on_ground && (s->flags & PF_POUND)) {
        // Ground pound landing: bounce if jump is held.
        s->flags &= ~PF_POUND;
        if (dbg) dbg->pound_landed = true;
        if (cmd->buttons & BTN_JUMP) {
            s->vel = reject_from(s->vel, up) + up * (m->jump_velocity * m->pound_bounce);
            on_ground = false;
            s->flags |= PF_JUMPED;
        }
    }
    if (on_ground) {
        s->flags &= ~(PF_WALLRUN | PF_SPIN_USED);
        s->wallrun_used = 0.0f;
        f32 drop = dot(before - s->pos, up);
        if (drop > 3.0f * c.skin && !airborne) {
            s->eye += drop;  // stepping down: the view eases down after the feet
            if (dbg) dbg->snapped = true;
        }
        if (!grounded) {
            if (dbg) {
                dbg->landed = true;
                dbg->land_speed = player_tangent_speed(s);
            }
            s->flags |= PF_GROUNDED;  // so move_speed measures along the new ground
            if (crouched && move_speed(s) >= m->slide_entry_speed) s->flags |= PF_SLIDING;
        }
        if (dot(s->vel, s->ground_normal) < 0.0f) s->vel = reject_from(s->vel, s->ground_normal);
        s->flags |= PF_GROUNDED;
        s->flags &= ~PF_JUMPED;
        s->air_time = 0.0f;
    } else {
        s->flags &= ~(PF_GROUNDED | PF_SLIDING);
        s->air_time += dt;
    }
    if ((s->flags & PF_SLIDING) && move_speed(s) < m->slide_exit_speed) s->flags &= ~PF_SLIDING;
    if (s->jump_buffer > 0.0f) s->jump_buffer = maxf(s->jump_buffer - dt, 0.0f);

    // Eye height eases toward the capsule's eye level (instant in the air, where it never jumps).
    f32 target = s->height - m->eye_below_top;
    f32 step = m->crouch_view_speed * dt;
    if (s->eye < target) s->eye = minf(s->eye + step, target);
    else if (s->eye > target) s->eye = maxf(s->eye - step, target);
}

// Stands a freshly spawned player along the gravity at its position. player_spawn stands it on
// world +Y; on the side or underside of a planetoid (a checkpoint there) that put the capsule
// inside the ground before the first tick could turn it.
void player_orient_to_gravity(PlayerState* s, const MoveTuning* m, const GravityWorld* grav) {
    GravitySample g = gravity_at(s->pos, m, grav);
    if (g.in_void) return;
    vec3 up = normalize_or(-g.g, V3(0, 1, 0));
    s->frame = quat_normalize(quat_from_to(s->up, up) * s->frame);
    s->up = s->body_up = s->ground_normal = up;
}

void sim_step(PlayerState* s, const PlayerCmd* cmd, const MoveTuning* m, const SimWorld* world, f32 dt,
              PlayerDebug* dbg) {
    if (world->kin) kin_update(world->kin, world->coll, (f32)(s->ticks + 1) * dt, dt);
    GameplayState* g = world->play;
    // Powerups wrap the movement tick: they may change the command, the tuning it runs with and
    // which triangle kinds are solid (game/powerups.cpp).
    SimWorld w = *world;
    PowerState no_power = {};
    w.coll_skip = power_coll_skip(g ? &g->power : &no_power);
    PlayerCmd c = *cmd;
    MoveTuning eff;
    const MoveTuning* mt = m;
    if (g) {
        power_pre(g, s, &c, m, &eff, dt);
        mt = &eff;
    }
    PlayerDebug local_dbg;
    if (!dbg) dbg = &local_dbg;
    player_tick_world(s, &c, mt, &w, dt, dbg);
    if (g) power_post(g, s, &c, mt, &w, dbg, dt);
    if (g) gameplay_step(g, s, m, dt);
    if (g) bosses_step(g, s, m, &w, dt);  // before enemies_step, which consumes the pound landing
    if (g) enemies_step(g, s, m, &w, dt);
    if (g) trial_step(g, s, m, cmd, dt);
    bool bad = !std::isfinite(s->pos.x) || !std::isfinite(s->pos.y) || !std::isfinite(s->pos.z) ||
               !std::isfinite(s->vel.x) || !std::isfinite(s->vel.y) || !std::isfinite(s->vel.z);
    bool fell = world->grav ? s->void_time > m->void_time_s : s->pos.y < m->void_height;
    if (g && fell) {  // the void costs a pip (handoff "Player state")
        g->events |= EV_FELL;
        if (g->health > 0) g->health -= 1;
    }
    bool down = g && g->health == 0;
    if (bad || (cmd->pressed & BTN_RESPAWN) || fell || down) {
        s->respawns += 1;
        vec3 at = g ? g->checkpoint_pos : world->spawn_pos;
        f32 yaw = g ? g->checkpoint_yaw : world->spawn_yaw;
        if (g && g->trial.has_goal && (cmd->pressed & BTN_RESPAWN)) {
            // In a speed challenge R restarts the run from the level start.
            at = world->spawn_pos;
            yaw = world->spawn_yaw;
            g->checkpoint_pos = at;
            g->checkpoint_yaw = yaw;
            g->checkpoint_index = -1;
            g->trial.running = g->trial.finished = 0;
            g->trial.ticks = 0;
            g->trial.medal = 0;
        }
        player_spawn(s, at, yaw, m);  // the view resets to the checkpoint's yaw
        player_orient_to_gravity(s, m, world->grav);
        if (g) g->power.grappling = 0;  // the rope does not follow you back
        if (down) {
            power_drop(g);
            g->events |= EV_DOWN;
            g->deaths += 1;
            g->health = g->max_health;
        }
        if (dbg) dbg->respawned = true;
    }
}