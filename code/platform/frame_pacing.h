#pragma once
// Frame pacing for the two present modes the game offers (both uncapped, both low latency):
//
//   TEARING  (ULTRA)        Each frame's input read is scheduled so the frame reaches the GPU
//                           just as the GPU finishes the previous one: nothing ever waits in a
//                           queue, and the CPU still overlaps the GPU (like NVIDIA Reflex).
//   TEARLESS (LATENT SYNC)  The input read is scheduled one learnt "lead" before the next
//                           vertical blank, and the finished frame is flipped (immediate
//                           present) inside that blank: vsync's picture without vsync's queue.
//
// Ported from the owner's Quark engine (docs: Quark Latency Engineering, sections 4.5, 4.6, 5.3).
// Everything here is pure arithmetic on seconds so it is unit tested headlessly; the Win32 side
// (scan line queries, precise waits, fences) lives in win32_pacing.cpp.

#include "core/core_types.h"

enum PresentSync : u32 {
    SYNC_TEARING = 0,   // ULTRA pacing, immediate flips (may tear)
    SYNC_TEARLESS = 1,  // LATENT SYNC, immediate flips timed into the vertical blank
};

// --- ULTRA SAFETY: the learnt margin (Quark ultramargin.h) -----------------------------------
struct UltraMargin {
    f64 margin;
};

constexpr f64 ULTRA_MARGIN_FLOOR = 25e-6, ULTRA_MARGIN_MAX = 1000e-6, ULTRA_MARGIN_START = 150e-6;
constexpr f64 ULTRA_MARGIN_AIM = 15e-6, ULTRA_MARGIN_SHRINK = 0.01;
constexpr f64 ULTRA_MARGIN_GROW_ADD = 15e-6, ULTRA_MARGIN_GROW_MUL = 0.25;

inline f64 clamp_f64(f64 v, f64 lo, f64 hi) { return v < lo ? lo : (v > hi ? hi : v); }

// The CPU had to wait `wait` seconds after submitting for the previous frame: the read was early.
inline void ultra_margin_waited(UltraMargin* m, f64 wait) {
    m->margin = clamp_f64(m->margin - (wait - ULTRA_MARGIN_AIM) * ULTRA_MARGIN_SHRINK, ULTRA_MARGIN_FLOOR,
                          ULTRA_MARGIN_MAX);
}
// The GPU went idle before the new frame arrived: the read was late (lost throughput).
inline void ultra_margin_bubble(UltraMargin* m) {
    f64 grown = m->margin + ULTRA_MARGIN_GROW_ADD + m->margin * ULTRA_MARGIN_GROW_MUL;
    m->margin = grown < ULTRA_MARGIN_MAX ? grown : ULTRA_MARGIN_MAX;
}

// --- ULTRA pacing state -------------------------------------------------------------------------
struct UltraPacer {
    f64 gpu;       // learnt GPU time per frame: submit -> fence (moving average, weight 0.1)
    f64 cpu;       // learnt CPU time per frame: input read -> submit
    f64 swap_at;   // when the last frame was submitted
    UltraMargin margin;
};

inline void ultra_init(UltraPacer* p) {
    p->gpu = 0.0;
    p->cpu = 0.0;
    p->swap_at = 0.0;
    p->margin.margin = ULTRA_MARGIN_START;
}

// When to read input for the next frame so it reaches the GPU as the GPU finishes the last one.
inline f64 ultra_read_target(const UltraPacer* p) { return p->swap_at + p->gpu - p->cpu - p->margin.margin; }

inline void ultra_learn_gpu(UltraPacer* p, f64 done_at) { p->gpu += (done_at - p->swap_at - p->gpu) * 0.1; }
inline void ultra_learn_cpu(UltraPacer* p, f64 read_at, f64 submitted_at) {
    p->cpu += (submitted_at - read_at - p->cpu) * 0.1;
}

// --- LATENT SYNC: the lead (3rd slowest read -> GPU done of the last 256 frames) --------------
#define LATENT_SAMPLES 256

struct LatentLead {
    f32 samples[LATENT_SAMPLES];
    u32 count;
    u32 next;
};

inline void latent_add(LatentLead* l, f64 read_to_done, f64 refresh) {
    f64 v = read_to_done < refresh ? read_to_done : refresh;  // each sample clipped at one refresh
    l->samples[l->next] = (f32)v;
    l->next = (l->next + 1) % LATENT_SAMPLES;
    if (l->count < LATENT_SAMPLES) l->count += 1;
}

// One or two spikes tear once instead of raising the lead (and the latency) of every frame.
inline f64 latent_lead(const LatentLead* l) {
    if (l->count == 0) return 0.0;
    f32 top[3] = {-1.0f, -1.0f, -1.0f};  // top[0] >= top[1] >= top[2]
    for (u32 i = 0; i < l->count; ++i) {
        f32 v = l->samples[i];
        if (v > top[0]) {
            top[2] = top[1];
            top[1] = top[0];
            top[0] = v;
        } else if (v > top[1]) {
            top[2] = top[1];
            top[1] = v;
        } else if (v > top[2]) {
            top[2] = v;
        }
    }
    return l->count >= 3 ? top[2] : top[0];
}

// --- Raster clock: time of the next vertical blank from the current scan line (Quark 5.3) ------
// `total_lines` is learnt (visible lines + blank) and only ever grows.
inline f64 raster_next_blank(f64 now, u32 scan_line, bool in_vblank, u32 visible_lines, u32* total_lines, f64 refresh) {
    if (scan_line + 1 > *total_lines) *total_lines = scan_line + 1;
    if (*total_lines <= visible_lines) *total_lines = visible_lines + 1;
    f64 line_time = refresh / (f64)*total_lines;
    if (!in_vblank && scan_line < visible_lines) return now + (f64)(visible_lines - scan_line) * line_time;
    if (scan_line >= visible_lines) return now + (f64)(*total_lines - scan_line + visible_lines) * line_time;
    return now + (f64)visible_lines * line_time;  // in the blank but reporting a low line: next one
}

// Picks the flip time for the next frame: the first blank at least `lead` away that is also at
// least half a refresh after the previous flip (one frame per refresh).
inline f64 latent_pick_flip(f64 now, f64 next_blank, f64 lead, f64 refresh, f64 last_flip, f64 offset) {
    f64 flip = next_blank + offset;
    for (int i = 0; i < 8 && (flip - lead < now || flip < last_flip + refresh * 0.5); ++i) flip += refresh;
    return flip;
}
