// apoapsis.exe unity build: Win32 entry point and the frame loop.
//
// Frame loop (handoff "Frame loop"):
//   1. Pump Win32 messages (Raw Input, keys) into the input accumulator.
//   2. Run fixed ticks (1000 Hz by default, tuning/engine.cfg); each tick samples input once and calls game.dll.
//   3. Render the scene interpolated between the last two tick states.
//   4. Hand this frame's listener and sound emitters to the audio mixer thread (code/audio).
//   5. Present, then check for a new game.dll, changed tuning files and changed shaders.
//
// Every launch also runs the headless test suite on a background thread and shows the result
// in the HUD. `apoapsis.exe --test` runs the same suite without a window and sets the exit code.

#include "platform/win32_include.h"
#include <shlobj.h>  // SHGetKnownFolderPath (save data)

#include <algorithm>

#include "core/core_cfg.cpp"
#include "core/core_log.cpp"
#include "core/core_test.cpp"
#include "core/core_json.cpp"
#include "platform/win32_files.cpp"
#include "platform/win32_platform.cpp"
#include "render/debug_draw.cpp"
#include "render/font_atlas.cpp"
#include "render/gpu_alloc.cpp"
#include "render/vk_memory.cpp"
#include "core/mesh_gen.h"
#include "render/vk_renderer.cpp"
#include "audio/audio.cpp"

#include "core/core_tests.cpp"
#include "platform/platform_tests.cpp"
#include "render/render_tests.cpp"
#include "game/game_tests.cpp"
#include "audio/audio_tests.cpp"

#include "platform/fixed_clock.h"

#ifndef APO_BUILD_CONFIG
#define APO_BUILD_CONFIG "?"
#endif

// Engine settings from tuning/engine.cfg (hot reloaded). The values here are only fallbacks.
struct EngineTuning {
    f32 tick_hz;         // fixed simulation rate
    f32 max_catchup_ms;  // most simulated time one frame may run; the rest is dropped (no spiral of death)
    f32 tearless;        // 0 = TEARING (ultra pacing), 1 = TEARLESS (latent sync)
    f32 latent_safety_us;
    f32 tear_line_offset_us;
    bool changed;
};
static EngineTuning g_engine_tuning = {1000.0f, 50.0f, 0.0f, 100.0f, 0.0f, false};
static Audio* g_audio;  // null when there is no audio (the mixer thread retries a missing device itself)
static AudioTuning g_audio_tuning;  // as last applied (audio.cfg, then the settings menu's volume)

static u32 max_ticks_for(const EngineTuning& t) {
    f64 n = (f64)t.max_catchup_ms * 0.001 * (f64)t.tick_hz;
    return n < 1.0 ? 1u : (u32)n;
}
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
    HANDLE file;         // this session's log: logs\session_YYYY-MM-DD_HH-MM-SS.log
    HANDLE latest;       // the same lines, in logs\latest.log
    wchar_t dir[MAX_PATH];
    wchar_t session_name[64];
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
    // Written straight to the OS (no user-space buffering), so nothing is lost on a crash.
    if (g_log.file != INVALID_HANDLE_VALUE && g_log.file) {
        DWORD written;
        WriteFile(g_log.file, line, n, &written, nullptr);
    }
    if (g_log.latest != INVALID_HANDLE_VALUE && g_log.latest) {
        DWORD written;
        WriteFile(g_log.latest, line, n, &written, nullptr);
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

#define LOG_KEEP_SESSIONS 30

static HANDLE open_log_file(const wchar_t* path) {
    return CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}

// Deletes the oldest session logs (and their crash dumps) beyond LOG_KEEP_SESSIONS.
static void prune_old_sessions(const wchar_t* dir) {
    wchar_t pattern[MAX_PATH];
    wsprintfW(pattern, L"%s\\session_*.log", dir);
    wchar_t names[256][64];
    u32 count = 0;
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (count < 256 && lstrlenW(fd.cFileName) < 64) lstrcpynW(names[count++], fd.cFileName, 64);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    if (count <= LOG_KEEP_SESSIONS) return;
    // Names embed the timestamp, so sorting by name sorts by age.
    for (u32 i = 1; i < count; ++i)
        for (u32 j = i; j > 0 && lstrcmpW(names[j - 1], names[j]) > 0; --j) {
            wchar_t tmp[64];
            lstrcpynW(tmp, names[j], 64);
            lstrcpynW(names[j], names[j - 1], 64);
            lstrcpynW(names[j - 1], tmp, 64);
        }
    for (u32 i = 0; i + LOG_KEEP_SESSIONS < count; ++i) {
        wchar_t path[MAX_PATH];
        wsprintfW(path, L"%s\\%s", dir, names[i]);
        DeleteFileW(path);
        lstrcpyW(path + lstrlenW(path) - 4, L".dmp");  // session_X.log -> session_X.dmp
        DeleteFileW(path);
    }
}

// session false is used by --test runs, which only write logs\headless_tests.log.
static void log_open(const wchar_t* dir, bool session) {
    InitializeSRWLock(&g_log.lock);
    CreateDirectoryW(dir, nullptr);
    lstrcpynW(g_log.dir, dir, MAX_PATH);
    wchar_t path[MAX_PATH];
    if (session) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wsprintfW(g_log.session_name, L"session_%04u-%02u-%02u_%02u-%02u-%02u", st.wYear, st.wMonth, st.wDay, st.wHour,
                  st.wMinute, st.wSecond);
        wsprintfW(path, L"%s\\%s.log", dir, g_log.session_name);
        g_log.file = open_log_file(path);
        wsprintfW(path, L"%s\\latest.log", dir);
        g_log.latest = open_log_file(path);
        prune_old_sessions(dir);
    } else {
        wsprintfW(path, L"%s\\headless_tests.log", dir);
        g_log.file = open_log_file(path);
    }
    log_set_sink(engine_log_sink);
    core_set_assert_handler(engine_assert_handler);
}

static void log_close() {
    AcquireSRWLockExclusive(&g_log.lock);
    if (g_log.file && g_log.file != INVALID_HANDLE_VALUE) CloseHandle(g_log.file);
    if (g_log.latest && g_log.latest != INVALID_HANDLE_VALUE) CloseHandle(g_log.latest);
    g_log.file = nullptr;
    g_log.latest = nullptr;
    ReleaseSRWLockExclusive(&g_log.lock);
}

#include "platform/win32_diagnostics.cpp"
#include "platform/win32_pacing.cpp"
#include "platform/win32_live.cpp"

static FramePacer g_pacer;

static void pacer_apply_tuning(const EngineTuning& t) {
    PresentSync mode = t.tearless >= 0.5f ? SYNC_TEARLESS : SYNC_TEARING;
    if (mode != g_pacer.mode) pacer_reset(&g_pacer);
    g_pacer.mode = mode;
    g_pacer.latent_safety = (f64)t.latent_safety_us * 1e-6;
    g_pacer.tear_offset = (f64)t.tear_line_offset_us * 1e-6;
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
    {g_game_tests, ARRAY_COUNT(g_game_tests)},
    {g_audio_tests, ARRAY_COUNT(g_audio_tests)},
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

// Replay files live in <root>\replays\. Names are plain file names from game.dll.
static wchar_t g_replay_dir[MAX_PATH];
// Save data and settings live in %LOCALAPPDATA%\Apoapsis\ (handoff "Persistence").
static wchar_t g_save_dir[MAX_PATH];

static bool file_in(const wchar_t* dir, const char* name, wchar_t* out) {
    if (!dir[0] || !name || !name[0] || strlen(name) > 64) return false;
    for (const char* c = name; *c; ++c)
        if (*c == '\\' || *c == '/' || *c == ':' || (c[0] == '.' && c[1] == '.')) return false;
    wsprintfW(out, L"%s\\%S", dir, name);
    return true;
}

static bool write_parts(const wchar_t* dir, const char* name, const void* const* parts, const u64* sizes, u32 count) {
    wchar_t path[MAX_PATH], tmp[MAX_PATH];
    if (!file_in(dir, name, path)) return false;
    CreateDirectoryW(dir, nullptr);
    wsprintfW(tmp, L"%s.tmp", path);
    HANDLE h = CreateFileW(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        LOGW("could not create %ls (error %lu)", tmp, GetLastError());
        return false;
    }
    bool ok = true;
    for (u32 i = 0; i < count && ok; ++i) {
        const u8* p = (const u8*)parts[i];
        u64 left = sizes[i];
        while (left && ok) {
            DWORD chunk = left > 0x40000000ull ? 0x40000000u : (DWORD)left, written = 0;
            ok = WriteFile(h, p, chunk, &written, nullptr) && written == chunk;
            p += chunk;
            left -= chunk;
        }
    }
    CloseHandle(h);
    if (ok) ok = MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING) != 0;
    if (!ok) {
        LOGW("could not write %ls (error %lu)", path, GetLastError());
        DeleteFileW(tmp);
    }
    return ok;
}

// Baked assets under <root>\assets\ (read-only). Subfolders allowed, ".." and drive letters not.
static wchar_t g_asset_dir[MAX_PATH];
static Renderer* g_renderer;

static u64 api_read_asset(const char* path, void* dst, u64 capacity) {
    if (!path || !path[0] || strlen(path) > 120 || strstr(path, "..") || strchr(path, ':')) return 0;
    wchar_t full[MAX_PATH];
    wsprintfW(full, L"%s\\%S", g_asset_dir, path);
    for (wchar_t* c = full; *c; ++c)
        if (*c == L'/') *c = L'\\';
    HANDLE h = CreateFileW(full, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size;
    u64 total = 0;
    if (GetFileSizeEx(h, &size) && (u64)size.QuadPart <= capacity) {
        bool ok = true;
        while (ok && total < (u64)size.QuadPart) {
            u64 left = (u64)size.QuadPart - total;
            DWORD chunk = left > 0x40000000ull ? 0x40000000u : (DWORD)left, got = 0;
            ok = ReadFile(h, (u8*)dst + total, chunk, &got, nullptr) && got > 0;
            total += got;
        }
        if (!ok) total = 0;
    }
    CloseHandle(h);
    return total;
}

static u64 api_asset_time(const char* path) {
    if (!path || !path[0] || strlen(path) > 120 || strstr(path, "..") || strchr(path, ':')) return 0;
    wchar_t full[MAX_PATH];
    wsprintfW(full, L"%s\\%S", g_asset_dir, path);
    for (wchar_t* c = full; *c; ++c)
        if (*c == L'/') *c = L'\\';
    u64 t = 0;
    return win32_file_time(full, &t) ? t : 0;
}

// Live level editing: when a .glb in assets_src\levels is newer than its .pak, run bake.exe in the
// background (no window). The game sees the new .pak through asset_time and reloads the level.
struct AutoBake {
    wchar_t src_dir[MAX_PATH], dst_dir[MAX_PATH], baker[MAX_PATH];
    HANDLE process;
    f64 started;
};
static AutoBake g_autobake;

static void autobake_poll(f64 now) {
    AutoBake* b = &g_autobake;
    if (b->process) {
        if (WaitForSingleObject(b->process, 0) != WAIT_OBJECT_0) return;
        DWORD code = 1;
        GetExitCodeProcess(b->process, &code);
        CloseHandle(b->process);
        b->process = nullptr;
        if (code == 0) LOGI("auto-bake: levels re-baked in %.0f ms", (now - b->started) * 1000.0);
        else LOGW("auto-bake: bake.exe reported problems (exit %lu); run build.bat assets to see them", code);
        return;
    }
    if (!win32_file_exists(b->baker)) return;
    wchar_t pattern[MAX_PATH];
    wsprintfW(pattern, L"%s\\*.glb", b->src_dir);
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    bool stale = false;
    do {
        wchar_t src[MAX_PATH], dst[MAX_PATH];
        wsprintfW(src, L"%s\\%s", b->src_dir, fd.cFileName);
        wsprintfW(dst, L"%s\\%s", b->dst_dir, fd.cFileName);
        lstrcpyW(dst + lstrlenW(dst) - 4, L".pak");
        u64 ts = 0, td = 0;
        if (win32_file_time(src, &ts) && (!win32_file_time(dst, &td) || ts > td)) stale = true;
    } while (!stale && FindNextFileW(find, &fd));
    FindClose(find);
    if (!stale) return;
    wchar_t cmd[3 * MAX_PATH + 16];
    wsprintfW(cmd, L"\"%s\" \"%s\" \"%s\"", b->baker, b->src_dir, b->dst_dir);
    STARTUPINFOW si = {sizeof(si)};
    PROCESS_INFORMATION pi = {};
    CreateDirectoryW(b->dst_dir, nullptr);
    if (CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        b->process = pi.hProcess;
        b->started = now;
        LOGI("auto-bake: a level changed in assets_src\\levels; baking");
    }
}

static XInputPads* g_pads;
static void api_rumble(f32 low, f32 high, f32 seconds) {
    if (g_pads) xinput_rumble(g_pads, now_seconds(), low, high, seconds);
}

static u32 api_create_mesh(const char* key, const f32* vertices, u32 vertex_count, const u32* indices, u32 index_count) {
    return g_renderer ? renderer_create_mesh(g_renderer, key, vertices, vertex_count, indices, index_count) : MESH_INVALID;
}

static u64 read_whole(const wchar_t* dir, const char* name, void* dst, u64 capacity) {
    wchar_t path[MAX_PATH];
    if (!file_in(dir, name, path)) return 0;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return 0;
    LARGE_INTEGER size;
    u64 total = 0;
    if (GetFileSizeEx(h, &size) && (u64)size.QuadPart <= capacity) {
        bool ok = true;
        while (ok && total < (u64)size.QuadPart) {
            u64 left = (u64)size.QuadPart - total;
            DWORD chunk = left > 0x40000000ull ? 0x40000000u : (DWORD)left, got = 0;
            ok = ReadFile(h, (u8*)dst + total, chunk, &got, nullptr) && got > 0;
            total += got;
        }
        if (!ok) total = 0;
    }
    CloseHandle(h);
    return total;
}

static bool api_write_file(const char* name, const void* const* parts, const u64* sizes, u32 count) {
    return write_parts(g_replay_dir, name, parts, sizes, count);
}
static u64 api_read_file(const char* name, void* dst, u64 capacity) { return read_whole(g_replay_dir, name, dst, capacity); }
static bool api_write_save(const char* name, const void* const* parts, const u64* sizes, u32 count) {
    return write_parts(g_save_dir, name, parts, sizes, count);
}
static u64 api_read_save(const char* name, void* dst, u64 capacity) { return read_whole(g_save_dir, name, dst, capacity); }
static void api_draw_rect(f32 x, f32 y, f32 w, f32 h, vec4 c) { dd_rect(&g_dd, x, y, w, h, c); }
static void api_draw_text_scaled(f32 x, f32 y, f32 s, vec4 c, const char* t) { dd_text_scaled(&g_dd, x, y, s, c, t); }

// %LOCALAPPDATA%\Apoapsis (created on first save).
static void find_save_dir() {
    PWSTR base = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &base)) && base) {
        wsprintfW(g_save_dir, L"%s\\Apoapsis", base);
        LOGI("save data: %ls", g_save_dir);
    } else {
        LOGW("save data: %%LOCALAPPDATA%% not found; saving is off");
    }
    if (base) CoTaskMemFree(base);
}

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

// Moves raw mouse motion into the input accumulator (where the next tick will consume it) and
// remembers when the oldest not-yet-displayed report arrived, for the latency stats.
static void take_raw_mouse(RawMouse* m, InputAccum* input, i64* oldest_pending) {
    f32 dx, dy, wheel;
    i64 first_at;
    if (!raw_mouse_take(m, &dx, &dy, &wheel, &first_at)) return;
    input_mouse_delta(input, dx, dy);
    input->mouse_wheel += wheel;
    if (first_at && (*oldest_pending == 0 || first_at < *oldest_pending)) *oldest_pending = first_at;
}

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
    if (strcmp(file, "engine.cfg") == 0) {
        EngineTuning t = g_engine_tuning;
        CfgBinding b[] = {{"tick_hz", &t.tick_hz},
                          {"max_catchup_ms", &t.max_catchup_ms},
                          {"tearless", &t.tearless},
                          {"latent_safety_us", &t.latent_safety_us},
                          {"tear_line_offset_us", &t.tear_line_offset_us}};
        CfgApplyResult r = cfg_apply(text, length, b, ARRAY_COUNT(b));
        if (r.first_problem[0]) LOGW("tuning engine.cfg: %s", r.first_problem);
        t.tick_hz = clampf(t.tick_hz, 10.0f, 8000.0f);
        t.max_catchup_ms = clampf(t.max_catchup_ms, 1.0f, 250.0f);
        t.changed = t.tick_hz != g_engine_tuning.tick_hz || t.max_catchup_ms != g_engine_tuning.max_catchup_ms;
        g_engine_tuning = t;
        pacer_apply_tuning(t);
        LOGI("tuning engine.cfg: tick %.0f Hz, catch-up limit %.0f ms (%u ticks per frame)", t.tick_hz, t.max_catchup_ms,
             max_ticks_for(t));
        return;  // engine-only file
    }
    if (strcmp(file, "graphics.cfg") == 0) {
        // Quality settings (for integrated GPUs): MSAA, sun shadows, bloom. Apply live.
        f32 msaa = 4, shadows = 1, bloom = 1;
        CfgBinding b[] = {{"msaa", &msaa}, {"shadows", &shadows}, {"bloom", &bloom}};
        CfgApplyResult r = cfg_apply(text, length, b, ARRAY_COUNT(b));
        if (r.first_problem[0]) LOGW("tuning graphics.cfg: %s", r.first_problem);
        if (g_renderer) {
            renderer_set_msaa(g_renderer, (u32)msaa);
            g_renderer->shadows_off = shadows < 0.5f;
            g_renderer->bloom_off = bloom < 0.5f;
        }
        LOGI("tuning graphics.cfg: MSAA %ux, shadows %s, bloom %s", (u32)msaa, shadows >= 0.5f ? "on" : "off", bloom >= 0.5f ? "on" : "off");
        return;  // engine-only file
    }    if (strcmp(file, "audio.cfg") == 0) {
        AudioTuning t = audio_default_tuning();
        CfgBinding b[] = {{"master_volume", &t.master_volume},
                          {"speed_of_sound", &t.speed_of_sound},
                          {"doppler_scale", &t.doppler_scale},
                          {"rolloff_ref_m", &t.rolloff_ref_m},
                          {"max_distance_m", &t.max_distance_m}};
        CfgApplyResult r = cfg_apply(text, length, b, ARRAY_COUNT(b));
        if (r.first_problem[0]) LOGW("tuning audio.cfg: %s", r.first_problem);
        t.master_volume = clampf(t.master_volume, 0.0f, 2.0f);
        t.speed_of_sound = clampf(t.speed_of_sound, 10.0f, 5000.0f);
        t.doppler_scale = clampf(t.doppler_scale, 0.0f, 10.0f);
        t.rolloff_ref_m = clampf(t.rolloff_ref_m, 0.1f, 100.0f);
        t.max_distance_m = clampf(t.max_distance_m, 1.0f, 10000.0f);
        if (g_audio_tuning.master_volume > 0.0f || g_audio_tuning.speed_of_sound > 0.0f) t.master_volume = g_audio_tuning.master_volume;  // the settings menu owns the volume once set
        g_audio_tuning = t;
        audio_set_tuning(g_audio, &t);
        LOGI("tuning audio.cfg: volume %.2f, speed of sound %.0f m/s, doppler x%.2f, rolloff from %.1f m", t.master_volume,
             t.speed_of_sound, t.doppler_scale, t.rolloff_ref_m);
        return;  // engine-only file
    }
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
               APO_BUILD_CONFIG, fps, frame_ms, ticks_this_frame, 1.0 / clock->tick_seconds, fixed_clock_alpha(clock),
               (unsigned long long)clock->dropped_ticks, paused ? "  PAUSED" : "", load_test ? "  LOAD TEST" : "");
    dd_text(&g_dd, x, y, white, line);
    y += lh;
    str_format(line, sizeof(line), "%s  |  %ux MSAA  |  %ux%u  |  GPU memory %.1f / %.1f MB", r->phys_props.deviceName,
               (u32)r->samples, r->extent.width, r->extent.height,
               mem->bytes_used / (1024.0 * 1024.0), mem->bytes_reserved / (1024.0 * 1024.0));
    dd_text(&g_dd, x, y, grey, line);
    y += lh;
    if (g_pacer.mode == SYNC_TEARLESS) {
        if (g_pacer.clock.ok)
            str_format(line, sizeof(line), "Present: %s  |  lead %.2f ms + %.0f us safety  |  %.0f Hz  |  missed blanks %u",
                       pacer_mode_name(&g_pacer), latent_lead(&g_pacer.lead) * 1000.0, g_pacer.latent_safety * 1e6,
                       1.0 / g_pacer.clock.refresh, g_pacer.missed_blanks);
        else
            str_format(line, sizeof(line), "Present: %s  |  scan-line clock unavailable, flipping unsynced",
                       pacer_mode_name(&g_pacer));
    } else {
        str_format(line, sizeof(line), "Present: %s  |  GPU %.3f ms  CPU %.3f ms  margin %.0f us",
                   pacer_mode_name(&g_pacer), g_pacer.ultra.gpu * 1000.0, g_pacer.ultra.cpu * 1000.0,
                   g_pacer.ultra.margin.margin * 1e6);
    }
    dd_text(&g_dd, x, y, grey, line);
    y += lh;

    if (!g_tests.done) {
        dd_text(&g_dd, x, y, yellow, "Tests: running...");
    } else if (g_tests.tests_failed == 0) {
        str_format(line, sizeof(line), "Tests: all %u passed (%u checks, %.1f ms)", g_tests.tests_run, g_tests.checks,
                   g_tests.seconds * 1000.0);
        dd_text(&g_dd, x, y, green, line);
    } else {
        str_format(line, sizeof(line), "Tests: %u of %u FAILED -- see logs\\latest.log", g_tests.tests_failed,
                   g_tests.tests_run);
        dd_text(&g_dd, x, y, red, line);
    }
    y += lh;
    if (r->ts_pool) {
        str_format(line, sizeof(line), "GPU %.2f ms  (shadow %.2f  scene %.2f  post %.2f)  |  budget 6.94 ms for 144 fps  |  meshes %u drawn, %u culled", r->gpu_ms[3], r->gpu_ms[0],
                   r->gpu_ms[1], r->gpu_ms[2], r->drawn_last, r->culled_last);
        dd_text(&g_dd, x, y, r->gpu_ms[3] > 6.94 ? yellow : grey, line);
        y += lh;
    }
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
            "F2 tearing / tearless  F5 pause  F6 step tick  F8 load test  F11/Alt+Enter fullscreen  Esc release mouse");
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

// Brings the window to the front even when Windows' foreground lock would refuse a plain
// SetForegroundWindow (e.g. launched from a shortcut through play.bat): briefly attach our input
// queue to the current foreground window's thread, which makes the request count as its own.
static void take_foreground(HWND hwnd) {
    HWND fg = GetForegroundWindow();
    DWORD me = GetCurrentThreadId();
    DWORD fg_thread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    bool attached = fg_thread && fg_thread != me && AttachThreadInput(fg_thread, me, TRUE);
    ShowWindow(hwnd, SW_SHOW);
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    SetActiveWindow(hwnd);
    SetFocus(hwnd);
    if (attached) AttachThreadInput(fg_thread, me, FALSE);
}

// What the game asked of the engine this frame (menus, settings).
static bool g_hide_engine_hud, g_ui_was_down;
static void apply_game_requests(const RenderFrame* f, Win32Window* window) {
    g_hide_engine_hud = f->hide_engine_hud != 0;
    if (f->menu_open != (window->menu_open ? 1 : 0)) {
        window->menu_open = f->menu_open != 0;
        if (window->menu_open) win32_set_mouse_capture(window, false);
    }
    if (f->capture_mouse && !window->menu_open && window->focused) win32_set_mouse_capture(window, true);
    if (f->toggle_fullscreen) win32_toggle_fullscreen(window);
    if (f->quit) window->quit_requested = true;
    if (g_renderer && f->set_msaa && f->set_msaa != (u8)g_renderer->samples) {
        renderer_set_msaa(g_renderer, f->set_msaa);
        LOGI("graphics: MSAA %ux (settings)", (u32)f->set_msaa);
    }
    if (g_renderer && f->set_shadows >= 0) g_renderer->shadows_off = f->set_shadows == 0;
    if (f->set_tearless >= 0 && (f->set_tearless != 0) != (g_engine_tuning.tearless >= 0.5f)) {
        g_engine_tuning.tearless = f->set_tearless ? 1.0f : 0.0f;
        pacer_apply_tuning(g_engine_tuning);
        LOGI("present: %s (settings)", pacer_mode_name(&g_pacer));
    }
    if (f->set_master_volume >= 0.0f && clampf(f->set_master_volume, 0.0f, 2.0f) != g_audio_tuning.master_volume) {
        if (g_audio_tuning.speed_of_sound <= 0.0f) g_audio_tuning = audio_default_tuning();
        g_audio_tuning.master_volume = clampf(f->set_master_volume, 0.0f, 2.0f);
        audio_set_tuning(g_audio, &g_audio_tuning);
    }
}

// --perf: a 20 s benchmark of the default level for the Definition of Done ("holds frame-time
// budget in the perf test scene"). The camera turns at 60 deg/s so the view sweeps the level;
// the first 2 s are warm-up. Results go to the log and logs\perf.log, then the game quits.
struct PerfRun {
    f32 frames[400000];
    u32 count;
    f64 gpu_sum[4];
    u32 gpu_n;
    bool done;
};
static PerfRun perf_run;
static wchar_t g_perf_log[MAX_PATH];

static void perf_run_frame(PerfRun* p, f64 t, f64 frame_ms, const RenderFrame* rf, InputAccum* input, const Renderer* r, Win32Window* window) {
    if (p->done) return;
    if (rf->look_rad_per_count > 0.0f) input_mouse_delta(input, (f32)(deg_to_rad(60.0f) * frame_ms * 0.001 / rf->look_rad_per_count), 0.0f);
    if (t < 2.0) return;
    if (t < 22.0) {
        if (p->count < ARRAY_COUNT(p->frames)) p->frames[p->count++] = (f32)frame_ms;
        for (u32 k = 0; k < 4; ++k) p->gpu_sum[k] += r->gpu_ms[k];
        p->gpu_n += 1;
        return;
    }
    p->done = true;
    window->quit_requested = true;
    if (!p->count) return;
    std::sort(p->frames, p->frames + p->count);
    f64 sum = 0;
    for (u32 i = 0; i < p->count; ++i) sum += p->frames[i];
    f64 avg = sum / p->count, p50 = p->frames[p->count / 2], p99 = p->frames[(u32)((f64)p->count * 0.99)], worst = p->frames[p->count - 1];
    f64 gpu = p->gpu_n ? p->gpu_sum[3] / p->gpu_n : 0.0;
    char text[1024];
    u32 n = str_format(text, sizeof(text),
                       "Apoapsis perf run (%s, %s): %u frames over 20 s\r\n"
                       "frame ms: avg %.3f  p50 %.3f  p99 %.3f  worst %.3f  (avg %.0f fps)\r\n"
                       "GPU ms:   total %.3f  shadow %.3f  scene %.3f  post %.3f\r\n"
                       "144 fps budget (6.94 ms, p99): %s\r\n"
                       "60 fps budget (16.7 ms, p99):  %s\r\n",
                       APO_BUILD_CONFIG, r->phys_props.deviceName, p->count, avg, p50, p99, worst, 1000.0 / avg, gpu,
                       p->gpu_n ? p->gpu_sum[0] / p->gpu_n : 0.0, p->gpu_n ? p->gpu_sum[1] / p->gpu_n : 0.0,
                       p->gpu_n ? p->gpu_sum[2] / p->gpu_n : 0.0, p99 <= 6.94 ? "PASS" : "FAIL", p99 <= 16.7 ? "PASS" : "FAIL");
    LOGI("%s", text);
    HANDLE h = CreateFileW(g_perf_log, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD w;
        WriteFile(h, text, n, &w, nullptr);
        CloseHandle(h);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmdline, int) {
    QueryPerformanceFrequency(&g_qpc_freq);
    QueryPerformanceCounter(&g_qpc_start);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    Paths paths;
    find_paths(&paths);

    if (cmdline && wcsstr(cmdline, L"--test")) {
        log_open(paths.logs, false);
        int code = run_headless_tests();
        log_close();
        return code;
    }

    // Every launch writes logs\session_<date>_<time>.log and logs\latest.log.
    log_open(paths.logs, true);
    install_crash_handler();
    pacer_reset(&g_pacer);
    pacer_apply_tuning(g_engine_tuning);
    log_system_info(paths.exe_dir, cmdline);
    timeBeginPeriod(1);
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
                    L"Vulkan initialisation failed. A GPU with Vulkan 1.3 is required.\nSee logs\\latest.log for details.",
                    L"Apoapsis", MB_ICONERROR);
        renderer_shutdown(renderer);
        win32_window_destroy(&window);
        return 1;
    }

    window.resized = false;  // the swapchain was just created at the current size
    if (cmdline && wcsstr(cmdline, L"--live")) live_start(paths.root, window.hwnd);
    bool perf_mode = cmdline && wcsstr(cmdline, L"--perf");
    wsprintfW(g_perf_log, L"%s\\perf.log", paths.logs);
    if (perf_mode) LOGI("--perf: 20 s benchmark of the default level, then quit (results in logs\\perf.log)");
    g_audio = audio_init(&permanent);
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
    engine.write_file = api_write_file;
    engine.read_file = api_read_file;
    engine.read_asset = api_read_asset;
    engine.create_mesh = api_create_mesh;
    engine.asset_time = api_asset_time;
    engine.rumble = api_rumble;
    engine.draw_rect = api_draw_rect;
    engine.draw_text_scaled = api_draw_text_scaled;
    engine.write_save = api_write_save;
    engine.read_save = api_read_save;
    find_save_dir();
    wsprintfW(g_autobake.src_dir, L"%s\\assets_src\\levels", paths.root);
    wsprintfW(g_autobake.dst_dir, L"%s\\assets\\levels", paths.root);
    wsprintfW(g_autobake.baker, L"%s\\bake.exe", paths.exe_dir);
    wsprintfW(g_asset_dir, L"%s\\assets", paths.root);
    g_renderer = renderer;
    wsprintfW(g_replay_dir, L"%s\\replays", paths.root);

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

    if (cmdline && wcsstr(cmdline, L"--crash-test")) {
        // Deliberate access violation to check the crash handler writes a stack and a dump.
        LOGW("--crash-test: crashing on purpose");
        volatile int* null_pointer = nullptr;
        *null_pointer = 1;
    }

    XInputPads pads;
    xinput_init(&pads);
    g_pads = &pads;
    FixedClock clock;
    fixed_clock_init(&clock, g_engine_tuning.tick_hz, max_ticks_for(g_engine_tuning));
    g_engine_tuning.changed = false;
    LOGI("simulation: %.0f Hz fixed tick, up to %u ticks per frame", (f64)g_engine_tuning.tick_hz, max_ticks_for(g_engine_tuning));
    RenderFrame* render_frame = arena_push_struct<RenderFrame>(&permanent);

    bool paused = false, step_once = false, load_test = false;
    f64 last_time = now_seconds(), next_poll = last_time + HOT_RELOAD_POLL_SECONDS;
    f64 frame_ms = 0, fps = 0, fps_accum = 0;
    u32 fps_frames = 0;
    u64 tick_index = 0;
    u64 frame_count = 0;
    f64 session_start = last_time;
    PerfWindow perf;
    perf_reset(&perf, last_time, 0);
    const f64 PERF_LOG_SECONDS = 5.0;

    RawMouse raw_mouse;
    raw_mouse_start(&raw_mouse);
    window.raw_mouse = &raw_mouse;
    // Take focus and the mouse at start so the game is playable without a click (owner request).
    // Must come after the raw mouse thread exists, or capture never reaches it and look is dead.
    take_foreground(window.hwnd);
    LOGI("startup focus: %s", GetForegroundWindow() == window.hwnd ? "foreground" : "NOT foreground (Windows refused)");
    win32_set_mouse_capture(&window, true);
    i64 pending_motion_since = 0;  // QPC of the oldest mouse report not yet shown on screen
    bool was_focused = !window.focused;

    while (!window.quit_requested) {
        // 1. Wait for the GPU and acquire an image FIRST: waiting here costs no latency because
        //    nothing has been read yet. Everything after this is on the input-to-screen path.
        if (window.width && window.height) pacer_before_frame(&g_pacer, renderer, window.hwnd);
        f64 begin_start = now_seconds();
        bool drawing = renderer_begin_frame(renderer, window.width, window.height);
        if ((now_seconds() - begin_start) * 1000.0 > perf.begin_max_ms) perf.begin_max_ms = (now_seconds() - begin_start) * 1000.0;
        win32_window_pump(&window);

        // Run the game thread above normal priority while focused (Quark "PRIORITIZE GAME").
        if (window.focused != was_focused) {
            was_focused = window.focused;
            SetPriorityClass(GetCurrentProcess(), window.focused ? ABOVE_NORMAL_PRIORITY_CLASS : NORMAL_PRIORITY_CLASS);
            SetThreadPriority(GetCurrentThread(), window.focused ? THREAD_PRIORITY_HIGHEST : THREAD_PRIORITY_NORMAL);
        }
        // Engine hotkeys (read from the same accumulator the game uses, without consuming it).
        if (input.frame_pressed[VK_ESCAPE]) win32_set_mouse_capture(&window, false);
        if (input.frame_pressed[VK_F11]) win32_toggle_fullscreen(&window);
        if (input.frame_pressed[VK_F2]) {
            g_engine_tuning.tearless = g_engine_tuning.tearless >= 0.5f ? 0.0f : 1.0f;
            pacer_apply_tuning(g_engine_tuning);
            LOGI("present: %s", pacer_mode_name(&g_pacer));
        }
        // Debug keys only while the game shows its debug text (settings: "Debug text and keys"), so
        // a player cannot freeze the game or add 60 ms frames by accident.
        bool debug_keys = !g_hide_engine_hud;
        if (!debug_keys && (paused || load_test)) {
            paused = load_test = false;
            LOGI("debug keys off: simulation running, load test off");
        }
        if (debug_keys && input.frame_pressed[VK_F5]) {
            paused = !paused;
            LOGI("simulation %s at tick %llu", paused ? "paused" : "resumed", (unsigned long long)tick_index);
        }
        if (debug_keys && input.frame_pressed[VK_F6]) {
            step_once = true;
            LOGI("single tick step at tick %llu", (unsigned long long)tick_index);
        }
        if (debug_keys && input.frame_pressed[VK_F8]) {
            load_test = !load_test;
            LOGI("load test %s", load_test ? "on (+60 ms per frame)" : "off");
        }
        bool ui_clicked = input.frame_pressed[VK_LBUTTON] != 0 || (window.menu_open && GetAsyncKeyState(VK_LBUTTON) < 0 && !g_ui_was_down);
        g_ui_was_down = GetAsyncKeyState(VK_LBUTTON) < 0;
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

        // Mouse motion so far goes to the next tick.
        take_raw_mouse(&raw_mouse, &input, &pending_motion_since);
        if (perf_mode) perf_run_frame(&perf_run, now - session_start, frame_ms, render_frame, &input, renderer, &window);

        // Fixed-rate simulation. A changed engine.cfg restarts the clock at the new rate.
        if (g_engine_tuning.changed) {
            g_engine_tuning.changed = false;
            u64 total = clock.total_ticks, dropped = clock.dropped_ticks;
            fixed_clock_init(&clock, g_engine_tuning.tick_hz, max_ticks_for(g_engine_tuning));
            clock.total_ticks = total;
            clock.dropped_ticks = dropped;
        }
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
            input_take_tick(&input, &pad, ++tick_index, (f32)clock.tick_seconds, window.mouse_captured, &tick_input);
            if (game.dll) game.exports.tick(&game_memory, &tick_input);
        }

        // Build and render the frame.
        dd_reset(&g_dd);
        f32 hud_bottom = 0;
        if (!g_hide_engine_hud)
            draw_engine_hud(&hud_bottom, renderer, &clock, ticks, frame_ms, fps, &game, &forward, paused, load_test, now,
                            &renderer->mem);
        memset(render_frame, 0, sizeof(RenderFrame));
        render_frame->camera_rot = quat_identity();
        render_frame->camera_basis = quat_identity();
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
            POINT cursor;
            if (GetCursorPos(&cursor) && ScreenToClient(window.hwnd, &cursor)) {
                fi.mouse_x = (f32)cursor.x;
                fi.mouse_y = (f32)cursor.y;
            }
            fi.mouse_down = GetAsyncKeyState(VK_LBUTTON) < 0 && window.focused ? 1 : 0;
            fi.mouse_clicked = ui_clicked && window.focused && !window.mouse_captured ? 1 : 0;
            fi.tearless = g_engine_tuning.tearless >= 0.5f ? 1 : 0;
            fi.fullscreen = window.fullscreen ? 1 : 0;
            fi.msaa = g_renderer ? (u8)g_renderer->samples : 4;
            fi.shadows = g_renderer && g_renderer->shadows_off ? 0 : 1;
            render_frame->set_shadows = -1;
            fi.master_volume = g_audio_tuning.speed_of_sound > 0.0f ? g_audio_tuning.master_volume : 1.0f;
            render_frame->set_tearless = -1;
            render_frame->set_master_volume = -1.0f;
            game.exports.frame(&game_memory, &fi, render_frame);
            apply_game_requests(render_frame, &window);
        }
        // 2. CPU late latch: read the mouse once more, as late as possible, and aim the camera with
        //    everything that arrived since the latest tick. The counts stay queued for the next
        //    tick, so the simulation sees exactly the same motion one tick later.
        take_raw_mouse(&raw_mouse, &input, &pending_motion_since);
        LARGE_INTEGER latch_qpc;
        QueryPerformanceCounter(&latch_qpc);
        f32 yaw = render_frame->camera_yaw, pitch = render_frame->camera_pitch;
        if (render_frame->look_rad_per_count > 0.0f && window.mouse_captured) {
            yaw -= input.mouse_dx * render_frame->look_rad_per_count;
            f32 sign = render_frame->look_pitch_sign < 0.0f ? -1.0f : 1.0f;
            pitch = clampf(pitch - sign * input.mouse_dy * render_frame->look_rad_per_count, -render_frame->pitch_limit_rad,
                           render_frame->pitch_limit_rad);
        }
        if (game.dll)
            render_frame->camera_rot = quat_normalize(render_frame->camera_basis * quat_axis_angle(V3(0, 1, 0), yaw) *
                                                      quat_axis_angle(V3(1, 0, 0), pitch));
        // 3. Audio: the listener is the camera with its full late-latched orientation, so when
        //    gravity turns the player over, left and right and above and below turn with them.
        if (g_audio) {
            static AudioScene scene;  // game thread only
            scene.listener_pos = render_frame->camera_pos;
            scene.listener_rot = render_frame->camera_rot;
            scene.listener_vel = render_frame->listener_vel;
            scene.emitter_count = !game.dll ? 0u
                                 : render_frame->emitter_count < RENDER_MAX_EMITTERS ? render_frame->emitter_count
                                                                                      : RENDER_MAX_EMITTERS;
            memcpy(scene.emitters, render_frame->emitters, sizeof(SoundEmitter) * scene.emitter_count);
            audio_submit(g_audio, &scene);
        }
        if (drawing && pending_motion_since) {
            perf_motion(&perf, (f64)(latch_qpc.QuadPart - pending_motion_since) * 1000.0 / (f64)g_qpc_freq.QuadPart);
            pending_motion_since = 0;
        }
        live_before_draw(renderer, render_frame, (f32)fps, now, drawing);
        if (drawing) renderer_draw_frame(renderer, render_frame, &g_dd);
        live_after_draw(renderer);
        if (drawing) {
            LARGE_INTEGER submitted;
            QueryPerformanceCounter(&submitted);
            perf_submit(&perf, (f64)(submitted.QuadPart - latch_qpc.QuadPart) * 1000.0 / (f64)g_qpc_freq.QuadPart);
            pacer_after_submit(&g_pacer, renderer);
        }
        if (window.width == 0 || window.height == 0) Sleep(10);  // minimised
        if (load_test) Sleep(60);                                 // simulate a heavy frame
        frame_count += 1;

        // Performance summary every few seconds.
        perf_frame(&perf, frame_ms, ticks);
        if (now - perf.start >= PERF_LOG_SECONDS) {
            f64 span = now - perf.start;
            LOGI("perf: %.0f fps avg | frame ms avg %.3f min %.3f max %.3f | hitches >8ms %u >16ms %u >33ms %u | "
                 "ticks %u (%.1f/s) dropped %llu | %s (ultra gpu %.3f cpu %.3f margin %.0fus; latent lead %.3f ms, missed %u, unsynced %u, max read->submit %.3f submit->gpu done %.3f, begin max %.3f ms) | gpu mem %.1f/%.1f MB | "
                 "debug lines %u text verts %u%s | input: oldest new motion at latch avg %.3f ms max %.3f ms (%u frames), latch to present call avg %.3f ms",
                 perf.frames / span, perf.sum_ms / (perf.frames ? perf.frames : 1), perf.min_ms, perf.max_ms,
                 perf.over_8ms, perf.over_16ms, perf.over_33ms, perf.ticks, perf.ticks / span,
                 (unsigned long long)(clock.dropped_ticks - perf.dropped_at_start),
                 pacer_mode_name(&g_pacer), g_pacer.ultra.gpu * 1000.0, g_pacer.ultra.cpu * 1000.0,
                 g_pacer.ultra.margin.margin * 1e6, latent_lead(&g_pacer.lead) * 1000.0, g_pacer.missed_blanks,
                 g_pacer.unsynced_frames, g_pacer.max_read_to_submit * 1000.0, g_pacer.max_submit_to_done * 1000.0,
                 perf.begin_max_ms,
                 renderer->mem.bytes_used / (1024.0 * 1024.0), renderer->mem.bytes_reserved / (1024.0 * 1024.0),
                 g_dd.line_count, g_dd.text_count, g_dd.dropped ? " (debug draw OVERFLOW)" : "",
                 perf.motion_frames ? perf.motion_sum_ms / perf.motion_frames : 0.0, perf.motion_max_ms, perf.motion_frames,
                 perf.frames ? perf.submit_sum_ms / perf.frames : 0.0);
            char audio_line[160];
            audio_status(g_audio, audio_line, sizeof(audio_line));
            LOGI("%s", audio_line);
            if (renderer->ts_pool)
                LOGI("gpu: %.3f ms (shadow %.3f, scene %.3f, post %.3f)", renderer->gpu_ms[3], renderer->gpu_ms[0], renderer->gpu_ms[1],
                     renderer->gpu_ms[2]);
            perf_reset(&perf, now, clock.dropped_ticks);
            g_pacer.max_read_to_submit = g_pacer.max_submit_to_done = 0.0;
        }

        // Hot reload checks.
        if (now >= next_poll) {
            next_poll = now + HOT_RELOAD_POLL_SECONDS;
            if (game_module_check_reload(&game)) {
                game.exports.on_load(&game_memory, &engine);
                tuning_watch_poll(&tuning, &scratch, true, forward_tuning, &forward);
            }
            tuning_watch_poll(&tuning, &scratch, false, forward_tuning, &forward);
            autobake_poll(now);
            renderer_check_shader_reload(renderer);
        }
    }

    LOGI("Shutting down (window closed after %.1f s, %llu frames, %llu ticks)", now_seconds() - session_start,
         (unsigned long long)frame_count, (unsigned long long)tick_index);
    raw_mouse_stop(&raw_mouse);
    live_stop();
    audio_shutdown(g_audio);
    g_audio = nullptr;
    scanline_close(&g_pacer.clock);
    if (g_wait_timer) CloseHandle(g_wait_timer);
    window.raw_mouse = nullptr;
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
