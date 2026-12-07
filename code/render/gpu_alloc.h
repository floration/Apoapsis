#pragma once
// CPU-side bookkeeping for GPU memory (T-006). No Vulkan here, so it is unit tested headlessly.
//
// RangeAllocator: first-fit free list over one large VkDeviceMemory block, with alignment and
//                 coalescing on free.
// RingAllocator:  staging ring buffer. Space is handed out in order and reclaimed a whole
//                 frame at a time once that frame's fence has signalled.

#include "core/core_types.h"

#define RANGE_ALLOC_MAX_FREE 512

struct GpuRange {
    u64 offset;
    u64 size;
};

struct RangeAllocator {
    u64 capacity;
    u64 used;
    u32 free_count;
    u32 alloc_count;
    GpuRange free_ranges[RANGE_ALLOC_MAX_FREE];  // sorted by offset, never adjacent
};

void range_init(RangeAllocator* a, u64 capacity);
bool range_alloc(RangeAllocator* a, u64 size, u64 align, u64* out_offset);
void range_free(RangeAllocator* a, u64 offset, u64 size);
u64 range_largest_free(const RangeAllocator* a);

#define RING_MAX_FRAMES 4

struct RingAllocator {
    u64 capacity;  // power of two
    u64 head;      // monotonic write position
    u64 tail;      // monotonic position of the oldest byte still in use by the GPU
    u64 frame_end[RING_MAX_FRAMES];
};

void ring_init(RingAllocator* r, u64 capacity);
// Returns the byte offset into the ring buffer, never splitting an allocation across the wrap.
bool ring_alloc(RingAllocator* r, u64 size, u64 align, u64* out_offset);
// Call when the CPU finishes recording frame slot `slot`.
void ring_end_frame(RingAllocator* r, u32 slot);
// Call once frame slot `slot`'s fence has signalled: everything it used is free again.
void ring_retire_frame(RingAllocator* r, u32 slot);
inline u64 ring_in_use(const RingAllocator* r) { return r->head - r->tail; }
