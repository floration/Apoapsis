// Session diagnostics for the logs: system description at startup, periodic performance
// summaries, and a crash handler that logs a symbolised call stack and writes a minidump.
// Included into win32_main.cpp after the logging code.

#include <dbghelp.h>

#ifndef APO_GIT_HASH
#define APO_GIT_HASH "unknown"
#endif

// ---------------------------------------------------------------------------------------------
// System description

typedef LONG(WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*);

static void log_system_info(const wchar_t* exe_dir, const wchar_t* cmdline) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    LOGI("=== Apoapsis session %ls ===", g_log.session_name);
    LOGI("build: %s, commit %s, compiled %s %s", APO_BUILD_CONFIG, APO_GIT_HASH, __DATE__, __TIME__);
    LOGI("exe dir: %ls  command line: %ls", exe_dir, cmdline && cmdline[0] ? cmdline : L"(none)");
    LOGI("local time: %04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);

    OSVERSIONINFOW os = {sizeof(os)};
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    RtlGetVersionFn get_version = ntdll ? (RtlGetVersionFn)(void*)GetProcAddress(ntdll, "RtlGetVersion") : nullptr;
    if (get_version && get_version(&os) == 0)
        LOGI("os: Windows %lu.%lu build %lu", os.dwMajorVersion, os.dwMinorVersion, os.dwBuildNumber);

    wchar_t cpu[128] = L"?";
    DWORD cpu_size = sizeof(cpu);
    HKEY key;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_READ, &key) ==
        ERROR_SUCCESS) {
        RegQueryValueExW(key, L"ProcessorNameString", nullptr, nullptr, (LPBYTE)cpu, &cpu_size);
        RegCloseKey(key);
    }
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    MEMORYSTATUSEX mem = {sizeof(mem)};
    GlobalMemoryStatusEx(&mem);
    LOGI("cpu: %ls (%lu logical cores)  ram: %.1f GB (%.1f GB free)", cpu, si.dwNumberOfProcessors,
         mem.ullTotalPhys / (1024.0 * 1024.0 * 1024.0), mem.ullAvailPhys / (1024.0 * 1024.0 * 1024.0));

    DISPLAY_DEVICEW dd = {sizeof(dd)};
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &dd, 0); ++i) {
        if (dd.StateFlags & DISPLAY_DEVICE_ACTIVE) {
            DEVMODEW dm = {};
            dm.dmSize = sizeof(dm);
            if (EnumDisplaySettingsW(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm))
                LOGI("display %ls: %lux%lu @ %lu Hz%s", dd.DeviceName, dm.dmPelsWidth, dm.dmPelsHeight,
                     dm.dmDisplayFrequency, (dd.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE) ? " (primary)" : "");
        }
        dd.cb = sizeof(dd);
    }
}

// ---------------------------------------------------------------------------------------------
// Periodic performance summary

struct PerfWindow {
    f64 start;
    u32 frames;
    f64 sum_ms, min_ms, max_ms;
    u32 over_8ms, over_16ms, over_33ms;  // hitches
    u32 ticks;
    u64 dropped_at_start;
    f64 motion_sum_ms, motion_max_ms;  // age of the oldest new mouse report when the aim was latched
    u32 motion_frames;
    f64 submit_sum_ms;                  // latch -> vkQueuePresentKHR returned
    f64 begin_max_ms;                   // longest GPU-fence + acquire wait
};

static void perf_reset(PerfWindow* p, f64 now, u64 dropped) {
    memset(p, 0, sizeof(*p));
    p->start = now;
    p->min_ms = 1e9;
    p->dropped_at_start = dropped;
}

static void perf_motion(PerfWindow* p, f64 age_ms) {
    p->motion_sum_ms += age_ms;
    if (age_ms > p->motion_max_ms) p->motion_max_ms = age_ms;
    p->motion_frames += 1;
}

static void perf_submit(PerfWindow* p, f64 ms) { p->submit_sum_ms += ms; }

static void perf_frame(PerfWindow* p, f64 frame_ms, u32 ticks) {
    p->frames += 1;
    p->sum_ms += frame_ms;
    if (frame_ms < p->min_ms) p->min_ms = frame_ms;
    if (frame_ms > p->max_ms) p->max_ms = frame_ms;
    if (frame_ms > 8.0) p->over_8ms += 1;
    if (frame_ms > 16.7) p->over_16ms += 1;
    if (frame_ms > 33.3) p->over_33ms += 1;
    p->ticks += ticks;
}

// ---------------------------------------------------------------------------------------------
// Crash handler

static LONG WINAPI crash_filter(EXCEPTION_POINTERS* ep) {
    static volatile long entered = 0;
    if (InterlockedExchange(&entered, 1)) return EXCEPTION_EXECUTE_HANDLER;  // crash while handling a crash

    DWORD code = ep->ExceptionRecord->ExceptionCode;
    void* address = ep->ExceptionRecord->ExceptionAddress;
    LOGE("=== CRASH: exception 0x%08lX at %p (thread %lu) ===", code, address, GetCurrentThreadId());
    if (code == EXCEPTION_ACCESS_VIOLATION && ep->ExceptionRecord->NumberParameters >= 2)
        LOGE("access violation %s address %p", ep->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
             (void*)ep->ExceptionRecord->ExceptionInformation[1]);

    // Symbolised stack walk. PDBs sit next to the exe and game.dll, so names and lines resolve.
    HANDLE process = GetCurrentProcess();
    HANDLE thread = GetCurrentThread();
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
    SymInitializeW(process, nullptr, TRUE);
    CONTEXT ctx = *ep->ContextRecord;
    STACKFRAME64 frame = {};
    frame.AddrPC.Offset = ctx.Rip;
    frame.AddrPC.Mode = AddrModeFlat;
    frame.AddrFrame.Offset = ctx.Rbp;
    frame.AddrFrame.Mode = AddrModeFlat;
    frame.AddrStack.Offset = ctx.Rsp;
    frame.AddrStack.Mode = AddrModeFlat;
    for (int i = 0; i < 48; ++i) {
        if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, thread, &frame, &ctx, nullptr, SymFunctionTableAccess64,
                         SymGetModuleBase64, nullptr) ||
            frame.AddrPC.Offset == 0)
            break;
        DWORD64 pc = frame.AddrPC.Offset;
        alignas(SYMBOL_INFO) char sym_buf[sizeof(SYMBOL_INFO) + 256];
        SYMBOL_INFO* sym = (SYMBOL_INFO*)sym_buf;
        sym->SizeOfStruct = sizeof(SYMBOL_INFO);
        sym->MaxNameLen = 255;
        DWORD64 disp = 0;
        const char* name = SymFromAddr(process, pc, &disp, sym) ? sym->Name : "?";
        IMAGEHLP_LINE64 line = {sizeof(line)};
        DWORD line_disp = 0;
        char module[MAX_PATH] = "?";
        HMODULE mod = nullptr;
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCSTR)pc, &mod)) {
            char full[MAX_PATH];
            GetModuleFileNameA(mod, full, MAX_PATH);
            const char* base = full;
            for (const char* c = full; *c; ++c)
                if (*c == '\\') base = c + 1;
            str_format(module, sizeof(module), "%s+0x%llx", base, (unsigned long long)(pc - (DWORD64)mod));
        }
        if (SymGetLineFromAddr64(process, pc, &line_disp, &line))
            LOGE("  #%02d %s  %s  (%s:%lu)", i, module, name, line.FileName, line.LineNumber);
        else
            LOGE("  #%02d %s  %s", i, module, name);
    }

    // Minidump next to the session log, for a debugger.
    wchar_t dump_path[MAX_PATH];
    wsprintfW(dump_path, L"%s\\%s.dmp", g_log.dir, g_log.session_name);
    HANDLE dump = CreateFileW(dump_path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION info = {GetCurrentThreadId(), ep, FALSE};
        BOOL ok = MiniDumpWriteDump(process, GetCurrentProcessId(), dump,
                                    (MINIDUMP_TYPE)(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo),
                                    &info, nullptr, nullptr);
        CloseHandle(dump);
        LOGE("minidump %s: %ls", ok ? "written" : "FAILED", dump_path);
    }
    LOGE("=== process terminated by crash ===");
    log_close();
    return EXCEPTION_EXECUTE_HANDLER;
}

static void install_crash_handler() {
    SetUnhandledExceptionFilter(crash_filter);
    // Don't let the CRT swallow these into a silent exit.
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
}
