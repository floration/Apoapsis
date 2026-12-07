#pragma once
// Fixed-timestep accumulator (T-003). Pure logic so it can be unit tested headlessly.
//
// Each frame, real elapsed time goes into the accumulator and whole ticks come out. At most
// `max_ticks_per_frame` ticks run per frame; any further backlog is dropped (and counted)
// instead of carried, so a slow frame can never cause a spiral of death.

#include "core/core_types.h"

struct FixedClock {
    f64 tick_seconds;
    f64 accumulator;
    u32 max_ticks_per_frame;
    u64 total_ticks;
    u64 dropped_ticks;
};

inline void fixed_clock_init(FixedClock* c, f64 tick_hz, u32 max_ticks_per_frame) {
    c->tick_seconds = 1.0 / tick_hz;
    c->accumulator = 0.0;
    c->max_ticks_per_frame = max_ticks_per_frame;
    c->total_ticks = 0;
    c->dropped_ticks = 0;
}

// Adds a frame's elapsed real time and returns how many ticks to simulate now.
inline u32 fixed_clock_advance(FixedClock* c, f64 frame_seconds) {
    if (!(frame_seconds > 0.0)) frame_seconds = 0.0;  // also rejects NaN
    c->accumulator += frame_seconds;
    u32 ticks = 0;
    while (c->accumulator >= c->tick_seconds && ticks < c->max_ticks_per_frame) {
        c->accumulator -= c->tick_seconds;
        ++ticks;
    }
    if (c->accumulator >= c->tick_seconds) {
        u64 drop = (u64)(c->accumulator / c->tick_seconds);
        c->dropped_ticks += drop;
        c->accumulator -= (f64)drop * c->tick_seconds;
    }
    c->total_ticks += ticks;
    return ticks;
}

// Fraction of a tick left in the accumulator: how far the render sits between the previous
// and the latest simulated state.
inline f32 fixed_clock_alpha(const FixedClock* c) {
    f64 a = c->accumulator / c->tick_seconds;
    return (f32)(a < 0.0 ? 0.0 : (a > 1.0 ? 1.0 : a));
}
