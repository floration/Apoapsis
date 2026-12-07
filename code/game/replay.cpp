// Input recording and replay (T-012). See replay.h.

#include "game/replay.h"

#include <cstdio>
#include <cstring>

void replay_begin(Replay* r, const PlayerState* start, const MoveTuning* tuning, f32 dt, vec3 spawn_pos, f32 spawn_yaw,
                  const char* build, const GameplayState* gameplay) {
    ReplayHeader* h = &r->h;
    memset(h, 0, sizeof(*h));
    h->magic = REPLAY_MAGIC;
    h->version = REPLAY_VERSION;
    h->header_size = sizeof(ReplayHeader);
    h->cmd_size = sizeof(PlayerCmd);
    h->state_size = sizeof(PlayerState);
    h->tuning_size = sizeof(MoveTuning);
    snprintf(h->build, sizeof(h->build), "%s", build ? build : "");
    h->dt = dt;
    h->spawn_pos = spawn_pos;
    h->spawn_yaw = spawn_yaw;
    h->tuning = *tuning;
    h->start = *start;
    h->gameplay_size = sizeof(GameplayState);
    if (gameplay) {
        h->has_gameplay = 1;
        memcpy(&h->gameplay, gameplay, sizeof(GameplayState));
    }
}

bool replay_add(Replay* r, const PlayerCmd* cmd, const PlayerState* after) {
    ReplayHeader* h = &r->h;
    if (h->tick_count >= REPLAY_MAX_TICKS) return false;
    r->cmds[h->tick_count++] = *cmd;
    if (h->tick_count % REPLAY_CHECK_EVERY == 0 && h->check_count < REPLAY_MAX_CHECKS)
        r->checks[h->check_count++] = after->pos;
    h->has_end = 0;
    return true;
}

void replay_set_end(Replay* r, const PlayerState* end) {
    r->h.end = *end;
    r->h.has_end = 1;
}

u64 replay_serialized_size(const Replay* r) {
    return sizeof(ReplayHeader) + (u64)r->h.tick_count * sizeof(PlayerCmd) + (u64)r->h.check_count * sizeof(vec3);
}

bool replay_load(Replay* r, const u8* data, u64 size, char* why, u32 why_cap) {
    if (size < sizeof(ReplayHeader)) {
        snprintf(why, why_cap, "file too small (%llu bytes)", (unsigned long long)size);
        return false;
    }
    ReplayHeader h;
    memcpy(&h, data, sizeof(h));
    if (h.magic != REPLAY_MAGIC || h.version != REPLAY_VERSION) {
        snprintf(why, why_cap, "not a version %u replay", REPLAY_VERSION);
        return false;
    }
    if (h.header_size != sizeof(ReplayHeader) || h.cmd_size != sizeof(PlayerCmd) ||
        h.state_size != sizeof(PlayerState) || h.tuning_size != sizeof(MoveTuning) || h.gameplay_size != sizeof(GameplayState)) {
        snprintf(why, why_cap, "made by a build with a different layout");
        return false;
    }
    if (h.tick_count > REPLAY_MAX_TICKS || h.check_count > REPLAY_MAX_CHECKS ||
        h.check_count != h.tick_count / REPLAY_CHECK_EVERY) {
        snprintf(why, why_cap, "bad tick or check count");
        return false;
    }
    u64 need = sizeof(ReplayHeader) + (u64)h.tick_count * sizeof(PlayerCmd) + (u64)h.check_count * sizeof(vec3);
    if (size < need) {
        snprintf(why, why_cap, "truncated (%llu of %llu bytes)", (unsigned long long)size, (unsigned long long)need);
        return false;
    }
    r->h = h;
    const u8* at = data + sizeof(ReplayHeader);
    memcpy(r->cmds, at, (u64)h.tick_count * sizeof(PlayerCmd));
    at += (u64)h.tick_count * sizeof(PlayerCmd);
    memcpy(r->checks, at, (u64)h.check_count * sizeof(vec3));
    why[0] = 0;
    return true;
}

bool replay_step(const Replay* r, ReplayPlayback* pb, PlayerState* s, const SimWorld* world, PlayerDebug* dbg) {
    if (pb->index >= r->h.tick_count) return false;
    sim_step(s, &r->cmds[pb->index], &r->h.tuning, world, r->h.dt, dbg);
    pb->index += 1;
    if (pb->index % REPLAY_CHECK_EVERY == 0) {
        u32 k = pb->index / REPLAY_CHECK_EVERY - 1;
        if (k < r->h.check_count && memcmp(&r->checks[k], &s->pos, sizeof(vec3)) != 0 && pb->mismatch_tick == 0)
            pb->mismatch_tick = pb->index;
    }
    if (pb->index == r->h.tick_count && r->h.has_end) {
        pb->end_checked = true;
        pb->end_matches = memcmp(&r->h.end, s, sizeof(PlayerState)) == 0;
    }
    return true;
}

bool replay_run(const Replay* r, const CollWorld* coll, const GravityWorld* grav, PlayerState* out, ReplayPlayback* pb,
                GameplayState* gameplay) {
    *pb = {};
    SimWorld world = {(CollWorld*)coll, grav, r->h.spawn_pos, r->h.spawn_yaw, nullptr, nullptr};
    if (gameplay && r->h.has_gameplay) {
        memcpy(gameplay, &r->h.gameplay, sizeof(GameplayState));
        world.play = gameplay;
    }
    *out = r->h.start;
    while (replay_step(r, pb, out, &world, nullptr)) {
    }
    return pb->mismatch_tick == 0 && (!r->h.has_end || pb->end_matches);
}
