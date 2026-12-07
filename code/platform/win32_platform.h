#pragma once
// Win32 window (T-001), Raw Input + XInput (T-002), DLL / tuning hot reload (T-009).

#include "game/game_api.h"
#include "platform/input_accum.h"
#include "platform/win32_include.h"

struct Win32Window {
    HINSTANCE instance;
    HWND hwnd;
    WINDOWPLACEMENT windowed_placement;
    bool fullscreen;
    bool quit_requested;
    bool resized;
    bool focused;
    bool mouse_captured;
    u32 dpi;
    u32 width, height;  // client area, pixels
    InputAccum* input;
};

bool win32_window_create(Win32Window* w, HINSTANCE instance, const wchar_t* title, u32 logical_width,
                         u32 logical_height, InputAccum* input);
void win32_window_destroy(Win32Window* w);
void win32_window_pump(Win32Window* w);  // processes all pending messages
void win32_toggle_fullscreen(Win32Window* w);
void win32_set_mouse_capture(Win32Window* w, bool capture);

// XInput, loaded at runtime from xinput1_4.dll (no import library needed).
typedef DWORD WINAPI XInputGetStateFn(DWORD index, XINPUT_STATE* state);

struct XInputPads {
    XInputGetStateFn* get_state;
    u32 active;  // pad index currently driving input, or 4 for none
    f64 next_probe[4];
};

void xinput_init(XInputPads* pads);
// Polls the active pad (and probes for new ones at most once a second).
void xinput_poll(XInputPads* pads, f64 now_seconds, PadState* out);

// game.dll hot reload. The DLL is copied before loading so the build can overwrite game.dll.
struct GameModule {
    HMODULE dll;
    GameExports exports;
    u64 loaded_time;
    u32 copy_index;
    u32 reload_count;
    wchar_t dir[MAX_PATH];
};

bool game_module_init(GameModule* m, const wchar_t* exe_dir);
// Returns true when a new game.dll was loaded (first load or reload).
bool game_module_check_reload(GameModule* m);
void game_module_unload(GameModule* m);

// tuning/*.cfg watcher. Calls `on_change` for every new or modified file.
#define TUNING_MAX_FILES 32

struct TuningWatch {
    wchar_t dir[MAX_PATH];
    wchar_t names[TUNING_MAX_FILES][64];
    u64 times[TUNING_MAX_FILES];
    u32 count;
};

typedef void TuningChangedFn(void* user, const char* file_name, const char* text, u64 length);
// `force` resends every file (used after a game.dll reload).
void tuning_watch_poll(TuningWatch* t, Arena* scratch, bool force, TuningChangedFn* on_change, void* user);
