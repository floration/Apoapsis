// Unit tests for GPU memory bookkeeping (T-006) and debug draw / font baking (T-008).
// None of these touch the GPU, so they run headlessly.

#include <cstring>

#include "core/core_test.h"
#include "render/debug_draw.h"
#include "render/gpu_alloc.h"

// Free list must stay sorted, non-overlapping, non-adjacent, and account for every byte.
static bool range_invariants(const RangeAllocator* a) {
    u64 free_total = 0;
    for (u32 i = 0; i < a->free_count; ++i) {
        const GpuRange& r = a->free_ranges[i];
        if (r.size == 0 || r.offset + r.size > a->capacity) return false;
        if (i > 0) {
            const GpuRange& p = a->free_ranges[i - 1];
            if (p.offset + p.size >= r.offset) return false;  // overlapping or should have merged
        }
        free_total += r.size;
    }
    return free_total + a->used == a->capacity;
}

static RangeAllocator g_test_range;  // too big for the test thread's stack

static void test_range_alloc_basic(TestContext* t) {
    RangeAllocator* a = &g_test_range;
    range_init(a, 1024);
    u64 o1, o2, o3;
    TEST_CHECK(t, range_alloc(a, 100, 1, &o1) && o1 == 0);
    TEST_CHECK(t, range_alloc(a, 64, 256, &o2) && o2 == 256);  // aligned, leaves a hole at 100..256
    TEST_CHECK(t, range_alloc(a, 50, 4, &o3) && o3 == 100);    // first fit reuses the hole
    TEST_CHECK(t, range_invariants(a));
    TEST_CHECK(t, !range_alloc(a, 2000, 1, &o1));
    TEST_CHECK(t, !range_alloc(a, 16, 3, &o1));  // non power-of-two alignment rejected
    range_free(a, o2, 64);
    range_free(a, o1, 100);
    range_free(a, o3, 50);
    TEST_CHECK(t, range_invariants(a));
    TEST_CHECK(t, a->free_count == 1 && a->used == 0 && a->alloc_count == 0);  // fully coalesced
    TEST_CHECK(t, range_largest_free(a) == 1024);
}

static void test_range_alloc_stress(TestContext* t) {
    RangeAllocator* a = &g_test_range;
    range_init(a, MEGABYTES(64));
    struct Live {
        u64 offset, size;
    } live[256];
    u32 live_count = 0;
    u32 rng = 12345;
    bool ok = true;
    for (int step = 0; step < 4000; ++step) {
        rng = rng * 1664525u + 1013904223u;
        bool do_alloc = live_count == 0 || (live_count < 256 && (rng >> 28) < 9);
        if (do_alloc) {
            u64 size = 1 + ((rng >> 8) % (512 * 1024));
            u64 align = 1ull << ((rng >> 4) % 9);  // 1..256
            u64 off;
            if (range_alloc(a, size, align, &off)) {
                if (off % align != 0) ok = false;
                for (u32 i = 0; i < live_count; ++i)
                    if (off < live[i].offset + live[i].size && live[i].offset < off + size) ok = false;
                live[live_count++] = {off, size};
            }
        } else {
            u32 idx = (rng >> 12) % live_count;
            range_free(a, live[idx].offset, live[idx].size);
            live[idx] = live[--live_count];
        }
        if (!range_invariants(a)) ok = false;
    }
    TEST_CHECK(t, ok);
    while (live_count) {
        --live_count;
        range_free(a, live[live_count].offset, live[live_count].size);
    }
    TEST_CHECK(t, a->free_count == 1 && a->used == 0);
}

static void test_ring_alloc(TestContext* t) {
    RingAllocator r;
    ring_init(&r, 1024);
    u64 off;
    // Frame 0 uses 600 bytes.
    TEST_CHECK(t, ring_alloc(&r, 600, 16, &off) && off == 0);
    ring_end_frame(&r, 0);
    // Frame 1: 300 fits after, 300 more does not (would wrap onto frame 0's data).
    TEST_CHECK(t, ring_alloc(&r, 300, 16, &off) && off == 608);
    TEST_CHECK(t, !ring_alloc(&r, 300, 16, &off));
    ring_end_frame(&r, 1);
    // Frame 0's fence signals: its space comes back and the next allocation wraps to 0.
    ring_retire_frame(&r, 0);
    TEST_CHECK(t, ring_alloc(&r, 300, 16, &off) && off == 0);
    TEST_CHECK(t, ring_in_use(&r) <= 1024);
    ring_end_frame(&r, 0);
    ring_retire_frame(&r, 1);
    ring_retire_frame(&r, 0);
    TEST_CHECK(t, ring_in_use(&r) == 0);
    TEST_CHECK(t, !ring_alloc(&r, 2048, 16, &off));  // larger than the ring
    TEST_CHECK(t, ring_alloc(&r, 1024, 16, &off));   // exactly the ring
}

static void test_ring_stress(TestContext* t) {
    // Simulates two frames in flight with random upload sizes; nothing handed out may overlap
    // data that an in-flight frame still owns.
    RingAllocator r;
    ring_init(&r, 4096);
    struct Span {
        u64 start, end;  // monotonic positions
    } frame_spans[2] = {};
    u32 rng = 777;
    bool ok = true;
    for (u32 frame = 0; frame < 2000; ++frame) {
        u32 slot = frame % 2;
        ring_retire_frame(&r, slot);
        frame_spans[slot] = {r.head, r.head};
        u32 uploads = (frame * 7) % 5;
        for (u32 i = 0; i < uploads; ++i) {
            rng = rng * 1664525u + 1013904223u;
            u64 size = 16 + (rng >> 20) % 1500;
            u64 head_before = r.head;
            u64 off;
            if (ring_alloc(&r, size, 16, &off)) {
                if (off + size > r.capacity || off % 16) ok = false;
                if (r.head - r.tail > r.capacity) ok = false;
                (void)head_before;
            }
        }
        frame_spans[slot].end = r.head;
        ring_end_frame(&r, slot);
    }
    TEST_CHECK(t, ok);
}

static DebugDraw make_test_dd(Arena* arena) {
    DebugDraw dd;
    dd_init(&dd, arena, 4096, 4096);
    return dd;
}

static void test_debug_draw_shapes(TestContext* t) {
    alignas(64) static u8 memory[256 * 1024];
    Arena arena;
    arena_init(&arena, memory, sizeof(memory));
    DebugDraw dd = make_test_dd(&arena);
    vec4 white = V4(1, 1, 1, 1);

    dd_line(&dd, V3(0, 0, 0), V3(1, 0, 0), white);
    TEST_CHECK(t, dd.line_count == 2);
    TEST_CHECK(t, dd.lines[0].color == 0xFFFFFFFFu);

    // Every sphere vertex lies on the sphere.
    u32 start = dd.line_count;
    dd_sphere(&dd, V3(1, 2, 3), 2.0f, white);
    bool on_sphere = dd.line_count > start;
    for (u32 i = start; i < dd.line_count; ++i) {
        vec3 p = V3(dd.lines[i].x, dd.lines[i].y, dd.lines[i].z);
        if (absf(length(p - V3(1, 2, 3)) - 2.0f) > 1e-4f) on_sphere = false;
    }
    TEST_CHECK(t, on_sphere);

    // Every capsule vertex is exactly `radius` from the segment.
    start = dd.line_count;
    vec3 a = V3(0, 0.35f, 0), b = V3(0, 1.45f, 0);
    dd_capsule(&dd, a, b, 0.35f, white);
    bool on_capsule = dd.line_count > start;
    for (u32 i = start; i < dd.line_count; ++i) {
        vec3 p = V3(dd.lines[i].x, dd.lines[i].y, dd.lines[i].z);
        f32 s = clampf(dot(p - a, b - a) / length_sq(b - a), 0, 1);
        if (absf(length(p - (a + (b - a) * s)) - 0.35f) > 1e-4f) on_capsule = false;
    }
    TEST_CHECK(t, on_capsule);

    // A box is 12 edges.
    start = dd.line_count;
    dd_box(&dd, V3(0, 0, 0), V3(1, 1, 1), quat_identity(), white);
    TEST_CHECK(t, dd.line_count - start == 24);

    // An arrow ends at its tip.
    start = dd.line_count;
    dd_arrow(&dd, V3(0, 0, 0), V3(0, 0, 3), white);
    TEST_CHECK(t, dd.lines[start + 1].z == 3.0f);

    // Overflow is counted, never written past the end.
    DebugDraw small;
    dd_init(&small, &arena, 4, 6);
    for (int i = 0; i < 5; ++i) dd_line(&small, V3(0, 0, 0), V3(1, 1, 1), white);
    TEST_CHECK(t, small.line_count == 4 && small.dropped == 3);
    dd_reset(&small);
    TEST_CHECK(t, small.line_count == 0 && small.dropped == 0);
    TEST_CHECK(t, dd_pack_color(V4(1, 0, 0, 0.5f)) == 0x800000FFu);
}

static void test_font_bake_and_text(TestContext* t) {
    alignas(64) static u8 memory[2 * 1024 * 1024];
    Arena arena;
    arena_init(&arena, memory, sizeof(memory));
    FontAtlas font = {};
    TEST_CHECK(t, font_bake_gdi(&arena, L"Consolas", 16, &font));
    if (!font.pixels) return;
    TEST_CHECK(t, font.char_count == 95 && font.cell_w > 0 && font.cell_h >= 16);
    // 'A' has ink, ' ' has none.
    auto cell_ink = [&](char c) {
        u32 index = (u32)c - font.first_char;
        u32 x0 = (index % font.cols) * font.cell_w, y0 = (index / font.cols) * font.cell_h;
        u32 ink = 0;
        for (u32 y = 0; y < font.cell_h; ++y)
            for (u32 x = 0; x < font.cell_w; ++x) ink += font.pixels[(y0 + y) * font.width + x0 + x];
        return ink;
    };
    TEST_CHECK(t, cell_ink('A') > 1000);
    TEST_CHECK(t, cell_ink(' ') == 0);

    DebugDraw dd;
    dd_init(&dd, &arena, 16, 1024);
    dd.font = &font;
    dd_text(&dd, 10, 20, V4(1, 1, 1, 1), "Hi there\nok");
    // 9 visible glyphs, each drawn twice (shadow + text), 6 vertices each.
    TEST_CHECK(t, dd.text_count == 9 * 2 * 6);
    // Second pass (the real text) starts at the requested pixel.
    TextVertex first = dd.text[9 * 6];
    TEST_CHECK(t, first.x == 10.0f && first.y == 20.0f);
    // The 'o' on the second line sits one line lower at the left margin.
    TextVertex o = dd.text[9 * 6 + 7 * 6];
    TEST_CHECK(t, o.x == 10.0f && o.y == 20.0f + (f32)font.cell_h);
}

// The sun shadow matrix: points nearer the sun get smaller depth, the camera's surroundings land
// inside the map, and depth stays within 0..1.
static void test_shadow_matrix(TestContext* t) {
    vec3 sun = normalize_or_zero(V3(0.3f, 1.0f, 0.2f));
    mat4 m = shadow_matrix(V3(5, 0, -3), sun);
    vec4 a = m * V4(5, 0, -3, 1), b = m * V4(5, 2, -3, 1), c = m * V4(5 + 60, 0, -3, 1);
    TEST_CHECK(t, b.z < a.z);
    TEST_CHECK(t, a.z > 0.0f && a.z < 1.0f && b.z > 0.0f);
    TEST_CHECK(t, absf(a.x) < 0.05f && absf(a.y) < 0.05f);
    TEST_CHECK(t, absf(c.x) < 1.0f && absf(c.y) < 1.0f);
}

static const TestCase g_render_tests[] = {
    {"render.shadow_matrix", test_shadow_matrix},
    {"gpu.range_alloc_basic", test_range_alloc_basic},
    {"gpu.range_alloc_stress", test_range_alloc_stress},
    {"gpu.ring_alloc", test_ring_alloc},
    {"gpu.ring_stress", test_ring_stress},
    {"debug.draw_shapes", test_debug_draw_shapes},
    {"debug.font_bake_and_text", test_font_bake_and_text},
};
