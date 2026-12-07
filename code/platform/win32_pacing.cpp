// Win32 side of frame pacing: the display's scan line (D3DKMTGetScanLine, loaded from gdi32 at
// runtime), precise waits, and the per-frame ULTRA / LATENT SYNC logic around the renderer.
// Included into win32_main.cpp after the renderer.

#include "platform/frame_pacing.h"

// The few D3DKMT declarations we need (shared/d3dkmthk.h layouts, x64).
struct KmtOpenAdapterFromHdc {
    HDC hdc;
    UINT adapter;
    LUID luid;
    UINT source;
};
struct KmtGetScanLine {
    UINT adapter;
    UINT source;
    BOOLEAN in_vblank;
    UINT scan_line;
};
struct KmtCloseAdapter {
    UINT adapter;
};
typedef LONG(APIENTRY* KmtOpenAdapterFromHdcFn)(KmtOpenAdapterFromHdc*);
typedef LONG(APIENTRY* KmtGetScanLineFn)(KmtGetScanLine*);
typedef LONG(APIENTRY* KmtCloseAdapterFn)(const KmtCloseAdapter*);

struct ScanlineClock {
    KmtOpenAdapterFromHdcFn open;
    KmtGetScanLineFn get;
    KmtCloseAdapterFn close;
    UINT adapter, source;
    HMONITOR monitor;
    u32 visible_lines, total_lines;
    f64 refresh;  // seconds
    bool ok;
};

static void scanline_close(ScanlineClock* c) {
    if (c->ok && c->close) {
        KmtCloseAdapter ca = {c->adapter};
        c->close(&ca);
    }
    c->ok = false;
}

// (Re)opens the adapter for the monitor the window is on. Cheap to call when nothing changed.
static bool scanline_open(ScanlineClock* c, HWND hwnd) {
    HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (c->ok && monitor == c->monitor) return true;
    scanline_close(c);
    if (!c->open) {
        HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
        if (!gdi) return false;
        c->open = (KmtOpenAdapterFromHdcFn)(void*)GetProcAddress(gdi, "D3DKMTOpenAdapterFromHdc");
        c->get = (KmtGetScanLineFn)(void*)GetProcAddress(gdi, "D3DKMTGetScanLine");
        c->close = (KmtCloseAdapterFn)(void*)GetProcAddress(gdi, "D3DKMTCloseAdapter");
        if (!c->open || !c->get || !c->close) return false;
    }
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(monitor, &mi)) return false;
    DEVMODEW dm = {};
    dm.dmSize = sizeof(dm);
    if (!EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) || dm.dmDisplayFrequency < 20) return false;
    HDC dc = CreateDCW(nullptr, mi.szDevice, nullptr, nullptr);
    if (!dc) return false;
    KmtOpenAdapterFromHdc oa = {};
    oa.hdc = dc;
    LONG status = c->open(&oa);
    DeleteDC(dc);
    if (status != 0) return false;
    c->adapter = oa.adapter;
    c->source = oa.source;
    c->monitor = monitor;
    c->visible_lines = dm.dmPelsHeight;
    c->total_lines = dm.dmPelsHeight + 1;
    c->refresh = 1.0 / (f64)dm.dmDisplayFrequency;
    c->ok = true;
    LOGI("latent sync: scan-line clock on %ls, %lu lines visible, %lu Hz", mi.szDevice, dm.dmPelsHeight,
         dm.dmDisplayFrequency);
    return true;
}

static bool scanline_next_blank(ScanlineClock* c, f64 now, f64* at) {
    if (!c->ok) return false;
    KmtGetScanLine s = {};
    s.adapter = c->adapter;
    s.source = c->source;
    if (c->get(&s) != 0) return false;
    *at = raster_next_blank(now, s.scan_line, s.in_vblank != 0, c->visible_lines, &c->total_lines, c->refresh);
    return true;
}

// Sleeps on a high-resolution waitable timer until about 1 ms before `t`, then spins to `t`.
static HANDLE g_wait_timer;

static void precise_wait_until(f64 t) {
    f64 remaining = t - now_seconds();
    if (remaining <= 0.0) return;
    if (remaining > 0.0015) {
        if (!g_wait_timer)
            g_wait_timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        if (g_wait_timer) {
            LARGE_INTEGER due;
            due.QuadPart = -(LONGLONG)((remaining - 0.001) * 1e7);  // relative, 100 ns units
            if (SetWaitableTimerEx(g_wait_timer, &due, 0, nullptr, nullptr, nullptr, 0))
                WaitForSingleObject(g_wait_timer, INFINITE);
        } else {
            Sleep((DWORD)((remaining - 0.0015) * 1000.0));
        }
    }
    while (now_seconds() < t) YieldProcessor();
}

// --- Per-frame pacing ---------------------------------------------------------------------------

struct FramePacer {
    PresentSync mode;
    f64 latent_safety;     // seconds added to the learnt lead
    f64 tear_offset;       // seconds added to the predicted blank

    UltraPacer ultra;
    bool ultra_pending;    // previous frame's fence not seen signalled yet
    bool ultra_held;       // the read was held back waiting for it
    u32 ultra_prev_slot;

    LatentLead lead;
    ScanlineClock clock;
    f64 flip;              // planned flip time of the current frame (0 = unsynced)
    f64 last_flip;

    f64 read_at;
    // stats for the HUD and the log
    u32 frames, missed_blanks, unsynced_frames;
    f64 wait_sum;          // time spent waiting before the read (costs no latency)
    f64 max_read_to_submit, max_submit_to_done;  // latent sync breakdown, reset by the perf log
};

static void pacer_reset(FramePacer* p) {
    ultra_init(&p->ultra);
    p->ultra_pending = false;
    p->ultra_held = false;
    memset(&p->lead, 0, sizeof(p->lead));
    p->flip = p->last_flip = 0.0;
}

static const char* pacer_mode_name(const FramePacer* p) {
    return p->mode == SYNC_TEARLESS ? "TEARLESS (latent sync)" : "TEARING (ultra)";
}

// Before input is read: hold the frame until the right moment for the current mode.
static void pacer_before_frame(FramePacer* p, Renderer* r, HWND hwnd) {
    f64 start = now_seconds();
    p->flip = 0.0;
    if (p->mode == SYNC_TEARLESS && scanline_open(&p->clock, hwnd)) {
        f64 refresh = p->clock.refresh;
        f64 lead = latent_lead(&p->lead) + p->latent_safety;
        f64 blank;
        if (lead < refresh * 0.9 && scanline_next_blank(&p->clock, start, &blank)) {
            p->flip = latent_pick_flip(start, blank, lead, refresh, p->last_flip, p->tear_offset);
            p->last_flip = p->flip;
            precise_wait_until(p->flip - lead);
        } else {
            p->unsynced_frames += 1;  // frame takes most of a refresh: can't make every blank
        }
    } else if (p->mode == SYNC_TEARING && p->ultra_pending) {
        // ULTRA: read input just early enough that this frame reaches the GPU as it goes idle.
        f64 target = ultra_read_target(&p->ultra);
        bool waited = false;
        for (;;) {
            f64 now = now_seconds();
            if (renderer_slot_done(r, p->ultra_prev_slot)) {
                if (waited) {  // seen finishing: a measurement, and the GPU idles while this frame is made
                    ultra_learn_gpu(&p->ultra, now);
                    ultra_margin_bubble(&p->ultra.margin);
                }
                p->ultra_pending = false;
                break;
            }
            if (now >= target) break;  // still busy: start now, it'll be done about when we submit
            waited = true;
            f64 until = target < now + 10e-6 ? target : now + 10e-6;
            while (now_seconds() < until) YieldProcessor();
        }
        p->ultra_held = waited && p->ultra_pending;
    }
    p->read_at = now_seconds();
    p->wait_sum += p->read_at - start;
}

// After the frame was submitted: present it at the right moment and learn from what happened.
static void pacer_after_submit(FramePacer* p, Renderer* r) {
    p->frames += 1;
    if (p->mode == SYNC_TEARLESS) {
        f64 submitted = now_seconds();
        renderer_wait_last_frame(r);
        f64 done = now_seconds();
        if (submitted - p->read_at > p->max_read_to_submit) p->max_read_to_submit = submitted - p->read_at;
        if (done - submitted > p->max_submit_to_done) p->max_submit_to_done = done - submitted;
        if (p->clock.ok) latent_add(&p->lead, done - p->read_at, p->clock.refresh);
        if (p->flip > 0.0) {
            if (done <= p->flip) precise_wait_until(p->flip);  // hold it for the blank
            else p->missed_blanks += 1;                        // late: flip now (tears once, near the top)
        }
        renderer_present(r);
        return;
    }

    // TEARING / ULTRA
    f64 swapped = now_seconds();
    renderer_present(r);
    if (p->ultra_pending) {  // the previous frame wasn't seen finishing: never more than one on the GPU
        bool already = renderer_slot_done(r, p->ultra_prev_slot);
        if (!already) {
            renderer_wait_slot(r, p->ultra_prev_slot);
            f64 done = now_seconds();
            ultra_learn_gpu(&p->ultra, done);  // only learn from a finish we actually saw happen
            ultra_margin_waited(&p->ultra.margin, done - swapped);
        } else if (p->ultra_held) {
            ultra_margin_bubble(&p->ultra.margin);
        }
    }
    ultra_learn_cpu(&p->ultra, p->read_at, swapped);
    p->ultra_pending = true;
    p->ultra_prev_slot = r->last_submitted_slot;
    p->ultra.swap_at = now_seconds();
}
