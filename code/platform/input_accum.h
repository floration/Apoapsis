#pragma once
// Collects input events between ticks and hands out one TickInput per tick (T-002).
// Pure logic: the Win32 layer feeds events in, the tests feed synthetic events in.

#include <cstring>

#include "game/game_api.h"

struct InputAccum {
    u8 down[256];
    u8 pressed[256];   // a down transition happened since the last tick was taken
    u8 released[256];  // an up transition happened since the last tick was taken
    u8 frame_pressed[256];  // down transitions since the engine last cleared it (engine hotkeys)
    f32 mouse_dx, mouse_dy, mouse_wheel;
    u16 pad_buttons_prev;
};

inline void input_key_event(InputAccum* in, u32 vk, bool is_down) {
    if (vk >= 256) return;
    if (is_down && !in->down[vk]) in->pressed[vk] = in->frame_pressed[vk] = 1;
    if (!is_down && in->down[vk]) in->released[vk] = 1;
    in->down[vk] = is_down ? 1 : 0;
}

inline void input_mouse_delta(InputAccum* in, f32 dx, f32 dy) {
    in->mouse_dx += dx;
    in->mouse_dy += dy;
}

// Releases every held key (e.g. when the window loses focus) so nothing sticks.
inline void input_release_all(InputAccum* in) {
    for (u32 vk = 0; vk < 256; ++vk)
        if (in->down[vk]) input_key_event(in, vk, false);
}

// Produces the input for one tick and clears the per-tick accumulators. Mouse motion is
// consumed by the first tick after it arrives; later ticks in the same frame see zero.
inline void input_take_tick(InputAccum* in, const PadState* pad, u64 tick_index, f32 dt, bool mouse_captured,
                            TickInput* out) {
    out->tick_index = tick_index;
    out->dt = dt;
    memcpy(out->key_down, in->down, sizeof(in->down));
    memcpy(out->key_pressed, in->pressed, sizeof(in->pressed));
    memcpy(out->key_released, in->released, sizeof(in->released));
    memset(in->pressed, 0, sizeof(in->pressed));
    memset(in->released, 0, sizeof(in->released));
    out->mouse_dx = in->mouse_dx;
    out->mouse_dy = in->mouse_dy;
    out->mouse_wheel = in->mouse_wheel;
    in->mouse_dx = in->mouse_dy = in->mouse_wheel = 0.0f;
    out->mouse_captured = mouse_captured ? 1 : 0;

    if (pad) {
        out->pad = *pad;
        u16 now = pad->connected ? pad->buttons : 0;
        out->pad.buttons = now;
        out->pad.pressed = (u16)(now & ~in->pad_buttons_prev);
        out->pad.released = (u16)(~now & in->pad_buttons_prev);
        in->pad_buttons_prev = now;
    } else {
        memset(&out->pad, 0, sizeof(out->pad));
    }
}

// Radial deadzone for a stick, rescaled so output starts at 0 at the deadzone edge.
inline vec2 stick_deadzone(f32 raw_x, f32 raw_y, f32 deadzone) {
    f32 mag = sqrtf32(raw_x * raw_x + raw_y * raw_y);
    if (mag <= deadzone || mag <= 0.0f) return V2(0, 0);
    f32 scaled = (minf(mag, 1.0f) - deadzone) / (1.0f - deadzone);
    return V2(raw_x / mag * scaled, raw_y / mag * scaled);
}
