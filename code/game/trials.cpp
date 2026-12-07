// Speed challenges: run timer, goal gates, medals, best times, ghosts. See trials.h.

#include "game/trials.h"

#include <cstring>

#include "game/entities.h"
#include "game/player_move.h"

u32 trial_medal(f32 seconds, f32 gold_s) {
    if (gold_s <= 0.0f) return MEDAL_NONE;
    if (seconds <= gold_s * 0.85f) return MEDAL_DEV;
    if (seconds <= gold_s) return MEDAL_GOLD;
    if (seconds <= gold_s * 1.2f) return MEDAL_SILVER;
    if (seconds <= gold_s * 1.5f) return MEDAL_BRONZE;
    return MEDAL_NONE;
}

f32 trial_medal_time(u32 medal, f32 gold_s) {
    switch (medal) {
        case MEDAL_DEV: return gold_s * 0.85f;
        case MEDAL_GOLD: return gold_s;
        case MEDAL_SILVER: return gold_s * 1.2f;
        case MEDAL_BRONZE: return gold_s * 1.5f;
    }
    return 0.0f;
}

// Called by gameplay_reset (via trial_reset) and sim_step.
void trial_reset(TrialState* t, const Entity* defs, u32 count) {
    memset(t, 0, sizeof(*t));
    for (u32 i = 0; i < count; ++i)
        if (defs[i].type == ENT_GOAL) {
            t->has_goal = 1;
            t->gold_s = defs[i].value;
        }
}

void trial_step(GameplayState* g, PlayerState* p, const MoveTuning* m, const PlayerCmd* cmd, f32 dt) {
    TrialState* t = &g->trial;
    t->events = 0;
    if (!t->has_goal || t->finished) return;
    if (!t->running) {
        // The clock starts with the first move after the start (any input or speed).
        bool moved = cmd->move_fwd != 0.0f || cmd->move_side != 0.0f || (cmd->pressed & (BTN_JUMP | BTN_CROUCH | BTN_SPIN)) ||
                     length(reject_from(p->vel, p->up)) > 0.5f;
        if (!moved) return;
        t->running = 1;
        t->ticks = 0;
        t->events |= TRIAL_EV_START;
    }
    t->ticks += 1;
    Capsule c = player_capsule(p, m->capsule_radius);
    for (u32 i = 0; i < MAX_ENTITIES; ++i) {
        if (!g->entities.alive[i] || g->entities.items[i].type != ENT_GOAL) continue;
        const Entity* e = &g->entities.items[i];
        vec3 ab = c.p1 - c.p0;
        f32 s = clampf(dot(e->pos - c.p0, ab) / maxf(dot(ab, ab), 1e-9f), 0.0f, 1.0f);
        if (length(e->pos - (c.p0 + ab * s)) > e->radius + m->capsule_radius) continue;
        t->finished = 1;
        t->running = 0;
        t->medal = trial_medal((f32)t->ticks * dt, t->gold_s);
        t->events |= TRIAL_EV_FINISH;
        break;
    }
}

// --- best times ------------------------------------------------------------------------------------

const TrialRecord* trial_book_find(const TrialBook* book, const char* level) {
    for (u32 i = 0; i < book->count; ++i)
        if (strncmp(book->records[i].level, level, sizeof(book->records[i].level)) == 0) return &book->records[i];
    return nullptr;
}

bool trial_book_submit(TrialBook* book, const char* level, u32 ticks, f32 tick_s, u32 medal) {
    TrialRecord* r = (TrialRecord*)trial_book_find(book, level);
    if (!r) {
        if (book->count >= TRIAL_BOOK_MAX) return false;
        r = &book->records[book->count++];
        memset(r, 0, sizeof(*r));
        strncpy(r->level, level, sizeof(r->level) - 1);
    }
    r->runs += 1;
    f32 old_s = (f32)r->best_ticks * r->tick_s;
    f32 new_s = (f32)ticks * tick_s;
    if (r->best_ticks && new_s >= old_s) return false;
    r->best_ticks = ticks;
    r->tick_s = tick_s;
    if (medal > r->medal) r->medal = medal;
    return true;
}

struct TrialBookFile {
    u32 magic;  // "ATRB"
    u32 version;
    u32 record_size;
    u32 count;
};

u32 trial_book_serialize(const TrialBook* book, void* out, u32 cap) {
    u32 need = (u32)(sizeof(TrialBookFile) + book->count * sizeof(TrialRecord));
    if (cap < need) return 0;
    TrialBookFile h = {0x42525441u, 1u, (u32)sizeof(TrialRecord), book->count};
    memcpy(out, &h, sizeof(h));
    memcpy((u8*)out + sizeof(h), book->records, book->count * sizeof(TrialRecord));
    return need;
}

bool trial_book_deserialize(TrialBook* book, const void* data, u32 size) {
    if (size < sizeof(TrialBookFile)) return false;
    TrialBookFile h;
    memcpy(&h, data, sizeof(h));
    if (h.magic != 0x42525441u || h.version != 1u || h.record_size != sizeof(TrialRecord) || h.count > TRIAL_BOOK_MAX ||
        sizeof(h) + h.count * sizeof(TrialRecord) > size)
        return false;
    book->count = h.count;
    memcpy(book->records, (const u8*)data + sizeof(h), h.count * sizeof(TrialRecord));
    for (u32 i = 0; i < book->count; ++i) book->records[i].level[sizeof(book->records[i].level) - 1] = 0;
    return true;
}

// --- ghosts ----------------------------------------------------------------------------------------

bool ghost_pose(const Ghost* g, u32 ticks, GhostSample* out) {
    if (!g->h.count || ticks >= g->h.ticks) return false;
    f32 x = (f32)ticks / (f32)g->h.every;
    u32 i = (u32)x;
    if (i + 1 >= g->h.count) {
        *out = g->samples[g->h.count - 1];
        return true;
    }
    f32 f = x - (f32)i;
    const GhostSample& a = g->samples[i];
    const GhostSample& b = g->samples[i + 1];
    out->pos = lerp(a.pos, b.pos, f);
    out->up = normalize_or(lerp(a.up, b.up, f), a.up);
    out->height = a.height + (b.height - a.height) * f;
    return true;
}

u64 ghost_serialized_size(const Ghost* g) { return sizeof(GhostHeader) + (u64)g->h.count * sizeof(GhostSample); }

bool ghost_load(Ghost* g, const u8* data, u64 size) {
    if (size < sizeof(GhostHeader)) return false;
    GhostHeader h;
    memcpy(&h, data, sizeof(h));
    if (h.magic != GHOST_MAGIC || h.version != GHOST_VERSION || h.count > GHOST_MAX_SAMPLES || h.every == 0 ||
        sizeof(h) + (u64)h.count * sizeof(GhostSample) > size)
        return false;
    g->h = h;
    memcpy(g->samples, data + sizeof(h), (u64)h.count * sizeof(GhostSample));
    return true;
}
