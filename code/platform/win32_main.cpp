// apoapsis.exe unity build: Win32 entry point and the frame loop.
//
// Frame loop (handoff "Frame loop"):
//   1. Pump Win32 messages (Raw Input, keys) into the input accumulator.
//   2. Run 0..8 fixed 128 Hz ticks; each tick samples input once and calls game.dll.
//   3. Render the scene interpolated between the last two tick states.
//   4. (Audio arrives in a later milestone.)
//   5. Present, then check for a new game.dll, changed tuning files and changed shaders.
//
// Every launch also runs the headless test suite on a background thread and shows the result
// in the HUD. `apoapsis.exe --test` runs the same suite without a window and sets the exit code.

#include "platform/win32_include.h"

#include "core/core_cfg.cpp"
#include "core/core_log.cpp"
#include "core/core_test.cpp"
#include "platform/win32_files.cpp"
#include "platform/win32_platform.cpp"
#include "render/debug_draw.cpp"
#include "render/font_atlas.cpp"
#include "render/gpu_alloc.cpp"
#include "render/vk_memory.cpp"
#include "render/vk_renderer.cpp"

#include "core/core_tests.cpp"
#include "platform/platform_tests.cpp"
#include "render/render_tests.cpp"

#include "platform/fixed_clock.h"

#ifndef APO_BUILD_CONFIG
#define APO_BUILD_CONFIG "?"
#endif

static const f64 TICK_HZ = 128.0;
static const u32 MAX_TICKS_PER_FRAME = 8;
static const u32 MAX_LINE_VERTICES = 256 * 1024;
static const u32 MAX_TEXT_VERTICES = 96 * 1024;
static const f64 HOT_RELOAD_POLL_SECONDS = 0.25;

// ---------------------------------------------------------------------------------------------
// Timing

static LARGE_INTEGER g_qpc_freq;
static LARGE_INTEGER g_qpc_start;

static f64 now_seconds() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (f64)(t.QuadPart - g_qpc_start.QuadPart) / (f64)g_qpc_freq.QuadPart;
}

// ---------------------------------------------------------------------------------------------
// Logging: file + debugger + stdout (in --test mode) + a ring of recent problems for the HUD.

#define LOG_RECENT 6

struct LogState {
    SRWLOCK lock;
    HANDLE file;
    HANDLE stdout_handle;
    char recent[LOG_RECENT][240];
    LogLevel recent_level[LOG_RECENT];
    f64 recent_time[LOG_RECENT];
    u32 recent_next;
    u32 warnings, errors;
};
static LogState g_log;

static void engine_log_sink(LogLevel level, const char* message) {
    char line[2300];
    const char* tag = level == LOG_ERROR ? "ERROR" : level == LOG_WARN ? "WARN " : "info ";
    f64 t = now_seconds();
    u32 n = str_format(line, sizeof(line), "[%9.3f] %s %s\r\n", t, tag, message);
    AcquireSRWLockExclusive(&g_log.lock);
    if (g_log.file != INVALID_HANDLE_VALUE && g_log.file) {
        DWORD written;
        WriteFile(g_log.file, line, n, &written, nullptr);
    }
    if (g_log.stdout_handle) {
        DWORD written;
        WriteFile(g_log.stdout_handle, line, n, &written, nullptr);
    }
    if (level >= LOG_WARN) {
        u32 slot = g_log.recent_next++ % LOG_RECENT;
        str_format(g_log.recent[slot], sizeof(g_log.recent[slot]), "%s", message);
        g_log.recent_level[slot] = level;
        g_log.recent_time[slot] = t;
        if (level == LOG_WARN) g_log.warnings += 1;
        else g_log.errors += 1;
    }
    ReleaseSRWLockExclusive(&g_log.lock);
    OutputDebugStringA(line);
}

static void engine_assert_handler(const char* expr, const char* file, int line) {
    (void)expr;
    (void)file;
    (void)line;
    if (IsDebuggerPresent()) __debugbreak();
}

static void log_open(const wchar_t* dir) {
    InitializeSRWLock(&g_log.lock);
    CreateDirectoryW(dir, nullptr);
    wchar_t path[MAX_PATH];
    wsprintfW(path, L"%s\\apoapsis.log", dir);
    g_log.file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    log_set_sink(engine_log_sink);
    core_set_assert_handler(engine_assert_handler);
}

static void log_close() {
    AcquireSRWLockExclusive(&g_log.lock);
    if (g_log.file && g_log.file != INVALID_HANDLE_VALUE) CloseHandle(g_log.file);
    g_log.file = nullptr;
    ReleaseSRWLockExclusive(&g_log.lock);
}

// ---------------------------------------------------------------------------------------------
// Headless tests

struct TestGroup {
    const TestCase* cases;
    u32 count;
};

static const TestGroup g_test_groups[] = {
    {g_core_tests, ARRAY_COUNT(g_core_tests)},
    {g_platform_tests, ARRAY_COUNT(g_platform_tests)},
    {g_render_tests, ARRAY_COUNT(g_render_tests)},
};

struct TestRun {
    volatile long done;
    u32 tests_run, tests_failed, checks;
    f64 seconds;
    char report[4096];
};
static TestRun g_tests;

static void test_line_to_log(const char* line) {
    bool failed = strncmp(line, "  FAIL", 6) == 0;
    log_write(failed ? LOG_ERROR : LOG_INFO, "%s", line);
}

static void run_all_tests(TestRun* out) {
    f64 start = now_seconds();
    out->tests_run = out->tests_failed = out->checks = 0;
    out->report[0] = 0;
    u32 report_len = 0;
    for (u32 g = 0; g < ARRAY_COUNT(g_test_groups); ++g) {
        static TestSummary summary;  // large; only one test run happens at a time
        tests_run(g_test_groups[g].cases, g_test_groups[g].count, &summary, test_line_to_log);
        out->tests_run += summary.tests_run;
        out->tests_failed += summary.tests_failed;
        out->checks += summary.checks;
        if (summary.report[0] && report_len < sizeof(out->report) - 1)
            report_len += str_format(out->report + report_len, (u32)sizeof(out->report) - report_len, "%s",
                                     summary.report);
    }
    out->seconds = now_seconds() - start;
    if (out->tests_failed) {
        LOGE("Tests: %u of %u FAILED (%u checks):\n%s", out->tests_failed, out->tests_run, out->checks, out->report);
    } else {
        LOGI("Tests: all %u passed (%u checks, %.1f ms)", out->tests_run, out->checks, out->seconds * 1000.0);
    }
}

static DWORD WINAPI test_thread_proc(void* param) {
    TestRun* run = (TestRun*)param;
    run_all_tests(run);
    InterlockedExchange(&run->done, 1);
    return 0;
}

// ---------------------------------------------------------------------------------------------
// Engine services handed to game.dll

static DebugDraw g_dd;

static void api_draw_line(vec3 a, vec3 b, vec4 c) { dd_line(&g_dd, a, b, c); }
static void api_draw_arrow(vec3 a, vec3 b, vec4 c) { dd_arrow(&g_dd, a, b, c); }
static void api_draw_sphere(vec3 p, f32 r, vec4 c) { dd_sphere(&g_dd, p, r, c); }
static void api_draw_capsule(vec3 a, vec3 b, f32 r, vec4 c) { dd_capsule(&g_dd, a, b, r, c); }
static void api_draw_box(vec3 p, vec3 h, quat q, vec4 c) { dd_box(&g_dd, p, h, q, c); }
static void api_draw_grid(vec3 p, f32 h, f32 s, vec4 c) { dd_grid(&g_dd, p, h, s, c); }
static void api_draw_text(f32 x, f32 y, vec4 c, const char* t) { dd_text(&g_dd, x, y, c, t); }
static void api_log(LogLevel level, const char* message) { log_write(level, "%s", message); }

// ---------------------------------------------------------------------------------------------
// Paths

struct Paths {
    wchar_t exe_dir[MAX_PATH];
    wchar_t root[MAX_PATH];  // folder that holds tuning/ (repo root in dev, the exe folder in a package)
    wchar_t tuning[MAX_PATH];
    wchar_t shaders[MAX_PATH];
    wchar_t logs[MAX_PATH];
};

static void strip_last_component(wchar_t* path) {
    wchar_t* last = nullptr;
    for (wchar_t* c = path; *c; ++c)
        if (*c == L'\\' || *c == L'/') last = c;
    if (last) *last = 0;
}

static void find_paths(Paths* p) {
    GetModuleFileNameW(nullptr, p->exe_dir, MAX_PATH);
    strip_last_component(p->exe_dir);
    lstrcpynW(p->root, p->exe_dir, MAX_PATH);
    for (int up = 0; up < 4; ++up) {
        wchar_t probe[MAX_PATH];
        wsprintfW(probe, L"%s\\tuning", p->root);
        DWORD attr = GetFileAttributesW(probe);
        if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY)) break;
        if (up == 3) lstrcpynW(p->root, p->exe_dir, MAX_PATH);  // not found: fall back to exe dir
        else strip_last_component(p->root);
    }
    wsprintfW(p->tuning, L"%s\\tuning", p->root);
    wsprintfW(p->shaders, L"%s\\shaders", p->exe_dir);
    wsprintfW(p->logs, L"%s\\logs", p->root);
}

// ---------------------------------------------------------------------------------------------

struct TuningForward {
    GameModule* game;
    GameMemory* memory;
    char last_file[64];
    f64 last_time;
};

static void forward_tuning(void* user, const char* file, const char* text, u64 length) {
    TuningForward* f = (TuningForward*)user;
    str_format(f->last_file, sizeof(f->last_file), "%s", file);
    f->last_time = now_seconds();
    if (f->game->dll) f->game->exports.on_tuning(f->memory, file, text, length);
}

static int run_headless_tests() {
    g_log.stdout_handle = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!g_log.stdout_handle || g_log.stdout_handle == INVALID_HANDLE_VALUE) {
        if (AttachConsole(ATTACH_PARENT_PROCESS))
            g_log.stdout_handle = CreateFileW(L"CONOUT$", GENERIC_WRITE, FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    LOGI("Apoapsis headless tests (%s build)", APO_BUILD_CONFIG);
    run_all_tests(&g_tests);
    return g_tests.tests_failed ? 1 : 0;
}

static void draw_engine_hud(f32* y_out, const Renderer* r, const FixedClock* clock, u32 ticks_this_frame,
                            f64 frame_ms, f64 fps, const GameModule* game, const TuningForward* tuning, bool paused,
                            bool load_test, f64 now, const GpuMemory* mem) {
    char line[512];
    f32 lh = dd_line_height(&g_dd);
    f32 x = 12.0f * g_dd.text_scale, y = 10.0f * g_dd.text_scale;
    vec4 white = V4(0.95f, 0.95f, 0.95f, 1), green = V4(0.45f, 1.0f, 0.5f, 1), red = V4(1.0f, 0.35f, 0.3f, 1),
         yellow = V4(1.0f, 0.85f, 0.3f, 1), grey = V4(0.7f, 0.72f, 0.78f, 1);

    str_format(line, sizeof(line), "Apoapsis M0  %s  |  %5.0f fps  %6.2f ms  |  ticks %u @ %.0f Hz  alpha %.2f  dropped %llu%s%s",
               APO_BUILD_CONFIG, fps, frame_ms, ticks_this_frame, TICK_HZ, fixed_clock_alpha(clock),
               (unsigned long long)clock->dropped_ticks, paused ? "  PAUSED" : "", load_test ? "  LOAD TEST" : "");
    dd_text(&g_dd, x, y, white, line);
    y += lh;
    str_format(line, sizeof(line), "%s  |  %s  %ux MSAA  |  %ux%u  |  GPU memory %.1f / %.1f MB", r->phys_props.deviceName,
               renderer_present_mode_name(r->present_mode), (u32)r->samples, r->extent.width, r->extent.height,
               mem->bytes_used / (1024.0 * 1024.0), mem->bytes_reserved / (1024.0 * 1024.0));
    dd_text(&g_dd, x, y, grey, line);
    y += lh;

    if (!g_tests.done) {
        dd_text(&g_dd, x, y, yellow, "Tests: running...");
    } else if (g_tests.tests_failed == 0) {
        str_format(line, sizeof(line), "Tests: all %u passed (%u checks, %.1f ms)", g_tests.tests_run, g_tests.checks,
                   g_tests.seconds * 1000.0);
        dd_text(&g_dd, x, y, green, line);
    } else {
        str_format(line, sizeof(line), "Tests: %u of %u FAILED -- see logs\\apoapsis.log", g_tests.tests_failed,
                   g_tests.tests_run);
        dd_text(&g_dd, x, y, red, line);
    }
    y += lh;
    if (r->validation) {
        str_format(line, sizeof(line), "Vulkan validation: %ld errors, %ld warnings", r->validation_errors,
                   r->validation_warnings);
        dd_text(&g_dd, x, y, r->validation_errors ? red : (r->validation_warnings ? yellow : green), line);
    } else {
        dd_text(&g_dd, x, y, grey, "Vulkan validation: off (release build)");
    }
    y += lh;
    str_format(line, sizeof(line), "Hot reload: game.dll %s (%u reloads)  |  shaders %u reloads  |  tuning %s%s",
               game->dll ? "loaded" : "MISSING", game->reload_count, r->shader_reloads,
               tuning->last_file[0] ? tuning->last_file : "-",
               (tuning->last_file[0] && now - tuning->last_time < 3.0) ? " (just reloaded)" : "");
    dd_text(&g_dd, x, y, game->dll ? grey : red, line);
    y += lh;
    dd_text(&g_dd, x, y, grey,
            "F2 vsync  F5 pause  F6 step tick  F8 load test  F11/Alt+Enter fullscreen  Esc release mouse");
    y += lh;

    // Recent warnings / errors, newest last, along the bottom.
    f32 by = (f32)r->extent.height - lh * (LOG_RECENT + 1);
    AcquireSRWLockShared(&g_log.lock);
    u32 n = g_log.recent_next < LOG_RECENT ? g_log.recent_next : LOG_RECENT;
    for (u32 i = 0; i < n; ++i) {
        u32 slot = (g_log.recent_next - n + i) % LOG_RECENT;
        if (now - g_log.recent_time[slot] > 20.0) continue;
        dd_text(&g_dd, x, by + lh * (f32)i, g_log.recent_level[slot] == LOG_ERROR ? red : yellow, g_log.recent[slot]);
    }
    ReleaseSRWLockShared(&g_log.lock);
    *y_out = y;
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmdline, int) {
    QueryPerformanceFrequency(&g_qpc_freq);
    QueryPerformanceCounter(&g_qpc_start);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Paths paths;
    find_paths(&paths);
    log_open(paths.logs);

    if (cmdline && wcsstr(cmdline, L"--test")) {
        int code = run_headless_tests();
        log_close();
        return code;
    }

    timeBeginPeriod(1);
    LOGI("Apoapsis starting (%s build)", APO_BUILD_CONFIG);
    HANDLE test_thread = CreateThread(nullptr, 0, test_thread_proc, &g_tests, 0, nullptr);

    // All engine and game memory is reserved up front.
    u64 engine_size = MEGABYTES(64), game_size = MEGABYTES(64);
    u8* block = (u8*)VirtualAlloc(nullptr, engine_size + game_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!block) {
        MessageBoxW(nullptr, L"Out of memory.", L"Apoapsis", MB_ICONERROR);
        return 1;
    }
    Arena permanent;
    arena_init(&permanent, block, engine_size);
    GameMemory game_memory = {block + engine_size, game_size};
    Arena scratch;
    arena_init(&scratch, arena_push(&permanent, MEGABYTES(8)), MEGABYTES(8));

    InputAccum input = {};
    Win32Window window;
    if (!win32_window_create(&window, instance, L"Apoapsis", 1280, 720, &input)) {
        MessageBoxW(nullptr, L"Could not create the window.", L"Apoapsis", MB_ICONERROR);
        return 1;
    }

    Renderer* renderer = arena_push_struct<Renderer>(&permanent);
    if (!renderer_init(renderer, &permanent, instance, window.hwnd, APO_DEBUG != 0, paths.shaders, MAX_LINE_VERTICES,
                       MAX_TEXT_VERTICES)) {
        LOGE("Renderer initialisation failed");
        MessageBoxW(window.hwnd,
                    L"Vulkan initialisation failed. A GPU with Vulkan 1.3 is required.\nSee logs\\apoapsis.log for details.",
                    L"Apoapsis", MB_ICONERROR);
        renderer_shutdown(renderer);
        win32_window_destroy(&window);
        return 1;
    }

    window.resized = false;  // the swapchain was just created at the current size
    dd_init(&g_dd, &permanent, MAX_LINE_VERTICES, MAX_TEXT_VERTICES);
    FontAtlas font = {};
    u32 font_dpi = window.dpi ? window.dpi : 96;
    if (font_bake_gdi(&permanent, L"Consolas", (u32)MulDiv(16, (int)font_dpi, 96), &font) &&
        renderer_upload_font(renderer, &font)) {
        g_dd.font = &font;
    } else {
        LOGW("Debug font could not be baked; on-screen text disabled");
    }

    EngineApi engine = {};
    engine.log = api_log;
    engine.assert_failed = engine_assert_handler;
    engine.draw_line = api_draw_line;
    engine.draw_arrow = api_draw_arrow;
    engine.draw_sphere = api_draw_sphere;
    engine.draw_capsule = api_draw_capsule;
    engine.draw_box = api_draw_box;
    engine.draw_grid = api_draw_grid;
    engine.draw_text = api_draw_text;

    GameModule game;
    TuningWatch tuning = {};
    lstrcpynW(tuning.dir, paths.tuning, MAX_PATH);
    TuningForward forward = {&game, &game_memory, {}, 0.0};
    if (game_module_init(&game, paths.exe_dir)) {
        game.exports.on_load(&game_memory, &engine);
    } else {
        LOGE("game.dll could not be loaded; running without gameplay");
    }
    tuning_watch_poll(&tuning, &scratch, true, forward_tuning, &forward);

    XInputPads pads;
    xinput_init(&pads);
    FixedClock clock;
    fixed_clock_init(&clock, TICK_HZ, MAX_TICKS_PER_FRAME);
    RenderFrame* render_frame = arena_push_struct<RenderFrame>(&permanent);

    bool paused = false, step_once = false, load_test = false;
    f64 last_time = now_seconds(), next_poll = last_time + HOT_RELOAD_POLL_SECONDS;
    f64 frame_ms = 0, fps = 0, fps_accum = 0;
    u32 fps_frames = 0;
    u64 tick_index = 0;

    while (!window.quit_requested) {
        win32_window_pump(&window);
        if (window.quit_requested) break;

        // Engine hotkeys (read from the same accumulator the game uses, without consuming it).
        if (input.frame_pressed[VK_ESCAPE]) win32_set_mouse_capture(&window, false);
        if (input.frame_pressed[VK_F11]) win32_toggle_fullscreen(&window);
        if (input.frame_pressed[VK_F2]) renderer_set_vsync(renderer, !renderer->vsync);
        if (input.frame_pressed[VK_F5]) paused = !paused;
        if (input.frame_pressed[VK_F6]) step_once = true;
        if (input.frame_pressed[VK_F8]) load_test = !load_test;
        memset(input.frame_pressed, 0, sizeof(input.frame_pressed));
        if (window.resized) {
            renderer_mark_resized(renderer);
            window.resized = false;
        }
        if (g_dd.font) g_dd.text_scale = (f32)window.dpi / (f32)font_dpi;

        f64 now = now_seconds();
        f64 dt = now - last_time;
        last_time = now;
        frame_ms = dt * 1000.0;
        fps_accum += dt;
        fps_frames += 1;
        if (fps_accum >= 0.5) {
            fps = fps_frames / fps_accum;
            fps_accum = 0;
            fps_frames = 0;
        }

        // Fixed 128 Hz simulation.
        u32 ticks = 0;
        if (!paused) {
            ticks = fixed_clock_advance(&clock, dt);
        } else if (step_once) {
            ticks = 1;
            clock.total_ticks += 1;
        }
        step_once = false;
        for (u32 i = 0; i < ticks; ++i) {
            PadState pad;
            xinput_poll(&pads, now, &pad);
            TickInput tick_input;
            input_take_tick(&input, &pad, ++tick_index, (f32)(1.0 / TICK_HZ), window.mouse_captured, &tick_input);
            if (game.dll) game.exports.tick(&game_memory, &tick_input);
        }

        // Build and render the frame.
        dd_reset(&g_dd);
        f32 hud_bottom = 0;
        draw_engine_hud(&hud_bottom, renderer, &clock, ticks, frame_ms, fps, &game, &forward, paused, load_test, now,
                        &renderer->mem);
        memset(render_frame, 0, sizeof(RenderFrame));
        render_frame->camera_rot = quat_identity();
        render_frame->fov_x_deg = 90;
        render_frame->near_z = 0.1f;
        if (game.dll) {
            FrameInput fi = {};
            fi.alpha = paused ? 1.0f : fixed_clock_alpha(&clock);
            fi.frame_dt = (f32)dt;
            fi.screen_width = (f32)renderer->extent.width;
            fi.screen_height = (f32)renderer->extent.height;
            fi.text_line_height = dd_line_height(&g_dd);
            fi.hud_top = hud_bottom;
            fi.reload_count = game.reload_count;
            fi.paused = paused ? 1 : 0;
            fi.mouse_captured = window.mouse_captured ? 1 : 0;
            game.exports.frame(&game_memory, &fi, render_frame);
        }
        renderer_draw_frame(renderer, render_frame, &g_dd, window.width, window.height);
        if (window.width == 0 || window.height == 0) Sleep(10);  // minimised
        if (load_test) Sleep(60);                                 // simulate a heavy frame

        // Hot reload checks.
        if (now >= next_poll) {
            next_poll = now + HOT_RELOAD_POLL_SECONDS;
            if (game_module_check_reload(&game)) {
                game.exports.on_load(&game_memory, &engine);
                tuning_watch_poll(&tuning, &scratch, true, forward_tuning, &forward);
            }
            tuning_watch_poll(&tuning, &scratch, false, forward_tuning, &forward);
            renderer_check_shader_reload(renderer);
        }
    }

    LOGI("Shutting down");
    renderer_shutdown(renderer);
    game_module_unload(&game);
    win32_window_destroy(&window);
    if (test_thread) {
        WaitForSingleObject(test_thread, 5000);
        CloseHandle(test_thread);
    }
    VirtualFree(block, 0, MEM_RELEASE);
    timeEndPeriod(1);
    LOGI("Clean shutdown (warnings %u, errors %u)", g_log.warnings, g_log.errors);
    log_close();
    return 0;
}
