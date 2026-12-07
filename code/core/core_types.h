#pragma once
// Basic types, sizes and asserts shared by the engine exe and game.dll.

#include <cstddef>
#include <cstdint>

typedef int8_t i8;
typedef int16_t i16;
typedef int32_t i32;
typedef int64_t i64;
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef float f32;
typedef double f64;

#define ARRAY_COUNT(a) (sizeof(a) / sizeof((a)[0]))
#define KILOBYTES(x) ((u64)(x) << 10)
#define MEGABYTES(x) ((u64)(x) << 20)
#define GIGABYTES(x) ((u64)(x) << 30)

#ifndef APO_DEBUG
#define APO_DEBUG 0
#endif

// Called when an assert fails. Each module (exe, game.dll) installs its own
// handler so asserts can log and break into the debugger when one is attached.
typedef void AssertHandlerFn(const char* expr, const char* file, int line);
void core_set_assert_handler(AssertHandlerFn* fn);
void core_assert_fail(const char* expr, const char* file, int line);

#if APO_DEBUG
#define APO_ASSERT(x)                                    \
    do {                                                 \
        if (!(x)) core_assert_fail(#x, __FILE__, __LINE__); \
    } while (0)
#else
#define APO_ASSERT(x) \
    do {              \
        (void)sizeof(x); \
    } while (0)
#endif

inline u64 align_up_u64(u64 v, u64 align) {
    // align must be a power of two
    return (v + (align - 1)) & ~(align - 1);
}

inline bool is_pow2_u64(u64 v) { return v != 0 && (v & (v - 1)) == 0; }
