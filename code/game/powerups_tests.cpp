// Headless tests for the powerups (game/powerups.cpp). Included by game_tests.cpp, which provides
// the fixtures (test_tuning, world_floor, cmd_none, g_tw, TICK ...).

static Entity test_powerup(u32 kind, vec3 pos) {
    Entity e = {};
    e.type = ENT_POWERUP;
    e.pos = pos;
    e.dir = V3(0, 1, 0);
    e.radius = entity_default_radius(ENT_POWERUP);
    e.value = (f32)kind;
    return e;
}

// A world, a player standing at `at`, and a gameplay state with `kind` equipped.
struct PowerRig {
    GameplayState* g;
    SimWorld w;
    PlayerState s;
};

static PowerRig power_rig(u32 kind, vec3 at, f32 yaw, const MoveTuning* m, const Entity* defs = nullptr, u32 count = 0) {
    static GameplayState g;
    PowerRig r;
    r.g = &g;
    gameplay_reset(&g, defs, count, at, yaw);
    r.w = {};
    r.w.coll = &g_tw;
    r.w.spawn_pos = at;
    r.w.spawn_yaw = yaw;
    r.w.play = &g;
    r.s = {};
    player_spawn(&r.s, at, yaw, m);
    power_give(&g, kind, m);
    PlayerCmd idle = cmd_none(yaw);
    for (u32 i = 0; i < 200; ++i) sim_step(&r.s, &idle, m, &r.w, TICK, nullptr);
    g.power.events = 0;
    return r;
}

static f32 peak_height(PowerRig* r, PlayerCmd first, PlayerCmd rest, const MoveTuning* m, u32 ticks) {
    f32 top = r->s.pos.y;
    for (u32 i = 0; i < ticks; ++i) {
        sim_step(&r->s, i == 0 ? &first : &rest, m, &r->w, TICK, nullptr);
        top = maxf(top, r->s.pos.y);
    }
    return top;
}

// Pickup equips and unlocks; a new one replaces it; timed ones run out; being downed drops it.
static void test_power_pickup(TestContext* t) {
    MoveTuning m = test_tuning();
    m.power.phase_time = 0.2f;
    world_floor(&g_tw);
    Entity defs[] = {test_powerup(POWER_BLAST, V3(0, 0.9f, 0)), test_powerup(POWER_PHASE, V3(6, 0.9f, 0))};
    PowerRig r = power_rig(POWER_NONE, V3(0, 0.02f, 0), YAW_PLUS_X, &m, defs, 2);
    TEST_CHECK(t, r.g->power.kind == POWER_BLAST && (r.g->power.unlocked & (1u << POWER_BLAST)));
    TEST_CHECK(t, r.g->entities.live == 2);  // pickups stay for later
    // Walk onto the phase cloak: it replaces the launcher, then wears off.
    PlayerCmd walk = cmd_none(YAW_PLUS_X);
    walk.move_fwd = 1;
    u32 got = 0, expired = 0;
    for (u32 i = 0; i < 1500; ++i) {
        sim_step(&r.s, &walk, &m, &r.w, TICK, nullptr);
        if (r.g->power.events & PEV_PICKUP) got++;
        if (r.g->power.events & PEV_EXPIRE) expired++;
        if (r.s.pos.x > 9.0f) walk.move_fwd = 0;
    }
    TEST_CHECK(t, got >= 1 && expired >= 1 && r.g->power.kind == POWER_NONE);
    TEST_CHECK(t, r.g->power.unlocked == ((1u << POWER_BLAST) | (1u << POWER_PHASE)));
    TEST_CHECK(t, power_kind_from_name("grapple") == POWER_GRAPPLE && power_kind_from_name("nope") == POWER_NONE);
    // Downed: dropped.
    power_give(r.g, POWER_HOVER, &m);
    r.g->health = 0;
    PlayerCmd idle = cmd_none(YAW_PLUS_X);
    sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.g->power.kind == POWER_NONE && (r.g->power.events & PEV_LOST) && (r.g->events & EV_DOWN));
}

// Blast Launcher: a rocket at your feet launches you; a rocket defeats an enemy it hits.
static void test_power_blast(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    PowerRig r = power_rig(POWER_BLAST, V3(0, 0.02f, 0), YAW_PLUS_X, &m);
    PlayerCmd jump = cmd_none(YAW_PLUS_X);
    jump.buttons = jump.pressed = BTN_JUMP;
    PlayerCmd idle = cmd_none(YAW_PLUS_X);
    f32 plain = peak_height(&r, jump, idle, &m, 1500);  // jump only (no fire)
    r = power_rig(POWER_BLAST, V3(0, 0.02f, 0), YAW_PLUS_X, &m);
    PlayerCmd rj = jump;
    rj.pitch = -1.45f;  // looking at your feet
    rj.buttons |= BTN_FIRE;
    rj.pressed |= BTN_FIRE;
    PlayerCmd hold = cmd_none(YAW_PLUS_X);
    hold.pitch = -1.45f;
    u32 blasts = 0;
    f32 top = r.s.pos.y;
    for (u32 i = 0; i < 2000; ++i) {
        sim_step(&r.s, i == 0 ? &rj : &hold, &m, &r.w, TICK, nullptr);
        if (r.g->power.events & PEV_BLAST) blasts++;
        top = maxf(top, r.s.pos.y);
    }
    TEST_CHECK(t, blasts == 1);
    TEST_CHECK(t, top > plain + 1.0f);
    TEST_CHECK(t, r.g->health == 3);  // no self-damage

    // Shoot a walker 8 m ahead.
    Entity walker = test_enemy(ENT_WALKER, V3(8, 0.62f, 0));
    r = power_rig(POWER_BLAST, V3(0, 0.02f, 0), YAW_PLUS_X, &m, &walker, 1);
    r.g->entities.items[0].vel = V3(0, 0, 0);
    PlayerCmd fire = cmd_none(YAW_PLUS_X);
    fire.pitch = -0.12f;
    fire.buttons = fire.pressed = BTN_FIRE;
    u32 defeated = 0;
    for (u32 i = 0; i < 1000; ++i) {
        sim_step(&r.s, i == 0 ? &fire : &idle, &m, &r.w, TICK, nullptr);
        if (r.g->events & EV_STOMP) defeated++;
    }
    TEST_CHECK(t, defeated == 1);
}

// Grapple Line: hook an anchor and swing under it on a rope that keeps its length; hook a wall.
static void test_power_grapple(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    // Stand on a pillar top with the anchor 10 m to the -X side at eye height, 30 m up.
    coll_add_box(&g_tw, V3(10, 15, 0), V3(0.6f, 15, 0.6f), quat_identity());
    f32 eye_h = m.capsule_height - m.eye_below_top;
    Entity anchor = {};
    anchor.type = ENT_ANCHOR;
    anchor.pos = V3(0, 30 + eye_h, 0);
    anchor.dir = V3(0, 1, 0);
    anchor.radius = entity_default_radius(ENT_ANCHOR);
    const f32 YAW_MINUS_X = PI32 * 0.5f;
    PowerRig r = power_rig(POWER_GRAPPLE, V3(10, 30.02f, 0), YAW_MINUS_X, &m, &anchor, 1);
    PlayerCmd hook = cmd_none(YAW_MINUS_X);
    hook.buttons = hook.pressed = BTN_FIRE;
    PlayerCmd hold = cmd_none(YAW_MINUS_X);
    hold.buttons = BTN_FIRE;
    hold.move_fwd = 1;  // step off the pillar
    sim_step(&r.s, &hook, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.g->power.grappling && r.g->power.anchor_entity == 0);
    f32 rope = r.g->power.rope, worst_stretch = 0, lowest = 100, min_x = 100;
    for (u32 i = 0; i < 2600; ++i) {
        sim_step(&r.s, &hold, &m, &r.w, TICK, nullptr);
        if (i == 300) hold.move_fwd = 0;
        vec3 mid = r.s.pos + r.s.up * (r.s.height * 0.5f);
        worst_stretch = maxf(worst_stretch, length(mid - anchor.pos) - rope);
        lowest = minf(lowest, mid.y);
        min_x = minf(min_x, mid.x);
    }
    TEST_CHECK(t, r.g->power.grappling);
    TEST_CHECK(t, worst_stretch < 0.3f);
    TEST_CHECK(t, lowest < anchor.pos.y - rope + 0.5f);  // swung through the bottom
    TEST_CHECK(t, min_x < -6.0f);                        // and up the other side
    TEST_CHECK(t, r.s.pos.y > 10.0f);                    // never fell to the floor
    PlayerCmd let_go = cmd_none(YAW_MINUS_X);
    sim_step(&r.s, &let_go, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, !r.g->power.grappling && (r.g->power.events & PEV_UNHOOK));

    // A plain wall works too, and nothing in range is a miss.
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(12, 5, 0), V3(0.5f, 5, 5), quat_identity());
    r = power_rig(POWER_GRAPPLE, V3(0, 0.02f, 0), YAW_PLUS_X, &m);
    PlayerCmd aim = cmd_none(YAW_PLUS_X);
    aim.buttons = aim.pressed = BTN_FIRE;
    sim_step(&r.s, &aim, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.g->power.grappling && absf(r.g->power.anchor.x - 11.5f) < 0.1f);
    PlayerCmd idle = cmd_none(YAW_PLUS_X);
    sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
    PlayerCmd away = cmd_none(-YAW_PLUS_X);
    away.buttons = away.pressed = BTN_FIRE;
    sim_step(&r.s, &away, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, !r.g->power.grappling && (r.g->power.events & PEV_MISS));
}

// Frost Skates keep speed; water is soft without them and ice with them.
static void test_power_skates(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    PlayerCmd idle = cmd_none(YAW_PLUS_X);
    f32 speed[2];
    for (u32 k = 0; k < 2; ++k) {
        PowerRig r = power_rig(k ? POWER_SKATES : POWER_NONE, V3(0, 0.02f, 0), YAW_PLUS_X, &m);
        r.s.vel = V3(10, 0, 0);
        for (u32 i = 0; i < 1000; ++i) sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
        speed[k] = length(r.s.vel);
    }
    TEST_CHECK(t, speed[0] < 1.0f && speed[1] > 7.0f);

    // A pool: water surface at y = 0 over a floor at y = -3.
    coll_clear(&g_tw);
    coll_add_box(&g_tw, V3(0, -3.5f, 0), V3(50, 0.5f, 50), quat_identity());
    g_tw.current_flags = COLL_WATER;
    coll_add_box(&g_tw, V3(0, -0.5f, 0), V3(50, 0.5f, 50), quat_identity());
    g_tw.current_flags = 0;
    PowerRig r = power_rig(POWER_SKATES, V3(0, 0.02f, 0), YAW_PLUS_X, &m);
    TEST_CHECK(t, (r.s.flags & PF_GROUNDED) && absf(r.s.pos.y) < 0.05f);  // standing on ice
    power_drop(r.g);
    u32 splash = 0;
    for (u32 i = 0; i < 3000; ++i) {
        sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
        if (r.g->power.events & PEV_SPLASH) splash++;
    }
    TEST_CHECK(t, splash >= 1 && absf(r.s.pos.y + 3.0f) < 0.05f);  // sank to the bottom
}

// Coil Boots: a charged jump goes much higher; chained hops gain speed.
static void test_power_coil(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    PlayerCmd jump = cmd_none();
    jump.buttons = jump.pressed = BTN_JUMP;
    PlayerCmd idle = cmd_none();
    PowerRig r = power_rig(POWER_COIL, V3(0, 0.02f, 0), 0, &m);
    f32 plain = peak_height(&r, jump, idle, &m, 1500);
    r = power_rig(POWER_COIL, V3(0, 0.02f, 0), 0, &m);
    PlayerCmd crouch = cmd_none();
    crouch.buttons = crouch.pressed = BTN_CROUCH;
    for (u32 i = 0; i < 1000; ++i) {
        sim_step(&r.s, &crouch, &m, &r.w, TICK, nullptr);
        crouch.pressed = 0;
    }
    TEST_CHECK(t, r.g->power.charge > 0.99f);
    PlayerCmd cj = jump;
    cj.buttons |= BTN_CROUCH;
    f32 charged = peak_height(&r, cj, idle, &m, 2500);
    TEST_CHECK(t, charged > plain * 3.0f);

    // Hold jump and strafe-hop forward for 4 s: the coil chain ends faster.
    MoveTuning hop = m;
    hop.auto_hop = 1;
    f32 end_speed[2];
    for (u32 k = 0; k < 2; ++k) {
        PowerRig h = power_rig(k ? POWER_COIL : POWER_NONE, V3(0, 0.02f, 0), YAW_PLUS_X, &hop);
        PlayerCmd c = cmd_none(YAW_PLUS_X);
        c.move_fwd = 1;
        c.buttons = BTN_JUMP;
        h.s.vel = V3(10, 0, 0);  // already running (hops alone never build ground speed)
        u32 hops = 0, jumps0 = h.s.jumps;
        for (u32 i = 0; i < 4000; ++i) {
            sim_step(&h.s, &c, &hop, &h.w, TICK, nullptr);
            if (h.g->power.events & PEV_HOP) hops++;
        }
        end_speed[k] = player_tangent_speed(&h.s);
        LOGI("coil test: power %u, %u jumps, %u bonus hops, end speed %.2f", k, h.s.jumps - jumps0, hops, end_speed[k]);
    }
    TEST_CHECK(t, end_speed[1] > end_speed[0] + 3.0f);
}

// Hover Pack: holding jump in the air holds you up until the fuel runs out; it refuels on the ground.
static void test_power_hover(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    PlayerCmd hold = cmd_none();
    hold.buttons = BTN_JUMP;
    PowerRig r = power_rig(POWER_HOVER, V3(0, 0.02f, 0), 0, &m);
    r.s.pos = V3(0, 20, 0);
    r.s.flags &= ~PF_GROUNDED;
    r.s.air_time = 1.0f;
    for (u32 i = 0; i < 1000; ++i) sim_step(&r.s, &hold, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.s.pos.y > 20.0f && r.g->power.fuel < m.power.hover_fuel - 0.9f);  // rising, not falling
    f32 least = 100;
    for (u32 i = 0; i < 4000; ++i) {
        sim_step(&r.s, &hold, &m, &r.w, TICK, nullptr);
        least = minf(least, r.g->power.fuel);
    }
    TEST_CHECK(t, least <= 0.0f && (r.s.flags & PF_GROUNDED));  // ran out of fuel, landed
    PlayerCmd idle = cmd_none();
    for (u32 i = 0; i < 2000; ++i) sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
    TEST_NEAR(t, r.g->power.fuel, m.power.hover_fuel, 1e-4);
}

// Phase Cloak: through phase walls (and not without it), immune to hazards, and it never ends
// while you are inside a wall.
static void test_power_phase(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    g_tw.current_flags = COLL_PHASE;
    coll_add_box(&g_tw, V3(4, 2, 0), V3(0.5f, 2, 5), quat_identity());
    g_tw.current_flags = 0;
    Entity hazard = {};
    hazard.type = ENT_HAZARD;
    hazard.pos = V3(7, 0.5f, 0);
    hazard.dir = V3(0, 1, 0);
    hazard.radius = 0.5f;
    f32 end_x[2];
    u32 health[2];
    for (u32 k = 0; k < 2; ++k) {
        PowerRig r = power_rig(k ? POWER_PHASE : POWER_NONE, V3(0, 0.02f, 0), YAW_PLUS_X, &m, &hazard, 1);
        PlayerCmd walk = cmd_none(YAW_PLUS_X);
        walk.move_fwd = 1;
        for (u32 i = 0; i < 1500; ++i) sim_step(&r.s, &walk, &m, &r.w, TICK, nullptr);
        end_x[k] = r.s.pos.x;
        health[k] = r.g->health;
    }
    TEST_CHECK(t, end_x[0] < 3.6f && end_x[1] > 8.0f);
    TEST_CHECK(t, health[1] == 3);
    // Run out inside the wall (phase walls are thin: under 2 m): the cloak holds until you step out.
    PowerRig r = power_rig(POWER_PHASE, V3(4, 0.02f, 0), YAW_PLUS_X, &m);
    r.g->power.timer = 0.01f;
    PlayerCmd idle = cmd_none(YAW_PLUS_X);
    for (u32 i = 0; i < 200; ++i) sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.g->power.kind == POWER_PHASE);
    PlayerCmd walk = cmd_none(YAW_PLUS_X);
    walk.move_fwd = 1;
    for (u32 i = 0; i < 1000; ++i) sim_step(&r.s, &walk, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.g->power.kind == POWER_NONE && r.s.pos.x > 4.9f);
}

// Shell Roll: rolls up into a ball, keeps speed, gains it downhill and bounces off walls.
static void test_power_shell(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(15, 2, 0), V3(0.5f, 2, 5), quat_identity());  // wall face at x = 14.5
    PowerRig r = power_rig(POWER_SHELL, V3(0, 0.02f, 0), YAW_PLUS_X, &m);
    PlayerCmd toggle = cmd_none(YAW_PLUS_X);
    toggle.buttons = toggle.pressed = BTN_FIRE;
    sim_step(&r.s, &toggle, &m, &r.w, TICK, nullptr);
    PlayerCmd idle = cmd_none(YAW_PLUS_X);
    sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.g->power.rolling && (r.s.flags & PF_SLIDING) && r.s.height < m.capsule_crouch_height);
    r.s.vel = V3(12, 0, 0);
    u32 bounces = 0;
    f32 min_vx = 100;
    for (u32 i = 0; i < 1500; ++i) {
        sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
        if (r.g->power.events & PEV_BOUNCE) bounces++;
        min_vx = minf(min_vx, r.s.vel.x);
    }
    TEST_CHECK(t, bounces == 1 && min_vx < -7.0f);
    // Downhill: a 20 degree ramp speeds the ball up with no input.
    coll_clear(&g_tw);
    quat tilt = quat_axis_angle(V3(0, 0, 1), deg_to_rad(-20.0f));  // surface falls toward +X
    coll_add_box(&g_tw, V3(0, -0.5f, 0), V3(60, 0.5f, 10), tilt);
    vec3 top = quat_rotate(tilt, V3(-40, 0, 0)) + V3(0, 0.05f, 0);
    r = power_rig(POWER_SHELL, top, YAW_PLUS_X, &m);
    toggle.pressed = BTN_FIRE;
    sim_step(&r.s, &toggle, &m, &r.w, TICK, nullptr);
    for (u32 i = 0; i < 1500; ++i) sim_step(&r.s, &idle, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.g->power.rolling && length(r.s.vel) > 8.0f);
}

// Overdrive: faster on the ground and hazards cannot hurt.
static void test_power_overdrive(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    Entity hazard = {};
    hazard.type = ENT_HAZARD;
    hazard.pos = V3(3, 0.5f, 0);
    hazard.dir = V3(0, 1, 0);
    hazard.radius = 0.5f;
    PowerRig r = power_rig(POWER_OVERDRIVE, V3(0, 0.02f, 0), YAW_PLUS_X, &m, &hazard, 1);
    PlayerCmd run = cmd_none(YAW_PLUS_X);
    run.move_fwd = 1;
    for (u32 i = 0; i < 2000; ++i) sim_step(&r.s, &run, &m, &r.w, TICK, nullptr);
    TEST_CHECK(t, r.g->health == 3 && player_tangent_speed(&r.s) > m.run_wish_speed * 1.4f);
}

// A run that fires rockets and swings on the grapple replays bit for bit.
static void test_power_replay(TestContext* t) {
    MoveTuning m = test_tuning();
    world_floor(&g_tw);
    coll_add_box(&g_tw, V3(14, 6, 0), V3(0.5f, 6, 6), quat_identity());
    coll_build_bvh(&g_tw);
    Entity defs[] = {test_powerup(POWER_BLAST, V3(2, 0.9f, 0)), test_powerup(POWER_GRAPPLE, V3(6, 0.9f, 0))};
    PowerRig r = power_rig(POWER_NONE, V3(0, 0.02f, 0), YAW_PLUS_X, &m, defs, 2);
    static GameplayState start;
    start = *r.g;
    replay_begin(&g_trec, &r.s, &m, TICK, r.w.spawn_pos, r.w.spawn_yaw, "test", &start);
    u32 fired = 0, hooked = 0;
    for (u32 i = 0; i < 4000; ++i) {
        PlayerCmd c = cmd_none(YAW_PLUS_X);
        c.move_fwd = i < 1500 ? 1.0f : 0.0f;
        c.pitch = i < 1000 ? -1.3f : 0.3f;
        if ((i % 400) < 200) c.buttons |= BTN_FIRE;
        if ((i % 400) == 0) c.pressed |= BTN_FIRE;
        if ((i % 700) == 0) c.buttons |= BTN_JUMP, c.pressed |= BTN_JUMP;
        sim_step(&r.s, &c, &m, &r.w, TICK, nullptr);
        if (r.g->power.events & PEV_FIRE) fired++;
        if (r.g->power.events & PEV_HOOK) hooked++;
        TEST_CHECK(t, replay_add(&g_trec, &c, &r.s));
    }
    replay_set_end(&g_trec, &r.s);
    TEST_CHECK(t, fired > 0 && hooked > 0);
    static GameplayState play;
    play = start;
    PlayerState out;
    ReplayPlayback pb;
    TEST_CHECK(t, replay_run(&g_trec, &g_tw, nullptr, &out, &pb, &play));
    TEST_CHECK(t, pb.mismatch_tick == 0 && pb.end_matches);
    TEST_CHECK(t, memcmp(&play.power, &r.g->power, sizeof(PowerState)) == 0);
}
