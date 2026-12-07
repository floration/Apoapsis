#include <cstring>

#include "core/core_log.h"
#include "platform/win32_files.h"
#include "platform/win32_platform.h"

static Win32Window* g_window;  // the WndProc needs to reach the one window

// ---------------------------------------------------------------------------------------------
// Window (T-001)

void win32_set_mouse_capture(Win32Window* w, bool capture) {
    // Always tell the raw mouse thread, even if nothing changed here (it may have started later).
    if (w->raw_mouse) InterlockedExchange(&w->raw_mouse->capture, capture ? 1 : 0);
    if (capture == w->mouse_captured) return;
    w->mouse_captured = capture;
    LOGI("input: mouse %s", capture ? "captured" : "released");
    if (w->raw_mouse) InterlockedExchange(&w->raw_mouse->capture, capture ? 1 : 0);
    if (capture) {
        RECT rc;
        GetClientRect(w->hwnd, &rc);
        MapWindowPoints(w->hwnd, nullptr, (POINT*)&rc, 2);
        ClipCursor(&rc);
        while (ShowCursor(FALSE) >= 0) {
        }
    } else {
        ClipCursor(nullptr);
        while (ShowCursor(TRUE) < 0) {
        }
    }
}

void win32_toggle_fullscreen(Win32Window* w) {
    DWORD style = (DWORD)GetWindowLongW(w->hwnd, GWL_STYLE);
    if (!w->fullscreen) {
        // Borderless fullscreen on whichever monitor the window is on.
        MONITORINFO mi = {sizeof(mi)};
        w->windowed_placement.length = sizeof(WINDOWPLACEMENT);
        if (GetWindowPlacement(w->hwnd, &w->windowed_placement) &&
            GetMonitorInfoW(MonitorFromWindow(w->hwnd, MONITOR_DEFAULTTOPRIMARY), &mi)) {
            SetWindowLongW(w->hwnd, GWL_STYLE, (LONG)(style & ~WS_OVERLAPPEDWINDOW));
            SetWindowPos(w->hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            w->fullscreen = true;
            LOGI("window: borderless fullscreen %ldx%ld", mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top);
        }
    } else {
        SetWindowLongW(w->hwnd, GWL_STYLE, (LONG)(style | WS_OVERLAPPEDWINDOW));
        SetWindowPlacement(w->hwnd, &w->windowed_placement);
        SetWindowPos(w->hwnd, nullptr, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        w->fullscreen = false;
        LOGI("window: windowed");
    }
    if (w->mouse_captured) {
        // Re-clip to the new client rectangle.
        w->mouse_captured = false;
        win32_set_mouse_capture(w, true);
    }
}

static void handle_key(Win32Window* w, WPARAM vk, LPARAM lparam, bool down) {
    bool was_down = (lparam & (1 << 30)) != 0;
    if (down && was_down) return;  // auto-repeat
    // Every key press and release goes in the session log so a playtest can be reconstructed.
    wchar_t wname[64];
    char name[64];
    if (!GetKeyNameTextW((LONG)lparam, wname, 64)) wsprintfW(wname, L"vk 0x%02X", (u32)vk);
    WideCharToMultiByte(CP_UTF8, 0, wname, -1, name, sizeof(name), nullptr, nullptr);
    LOGI("input: key %s %s", name, down ? "down" : "up");
    u32 code = (u32)vk;
    // Split generic modifier codes into left/right using the scan code / extended bit, but
    // also keep the generic code so either works.
    if (code == VK_SHIFT) {
        UINT scan = (UINT)((lparam >> 16) & 0xFF);
        input_key_event(w->input, MapVirtualKeyW(scan, MAPVK_VSC_TO_VK_EX), down);
    } else if (code == VK_CONTROL) {
        input_key_event(w->input, (lparam & (1 << 24)) ? VK_RCONTROL : VK_LCONTROL, down);
    } else if (code == VK_MENU) {
        input_key_event(w->input, (lparam & (1 << 24)) ? VK_RMENU : VK_LMENU, down);
    }
    input_key_event(w->input, code, down);
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    Win32Window* w = g_window;
    if (!w || !w->hwnd) return DefWindowProcW(hwnd, msg, wparam, lparam);
    switch (msg) {
        case WM_CLOSE:
            w->quit_requested = true;  // shut down cleanly from the main loop
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        case WM_SIZE: {
            if (wparam == SIZE_MINIMIZED) LOGI("window: minimised");
            else if (w->width == 0 && LOWORD(lparam) != 0) LOGI("window: restored");
            w->width = LOWORD(lparam);
            w->height = HIWORD(lparam);
            w->resized = true;
            return 0;
        }
        case WM_DPICHANGED: {
            w->dpi = HIWORD(wparam);
            LOGI("window: DPI changed to %u (%u%%)", w->dpi, w->dpi * 100 / 96);
            const RECT* suggested = (const RECT*)lparam;
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
                         suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_ACTIVATEAPP:
            w->focused = wparam != 0;
            LOGI("window: %s focus", w->focused ? "gained" : "lost");
            if (!w->focused) {
                win32_set_mouse_capture(w, false);
                input_release_all(w->input);
            }
            return 0;
        case WM_KILLFOCUS:
            win32_set_mouse_capture(w, false);
            input_release_all(w->input);
            return 0;
        case WM_KEYDOWN:
        case WM_KEYUP:
            handle_key(w, wparam, lparam, msg == WM_KEYDOWN);
            return 0;
        case WM_SYSKEYDOWN:
        case WM_SYSKEYUP:
            if (msg == WM_SYSKEYDOWN && wparam == VK_RETURN && (lparam & (1 << 29))) {
                if (!(lparam & (1 << 30))) win32_toggle_fullscreen(w);  // Alt+Enter
                return 0;
            }
            handle_key(w, wparam, lparam, msg == WM_SYSKEYDOWN);
            if (wparam == VK_F10 || wparam == VK_MENU) return 0;  // don't open the window menu
            return DefWindowProcW(hwnd, msg, wparam, lparam);  // keeps Alt+F4 working
        case WM_SYSCHAR:
            return 0;  // no beep on Alt+key
        case WM_LBUTTONDOWN:
        case WM_LBUTTONUP:
            if (msg == WM_LBUTTONDOWN && !w->mouse_captured && !w->menu_open) {
                win32_set_mouse_capture(w, true);
                return 0;  // the capturing click is not a game click
            }
            LOGI("input: left mouse %s", msg == WM_LBUTTONDOWN ? "down" : "up");
            input_key_event(w->input, VK_LBUTTON, msg == WM_LBUTTONDOWN);
            return 0;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONUP:
            LOGI("input: right mouse %s", msg == WM_RBUTTONDOWN ? "down" : "up");
            input_key_event(w->input, VK_RBUTTON, msg == WM_RBUTTONDOWN);
            return 0;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONUP:
            LOGI("input: middle mouse %s", msg == WM_MBUTTONDOWN ? "down" : "up");
            input_key_event(w->input, VK_MBUTTON, msg == WM_MBUTTONDOWN);
            return 0;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONUP:
            input_key_event(w->input, GET_XBUTTON_WPARAM(wparam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2,
                            msg == WM_XBUTTONDOWN);
            return TRUE;
        case WM_ERASEBKGND:
            return 1;  // Vulkan owns the client area
        default:
            return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

bool win32_window_create(Win32Window* w, HINSTANCE instance, const wchar_t* title, u32 logical_width,
                         u32 logical_height, InputAccum* input) {
    memset(w, 0, sizeof(*w));
    w->instance = instance;
    w->input = input;
    g_window = w;

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.lpszClassName = L"ApoapsisWindow";
    if (!RegisterClassExW(&wc)) return false;

    // Size the window for the system DPI; WM_DPICHANGED fixes it up if it opens elsewhere.
    UINT dpi = GetDpiForSystem();
    DWORD style = WS_OVERLAPPEDWINDOW;
    RECT rc = {0, 0, (LONG)MulDiv((int)logical_width, (int)dpi, 96), (LONG)MulDiv((int)logical_height, (int)dpi, 96)};
    AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi);

    w->hwnd = CreateWindowExW(0, wc.lpszClassName, title, style, CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                              rc.bottom - rc.top, nullptr, nullptr, instance, nullptr);
    if (!w->hwnd) return false;
    w->dpi = GetDpiForWindow(w->hwnd);


    ShowWindow(w->hwnd, SW_SHOW);
    RECT client;
    GetClientRect(w->hwnd, &client);
    w->width = (u32)(client.right - client.left);
    w->height = (u32)(client.bottom - client.top);
    w->focused = GetForegroundWindow() == w->hwnd;
    return true;
}

void win32_window_destroy(Win32Window* w) {
    win32_set_mouse_capture(w, false);
    if (w->hwnd) {
        HWND hwnd = w->hwnd;
        DestroyWindow(hwnd);
        w->hwnd = nullptr;
    }
    // Drain WM_DESTROY / WM_QUIT.
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
    }
    g_window = nullptr;
}

void win32_window_pump(Win32Window* w) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            w->quit_requested = true;
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

// ---------------------------------------------------------------------------------------------
// Raw mouse thread (T-002, latency)

static LRESULT CALLBACK raw_mouse_proc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam) {
    if (msg == WM_INPUT) {
        RawMouse* m = (RawMouse*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
        alignas(8) u8 buffer[sizeof(RAWINPUT) + 64];
        UINT size = sizeof(buffer);
        if (m && GetRawInputData((HRAWINPUT)lparam, RID_INPUT, buffer, &size, sizeof(RAWINPUTHEADER)) != (UINT)-1) {
            const RAWINPUT* raw = (const RAWINPUT*)buffer;
            if (raw->header.dwType == RIM_TYPEMOUSE) {
                const RAWMOUSE& rm = raw->data.mouse;
                InterlockedIncrement(&m->total_reports);
                bool moved = !(rm.usFlags & MOUSE_MOVE_ABSOLUTE) && (rm.lLastX || rm.lLastY);
                bool wheel = (rm.usButtonFlags & RI_MOUSE_WHEEL) != 0;
                if (m->capture && (moved || wheel)) {
                    LARGE_INTEGER now;
                    QueryPerformanceCounter(&now);
                    InterlockedCompareExchange64(&m->first_at, now.QuadPart, 0);
                    if (moved) {
                        InterlockedAdd64(&m->dx, rm.lLastX);
                        InterlockedAdd64(&m->dy, rm.lLastY);
                    }
                    if (wheel) InterlockedAdd64(&m->wheel, (SHORT)rm.usButtonData);
                    InterlockedIncrement(&m->reports);
                }
            }
        }
    }
    return DefWindowProcW(hwnd, msg, wparam, lparam);
}

static DWORD WINAPI raw_mouse_thread(void* param) {
    RawMouse* m = (RawMouse*)param;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = raw_mouse_proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"ApoapsisRawMouse";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return 1;
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)m);
    RAWINPUTDEVICE rid = {};
    rid.usUsagePage = 0x01;           // generic desktop
    rid.usUsage = 0x02;               // mouse
    rid.dwFlags = RIDEV_INPUTSINK;    // delivered here even though this window is never foreground
    rid.hwndTarget = hwnd;
    if (!RegisterRawInputDevices(&rid, 1, sizeof(rid))) LOGW("RegisterRawInputDevices failed; mouse look disabled");
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) DispatchMessageW(&msg);
    rid.dwFlags = RIDEV_REMOVE;
    rid.hwndTarget = nullptr;
    RegisterRawInputDevices(&rid, 1, sizeof(rid));
    DestroyWindow(hwnd);
    return 0;
}

bool raw_mouse_start(RawMouse* m) {
    memset((void*)m, 0, sizeof(*m));
    m->thread = CreateThread(nullptr, 0, raw_mouse_thread, m, 0, &m->thread_id);
    if (!m->thread) LOGW("raw mouse thread could not start");
    else LOGI("raw mouse thread started (TIME_CRITICAL)");
    return m->thread != nullptr;
}

void raw_mouse_stop(RawMouse* m) {
    if (!m->thread) return;
    PostThreadMessageW(m->thread_id, WM_QUIT, 0, 0);
    WaitForSingleObject(m->thread, 2000);
    CloseHandle(m->thread);
    m->thread = nullptr;
}

bool raw_mouse_take(RawMouse* m, f32* dx, f32* dy, f32* wheel_notches, i64* first_at_qpc) {
    if (InterlockedExchange(&m->reports, 0) == 0) return false;
    *dx = (f32)InterlockedExchange64(&m->dx, 0);
    *dy = (f32)InterlockedExchange64(&m->dy, 0);
    *wheel_notches = (f32)InterlockedExchange64(&m->wheel, 0) / (f32)WHEEL_DELTA;
    *first_at_qpc = InterlockedExchange64(&m->first_at, 0);
    return true;
}

// ---------------------------------------------------------------------------------------------
// XInput (T-002)

void xinput_init(XInputPads* pads) {
    memset(pads, 0, sizeof(*pads));
    pads->active = 4;
    HMODULE lib = LoadLibraryW(L"xinput1_4.dll");
    if (!lib) lib = LoadLibraryW(L"xinput9_1_0.dll");
    if (lib) pads->get_state = (XInputGetStateFn*)(void*)GetProcAddress(lib, "XInputGetState");
    if (lib) pads->set_state = (XInputSetStateFn*)(void*)GetProcAddress(lib, "XInputSetState");
    if (!pads->get_state) LOGW("XInput not available; controller support disabled");
}

void xinput_rumble(XInputPads* pads, f64 now, f32 low, f32 high, f32 seconds) {
    if (!pads->set_state || pads->active >= 4) return;
    XINPUT_VIBRATION v = {(WORD)(clampf(low, 0, 1) * 65535.0f), (WORD)(clampf(high, 0, 1) * 65535.0f)};
    pads->set_state(pads->active, &v);
    pads->rumble_until = now + seconds;
    pads->rumbling = true;
}

void xinput_poll(XInputPads* pads, f64 now, PadState* out) {
    memset(out, 0, sizeof(*out));
    if (pads->rumbling && now >= pads->rumble_until && pads->set_state && pads->active < 4) {
        XINPUT_VIBRATION off = {0, 0};
        pads->set_state(pads->active, &off);
        pads->rumbling = false;
    }
    if (!pads->get_state) return;
    XINPUT_STATE state;
    if (pads->active < 4) {
        if (pads->get_state(pads->active, &state) != ERROR_SUCCESS) {
            LOGI("Controller %u disconnected", pads->active);
            pads->next_probe[pads->active] = now + 1.0;
            pads->active = 4;
        }
    }
    if (pads->active == 4) {
        // Probing an empty slot is slow, so each slot is tried at most once a second.
        for (u32 i = 0; i < 4; ++i) {
            if (now < pads->next_probe[i]) continue;
            if (pads->get_state(i, &state) == ERROR_SUCCESS) {
                pads->active = i;
                LOGI("Controller %u connected", i);
                break;
            }
            pads->next_probe[i] = now + 1.0;
        }
    }
    if (pads->active == 4) return;
    const XINPUT_GAMEPAD& g = state.Gamepad;
    out->connected = 1;
    out->index = (u8)pads->active;
    out->buttons = g.wButtons;
    out->left_stick = stick_deadzone(g.sThumbLX / 32767.0f, g.sThumbLY / 32767.0f,
                                     XINPUT_GAMEPAD_LEFT_THUMB_DEADZONE / 32767.0f);
    out->right_stick = stick_deadzone(g.sThumbRX / 32767.0f, g.sThumbRY / 32767.0f,
                                      XINPUT_GAMEPAD_RIGHT_THUMB_DEADZONE / 32767.0f);
    f32 tdz = XINPUT_GAMEPAD_TRIGGER_THRESHOLD / 255.0f;
    out->left_trigger = g.bLeftTrigger / 255.0f > tdz ? (g.bLeftTrigger / 255.0f - tdz) / (1.0f - tdz) : 0.0f;
    out->right_trigger = g.bRightTrigger / 255.0f > tdz ? (g.bRightTrigger / 255.0f - tdz) / (1.0f - tdz) : 0.0f;
}

// ---------------------------------------------------------------------------------------------
// game.dll hot reload (T-009)

bool game_module_init(GameModule* m, const wchar_t* exe_dir) {
    memset(m, 0, sizeof(*m));
    lstrcpynW(m->dir, exe_dir, MAX_PATH);
    return game_module_check_reload(m);
}

bool game_module_check_reload(GameModule* m) {
    wchar_t path[MAX_PATH], lock[MAX_PATH], live[MAX_PATH];
    wsprintfW(path, L"%s\\game.dll", m->dir);
    wsprintfW(lock, L"%s\\game.lock", m->dir);
    u64 time;
    if (!win32_file_time(path, &time) || time == m->loaded_time) return false;
    if (win32_file_exists(lock)) return false;  // build.bat is still writing it

    u32 next = m->copy_index ^ 1;
    wsprintfW(live, L"%s\\game_live_%u.dll", m->dir, next);
    if (!CopyFileW(path, live, FALSE)) return false;  // still locked by the linker; try later
    HMODULE dll = LoadLibraryW(live);
    if (!dll) {
        LOGE("game.dll: LoadLibrary failed (%lu)", GetLastError());
        m->loaded_time = time;  // don't retry this build every frame
        return false;
    }
    GameGetExportsFn* get = (GameGetExportsFn*)(void*)GetProcAddress(dll, GAME_GET_EXPORTS_NAME);
    GameExports exports = {};
    if (get) get(&exports);
    if (!get || exports.api_version != GAME_API_VERSION || !exports.on_load || !exports.tick || !exports.frame ||
        !exports.on_tuning) {
        LOGE("game.dll: missing exports or API version mismatch (dll %u, exe %u); keeping the old one",
             exports.api_version, GAME_API_VERSION);
        FreeLibrary(dll);
        m->loaded_time = time;
        return false;
    }
    bool first = m->dll == nullptr;
    if (m->dll) FreeLibrary(m->dll);
    m->dll = dll;
    m->exports = exports;
    m->loaded_time = time;
    m->copy_index = next;
    if (!first) m->reload_count += 1;
    LOGI("game.dll %s", first ? "loaded" : "hot reloaded");
    return true;
}

void game_module_unload(GameModule* m) {
    if (m->dll) FreeLibrary(m->dll);
    m->dll = nullptr;
    memset(&m->exports, 0, sizeof(m->exports));
}

// ---------------------------------------------------------------------------------------------
// tuning/*.cfg watcher (T-009)

void tuning_watch_poll(TuningWatch* t, Arena* scratch, bool force, TuningChangedFn* on_change, void* user) {
    wchar_t pattern[MAX_PATH];
    wsprintfW(pattern, L"%s\\*.cfg", t->dir);
    WIN32_FIND_DATAW fd;
    HANDLE find = FindFirstFileW(pattern, &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (lstrlenW(fd.cFileName) >= 64) continue;
        u64 time = ((u64)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        u32 slot = t->count;
        for (u32 i = 0; i < t->count; ++i)
            if (lstrcmpiW(t->names[i], fd.cFileName) == 0) slot = i;
        if (slot == t->count) {
            if (t->count >= TUNING_MAX_FILES) continue;
            lstrcpynW(t->names[slot], fd.cFileName, 64);
            t->times[slot] = 0;
            t->count += 1;
        }
        if (!force && t->times[slot] == time) continue;

        wchar_t path[MAX_PATH];
        wsprintfW(path, L"%s\\%s", t->dir, fd.cFileName);
        ArenaMark mark = arena_mark(scratch);
        FileData file;
        if (win32_read_file(scratch, path, &file)) {
            t->times[slot] = time;
            char name[64];
            WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, sizeof(name), nullptr, nullptr);
            on_change(user, name, (const char*)file.data, file.size);
        }
        arena_reset_to(scratch, mark);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
}
