#pragma once
// Speed challenges (handoff objective 2: "reach the goal under a par time, with Bronze / Silver /
// Gold medals and a ghost of your best run"), local only (decision 10: no online features).
//
//   - A level's goal gate (apo_entity = "goal", apo_gold = par seconds) ends the run. The run
//     timer starts on the first tick the player moves after spawning, counts in simulation ticks
//     (so it is exact and replays agree), and R restarts the run from the level start.
//   - Medals: Bronze <= 1.5 x gold, Silver <= 1.2 x gold, Gold <= gold, Dev <= 0.85 x gold.
//   - The best time per level is kept in a TrialBook. The menus/saves code embeds it in the save
//     file through trial_book_serialize / trial_book_deserialize; until then the game also keeps
//     it in replays\best_times.dat.
//   - The best run is saved as a ghost: the exact input replay (tagged with the build, so it is
//     only trusted by the same build) plus the player's position every 8 ticks, which is what is
//     drawn, so a ghost still plays back after the code changes.

#include "core/core_math.h"

enum Medal : u32 {
    MEDAL_NONE = 0,
    MEDAL_BRONZE,
    MEDAL_SILVER,
    MEDAL_GOLD,
    MEDAL_DEV,
};

inline const char* medal_name(u32 m) {
    static const char* names[] = {"no medal", "BRONZE", "SILVER", "GOLD", "DEV"};
    return m <= MEDAL_DEV ? names[m] : "?";
}

// Per-run state inside GameplayState (deterministic).
struct TrialState {
    u32 has_goal;      // the level has a goal gate
    u32 running;       // the clock is running
    u32 finished;      // reached the goal this run
    u32 ticks;         // run time in simulation ticks
    f32 gold_s;        // the level's gold par (seconds)
    u32 medal;         // medal earned when finished
    u32 events;        // TRIAL_EV_* this tick
};

enum TrialEvent : u32 {
    TRIAL_EV_START = 1u << 0,
    TRIAL_EV_FINISH = 1u << 1,
};

u32 trial_medal(f32 seconds, f32 gold_s);
f32 trial_medal_time(u32 medal, f32 gold_s);  // the time needed for a medal

// --- best times (the API for menus / saves) --------------------------------------------------------

#define TRIAL_BOOK_MAX 64

struct TrialRecord {
    char level[32];     // level name, e.g. "orbit"
    u32 best_ticks;     // 0 = never finished
    f32 tick_s;         // tick length the time was set with
    u32 medal;
    u32 runs;           // finished runs
};

struct TrialBook {
    u32 count;
    TrialRecord records[TRIAL_BOOK_MAX];
};

const TrialRecord* trial_book_find(const TrialBook* book, const char* level);
// Records a finished run; returns true if it is a new best for that level.
bool trial_book_submit(TrialBook* book, const char* level, u32 ticks, f32 tick_s, u32 medal);
// Plain byte image (versioned) to store in a save file; returns bytes written (0 if cap is short).
u32 trial_book_serialize(const TrialBook* book, void* out, u32 cap);
bool trial_book_deserialize(TrialBook* book, const void* data, u32 size);

// --- ghosts ------------------------------------------------------------------------------------------

#define GHOST_MAGIC 0x4F484741u  // "AGHO"
#define GHOST_VERSION 1u
#define GHOST_EVERY 8u            // ticks between samples
#define GHOST_MAX_SAMPLES 60000u  // 8 minutes at 1000 Hz

struct GhostSample {
    vec3 pos;  // feet
    vec3 up;
    f32 height;
};

struct GhostHeader {
    u32 magic, version;
    char build[32];   // the exact replay (ghost_<level>.rep) is only trusted by this build
    char level[32];
    u32 ticks;        // run time
    f32 tick_s;
    u32 every;
    u32 count;
};

struct Ghost {
    GhostHeader h;
    GhostSample samples[GHOST_MAX_SAMPLES];
};

// Interpolated pose of the ghost `ticks` into its run; false once it has finished.
bool ghost_pose(const Ghost* g, u32 ticks, GhostSample* out);
u64 ghost_serialized_size(const Ghost* g);
bool ghost_load(Ghost* g, const u8* data, u64 size);
