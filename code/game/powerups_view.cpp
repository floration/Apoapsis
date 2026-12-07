// Powerups: sounds, drawing and HUD (presentation only; the simulation is game/powerups.cpp).
// Part of the game.dll unity build, included by game_main.cpp after GameState and queue_sound.

static vec3 power_color(u32 kind) {
    switch (kind) {
        case POWER_BLAST: return V3(2.0f, 0.55f, 0.15f);
        case POWER_GRAPPLE: return V3(0.4f, 1.6f, 0.5f);
        case POWER_SKATES: return V3(0.7f, 1.4f, 2.2f);
        case POWER_COIL: return V3(1.8f, 1.6f, 0.3f);
        case POWER_HOVER: return V3(0.4f, 0.8f, 2.2f);
        case POWER_PHASE: return V3(1.4f, 0.5f, 2.0f);
        case POWER_SHELL: return V3(0.5f, 1.8f, 1.5f);
        case POWER_OVERDRIVE: return V3(2.4f, 0.3f, 0.6f);
        default: return V3(1, 1, 1);
    }
}

static const char* power_hint(u32 kind) {
    switch (kind) {
        case POWER_BLAST: return "LMB/F fire rockets: aim down and jump to rocket jump";
        case POWER_GRAPPLE: return "hold LMB/F to hook and swing, Space reels in, release to let go";
        case POWER_SKATES: return "near-zero friction; water is ice";
        case POWER_COIL: return "crouch on the ground to charge a big jump; chained hops add speed";
        case POWER_HOVER: return "hold Space in the air to hover; refuels on the ground";
        case POWER_PHASE: return "walk through phase walls; hazards ignore you";
        case POWER_SHELL: return "LMB/F rolls up: slopes speed you up, walls bounce you off";
        case POWER_OVERDRIVE: return "invincible, faster, no friction to speak of";
        default: return "";
    }
}

// Events of this tick -> one-shot sounds, banner and the blast flashes.
static void power_sound_events(GameState* s) {
    const PlayerState& p = s->player;
    const PowerState& ps = s->gameplay.power;
    u32 ev = ps.events;
    if (!ev) return;
    vec3 head = p.pos + p.up * p.eye;
    vec3 eye, aim;
    power_aim(&p, p.yaw, p.pitch, &eye, &aim);
    if (ev & PEV_PICKUP) {
        queue_sound(s, SOUND_POWERUP, head, 0.6f, 1.0f);
        str_format(s->banner, sizeof(s->banner), "%s!", power_title(ps.kind));
        s->banner_time = 2.5f;
        LOGI("powerup: %s", power_name(ps.kind));
    }
    if (ev & (PEV_EXPIRE | PEV_LOST)) {
        queue_sound(s, SOUND_POWERUP, head, 0.45f, 0.6f);
        str_format(s->banner, sizeof(s->banner), "%s", (ev & PEV_LOST) ? "POWERUP LOST" : "POWERUP WORE OFF");
        s->banner_time = 1.5f;
    }
    if (ev & PEV_FIRE) queue_sound(s, SOUND_FIRE, eye + aim * 0.5f, 0.55f, 1.0f);
    if (ev & PEV_BLAST) {
        for (u32 i = 0; i < ps.blast_count; ++i) {
            queue_sound(s, SOUND_BLAST, ps.blasts[i].pos, 1.0f, 1.0f);
            GameState::BlastFx* fx = &s->blast_fx[s->blast_fx_next++ % ARRAY_COUNT(s->blast_fx)];
            fx->pos = ps.blasts[i].pos;
            fx->radius = ps.blasts[i].radius;
            fx->age = 0.0f;
        }
    }
    if (ev & PEV_HOOK) queue_sound(s, SOUND_GRAPPLE, ps.anchor, 0.7f, 1.0f);
    if (ev & PEV_MISS) queue_sound(s, SOUND_GRAPPLE, eye + aim * 2.0f, 0.3f, 0.7f);
    if (ev & PEV_UNHOOK) queue_sound(s, SOUND_STEP, head, 0.25f, 1.6f);
    if (ev & PEV_COIL) queue_sound(s, SOUND_BOUNCE, p.pos, 0.7f, 0.8f);
    if (ev & PEV_HOP) queue_sound(s, SOUND_BOUNCE, p.pos, 0.3f, 1.3f + 0.05f * (f32)(ps.hop_chain < 10 ? ps.hop_chain : 10));
    if (ev & PEV_BOUNCE) queue_sound(s, SOUND_BOUNCE, p.pos + p.up * 0.4f, 0.6f, 1.0f);
    if (ev & PEV_ROLL) queue_sound(s, SOUND_BOUNCE, p.pos, 0.35f, ps.rolling ? 1.5f : 0.9f);
    if (ev & PEV_SPLASH) queue_sound(s, SOUND_LAND, p.pos, 0.6f, 0.6f);
}

// Hover thrust and rolling loops.
static void power_loop_sounds(GameState* s, const FrameInput* in, RenderFrame* out) {
    const PlayerState& p = s->player;
    const PowerState& ps = s->gameplay.power;
    f32 speed = length(p.vel);
    f32 hover_target = ps.hovering ? 0.55f : 0.0f;
    f32 roll_target = ps.rolling && (p.flags & PF_GROUNDED) ? 0.5f * clampf(speed / 14.0f, 0.15f, 1.3f) : 0.0f;
    f32 k = 1.0f - std::exp(-in->frame_dt * 12.0f);
    s->hover_gain += (hover_target - s->hover_gain) * k;
    s->roll_gain += (roll_target - s->roll_gain) * k;
    if (s->hover_gain > 0.002f && out->emitter_count < RENDER_MAX_EMITTERS)
        out->emitters[out->emitter_count++] = {52, SOUND_HOVER, p.pos, p.vel, s->hover_gain, 0.9f + 0.3f * (ps.fuel / maxf(s->move.power.hover_fuel, 0.01f))};
    if (s->roll_gain > 0.002f && out->emitter_count < RENDER_MAX_EMITTERS)
        out->emitters[out->emitter_count++] = {53, SOUND_ROLL, p.pos, p.vel, s->roll_gain, 0.7f + minf(speed, 40.0f) / 30.0f};
    // Rockets hiss as they fly (Doppler makes passing ones obvious).
    for (u32 i = 0; i < POWER_MAX_ROCKETS && out->emitter_count < RENDER_MAX_EMITTERS; ++i) {
        const Rocket& r = ps.rockets[i];
        if (!r.alive) continue;
        out->emitters[out->emitter_count++] = {60 + i, SOUND_HOVER, r.pos, r.vel, 0.35f, 1.6f};
    }
}

static DrawMesh* power_mesh(RenderFrame* out) {
    return out->mesh_count < RENDER_MAX_MESHES ? &out->meshes[out->mesh_count++] : nullptr;
}

// Pickups, anchors, rockets, blast flashes and the grapple rope.
static void power_draw(GameState* s, const FrameInput* in, RenderFrame* out, f32 t) {
    const GameplayState& g = s->gameplay;
    const PowerState& ps = g.power;
    for (u32 i = 0; i < MAX_ENTITIES; ++i) {
        if (!g.entities.alive[i]) continue;
        const Entity& en = g.entities.items[i];
        if (en.type == ENT_POWERUP) {
            u32 kind = (u32)en.value;
            vec3 c = power_color(kind);
            bool have = ps.kind == kind;
            quat up_rot = quat_from_to(V3(0, 1, 0), en.dir);
            vec3 at = en.pos + en.dir * (0.15f * std::sin(t * 2.0f + (f32)i));
            if (DrawMesh* d = power_mesh(out)) {  // a spinning box in a ring
                d->mesh = MESH_CUBE;
                d->model = mat4_trs(at, up_rot * quat_axis_angle(V3(0, 1, 0), t * 1.8f) * quat_axis_angle(V3(1, 0, 1) * 0.7071f, 0.6f),
                                    V3(0.5f, 0.5f, 0.5f));
                d->color = V4(have ? c * 0.5f : c, 0);
            }
            if (DrawMesh* d = power_mesh(out)) {
                d->mesh = MESH_TORUS;
                d->model = mat4_trs(at, up_rot * quat_axis_angle(V3(1, 0, 0), 1.5708f) * quat_axis_angle(V3(0, 1, 0), -t), V3(0.6f, 0.6f, 0.6f));
                d->color = V4(c * 0.7f, 0);
            }
        } else if (en.type == ENT_ANCHOR) {
            bool hooked = ps.grappling && ps.anchor_entity == (i32)i;
            bool usable = ps.kind == POWER_GRAPPLE;
            if (DrawMesh* d = power_mesh(out)) {
                d->mesh = MESH_SPHERE;
                d->model = mat4_trs(en.pos, quat_identity(), V3(0.35f, 0.35f, 0.35f));
                d->color = hooked ? V4(0.6f, 2.4f, 0.8f, 0) : usable ? V4(0.4f, 1.4f, 0.5f, 0) : V4(0.45f, 0.5f, 0.45f, 0);
            }
            if (usable && !hooked) {  // a slow ring shows the snap range
                if (DrawMesh* d = power_mesh(out)) {
                    d->mesh = MESH_TORUS;
                    f32 r = 0.6f + 0.1f * std::sin(t * 3.0f);
                    vec3 to_cam = normalize_or(s->eye - en.pos, V3(0, 1, 0));
                    d->model = mat4_trs(en.pos, quat_from_to(V3(0, 1, 0), to_cam), V3(r, r, r));
                    d->color = V4(0.3f, 1.0f, 0.4f, 0);
                }
            }
        }
    }
    for (u32 i = 0; i < POWER_MAX_ROCKETS; ++i) {
        const Rocket& r = ps.rockets[i];
        if (!r.alive) continue;
        vec3 at = r.pos + r.vel * (in->alpha * s->tick_dt);
        if (DrawMesh* d = power_mesh(out)) {
            d->mesh = MESH_SPHERE;
            d->model = mat4_trs(at, quat_identity(), V3(0.18f, 0.18f, 0.18f));
            d->color = V4(3.0f, 1.2f, 0.3f, 0);
        }
        if (DrawMesh* d = power_mesh(out)) {  // exhaust glow behind it
            d->mesh = MESH_ATMOSPHERE;
            d->model = mat4_trs(at - normalize_or_zero(r.vel) * 0.3f, quat_identity(), V3(0.45f, 0.45f, 0.45f));
            d->color = V4(1.0f, 0.5f, 0.15f, 1.5f);
        }
    }
    for (u32 i = 0; i < ARRAY_COUNT(s->blast_fx); ++i) {
        GameState::BlastFx* fx = &s->blast_fx[i];
        if (fx->radius <= 0.0f) continue;
        fx->age += in->frame_dt;
        const f32 life = 0.45f;
        if (fx->age > life) {
            fx->radius = 0.0f;
            continue;
        }
        f32 k = fx->age / life;
        if (DrawMesh* d = power_mesh(out)) {
            d->mesh = MESH_ATMOSPHERE;
            f32 r = fx->radius * (0.4f + 0.7f * k);
            d->model = mat4_trs(fx->pos, quat_identity(), V3(r, r, r));
            d->color = V4(1.0f, 0.55f, 0.2f, 4.0f * (1.0f - k));
        }
        if (k < 0.3f) {
            if (DrawMesh* d = power_mesh(out)) {
                d->mesh = MESH_SPHERE;
                f32 r = fx->radius * 0.35f * (1.0f - k / 0.3f) + 0.1f;
                d->model = mat4_trs(fx->pos, quat_identity(), V3(r, r, r));
                d->color = V4(4.0f, 2.5f, 0.8f, 0);
            }
        }
    }
    if (ps.grappling) {
        // The rope from a little below the eye (the hand) to the anchor, as a thin stretched box.
        vec3 eye = lerp(s->eye_prev, s->eye, in->alpha);
        vec3 hand = eye - s->player.body_up * 0.35f;
        vec3 d = ps.anchor - hand;
        f32 len = length(d);
        if (len > 0.05f) {
            if (DrawMesh* m = power_mesh(out)) {
                m->mesh = MESH_CUBE;
                m->model = mat4_trs(hand + d * 0.5f, quat_from_to(V3(0, 1, 0), d / len), V3(0.03f, len, 0.03f));
                m->color = V4(0.5f, 1.6f, 0.6f, 0);
            }
        }
    }
}

// Tints level submeshes that a powerup changes: phase walls fade while cloaked, water turns to
// ice with the skates on.
static vec4 power_surface_color(const GameState* s, u32 flags, vec4 c) {
    u32 kind = s->gameplay.power.kind;
    if ((flags & COLL_PHASE) && kind == POWER_PHASE) return V4(c.x * 0.4f + 0.5f, c.y * 0.4f + 0.2f, c.z * 0.4f + 0.8f, 0.0f);
    if ((flags & COLL_WATER) && kind == POWER_SKATES) return V4(0.85f, 0.95f, 1.1f, c.w * 0.3f);
    return c;
}

// HUD line under the health line: the powerup, its timer or fuel, and how to use it.
static void power_hud(GameState* s, const FrameInput* in, f32 cx, f32 cw, f32 lh) {
    const PowerState& ps = s->gameplay.power;
    if (ps.kind == POWER_NONE) return;
    char bar[24];
    u32 n = 0;
    f32 frac = -1.0f;
    if (ps.kind == POWER_PHASE) frac = ps.timer / maxf(s->move.power.phase_time, 0.01f);
    if (ps.kind == POWER_OVERDRIVE) frac = ps.timer / maxf(s->move.power.overdrive_time, 0.01f);
    if (ps.kind == POWER_HOVER) frac = ps.fuel / maxf(s->move.power.hover_fuel, 0.01f);
    if (ps.kind == POWER_COIL) frac = ps.charge;
    if (ps.kind == POWER_BLAST) frac = 1.0f - ps.cooldown / maxf(s->move.power.blast_cooldown, 0.01f);
    if (frac >= 0.0f) {
        bar[n++] = '[';
        for (u32 i = 0; i < 16; ++i) bar[n++] = (f32)i < clampf(frac, 0.0f, 1.0f) * 16.0f ? '=' : ' ';
        bar[n++] = ']';
    }
    bar[n] = 0;
    char text[256];
    const char* state = ps.grappling ? "  HOOKED" : ps.rolling ? "  ROLLING" : ps.hovering ? "  THRUST" : "";
    str_format(text, sizeof(text), "%s %s%s", power_title(ps.kind), bar, state);
    vec3 c = power_color(ps.kind);
    f32 m = maxf(c.x, maxf(c.y, c.z));
    vec4 col = V4(c.x / m, c.y / m, c.z / m, 1.0f);
    bool ending = (ps.kind == POWER_PHASE || ps.kind == POWER_OVERDRIVE) && ps.timer < 2.0f && std::fmod(ps.timer, 0.3f) < 0.15f;
    if (ending) col.w = 0.4f;
    g_engine->draw_text(cx - cw * (f32)strlen(text) * 0.5f, in->screen_height - lh * 4.2f, col, text);
    const char* hint = power_hint(ps.kind);
    g_engine->draw_text(cx - cw * (f32)strlen(hint) * 0.5f, in->screen_height - lh * 1.8f, V4(0.8f, 0.85f, 0.95f, 0.7f), hint);
    // Grapple: show whether the crosshair is on something in reach.
    if (ps.kind == POWER_GRAPPLE && !ps.grappling) {
        vec3 eye, aim;
        power_aim(&s->player, s->look_yaw, s->look_pitch, &eye, &aim);
        f32 dist;
        vec3 nrm;
        bool ok = power_raycast(&s->world, eye, aim, s->move.power.grapple_range, power_coll_skip(&ps), &dist, &nrm);
        if (ok) g_engine->draw_text(in->screen_width * 0.5f - cw * 1.5f, in->screen_height * 0.5f - lh * 0.5f, V4(0.4f, 1.0f, 0.5f, 0.9f), "( )");
    }
}
