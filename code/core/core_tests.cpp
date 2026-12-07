// Unit tests for the core library: math, arenas and the tuning-file parser.

#include <cstring>

#include "core/core_arena.h"
#include "core/core_cfg.h"
#include "core/core_json.h"
#include "core/core_math.h"
#include "core/core_test.h"

static const f32 EPS = 1e-5f;

static bool vec3_near(vec3 a, vec3 b, f32 eps) {
    return absf(a.x - b.x) <= eps && absf(a.y - b.y) <= eps && absf(a.z - b.z) <= eps;
}

static bool mat4_near(const mat4& a, const mat4& b, f32 eps) {
    for (int i = 0; i < 16; ++i)
        if (absf(a.m[i] - b.m[i]) > eps) return false;
    return true;
}

// Deterministic pseudo-random numbers for property-style tests.
struct TestRng {
    u32 state;
};
static u32 rng_next(TestRng* r) {
    r->state = r->state * 1664525u + 1013904223u;
    return r->state;
}
static f32 rng_f32(TestRng* r, f32 lo, f32 hi) { return lo + (hi - lo) * (f32)(rng_next(r) >> 8) / 16777216.0f; }
static vec3 rng_unit(TestRng* r) {
    for (;;) {
        vec3 v = V3(rng_f32(r, -1, 1), rng_f32(r, -1, 1), rng_f32(r, -1, 1));
        f32 l = length_sq(v);
        if (l > 0.01f && l <= 1.0f) return v / sqrtf32(l);
    }
}
static quat rng_quat(TestRng* r) { return quat_axis_angle(rng_unit(r), rng_f32(r, -PI32, PI32)); }

// --- vec3 ------------------------------------------------------------------------------------

static void test_vec3_basics(TestContext* t) {
    vec3 a = V3(1, 2, 3), b = V3(-4, 5, 0.5f);
    TEST_CHECK(t, vec3_near(a + b, V3(-3, 7, 3.5f), EPS));
    TEST_CHECK(t, vec3_near(a - b, V3(5, -3, 2.5f), EPS));
    TEST_CHECK(t, vec3_near(a * 2.0f, V3(2, 4, 6), EPS));
    TEST_CHECK(t, vec3_near(2.0f * a, V3(2, 4, 6), EPS));
    TEST_NEAR(t, dot(a, b), -4 + 10 + 1.5f, EPS);
    TEST_NEAR(t, length(V3(3, 4, 0)), 5.0f, EPS);
    TEST_CHECK(t, vec3_near(lerp(a, b, 0.5f), V3(-1.5f, 3.5f, 1.75f), EPS));
    TEST_NEAR(t, a[0] + a[1] + a[2], 6.0f, EPS);
}

static void test_vec3_cross(TestContext* t) {
    TEST_CHECK(t, vec3_near(cross(V3(1, 0, 0), V3(0, 1, 0)), V3(0, 0, 1), EPS));
    TEST_CHECK(t, vec3_near(cross(V3(0, 1, 0), V3(0, 0, 1)), V3(1, 0, 0), EPS));
    TestRng rng = {7};
    for (int i = 0; i < 100; ++i) {
        vec3 a = rng_unit(&rng) * 3.0f, b = rng_unit(&rng) * 2.0f;
        vec3 c = cross(a, b);
        TEST_NEAR(t, dot(c, a), 0.0f, 1e-4f);
        TEST_NEAR(t, dot(c, b), 0.0f, 1e-4f);
        TEST_CHECK(t, vec3_near(cross(b, a), -c, 1e-5f));
    }
}

static void test_vec3_normalize(TestContext* t) {
    TEST_CHECK(t, vec3_near(normalize_or_zero(V3(0, 0, 0)), V3(0, 0, 0), 0));
    TEST_CHECK(t, vec3_near(normalize_or(V3(0, 0, 0), V3(0, 1, 0)), V3(0, 1, 0), 0));
    TEST_NEAR(t, length(normalize_or_zero(V3(1e-3f, 2e-3f, -5e-3f))), 1.0f, EPS);
    TEST_NEAR(t, length(normalize_or_zero(V3(1e6f, -2e6f, 3e6f))), 1.0f, EPS);
    vec3 v = V3(3, -2, 5), n = V3(0, 1, 0);
    TEST_CHECK(t, vec3_near(project_onto(v, n) + reject_from(v, n), v, EPS));
    TEST_NEAR(t, dot(reject_from(v, n), n), 0.0f, EPS);
}

static void test_basis_from_normal(TestContext* t) {
    TestRng rng = {99};
    vec3 normals[] = {V3(0, 0, 1), V3(0, 0, -1), V3(1, 0, 0), V3(0, -1, 0)};
    for (int i = 0; i < 204; ++i) {
        vec3 n = i < 4 ? normals[i] : rng_unit(&rng);
        vec3 a, b;
        basis_from_normal(n, &a, &b);
        TEST_NEAR(t, length(a), 1.0f, 1e-4f);
        TEST_NEAR(t, length(b), 1.0f, 1e-4f);
        TEST_NEAR(t, dot(a, b), 0.0f, 1e-4f);
        TEST_NEAR(t, dot(a, n), 0.0f, 1e-4f);
        TEST_CHECK(t, vec3_near(cross(a, b), n, 1e-4f));
    }
}

// --- quat ------------------------------------------------------------------------------------

static void test_quat_axis_angle(TestContext* t) {
    quat q = quat_axis_angle(V3(0, 1, 0), deg_to_rad(90));
    // Right-handed: +90 degrees about +Y takes +X to -Z.
    TEST_CHECK(t, vec3_near(quat_rotate(q, V3(1, 0, 0)), V3(0, 0, -1), EPS));
    TEST_CHECK(t, vec3_near(quat_rotate(q, V3(0, 1, 0)), V3(0, 1, 0), EPS));
    quat z = quat_axis_angle(V3(0, 0, 1), deg_to_rad(90));
    TEST_CHECK(t, vec3_near(quat_rotate(z, V3(1, 0, 0)), V3(0, 1, 0), EPS));
    TEST_CHECK(t, vec3_near(quat_rotate(quat_identity(), V3(1, 2, 3)), V3(1, 2, 3), EPS));
}

static void test_quat_compose(TestContext* t) {
    TestRng rng = {1234};
    for (int i = 0; i < 100; ++i) {
        quat a = rng_quat(&rng), b = rng_quat(&rng);
        vec3 v = rng_unit(&rng) * 4.0f;
        // a * b applies b first.
        TEST_CHECK(t, vec3_near(quat_rotate(a * b, v), quat_rotate(a, quat_rotate(b, v)), 1e-4f));
        // Rotation preserves length.
        TEST_NEAR(t, length(quat_rotate(a, v)), length(v), 1e-4f);
        // Conjugate undoes the rotation.
        TEST_CHECK(t, vec3_near(quat_rotate(quat_conjugate(a), quat_rotate(a, v)), v, 1e-4f));
        // Matrix form agrees with quaternion form.
        TEST_CHECK(t, vec3_near(mat4_transform_dir(mat4_from_quat(a), v), quat_rotate(a, v), 1e-4f));
    }
}

static void test_quat_slerp(TestContext* t) {
    quat a = quat_identity();
    quat b = quat_axis_angle(V3(0, 1, 0), deg_to_rad(90));
    quat mid = quat_slerp(a, b, 0.5f);
    quat expect = quat_axis_angle(V3(0, 1, 0), deg_to_rad(45));
    TEST_NEAR(t, absf(dot(mid, expect)), 1.0f, 1e-5f);
    TEST_NEAR(t, absf(dot(quat_slerp(a, b, 0.0f), a)), 1.0f, 1e-5f);
    TEST_NEAR(t, absf(dot(quat_slerp(a, b, 1.0f), b)), 1.0f, 1e-5f);
    // Takes the short way around when the inputs are in opposite hemispheres.
    quat nb = {-b.x, -b.y, -b.z, -b.w};
    TEST_NEAR(t, absf(dot(quat_slerp(a, nb, 0.5f), expect)), 1.0f, 1e-5f);
    // Nearly identical inputs fall back to nlerp without NaNs.
    quat c = quat_axis_angle(V3(1, 0, 0), 1e-5f);
    quat r = quat_slerp(a, c, 0.5f);
    TEST_CHECK(t, r.w == r.w);
    TEST_NEAR(t, dot(r, r), 1.0f, 1e-5f);
}

static void test_quat_from_to(TestContext* t) {
    TestRng rng = {555};
    for (int i = 0; i < 200; ++i) {
        vec3 a = rng_unit(&rng), b = rng_unit(&rng);
        quat q = quat_from_to(a, b);
        TEST_CHECK(t, vec3_near(quat_rotate(q, a), b, 1e-4f));
        // Minimal rotation: the rotation axis is perpendicular to both vectors, so a vector
        // perpendicular to both is left unchanged.
        vec3 axis = cross(a, b);
        if (length_sq(axis) > 1e-4f) {
            vec3 n = normalize_or_zero(axis);
            TEST_CHECK(t, vec3_near(quat_rotate(q, n), n, 1e-4f));
        }
    }
    // Parallel and anti-parallel cases.
    TEST_CHECK(t, vec3_near(quat_rotate(quat_from_to(V3(0, 1, 0), V3(0, 1, 0)), V3(1, 0, 0)), V3(1, 0, 0), EPS));
    TEST_CHECK(t, vec3_near(quat_rotate(quat_from_to(V3(0, 1, 0), V3(0, -1, 0)), V3(0, 1, 0)), V3(0, -1, 0), 1e-4f));
    TEST_CHECK(t, vec3_near(quat_rotate(quat_from_to(V3(1, 0, 0), V3(-1, 0, 0)), V3(1, 0, 0)), V3(-1, 0, 0), 1e-4f));
}

// --- mat4 ------------------------------------------------------------------------------------

static void test_mat4_multiply(TestContext* t) {
    mat4 tr = mat4_translation(V3(1, 2, 3));
    mat4 sc = mat4_scale(V3(2, 2, 2));
    // tr * sc scales first, then translates.
    TEST_CHECK(t, vec3_near(mat4_transform_point(tr * sc, V3(1, 1, 1)), V3(3, 4, 5), EPS));
    TEST_CHECK(t, vec3_near(mat4_transform_point(sc * tr, V3(1, 1, 1)), V3(4, 6, 8), EPS));
    TEST_CHECK(t, mat4_near(mat4_identity() * tr, tr, 0));
    TEST_CHECK(t, mat4_near(mat4_transpose(mat4_transpose(tr)), tr, 0));
    // Directions ignore translation.
    TEST_CHECK(t, vec3_near(mat4_transform_dir(tr, V3(0, 0, 1)), V3(0, 0, 1), EPS));
}

static void test_mat4_trs_inverse(TestContext* t) {
    TestRng rng = {42};
    for (int i = 0; i < 100; ++i) {
        vec3 pos = rng_unit(&rng) * 10.0f;
        quat q = rng_quat(&rng);
        vec3 s = V3(rng_f32(&rng, 0.5f, 3), rng_f32(&rng, 0.5f, 3), rng_f32(&rng, 0.5f, 3));
        mat4 m = mat4_trs(pos, q, s);
        mat4 composed = mat4_translation(pos) * mat4_from_quat(q) * mat4_scale(s);
        TEST_CHECK(t, mat4_near(m, composed, 1e-4f));
        mat4 inv;
        TEST_CHECK(t, mat4_inverse(m, &inv));
        TEST_CHECK(t, mat4_near(m * inv, mat4_identity(), 1e-4f));
    }
    mat4 singular = mat4_scale(V3(1, 0, 1)), inv;
    TEST_CHECK(t, !mat4_inverse(singular, &inv));
}

static void test_mat4_view(TestContext* t) {
    TestRng rng = {77};
    for (int i = 0; i < 50; ++i) {
        vec3 pos = rng_unit(&rng) * 20.0f;
        quat q = rng_quat(&rng);
        mat4 view = mat4_view(pos, q);
        mat4 cam_world = mat4_trs(pos, q, V3(1, 1, 1));
        TEST_CHECK(t, mat4_near(view * cam_world, mat4_identity(), 1e-4f));
        // A point one metre in front of the camera lands at view-space (0, 0, -1).
        vec3 ahead = pos + quat_rotate(q, V3(0, 0, -1));
        TEST_CHECK(t, vec3_near(mat4_transform_point(view, ahead), V3(0, 0, -1), 1e-4f));
    }
}

static void test_mat4_perspective(TestContext* t) {
    f32 near_z = 0.1f;
    mat4 p = mat4_perspective_reverse_z(deg_to_rad(90), 16.0f / 9.0f, near_z);
    vec4 at_near = p * V4(0, 0, -near_z, 1);
    TEST_NEAR(t, at_near.z / at_near.w, 1.0f, EPS);  // reverse-Z: near plane is depth 1
    vec4 distant = p * V4(0, 0, -1e6f, 1);
    TEST_NEAR(t, distant.z / distant.w, 0.0f, 1e-6f);  // infinity goes to 0
    vec4 mid = p * V4(0, 0, -10, 1);
    TEST_CHECK(t, mid.z / mid.w > 0.0f && mid.z / mid.w < 1.0f);
    // Vulkan clip space: +Y in view space goes up the screen, which is -Y in clip space.
    vec4 up = p * V4(0, 1, -1, 1);
    TEST_CHECK(t, up.y / up.w < 0.0f);
    // 90 degree vertical FOV: a point at 45 degrees up sits on the top edge.
    TEST_NEAR(t, up.y / up.w, -1.0f, EPS);
    // Horizontal-to-vertical FOV conversion.
    TEST_NEAR(t, fov_horizontal_to_vertical(deg_to_rad(90), 1.0f), deg_to_rad(90), 1e-5f);
    TEST_CHECK(t, fov_horizontal_to_vertical(deg_to_rad(100), 16.0f / 9.0f) < deg_to_rad(100));
}

// --- arena -----------------------------------------------------------------------------------

static void test_arena(TestContext* t) {
    alignas(64) static u8 memory[1024];
    Arena a;
    arena_init(&a, memory, sizeof(memory));
    u8* p1 = (u8*)arena_try_push(&a, 10, 1);
    TEST_CHECK(t, p1 == memory);
    u8* p2 = (u8*)arena_try_push(&a, 16, 16);
    TEST_CHECK(t, p2 && ((uintptr_t)p2 % 16) == 0 && p2 >= p1 + 10);
    ArenaMark mark = arena_mark(&a);
    u8* p3 = (u8*)arena_try_push(&a, 100, 64);
    TEST_CHECK(t, p3 && ((uintptr_t)p3 % 64) == 0);
    p3[0] = 0xAB;
    arena_reset_to(&a, mark);
    u8* p4 = (u8*)arena_try_push(&a, 100, 64);
    TEST_CHECK(t, p4 == p3);
    TEST_CHECK(t, p4[0] == 0);  // pushes are zeroed
    TEST_CHECK(t, arena_try_push(&a, 4096, 1) == nullptr);
    TEST_CHECK(t, a.used <= a.size);
    u64 used = a.used;
    TEST_CHECK(t, arena_try_push(&a, a.size - a.used + 1, 1) == nullptr);
    TEST_CHECK(t, a.used == used);  // a failed push leaves the arena untouched
    TEST_CHECK(t, arena_try_push(&a, a.size - a.used, 1) != nullptr);
    TEST_CHECK(t, a.used == a.size && a.peak == a.size);
    arena_reset(&a);
    TEST_CHECK(t, a.used == 0);
}

// --- cfg -------------------------------------------------------------------------------------

static void test_cfg_reader(TestContext* t) {
    const char* text =
        "# header comment\n"
        "\n"
        "run_speed = 8\r\n"
        "  air_cap=0.6   # trailing\n"
        "broken line\n"
        "gravity = -25.5";
    CfgReader r;
    cfg_reader_init(&r, text, strlen(text));
    CfgEntry e;
    TEST_CHECK(t, cfg_next(&r, &e) == CFG_ENTRY);
    TEST_CHECK(t, e.key_len == 9 && memcmp(e.key, "run_speed", 9) == 0 && e.line == 3);
    TEST_CHECK(t, e.value_len == 1 && e.value[0] == '8');
    TEST_CHECK(t, cfg_next(&r, &e) == CFG_ENTRY);
    TEST_CHECK(t, e.key_len == 7 && memcmp(e.value, "0.6", 3) == 0 && e.value_len == 3);
    TEST_CHECK(t, cfg_next(&r, &e) == CFG_ERROR && e.line == 5);
    TEST_CHECK(t, cfg_next(&r, &e) == CFG_ENTRY);
    TEST_CHECK(t, e.value_len == 5 && memcmp(e.value, "-25.5", 5) == 0);
    TEST_CHECK(t, cfg_next(&r, &e) == CFG_END);
}

static void test_cfg_parse_f32(TestContext* t) {
    f32 v = 0;
    TEST_CHECK(t, cfg_parse_f32("8.5", 3, &v) && v == 8.5f);
    TEST_CHECK(t, cfg_parse_f32("-0.25", 5, &v) && v == -0.25f);
    TEST_CHECK(t, cfg_parse_f32("1e3", 3, &v) && v == 1000.0f);
    TEST_CHECK(t, !cfg_parse_f32("8.5m", 4, &v));
    TEST_CHECK(t, !cfg_parse_f32("", 0, &v));
    TEST_CHECK(t, !cfg_parse_f32("abc", 3, &v));
    TEST_CHECK(t, !cfg_parse_f32("nan", 3, &v));
}

static void test_cfg_apply(TestContext* t) {
    f32 speed = 1, accel = 2, friction = 3;
    CfgBinding b[] = {{"speed", &speed}, {"accel", &accel}, {"friction", &friction}};
    const char* text = "speed = 9\naccel = fast\nmystery = 4\nnot a line\n";
    CfgApplyResult r = cfg_apply(text, strlen(text), b, 3);
    TEST_CHECK(t, r.applied == 1 && speed == 9.0f);
    TEST_CHECK(t, r.bad_values == 1 && accel == 2.0f);
    TEST_CHECK(t, r.unknown_keys == 1);
    TEST_CHECK(t, r.bad_lines == 1);
    TEST_CHECK(t, r.missing_keys == 2);  // accel never applied, friction absent
    TEST_CHECK(t, r.first_problem[0] != 0);
    const char* good = "speed=1\naccel=2\nfriction=0.5\n";
    r = cfg_apply(good, strlen(good), b, 3);
    TEST_CHECK(t, r.applied == 3 && r.missing_keys == 0 && r.unknown_keys == 0 && r.first_problem[0] == 0);
    TEST_CHECK(t, friction == 0.5f);
}

static void test_json(TestContext* t) {
    static u8 mem[64 * 1024];
    Arena a;
    arena_init(&a, mem, sizeof(mem));
    const char* text = "{\"asset\": {\"version\": \"2.0\"}, \"nodes\": [{\"name\": \"A\\u00e9\\n\", \"translation\": [1, -2.5, 3e2]},"
                       " {\"mesh\": 0, \"extras\": {\"apo_spawn\": 1, \"on\": true, \"off\": false, \"nothing\": null}}], \"empty\": [], \"o\": {}}";
    char err[128];
    JsonValue* root = json_parse(&a, text, strlen(text), err, sizeof(err));
    TEST_CHECK(t, root && root->type == JSON_OBJECT && root->count == 4);
    TEST_CHECK(t, strcmp(json_string(json_get(json_get(root, "asset"), "version"), ""), "2.0") == 0);
    const JsonValue* nodes = json_get(root, "nodes");
    TEST_CHECK(t, nodes && nodes->count == 2);
    const JsonValue* tr = json_get(json_at(nodes, 0), "translation");
    TEST_NEAR(t, json_number(json_at(tr, 1), 0), -2.5, 1e-9);
    TEST_NEAR(t, json_number(json_at(tr, 2), 0), 300.0, 1e-9);
    TEST_CHECK(t, strcmp(json_string(json_get(json_at(nodes, 0), "name"), ""), "A\xc3\xa9\n") == 0);
    const JsonValue* ex = json_get(json_at(nodes, 1), "extras");
    TEST_CHECK(t, json_number(json_get(ex, "apo_spawn"), 0) == 1 && json_number(json_get(ex, "on"), 0) == 1);
    TEST_CHECK(t, json_get(ex, "nothing") && json_get(ex, "nothing")->type == JSON_NULL);
    TEST_CHECK(t, json_get(root, "empty")->count == 0 && json_get(root, "missing") == nullptr);
    const char* bad[] = {"{\"a\": }", "[1, 2", "{\"a\" 1}", "tru", "\"open", "[1] x"};
    for (u32 i = 0; i < ARRAY_COUNT(bad); ++i) {
        arena_reset(&a);
        TEST_CHECK(t, json_parse(&a, bad[i], strlen(bad[i]), err, sizeof(err)) == nullptr && err[0]);
    }
}

static const TestCase g_core_tests[] = {
    {"core.json", test_json},
    {"math.vec3_basics", test_vec3_basics},
    {"math.vec3_cross", test_vec3_cross},
    {"math.vec3_normalize", test_vec3_normalize},
    {"math.basis_from_normal", test_basis_from_normal},
    {"math.quat_axis_angle", test_quat_axis_angle},
    {"math.quat_compose", test_quat_compose},
    {"math.quat_slerp", test_quat_slerp},
    {"math.quat_from_to", test_quat_from_to},
    {"math.mat4_multiply", test_mat4_multiply},
    {"math.mat4_trs_inverse", test_mat4_trs_inverse},
    {"math.mat4_view", test_mat4_view},
    {"math.mat4_perspective", test_mat4_perspective},
    {"core.arena", test_arena},
    {"core.cfg_reader", test_cfg_reader},
    {"core.cfg_parse_f32", test_cfg_parse_f32},
    {"core.cfg_apply", test_cfg_apply},
};
