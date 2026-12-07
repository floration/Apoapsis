#pragma once
// Linear arenas: permanent, per-level and per-frame memory. Nothing in the frame loop
// touches the heap; everything comes from one of these.

#include <cstring>

#include "core/core_types.h"

struct Arena {
    u8* base;
    u64 size;
    u64 used;
    u64 peak;
};

struct ArenaMark {
    u64 used;
};

inline void arena_init(Arena* a, void* memory, u64 size) {
    a->base = (u8*)memory;
    a->size = size;
    a->used = 0;
    a->peak = 0;
}

// Returns zeroed memory, or nullptr when the arena is full. Never asserts, so it is safe
// to probe with (the tests do).
inline void* arena_try_push(Arena* a, u64 size, u64 align = 16) {
    u64 start = align_up_u64((u64)(uintptr_t)(a->base + a->used), align) - (u64)(uintptr_t)a->base;
    if (start > a->size || size > a->size - start) return nullptr;
    a->used = start + size;
    if (a->used > a->peak) a->peak = a->used;
    void* p = a->base + start;
    memset(p, 0, (size_t)size);
    return p;
}

// Like arena_try_push, but running out of memory is a bug and asserts.
inline void* arena_push(Arena* a, u64 size, u64 align = 16) {
    void* p = arena_try_push(a, size, align);
    APO_ASSERT(p && "arena out of memory");
    return p;
}

template <typename T>
inline T* arena_push_array(Arena* a, u64 count) {
    return (T*)arena_push(a, sizeof(T) * count, alignof(T) > 16 ? alignof(T) : 16);
}

template <typename T>
inline T* arena_push_struct(Arena* a) {
    return arena_push_array<T>(a, 1);
}

inline ArenaMark arena_mark(const Arena* a) { return {a->used}; }
inline void arena_reset_to(Arena* a, ArenaMark m) { a->used = m.used; }
inline void arena_reset(Arena* a) { a->used = 0; }

// Copies a string into the arena (null-terminated).
inline char* arena_push_string(Arena* a, const char* s, u64 len) {
    char* p = (char*)arena_push(a, len + 1, 1);
    if (p) {
        memcpy(p, s, (size_t)len);
        p[len] = 0;
    }
    return p;
}
