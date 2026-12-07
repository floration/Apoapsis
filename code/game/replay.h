#pragma once
// Input recording and replay (T-012).
//
// A replay is the starting PlayerState, the movement tuning and tick length it was made with,
// and one PlayerCmd per tick. Because the simulation is a pure function of (state, cmd), playing
// the commands back from the same start reproduces the run bit for bit within the same build.
// The player's position is also stored every REPLAY_CHECK_EVERY ticks: playback compares
// against it to prove the run matched (and later, for ghosts that survive float drift across
// builds), and the final state is compared whole.

#include "game/player_move.h"

#define REPLAY_MAGIC 0x50525041u  // "APRP"
#define REPLAY_VERSION 3u
#define REPLAY_MAX_TICKS (5u * 60u * 1000u)  // 5 minutes at 1000 Hz
#define REPLAY_CHECK_EVERY 8u
#define REPLAY_MAX_CHECKS (REPLAY_MAX_TICKS / REPLAY_CHECK_EVERY)

struct ReplayHeader {
    u32 magic, version;
    u32 header_size, cmd_size, state_size, tuning_size;  // layout guards
    char build[32];                                    // commit hash + config; replays are exact within one build
    f32 dt;
    u32 tick_count;
    u32 check_count;
    u32 has_end;
    u32 map_id;  // which test map (game/test_map.h MapId)
    vec3 spawn_pos;
    f32 spawn_yaw;
    MoveTuning tuning;
    PlayerState start;
    PlayerState end;  // state after the last tick, when has_end
    u32 has_gameplay;
    u32 gameplay_size;
    GameplayState gameplay;  // gameplay state at the start (pickups, health, checkpoint)
};

struct Replay {
    ReplayHeader h;
    PlayerCmd cmds[REPLAY_MAX_TICKS];
    vec3 checks[REPLAY_MAX_CHECKS];
};

void replay_begin(Replay* r, const PlayerState* start, const MoveTuning* tuning, f32 dt, vec3 spawn_pos, f32 spawn_yaw,
                  const char* build, const GameplayState* gameplay = nullptr);
// Appends one tick; `after` is the state after simulating it. Returns false when full.
bool replay_add(Replay* r, const PlayerCmd* cmd, const PlayerState* after);
void replay_set_end(Replay* r, const PlayerState* end);

// Serialised form: header, then tick_count commands, then check_count positions.
u64 replay_serialized_size(const Replay* r);
// Validates and loads a serialised replay. Returns false (and says why) if it is unusable.
bool replay_load(Replay* r, const u8* data, u64 size, char* why, u32 why_cap);

// Playback state, stepped one tick at a time by the game, or all at once by replay_run.
struct ReplayPlayback {
    u32 index;          // ticks played
    u32 mismatch_tick;  // first tick whose check failed (0 = none so far)
    bool end_checked, end_matches;
};

// Plays tick `pb->index` into *s. Returns false when there are no ticks left.
bool replay_step(const Replay* r, ReplayPlayback* pb, PlayerState* s, const SimWorld* world, PlayerDebug* dbg);
// Plays the whole replay from its start. Returns true if every check and the end state matched.
bool replay_run(const Replay* r, const CollWorld* coll, const GravityWorld* grav, PlayerState* out, ReplayPlayback* pb,
                GameplayState* gameplay = nullptr);
