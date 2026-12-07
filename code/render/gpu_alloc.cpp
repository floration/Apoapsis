#include "render/gpu_alloc.h"

void range_init(RangeAllocator* a, u64 capacity) {
    a->capacity = capacity;
    a->used = 0;
    a->alloc_count = 0;
    a->free_count = 1;
    a->free_ranges[0] = {0, capacity};
}

static void range_remove_at(RangeAllocator* a, u32 index) {
    for (u32 i = index; i + 1 < a->free_count; ++i) a->free_ranges[i] = a->free_ranges[i + 1];
    a->free_count -= 1;
}

static bool range_insert_at(RangeAllocator* a, u32 index, GpuRange r) {
    if (a->free_count >= RANGE_ALLOC_MAX_FREE) return false;
    for (u32 i = a->free_count; i > index; --i) a->free_ranges[i] = a->free_ranges[i - 1];
    a->free_ranges[index] = r;
    a->free_count += 1;
    return true;
}

bool range_alloc(RangeAllocator* a, u64 size, u64 align, u64* out_offset) {
    if (size == 0 || !is_pow2_u64(align)) return false;
    for (u32 i = 0; i < a->free_count; ++i) {
        GpuRange r = a->free_ranges[i];
        u64 aligned = align_up_u64(r.offset, align);
        u64 pad = aligned - r.offset;
        if (pad > r.size || size > r.size - pad) continue;

        u64 end = aligned + size;
        u64 r_end = r.offset + r.size;
        if (pad > 0 && end < r_end) {
            // Leaves a hole on both sides; needs one more free-list slot.
            if (a->free_count >= RANGE_ALLOC_MAX_FREE) continue;
            a->free_ranges[i].size = pad;
            range_insert_at(a, i + 1, {end, r_end - end});
        } else if (pad > 0) {
            a->free_ranges[i].size = pad;
        } else if (end < r_end) {
            a->free_ranges[i] = {end, r_end - end};
        } else {
            range_remove_at(a, i);
        }
        a->used += size;
        a->alloc_count += 1;
        *out_offset = aligned;
        return true;
    }
    return false;
}

void range_free(RangeAllocator* a, u64 offset, u64 size) {
    APO_ASSERT(size > 0 && offset + size <= a->capacity);
    // Find the first free range after this one.
    u32 i = 0;
    while (i < a->free_count && a->free_ranges[i].offset < offset) ++i;

    bool merge_prev = i > 0 && a->free_ranges[i - 1].offset + a->free_ranges[i - 1].size == offset;
    bool merge_next = i < a->free_count && offset + size == a->free_ranges[i].offset;
    APO_ASSERT(i == 0 || a->free_ranges[i - 1].offset + a->free_ranges[i - 1].size <= offset);
    APO_ASSERT(i == a->free_count || offset + size <= a->free_ranges[i].offset);

    if (merge_prev && merge_next) {
        a->free_ranges[i - 1].size += size + a->free_ranges[i].size;
        range_remove_at(a, i);
    } else if (merge_prev) {
        a->free_ranges[i - 1].size += size;
    } else if (merge_next) {
        a->free_ranges[i].offset = offset;
        a->free_ranges[i].size += size;
    } else {
        bool ok = range_insert_at(a, i, {offset, size});
        APO_ASSERT(ok && "free list full; memory leaked until neighbours are freed");
        (void)ok;
    }
    a->used -= size;
    a->alloc_count -= 1;
}

u64 range_largest_free(const RangeAllocator* a) {
    u64 best = 0;
    for (u32 i = 0; i < a->free_count; ++i)
        if (a->free_ranges[i].size > best) best = a->free_ranges[i].size;
    return best;
}

void ring_init(RingAllocator* r, u64 capacity) {
    APO_ASSERT(is_pow2_u64(capacity));
    r->capacity = capacity;
    r->head = 0;
    r->tail = 0;
    for (u32 i = 0; i < RING_MAX_FRAMES; ++i) r->frame_end[i] = 0;
}

bool ring_alloc(RingAllocator* r, u64 size, u64 align, u64* out_offset) {
    if (size == 0 || size > r->capacity || !is_pow2_u64(align) || align > r->capacity) return false;
    if (r->head == r->tail) {
        // Empty: restart at offset 0 so a large allocation never needs to wrap.
        r->head = r->tail = align_up_u64(r->head, r->capacity);
    }
    u64 pos = r->head;
    u64 off = pos & (r->capacity - 1);
    u64 aligned = align_up_u64(off, align);
    if (aligned + size > r->capacity) {
        // Does not fit before the end: skip the rest of the buffer and start at offset 0.
        pos += r->capacity - off;
        aligned = 0;
    } else {
        pos += aligned - off;
    }
    if (pos + size - r->tail > r->capacity) return false;  // would overwrite in-flight data
    r->head = pos + size;
    *out_offset = aligned;
    return true;
}

void ring_end_frame(RingAllocator* r, u32 slot) { r->frame_end[slot % RING_MAX_FRAMES] = r->head; }

void ring_retire_frame(RingAllocator* r, u32 slot) {
    u64 end = r->frame_end[slot % RING_MAX_FRAMES];
    if (end > r->tail) r->tail = end;
}
