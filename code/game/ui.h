#pragma once
// A small immediate-mode UI for the menus (no Dear ImGui: handoff "Hard technical constraints").
//
// A menu is a vertical list of rows drawn every frame. Each widget call draws its row and returns
// whether it was used this frame. Keyboard / pad: up and down move the focus, left and right change
// a value, accept activates, back leaves. Mouse: hovering focuses a row, a click activates it, and
// clicking a slider sets it where you clicked. The only state kept between frames is the focused
// row (owned by the caller, one per menu).
//
// Drawing goes through EngineApi::draw_rect / draw_text / draw_text_scaled; with a null engine the
// widgets still run (the headless tests drive them that way).

#include <cmath>
#include <cstdio>

#include "core/core_math.h"
#include "game/game_api.h"

struct UiInput {
    f32 mouse_x, mouse_y;
    bool mouse_moved, clicked;
    bool up, down, left, right, accept, back;
    f32 screen_w, screen_h, line_h, char_w;
};

struct Ui {
    const EngineApi* e;
    UiInput in;
    i32* focus;    // the menu's focused row (persists between frames)
    i32 row;       // rows so far this frame
    f32 x, y, w, row_h;
    bool used;     // a widget took the accept/click this frame
    bool back;     // back was pressed and nothing else used it
};

static const vec4 UI_PANEL = {0.03f, 0.04f, 0.08f, 0.82f};
static const vec4 UI_ROW = {0.12f, 0.14f, 0.22f, 0.65f};
static const vec4 UI_ROW_FOCUS = {0.25f, 0.42f, 0.85f, 0.85f};
static const vec4 UI_TEXT = {0.92f, 0.94f, 1.0f, 1.0f};
static const vec4 UI_DIM = {0.6f, 0.64f, 0.72f, 1.0f};
static const vec4 UI_ACCENT = {1.0f, 0.82f, 0.35f, 1.0f};

inline void ui_rect(Ui* u, f32 x, f32 y, f32 w, f32 h, vec4 c) {
    if (u->e && u->e->draw_rect) u->e->draw_rect(x, y, w, h, c);
}
inline void ui_text(Ui* u, f32 x, f32 y, vec4 c, const char* t) {
    if (u->e && u->e->draw_text) u->e->draw_text(x, y, c, t);
}
inline void ui_text_big(Ui* u, f32 x, f32 y, f32 scale, vec4 c, const char* t) {
    if (u->e && u->e->draw_text_scaled) u->e->draw_text_scaled(x, y, scale, c, t);
    else ui_text(u, x, y, c, t);
}

// Starts a menu: a dimmed screen, a panel of `rows` rows with a title, centred.
inline void ui_begin(Ui* u, const EngineApi* e, const UiInput& in, i32* focus, const char* title, u32 rows, f32 width_chars = 46, u32 extra_lines = 1) {
    u->e = e;
    u->in = in;
    u->focus = focus;
    u->row = 0;
    u->used = false;
    u->back = in.back;
    u->row_h = in.line_h * 1.7f;
    u->w = minf(in.char_w * width_chars, in.screen_w - 40.0f);
    f32 title_h = in.line_h * 3.2f;
    f32 h = title_h + u->row_h * (f32)rows + in.line_h * (1.0f + 1.3f * (f32)extra_lines);
    u->x = (in.screen_w - u->w) * 0.5f;
    f32 top = maxf((in.screen_h - h) * 0.5f, 10.0f);
    ui_rect(u, 0, 0, in.screen_w, in.screen_h, V4(0, 0, 0, 0.35f));
    ui_rect(u, u->x - 14.0f, top - 10.0f, u->w + 28.0f, h + 20.0f, UI_PANEL);
    f32 scale = 1.8f;
    ui_text_big(u, u->x + (u->w - in.char_w * scale * (f32)strlen(title)) * 0.5f, top + in.line_h * 0.4f, scale, UI_ACCENT, title);
    u->y = top + title_h;
    // Keyboard focus moves before the rows are laid out; it wraps at the ends.
    if (rows) {
        if (in.up) *focus = (*focus + (i32)rows - 1) % (i32)rows;
        if (in.down) *focus = (*focus + 1) % (i32)rows;
        if (*focus >= (i32)rows) *focus = (i32)rows - 1;
        if (*focus < 0) *focus = 0;
    }
}

// Lays out the next row; returns its index and whether it is focused (mouse hover focuses).
inline bool ui_row(Ui* u, f32* rx, f32* ry, f32* rw, f32* rh) {
    i32 i = u->row++;
    *rx = u->x, *ry = u->y, *rw = u->w, *rh = u->row_h - 4.0f;
    u->y += u->row_h;
    bool hover = u->in.mouse_x >= *rx && u->in.mouse_x < *rx + *rw && u->in.mouse_y >= *ry && u->in.mouse_y < *ry + *rh;
    if (hover && (u->in.mouse_moved || u->in.clicked)) *u->focus = i;
    bool focused = *u->focus == i;
    ui_rect(u, *rx, *ry, *rw, *rh, focused ? UI_ROW_FOCUS : UI_ROW);
    return focused;
}

inline f32 ui_text_y(const Ui* u, f32 ry, f32 rh) { return ry + (rh - u->in.line_h) * 0.5f; }

inline bool ui_activated(Ui* u, bool focused, f32 rx, f32 ry, f32 rw, f32 rh) {
    bool click = u->in.clicked && u->in.mouse_x >= rx && u->in.mouse_x < rx + rw && u->in.mouse_y >= ry && u->in.mouse_y < ry + rh;
    bool hit = focused && (u->in.accept || click) && !u->used;
    if (hit) u->used = true;
    return hit;
}

// A button; `note` (optional) is drawn right-aligned and dim.
inline bool ui_button(Ui* u, const char* label, const char* note = nullptr, bool enabled = true) {
    f32 rx, ry, rw, rh;
    bool f = ui_row(u, &rx, &ry, &rw, &rh);
    f32 ty = ui_text_y(u, ry, rh);
    ui_text(u, rx + u->in.char_w, ty, enabled ? UI_TEXT : UI_DIM, label);
    if (note) ui_text(u, rx + rw - u->in.char_w * ((f32)strlen(note) + 1.0f), ty, UI_DIM, note);
    return ui_activated(u, f, rx, ry, rw, rh) && enabled;
}

// A value on the right of the row, changed with left / right (or accept / click: next).
inline bool ui_value_row(Ui* u, const char* label, const char* value, i32* step) {
    f32 rx, ry, rw, rh;
    bool f = ui_row(u, &rx, &ry, &rw, &rh);
    f32 ty = ui_text_y(u, ry, rh);
    ui_text(u, rx + u->in.char_w, ty, UI_TEXT, label);
    char shown[64];
    snprintf(shown, sizeof(shown), f ? "< %s >" : "%s", value);
    ui_text(u, rx + rw - u->in.char_w * ((f32)strlen(shown) + 1.0f), ty, f ? UI_ACCENT : UI_TEXT, shown);
    *step = 0;
    if (f && u->in.left) *step = -1;
    if (f && u->in.right) *step = 1;
    if (ui_activated(u, f, rx, ry, rw, rh)) *step = 1;
    return *step != 0;
}

inline bool ui_toggle(Ui* u, const char* label, u32* v) {
    i32 step;
    if (!ui_value_row(u, label, *v ? "On" : "Off", &step)) return false;
    *v = *v ? 0u : 1u;
    return true;
}

inline bool ui_choice(Ui* u, const char* label, u32* v, const char* const* names, u32 count) {
    i32 step;
    if (!ui_value_row(u, label, *v < count ? names[*v] : "?", &step)) return false;
    *v = (u32)(((i32)*v + step + (i32)count) % (i32)count);
    return true;
}

// A slider: left / right step it, a click or drag on the bar sets it.
inline bool ui_slider(Ui* u, const char* label, f32* v, f32 lo, f32 hi, f32 step, const char* fmt) {
    f32 rx, ry, rw, rh;
    bool f = ui_row(u, &rx, &ry, &rw, &rh);
    f32 ty = ui_text_y(u, ry, rh);
    ui_text(u, rx + u->in.char_w, ty, UI_TEXT, label);
    char shown[32];
    snprintf(shown, sizeof(shown), fmt, *v);
    f32 bar_w = rw * 0.38f, bar_x = rx + rw - bar_w - u->in.char_w * 9.0f, bar_h = rh * 0.3f, bar_y = ry + (rh - bar_h) * 0.5f;
    f32 t = clampf((*v - lo) / maxf(hi - lo, 1e-6f), 0.0f, 1.0f);
    ui_rect(u, bar_x, bar_y, bar_w, bar_h, V4(0.05f, 0.06f, 0.1f, 0.9f));
    ui_rect(u, bar_x, bar_y, bar_w * t, bar_h, f ? UI_ACCENT : UI_DIM);
    ui_text(u, rx + rw - u->in.char_w * 8.0f, ty, f ? UI_ACCENT : UI_TEXT, shown);
    f32 before = *v;
    if (f && u->in.left) *v = clampf(*v - step, lo, hi);
    if (f && u->in.right) *v = clampf(*v + step, lo, hi);
    bool on_bar = u->in.mouse_x >= bar_x - 4.0f && u->in.mouse_x <= bar_x + bar_w + 4.0f && u->in.mouse_y >= ry && u->in.mouse_y < ry + rh;
    if (f && u->in.clicked && on_bar) {
        f32 k = clampf((u->in.mouse_x - bar_x) / bar_w, 0.0f, 1.0f);
        f32 raw = lo + (hi - lo) * k;
        *v = clampf(lo + std::floor((raw - lo) / step + 0.5f) * step, lo, hi);
        u->used = true;
    }
    return *v != before;
}

inline void ui_label(Ui* u, const char* text, vec4 color = UI_DIM) {
    ui_text(u, u->x + u->in.char_w, u->y + u->in.line_h * 0.2f, color, text);
    u->y += u->in.line_h * 1.3f;
}

// Call after the rows: whether "back" was pressed (and not used by a widget).
inline bool ui_end(Ui* u) { return u->back && !u->used; }
