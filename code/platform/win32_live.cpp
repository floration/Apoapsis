// Live level editing support (`apoapsis.exe --live`, play_live.bat).
//
// Once a second the renderer copies the finished game frame (never the desktop) back to the CPU,
// and a worker thread writes it as live\shots\shot_<date>-<time>-<ms>.jpg with a .txt sidecar
// holding the camera pose. live\player.txt always holds the current pose (4 times a second), so
// the Blender edit tool can keep geometry away from the player. Claude reads the shots, writes
// notes and edits the level in Blender; the auto-bake + level reload picks the edits up.
//
// JPEG encoding uses WIC (Windows SDK). Everything slow happens on the worker thread; the game
// thread only memcpys the readback buffer once a second.

#include <wincodec.h>
#pragma comment(lib, "windowscodecs.lib")

#define LIVE_SHOT_SECONDS 1.0
#define LIVE_POSE_SECONDS 0.25
#define LIVE_MAX_SHOTS 40      // oldest shots are deleted past this, in case nobody is reading them
#define LIVE_MAX_WIDTH 1280    // shots are scaled down to this width

struct LivePose {
    vec3 pos, up, look, vel;
    f32 fps;
};

struct LiveCapture {
    bool enabled;
    wchar_t shots_dir[MAX_PATH];
    wchar_t player_file[MAX_PATH];
    f64 next_shot;
    u32 shots_written;

    HANDLE thread;
    HANDLE wake;
    SRWLOCK lock;
    volatile LONG quit;
    // Guarded by lock.
    LivePose pose;           // latest pose for player.txt
    bool shot_ready;         // the worker owns pixels/shot_pose while true
    LivePose shot_pose;
    u8* pixels;
    u64 pixel_capacity;
    u32 width, height;
    bool bgr;
    LivePose requested_pose;  // game thread only: the pose when the shot was requested
};

static LiveCapture g_live;

static void live_write_text(const wchar_t* path, const char* text) {
    wchar_t tmp[MAX_PATH];
    wsprintfW(tmp, L"%s.tmp", path);
    HANDLE f = CreateFileW(tmp, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(f, text, (DWORD)strlen(text), &written, nullptr);
    CloseHandle(f);
    MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING);
}

static int live_format_pose(char* out, int cap, const LivePose& p) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return snprintf(out, (size_t)cap,
                    "level orbit\npos %.2f %.2f %.2f\nup %.3f %.3f %.3f\nlook %.3f %.3f %.3f\nvel %.2f %.2f %.2f\n"
                    "fps %.0f\ntime %04d-%02d-%02d %02d:%02d:%02d.%03d\n",
                    p.pos.x, p.pos.y, p.pos.z, p.up.x, p.up.y, p.up.z, p.look.x, p.look.y, p.look.z, p.vel.x, p.vel.y,
                    p.vel.z, p.fps, st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
}

// Keeps at most LIVE_MAX_SHOTS .jpg files (names sort by time), deleting the oldest and their .txt.
static void live_prune(const wchar_t* dir) {
    wchar_t pattern[MAX_PATH];
    wsprintfW(pattern, L"%s\\shot_*.jpg", dir);
    static wchar_t names[256][64];
    u32 count = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (count < 256) lstrcpynW(names[count++], fd.cFileName, 64);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    if (count <= LIVE_MAX_SHOTS) return;
    // Selection of the oldest: simple sort (tiny list).
    for (u32 i = 1; i < count; ++i)
        for (u32 j = i; j > 0 && lstrcmpW(names[j - 1], names[j]) > 0; --j) {
            wchar_t t[64];
            lstrcpynW(t, names[j], 64);
            lstrcpynW(names[j], names[j - 1], 64);
            lstrcpynW(names[j - 1], t, 64);
        }
    for (u32 i = 0; i + LIVE_MAX_SHOTS < count; ++i) {
        wchar_t path[MAX_PATH];
        wsprintfW(path, L"%s\\%s", dir, names[i]);
        DeleteFileW(path);
        u32 len = (u32)lstrlenW(path);
        if (len > 4) {
            lstrcpyW(path + len - 4, L".txt");
            DeleteFileW(path);
        }
    }
}

// Encodes BGRA/RGBA pixels as a JPEG (scaled to LIVE_MAX_WIDTH) with WIC.
static bool live_write_jpeg(IWICImagingFactory* wic, const wchar_t* path, u8* pixels, u32 w, u32 h, bool bgr) {
    // WIC wants BGR(A); swap in place when the swapchain is RGBA, and force alpha opaque.
    for (u64 i = 0, n = (u64)w * h; i < n; ++i) {
        u8* p = pixels + i * 4;
        if (!bgr) {
            u8 t = p[0];
            p[0] = p[2];
            p[2] = t;
        }
        p[3] = 255;
    }
    bool ok = false;
    IWICBitmap* bitmap = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* converter = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    IWICBitmapSource* source = nullptr;
    u32 ow = w, oh = h;
    if (ow > LIVE_MAX_WIDTH) {
        oh = (u32)((u64)h * LIVE_MAX_WIDTH / w);
        ow = LIVE_MAX_WIDTH;
    }
    if (FAILED(wic->CreateBitmapFromMemory(w, h, GUID_WICPixelFormat32bppBGRA, w * 4, w * h * 4, pixels, &bitmap))) goto done;
    source = bitmap;
    if (ow != w) {
        if (FAILED(wic->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(bitmap, ow, oh, WICBitmapInterpolationModeFant)))
            goto done;
        source = scaler;
    }
    if (FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(source, GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom)))
        goto done;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromFilename(path, GENERIC_WRITE))) goto done;
    if (FAILED(wic->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) ||
        FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) || FAILED(encoder->CreateNewFrame(&frame, &props)))
        goto done;
    {
        PROPBAG2 option = {};
        option.pstrName = (LPOLESTR)L"ImageQuality";
        VARIANT value = {};
        value.vt = VT_R4;
        value.fltVal = 0.85f;
        props->Write(1, &option, &value);
    }
    {
        WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
        if (FAILED(frame->Initialize(props)) || FAILED(frame->SetSize(ow, oh)) || FAILED(frame->SetPixelFormat(&format)) ||
            FAILED(frame->WriteSource(converter, nullptr)) || FAILED(frame->Commit()) || FAILED(encoder->Commit()))
            goto done;
    }
    ok = true;
done:
    if (props) props->Release();
    if (frame) frame->Release();
    if (encoder) encoder->Release();
    if (stream) stream->Release();
    if (converter) converter->Release();
    if (scaler) scaler->Release();
    if (bitmap) bitmap->Release();
    return ok;
}

static DWORD WINAPI live_thread_proc(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* wic = nullptr;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))))
        LOGW("live: WIC is unavailable; screenshots disabled (player.txt still written)");
    f64 next_pose = 0;
    while (!g_live.quit) {
        WaitForSingleObject(g_live.wake, 50);
        f64 now = now_seconds();
        if (now >= next_pose) {
            next_pose = now + LIVE_POSE_SECONDS;
            AcquireSRWLockShared(&g_live.lock);
            LivePose pose = g_live.pose;
            ReleaseSRWLockShared(&g_live.lock);
            char text[512];
            live_format_pose(text, sizeof(text), pose);
            live_write_text(g_live.player_file, text);
        }
        if (g_live.shot_ready) {  // the game thread does not touch the pixels while this is set
            if (wic) {
                SYSTEMTIME st;
                GetLocalTime(&st);
                wchar_t base[MAX_PATH], jpg[MAX_PATH], tmp[MAX_PATH], txt[MAX_PATH];
                wsprintfW(base, L"%s\\shot_%04d%02d%02d-%02d%02d%02d-%03d", g_live.shots_dir, st.wYear, st.wMonth, st.wDay,
                          st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
                wsprintfW(jpg, L"%s.jpg", base);
                wsprintfW(tmp, L"%s.jpg.tmp", base);
                wsprintfW(txt, L"%s.txt", base);
                char text[512];
                live_format_pose(text, sizeof(text), g_live.shot_pose);
                live_write_text(txt, text);
                // The .jpg appears last and whole (renamed), so a reader never sees half a file.
                if (live_write_jpeg(wic, tmp, g_live.pixels, g_live.width, g_live.height, g_live.bgr) &&
                    MoveFileExW(tmp, jpg, MOVEFILE_REPLACE_EXISTING)) {
                    g_live.shots_written += 1;
                } else {
                    DeleteFileW(tmp);
                    DeleteFileW(txt);
                    LOGW("live: a screenshot could not be written");
                }
                live_prune(g_live.shots_dir);
            }
            MemoryBarrier();
            g_live.shot_ready = false;
        }
    }
    if (wic) wic->Release();
    CoUninitialize();
    return 0;
}

static void live_start(const wchar_t* root, HWND hwnd) {
    LiveCapture* l = &g_live;
    l->enabled = true;
    wchar_t live_dir[MAX_PATH];
    wsprintfW(live_dir, L"%s\\live", root);
    CreateDirectoryW(live_dir, nullptr);
    wsprintfW(l->shots_dir, L"%s\\shots", live_dir);
    CreateDirectoryW(l->shots_dir, nullptr);
    wsprintfW(l->player_file, L"%s\\player.txt", live_dir);
    InitializeSRWLock(&l->lock);
    l->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    l->thread = CreateThread(nullptr, 0, live_thread_proc, nullptr, 0, nullptr);
    l->next_shot = now_seconds() + 2.0;  // let the level load first
    SetWindowTextW(hwnd, L"Apoapsis - LIVE EDIT (screenshots of this window go to live\\shots)");
    char dir[MAX_PATH * 2];
    WideCharToMultiByte(CP_UTF8, 0, l->shots_dir, -1, dir, sizeof(dir), nullptr, nullptr);
    LOGI("live: level editing session on; game-window screenshots every %.0f s to %s", LIVE_SHOT_SECONDS, dir);
}

static LivePose live_pose_from(const RenderFrame* f, f32 fps) {
    LivePose p;
    p.pos = f->camera_pos;
    p.up = quat_rotate(f->camera_basis, V3(0, 1, 0));
    p.look = quat_rotate(f->camera_rot, V3(0, 0, -1));
    p.vel = f->listener_vel;
    p.fps = fps;
    return p;
}

// Before renderer_draw_frame: publish the pose and ask for a screenshot when one is due.
static void live_before_draw(Renderer* r, const RenderFrame* frame, f32 fps, f64 now, bool drawing) {
    LiveCapture* l = &g_live;
    if (!l->enabled) return;
    LivePose pose = live_pose_from(frame, fps);
    AcquireSRWLockExclusive(&l->lock);
    l->pose = pose;
    ReleaseSRWLockExclusive(&l->lock);
    if (drawing && now >= l->next_shot && !l->shot_ready) {
        l->next_shot = now + LIVE_SHOT_SECONDS;
        l->requested_pose = pose;
        renderer_request_capture(r);
    }
}

// After the frame: hand a finished readback to the worker.
static void live_after_draw(Renderer* r) {
    LiveCapture* l = &g_live;
    if (!l->enabled || l->shot_ready) return;
    u32 w, h;
    bool bgr;
    const u8* src = renderer_take_capture(r, &w, &h, &bgr);
    if (!src) return;
    u64 bytes = (u64)w * h * 4;
    if (l->pixel_capacity < bytes) {
        if (l->pixels) VirtualFree(l->pixels, 0, MEM_RELEASE);
        l->pixels = (u8*)VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        l->pixel_capacity = l->pixels ? bytes : 0;
        if (!l->pixels) return;
    }
    memcpy(l->pixels, src, bytes);
    l->width = w;
    l->height = h;
    l->bgr = bgr;
    l->shot_pose = l->requested_pose;
    MemoryBarrier();
    l->shot_ready = true;
    SetEvent(l->wake);
}

static void live_stop() {
    LiveCapture* l = &g_live;
    if (!l->enabled) return;
    l->quit = 1;
    SetEvent(l->wake);
    if (l->thread) {
        WaitForSingleObject(l->thread, 3000);
        CloseHandle(l->thread);
    }
    if (l->wake) CloseHandle(l->wake);
    DeleteFileW(l->player_file);  // no player.txt means no game is running
    LOGI("live: session off (%u screenshots written)", l->shots_written);
}
