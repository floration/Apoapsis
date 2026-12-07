// Unit tests for the fixed-tick clock (T-003) and per-tick input sampling (T-002).

#include <cstring>

#include "core/core_test.h"
#include "platform/fixed_clock.h"
#include "platform/frame_pacing.h"
#include "platform/input_accum.h"

static const u32 KEY_SPACE_TEST = 0x20;

static void test_fixed_clock_steady(TestContext* t) {
    FixedClock c;
    fixed_clock_init(&c, 128.0, 8);
    // One second of 60 Hz frames produces exactly 128 ticks.
    u32 total = 0;
    for (int i = 0; i < 60; ++i) {
        u32 n = fixed_clock_advance(&c, 1.0 / 60.0);
        TEST_CHECK(t, n == 2 || n == 3);
        total += n;
        f32 a = fixed_clock_alpha(&c);
        TEST_CHECK(t, a >= 0.0f && a <= 1.0f);
    }
    TEST_CHECK(t, total == 128 || total == 127);  // last tick may sit just under the boundary
    TEST_CHECK(t, c.dropped_ticks == 0);
    // 144 Hz frames: 0 or 1 ticks each, never more.
    for (int i = 0; i < 1440; ++i) {
        u32 n = fixed_clock_advance(&c, 1.0 / 144.0);
        TEST_CHECK(t, n <= 1);
    }
    TEST_NEAR(t, (f64)c.total_ticks, 128.0 * 11.0, 2.0);
}

static void test_fixed_clock_no_spiral(TestContext* t) {
    FixedClock c;
    fixed_clock_init(&c, 128.0, 8);
    // A one-second hitch runs at most 8 ticks and drops the rest of the backlog.
    u32 n = fixed_clock_advance(&c, 1.0);
    TEST_CHECK(t, n == 8);
    TEST_CHECK(t, c.dropped_ticks == 120);
    TEST_CHECK(t, c.accumulator < c.tick_seconds);
    // The next normal frame is back to normal: no carried debt.
    n = fixed_clock_advance(&c, 1.0 / 128.0);
    TEST_CHECK(t, n <= 2);
    // Sustained overload (every frame 100 ms) stays bounded at 8 ticks per frame forever.
    for (int i = 0; i < 100; ++i) TEST_CHECK(t, fixed_clock_advance(&c, 0.1) <= 8);
    TEST_CHECK(t, c.accumulator < c.tick_seconds);
    // Garbage input is ignored.
    TEST_CHECK(t, fixed_clock_advance(&c, -5.0) <= 1);
    f64 nan = std::sqrt(-1.0);
    TEST_CHECK(t, fixed_clock_advance(&c, nan) <= 1);
    TEST_CHECK(t, c.accumulator == c.accumulator);
}

static void test_fixed_clock_alpha(TestContext* t) {
    FixedClock c;
    fixed_clock_init(&c, 128.0, 8);
    fixed_clock_advance(&c, 0.5 / 128.0);
    TEST_NEAR(t, fixed_clock_alpha(&c), 0.5f, 1e-4f);
    fixed_clock_advance(&c, 0.75 / 128.0);
    TEST_NEAR(t, fixed_clock_alpha(&c), 0.25f, 1e-4f);
}

static void test_fixed_clock_1khz(TestContext* t) {
    FixedClock c;
    fixed_clock_init(&c, 1000.0, 50);  // 1 ms ticks, 50 ms catch-up limit (the engine.cfg defaults)
    u32 total = 0;
    for (int i = 0; i < 60; ++i) {
        u32 n = fixed_clock_advance(&c, 1.0 / 60.0);
        TEST_CHECK(t, n == 16 || n == 17);
        total += n;
    }
    TEST_CHECK(t, total >= 999 && total <= 1000);
    TEST_CHECK(t, c.dropped_ticks == 0);
    // At 3000 fps most frames run no tick and some run one.
    u32 zero = 0, one = 0;
    for (int i = 0; i < 3000; ++i) {
        u32 n = fixed_clock_advance(&c, 1.0 / 3000.0);
        if (n == 0) zero++;
        if (n == 1) one++;
    }
    TEST_CHECK(t, zero + one == 3000 && one >= 999 && one <= 1001);
    // A one-second hitch runs 50 ticks and drops the other 950.
    TEST_CHECK(t, fixed_clock_advance(&c, 1.0) == 50);
    TEST_CHECK(t, c.dropped_ticks >= 949 && c.dropped_ticks <= 951);
}

static void test_input_edges(TestContext* t) {
    InputAccum in = {};
    TickInput tick;
    input_key_event(&in, 'W', true);
    input_key_event(&in, 'W', true);  // repeat while held is not a second press
    input_take_tick(&in, nullptr, 1, 1.0f / 128.0f, false, &tick);
    TEST_CHECK(t, tick.key_down['W'] && tick.key_pressed['W'] && !tick.key_released['W']);
    input_take_tick(&in, nullptr, 2, 1.0f / 128.0f, false, &tick);
    TEST_CHECK(t, tick.key_down['W'] && !tick.key_pressed['W']);  // edges last one tick
    // A tap that starts and ends between two ticks is still seen.
    input_key_event(&in, KEY_SPACE_TEST, true);
    input_key_event(&in, KEY_SPACE_TEST, false);
    input_take_tick(&in, nullptr, 3, 1.0f / 128.0f, false, &tick);
    TEST_CHECK(t, !tick.key_down[KEY_SPACE_TEST] && tick.key_pressed[KEY_SPACE_TEST] &&
                      tick.key_released[KEY_SPACE_TEST]);
    // Losing focus releases held keys.
    input_release_all(&in);
    input_take_tick(&in, nullptr, 4, 1.0f / 128.0f, false, &tick);
    TEST_CHECK(t, !tick.key_down['W'] && tick.key_released['W']);
    input_key_event(&in, 300, true);  // out of range is ignored
    TEST_CHECK(t, tick.tick_index == 4);
}

static void test_input_mouse_once_per_tick(TestContext* t) {
    InputAccum in = {};
    TickInput tick;
    input_mouse_delta(&in, 3, -2);
    input_mouse_delta(&in, 4, 1);
    input_take_tick(&in, nullptr, 1, 1.0f / 128.0f, true, &tick);
    TEST_CHECK(t, tick.mouse_dx == 7.0f && tick.mouse_dy == -1.0f && tick.mouse_captured);
    // The second tick in the same frame sees no motion: deltas are consumed exactly once.
    input_take_tick(&in, nullptr, 2, 1.0f / 128.0f, true, &tick);
    TEST_CHECK(t, tick.mouse_dx == 0.0f && tick.mouse_dy == 0.0f);
}

static void test_input_pad_edges(TestContext* t) {
    InputAccum in = {};
    TickInput tick;
    PadState pad = {};
    pad.connected = 1;
    pad.buttons = PAD_A;
    input_take_tick(&in, &pad, 1, 1.0f / 128.0f, false, &tick);
    TEST_CHECK(t, (tick.pad.pressed & PAD_A) && (tick.pad.buttons & PAD_A));
    input_take_tick(&in, &pad, 2, 1.0f / 128.0f, false, &tick);
    TEST_CHECK(t, !(tick.pad.pressed & PAD_A));
    pad.connected = 0;  // unplugging releases everything
    input_take_tick(&in, &pad, 3, 1.0f / 128.0f, false, &tick);
    TEST_CHECK(t, (tick.pad.released & PAD_A) && tick.pad.buttons == 0);
}

static void test_stick_deadzone(TestContext* t) {
    vec2 z = stick_deadzone(0.1f, 0.1f, 0.24f);
    TEST_CHECK(t, z.x == 0 && z.y == 0);
    vec2 full = stick_deadzone(1.0f, 0.0f, 0.24f);
    TEST_NEAR(t, full.x, 1.0f, 1e-5f);
    vec2 edge = stick_deadzone(0.25f, 0.0f, 0.24f);
    TEST_CHECK(t, edge.x > 0.0f && edge.x < 0.05f);  // ramps from zero, no jump
    vec2 diag = stick_deadzone(1.0f, 1.0f, 0.24f);
    TEST_NEAR(t, length(diag), 1.0f, 1e-5f);  // clamped to the unit circle
}

static void test_ultra_margin(TestContext* t) {
    UltraMargin m = {ULTRA_MARGIN_START};
    for (int i = 0; i < 2000; ++i) ultra_margin_waited(&m, 100e-6);  // always early: shrinks to the floor
    TEST_NEAR(t, m.margin, ULTRA_MARGIN_FLOOR, 1e-9);
    ultra_margin_bubble(&m);  // a bubble grows it fast
    TEST_CHECK(t, m.margin > ULTRA_MARGIN_FLOOR + 14e-6);
    for (int i = 0; i < 100; ++i) ultra_margin_bubble(&m);
    TEST_NEAR(t, m.margin, ULTRA_MARGIN_MAX, 1e-9);  // never past the maximum
    // With a GPU whose frame time jitters by up to 60 us, the margin settles a little above the
    // jitter: a frame that runs long (jitter > margin) is a bubble, otherwise the CPU waits for
    // the leftover margin.
    UltraMargin s = {ULTRA_MARGIN_START};
    u32 rng = 99, bubbles = 0;
    f64 sum = 0.0;
    for (int i = 0; i < 20000; ++i) {
        rng = rng * 1664525u + 1013904223u;
        f64 jitter = 60e-6 * (f64)(rng >> 8) / 16777216.0;
        if (jitter > s.margin) {
            ultra_margin_bubble(&s);
            if (i >= 10000) bubbles++;
        } else {
            ultra_margin_waited(&s, s.margin - jitter);
        }
        if (i >= 10000) sum += s.margin;
    }
    f64 avg = sum / 10000.0;
    TEST_CHECK(t, avg > 40e-6 && avg < 120e-6);
    TEST_CHECK(t, bubbles < 500);  // under 5% of frames
}

static void test_ultra_pacer(TestContext* t) {
    // Simulated GPU-bound loop: GPU 2 ms, CPU 0.7 ms. The learnt read target converges so the next
    // frame is submitted about when the GPU finishes the previous one.
    UltraPacer p;
    ultra_init(&p);
    f64 now = 0.0, gpu_free = 0.0;
    for (int frame = 0; frame < 400; ++frame) {
        f64 target = ultra_read_target(&p);
        f64 read = now > target ? now : target;
        f64 submit = read + 0.0007;
        f64 gpu_start = submit > gpu_free ? submit : gpu_free;
        f64 prev_done = gpu_free;
        ultra_learn_gpu(&p, prev_done > p.swap_at ? prev_done : p.swap_at + 0.002);
        ultra_learn_cpu(&p, read, submit);
        p.swap_at = submit;
        gpu_free = gpu_start + 0.002;
        now = submit;
    }
    TEST_NEAR(t, p.cpu, 0.0007, 1e-5);
    TEST_CHECK(t, p.gpu > 0.0015 && p.gpu < 0.0025);
    f64 target = ultra_read_target(&p);
    TEST_CHECK(t, target > p.swap_at && target < p.swap_at + 0.002);  // reads in the middle of the GPU frame
}

static void test_latent_lead(TestContext* t) {
    static LatentLead l;
    memset(&l, 0, sizeof(l));
    TEST_CHECK(t, latent_lead(&l) == 0.0);
    for (int i = 0; i < 300; ++i) latent_add(&l, 0.002, 1.0 / 144.0);
    TEST_NEAR(t, latent_lead(&l), 0.002, 1e-6);
    latent_add(&l, 0.006, 1.0 / 144.0);  // one or two spikes don't raise the lead...
    latent_add(&l, 0.005, 1.0 / 144.0);
    TEST_NEAR(t, latent_lead(&l), 0.002, 1e-6);
    latent_add(&l, 0.004, 1.0 / 144.0);  // ...a third one does
    TEST_NEAR(t, latent_lead(&l), 0.004, 1e-6);
    latent_add(&l, 1.0, 1.0 / 144.0);    // samples are clipped at one refresh
    TEST_NEAR(t, latent_lead(&l), 0.005, 1e-6);
}

static void test_raster_clock(TestContext* t) {
    f64 refresh = 1.0 / 240.0;
    u32 total = 0;
    // 1440 visible lines; learns the total from what it sees.
    f64 blank = raster_next_blank(1.0, 720, false, 1440, &total, refresh);
    TEST_CHECK(t, total == 1441);
    TEST_CHECK(t, blank > 1.0 && blank < 1.0 + refresh);
    raster_next_blank(1.0, 1480, true, 1440, &total, refresh);  // a line inside the blank
    TEST_CHECK(t, total == 1481);
    f64 mid = raster_next_blank(2.0, 740, false, 1440, &total, refresh);
    TEST_NEAR(t, mid - 2.0, (1440.0 - 740.0) * refresh / 1481.0, 1e-9);
    f64 in_blank = raster_next_blank(3.0, 1460, true, 1440, &total, refresh);
    TEST_NEAR(t, in_blank - 3.0, (1481.0 - 1460.0 + 1440.0) * refresh / 1481.0, 1e-9);
    // Flip choice: a blank too soon for the lead moves on by whole refreshes; one frame per refresh.
    f64 flip = latent_pick_flip(10.0, 10.001, 0.002, refresh, 0.0, 0.0);
    TEST_NEAR(t, flip, 10.001 + refresh, 1e-9);
    f64 next = latent_pick_flip(flip - 0.0001, flip + 0.0005, 0.002, refresh, flip, 0.0);
    TEST_CHECK(t, next >= flip + refresh * 0.5);
}

static const TestCase g_platform_tests[] = {
    {"pacing.ultra_margin", test_ultra_margin},
    {"pacing.ultra_pacer", test_ultra_pacer},
    {"pacing.latent_lead", test_latent_lead},
    {"pacing.raster_clock", test_raster_clock},
    {"tick.fixed_clock_steady", test_fixed_clock_steady},
    {"tick.fixed_clock_no_spiral", test_fixed_clock_no_spiral},
    {"tick.fixed_clock_alpha", test_fixed_clock_alpha},
    {"tick.fixed_clock_1khz", test_fixed_clock_1khz},
    {"input.key_edges", test_input_edges},
    {"input.mouse_once_per_tick", test_input_mouse_once_per_tick},
    {"input.pad_edges", test_input_pad_edges},
    {"input.stick_deadzone", test_stick_deadzone},
};
