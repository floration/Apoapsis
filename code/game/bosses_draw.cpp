// Drawing bosses and their projectiles (placeholder shapes, like every entity until the art
// pass). Included into game_main.cpp; only reads the boss state.

static void boss_draw_mesh(RenderFrame* out, u32 mesh, vec3 pos, quat rot, vec3 scale, vec4 color) {
    if (out->mesh_count >= RENDER_MAX_MESHES) return;
    DrawMesh* d = &out->meshes[out->mesh_count++];
    d->mesh = mesh;
    d->first_index = d->index_count = 0;
    d->model = mat4_trs(pos, rot, scale);
    d->color = color;
}

static void draw_circle(const EngineApi* e, vec3 center, vec3 up, f32 radius, vec4 color) {
    vec3 t, b;
    basis_from_normal(normalize_or(up, V3(0, 1, 0)), &t, &b);
    const u32 N = 48;
    vec3 prev = center + t * radius;
    for (u32 i = 1; i <= N; ++i) {
        f32 a = TAU32 * (f32)i / (f32)N;
        vec3 cur = center + (t * std::cos(a) + b * std::sin(a)) * radius;
        e->draw_line(prev, cur, color);
        prev = cur;
    }
}

// A beam as a bright upright slab from `inner` to `outer` radius around `center`, at `angle`.
static void draw_beam(RenderFrame* out, vec3 center, vec3 axis, f32 angle, f32 inner, f32 outer, f32 height, vec4 color) {
    vec3 t, b;
    basis_from_normal(axis, &t, &b);
    vec3 dir = t * std::cos(angle) + b * std::sin(angle);
    vec3 mid = center + dir * ((inner + outer) * 0.5f);
    quat rot = quat_from_to(V3(0, 0, 1), dir);
    rot = quat_from_to(quat_rotate(rot, V3(0, 1, 0)), axis) * rot;
    boss_draw_mesh(out, MESH_CUBE, mid, rot, V3(0.25f, height, outer - inner), color);
}

static void draw_bosses(const GameState* s, const EngineApi* e, RenderFrame* out, f32 time) {
    const BossWorld* bw = &s->gameplay.bosses;
    for (u32 i = 0; i < bw->count; ++i) {
        const BossState* b = &bw->bosses[i];
        if (!b->active || b->phase > 3) continue;
        bool flash = b->invuln > 0.0f && std::fmod(b->invuln, 0.2f) < 0.1f;
        quat up_rot = quat_from_to(V3(0, 1, 0), normalize_or(b->up, V3(0, 1, 0)));
        switch (b->kind) {
            case BOSS_STRIDER: {
                vec3 center;
                f32 r;
                strider_body(b, &center, &r);
                bool tell = b->action == ST_TELL || b->action == ST_STOMP_TELL;
                vec4 body = tell && std::fmod(time, 0.25f) < 0.12f ? V4(1.6f, 0.3f, 0.2f, 0) : V4(0.45f, 0.3f, 0.6f, 0);
                if (flash) body = V4(2, 2, 2, 0);
                boss_draw_mesh(out, MESH_SPHERE, center, up_rot, V3(r * 1.15f, r, r * 1.15f), body);
                // Legs.
                vec3 side = normalize_or_zero(cross(b->up, b->facing));
                for (i32 k = 0; k < 4; ++k) {
                    vec3 off = b->facing * ((k & 1) ? 1.0f : -1.0f) * r * 0.8f + side * ((k & 2) ? 1.0f : -1.0f) * r * 0.8f;
                    f32 swing = std::sin(time * 8.0f + (f32)k * 1.6f) * 0.25f;
                    boss_draw_mesh(out, MESH_CUBE, center + off - b->up * (r * 0.6f) + b->facing * swing, up_rot, V3(0.35f, r * 1.2f, 0.35f), V4(0.3f, 0.22f, 0.4f, 0));
                }
                // The weak spot on its back glows brighter while it is in reach.
                f32 glow = strider_crouched(b) ? 2.5f : 1.0f;
                boss_draw_mesh(out, MESH_SPHERE, center + b->up * r, quat_identity(), V3(0.55f, 0.55f, 0.55f), V4(1.0f * glow, 0.9f * glow, 0.2f, 0));
                for (i32 k = -1; k <= 1; k += 2)
                    boss_draw_mesh(out, MESH_SPHERE, center + b->facing * (r * 0.95f) + side * (0.5f * (f32)k) + b->up * (r * 0.2f), quat_identity(),
                              V3(0.2f, 0.2f, 0.2f), V4(2.2f, 1.6f, 0.4f, 0));
                break;
            }
            case BOSS_LANTERN: {
                bool hot = b->action == LA_OVERHEAT;
                boss_draw_mesh(out, MESH_CUBE, b->pos - b->up * 0.5f, up_rot, V3(2.0f, 1.0f, 2.0f), V4(0.55f, 0.65f, 0.8f, 0));
                vec4 core = hot ? V4(2.4f, 0.9f, 0.3f, 0) : V4(0.6f, 1.6f, 2.4f, 0);
                if (flash) core = V4(2, 2, 2, 0);
                boss_draw_mesh(out, MESH_SPHERE, b->pos + b->up * 0.7f, quat_identity(), V3(1, 1, 1) * (hot ? 1.0f : 0.7f), core);
                if (b->action != LA_OVERHEAT) {
                    bool flicker = b->action == LA_FLICKER;
                    if (!flicker || std::fmod(time, 0.15f) < 0.07f) {
                        f32 tube = b->arena * 0.3f;
                        u32 beams = b->phase >= 2 ? 2u : 1u;
                        for (u32 k = 0; k < beams; ++k)
                            draw_beam(out, b->home, b->axis, b->angle + PI32 * (f32)k, b->arena - tube - 2.0f, b->arena + tube + 3.0f,
                                      tube * 2.0f + 6.0f, V4(0.6f, 2.0f, 2.6f, 0));
                    }
                }
                break;
            }
            case BOSS_BURROWER: {
                if (b->action == BU_TELL) {
                    vec3 at = burrower_point(b, 0.0f);
                    vec3 n = normalize_or(at - b->home, b->axis);
                    f32 pulse = 1.0f + 0.3f * std::sin(time * 12.0f);
                    boss_draw_mesh(out, MESH_TORUS, at, quat_from_to(V3(0, 1, 0), n), V3(1.6f, 1.6f, 1.6f) * pulse, V4(2.4f, 1.2f, 0.3f, 0));
                } else if (b->action == BU_ARC) {
                    for (u32 k = 0; k < BURROWER_SEGMENTS; ++k) {
                        f32 sk = b->angle - 0.06f * (f32)k;
                        if (sk <= 0.0f || sk >= 1.0f) continue;
                        f32 r = 1.0f - 0.08f * (f32)k;
                        boss_draw_mesh(out, MESH_SPHERE, burrower_point(b, sk), quat_identity(), V3(r, r, r),
                                  k == 0 ? V4(0.9f, 0.6f, 0.3f, 0) : V4(0.6f, 0.45f, 0.3f, 0));
                    }
                    boss_draw_mesh(out, MESH_TORUS, b->pos, up_rot * quat_axis_angle(V3(0, 1, 0), time * 15.0f), V3(1.1f, 1.1f, 1.1f), V4(0.8f, 0.8f, 0.9f, 0));
                } else if (b->action == BU_STUNNED) {
                    boss_draw_mesh(out, MESH_SPHERE, b->pos, up_rot, V3(1.0f, 0.7f, 1.0f), flash ? V4(2, 2, 2, 0) : V4(0.5f, 0.5f, 0.55f, 0));
                    boss_draw_mesh(out, MESH_SPHERE, b->pos + b->up * 0.8f, quat_identity(), V3(0.45f, 0.45f, 0.45f), V4(2.2f, 1.6f, 0.3f, 0));
                }
                break;
            }
            case BOSS_INVERTER: {
                bool siren = b->action == IN_SIREN && std::fmod(time, 0.3f) < 0.15f;
                boss_draw_mesh(out, MESH_SPHERE, b->pos, up_rot, V3(3.0f, 1.0f, 3.0f), flash ? V4(2, 2, 2, 0) : V4(0.5f, 0.55f, 0.65f, 0));
                boss_draw_mesh(out, MESH_TORUS, b->pos, up_rot * quat_axis_angle(V3(0, 1, 0), time), V3(3.4f, 3.4f, 3.4f),
                          siren ? V4(2.6f, 0.4f, 0.3f, 0) : V4(0.4f, 1.2f, 2.0f, 0));
                vec3 down = s->gameplay.bosses.grav_override ? s->gameplay.bosses.grav_target : b->home;
                e->draw_arrow(b->pos, b->pos + normalize_or_zero(down - b->pos) * 4.0f, V4(1.0f, 0.4f, 0.3f, 1));
                break;
            }
            case BOSS_ADMIRAL: {
                bool tell = b->action == AD_TELL && std::fmod(time, 0.2f) < 0.1f;
                vec4 body = flash ? V4(2, 2, 2, 0) : tell ? V4(1.8f, 0.4f, 0.3f, 0) : V4(0.25f, 0.3f, 0.55f, 0);
                boss_draw_mesh(out, MESH_SPHERE, b->pos + b->up * 0.7f, up_rot, V3(0.7f, 0.9f, 0.7f), body);
                boss_draw_mesh(out, MESH_CUBE, b->pos + b->up * 1.75f, up_rot, V3(1.0f, 0.3f, 0.7f), V4(0.9f, 0.75f, 0.2f, 0));
                break;
            }
            case BOSS_HEART: {
                vec4 eye = flash ? V4(2, 2, 2, 0) : V4(2.4f, 0.5f, 0.8f, 0);
                boss_draw_mesh(out, MESH_SPHERE, b->pos, quat_identity(), V3(1.3f, 1.3f, 1.3f), eye);
                boss_draw_mesh(out, MESH_ATMOSPHERE, b->pos, quat_identity(), V3(2.4f, 2.4f, 2.4f), V4(1.0f, 0.3f, 0.6f, 2.0f));
                if (b->phase == 1 && b->action == 0)
                    draw_beam(out, b->home, b->axis, b->angle, 0.5f, b->arena + 4.0f, b->arena * 1.2f, V4(2.4f, 0.6f, 1.6f, 0));
                break;
            }
        }
    }
    for (u32 i = 0; i < bw->projectile_count; ++i) {
        const Projectile* pr = &bw->projectiles[i];
        if (pr->kind == PROJ_RING) {
            draw_circle(e, pr->pos + pr->up * 0.15f, pr->up, pr->size, V4(1.0f, 0.6f, 0.2f, 1));
            draw_circle(e, pr->pos + pr->up * 0.45f, pr->up, pr->size, V4(1.0f, 0.4f, 0.2f, 0.7f));
        } else {
            vec4 col = pr->kind == PROJ_BOMB ? V4(0.25f, 0.2f, 0.2f, 0) : V4(2.2f, 0.5f, 1.8f, 0);
            if (pr->deflected) col = V4(0.6f, 2.0f, 2.4f, 0);
            boss_draw_mesh(out, MESH_SPHERE, pr->pos, quat_identity(), V3(1, 1, 1) * pr->size, col);
            if (pr->kind == PROJ_BOMB) boss_draw_mesh(out, MESH_ATMOSPHERE, pr->pos, quat_identity(), V3(1, 1, 1) * (pr->size * 1.6f), V4(1.0f, 0.3f, 0.1f, 2.0f));
        }
    }
}
