#include "render/debug_draw.h"

static const u32 DD_CIRCLE_SEGMENTS = 32;

void dd_init(DebugDraw* dd, Arena* arena, u32 max_line_vertices, u32 max_text_vertices) {
    dd->lines = arena_push_array<LineVertex>(arena, max_line_vertices);
    dd->line_capacity = max_line_vertices;
    dd->text = arena_push_array<TextVertex>(arena, max_text_vertices);
    dd->text_capacity = max_text_vertices;
    dd->font = nullptr;
    dd->text_scale = 1.0f;
    dd_reset(dd);
}

void dd_reset(DebugDraw* dd) {
    dd->line_count = 0;
    dd->text_count = 0;
    dd->dropped = 0;
}

u32 dd_pack_color(vec4 c) {
    u32 r = (u32)(clampf(c.x, 0, 1) * 255.0f + 0.5f);
    u32 g = (u32)(clampf(c.y, 0, 1) * 255.0f + 0.5f);
    u32 b = (u32)(clampf(c.z, 0, 1) * 255.0f + 0.5f);
    u32 a = (u32)(clampf(c.w, 0, 1) * 255.0f + 0.5f);
    return r | (g << 8) | (b << 16) | (a << 24);
}

void dd_line(DebugDraw* dd, vec3 a, vec3 b, vec4 color) {
    if (dd->line_count + 2 > dd->line_capacity) {
        dd->dropped += 1;
        return;
    }
    u32 c = dd_pack_color(color);
    dd->lines[dd->line_count++] = {a.x, a.y, a.z, c};
    dd->lines[dd->line_count++] = {b.x, b.y, b.z, c};
}

void dd_arc(DebugDraw* dd, vec3 center, vec3 axis_a, vec3 axis_b, f32 radius, f32 angle0, f32 angle1, u32 segments,
            vec4 color) {
    if (segments == 0) return;
    f32 step = (angle1 - angle0) / (f32)segments;
    vec3 prev = center + (axis_a * std::cos(angle0) + axis_b * std::sin(angle0)) * radius;
    for (u32 i = 1; i <= segments; ++i) {
        f32 ang = angle0 + step * (f32)i;
        vec3 p = center + (axis_a * std::cos(ang) + axis_b * std::sin(ang)) * radius;
        dd_line(dd, prev, p, color);
        prev = p;
    }
}

void dd_circle(DebugDraw* dd, vec3 center, vec3 normal, f32 radius, vec4 color) {
    vec3 a, b;
    basis_from_normal(normalize_or(normal, V3(0, 1, 0)), &a, &b);
    dd_arc(dd, center, a, b, radius, 0.0f, TAU32, DD_CIRCLE_SEGMENTS, color);
}

void dd_sphere(DebugDraw* dd, vec3 center, f32 radius, vec4 color) {
    dd_circle(dd, center, V3(1, 0, 0), radius, color);
    dd_circle(dd, center, V3(0, 1, 0), radius, color);
    dd_circle(dd, center, V3(0, 0, 1), radius, color);
}

void dd_capsule(DebugDraw* dd, vec3 a, vec3 b, f32 radius, vec4 color) {
    vec3 axis = b - a;
    if (length_sq(axis) < 1e-12f) {
        dd_sphere(dd, a, radius, color);
        return;
    }
    vec3 d = normalize_or_zero(axis);
    vec3 t, u;
    basis_from_normal(d, &t, &u);
    // Rings at both cap centres, four side lines, and two half-circle arcs per cap.
    dd_arc(dd, a, t, u, radius, 0.0f, TAU32, DD_CIRCLE_SEGMENTS, color);
    dd_arc(dd, b, t, u, radius, 0.0f, TAU32, DD_CIRCLE_SEGMENTS, color);
    dd_line(dd, a + t * radius, b + t * radius, color);
    dd_line(dd, a - t * radius, b - t * radius, color);
    dd_line(dd, a + u * radius, b + u * radius, color);
    dd_line(dd, a - u * radius, b - u * radius, color);
    u32 half = DD_CIRCLE_SEGMENTS / 2;
    dd_arc(dd, b, t, d, radius, 0.0f, PI32, half, color);
    dd_arc(dd, b, u, d, radius, 0.0f, PI32, half, color);
    dd_arc(dd, a, t, -d, radius, 0.0f, PI32, half, color);
    dd_arc(dd, a, u, -d, radius, 0.0f, PI32, half, color);
}

void dd_arrow(DebugDraw* dd, vec3 from, vec3 to, vec4 color) {
    dd_line(dd, from, to, color);
    vec3 dir = to - from;
    f32 len = length(dir);
    if (len < 1e-6f) return;
    vec3 d = dir / len;
    f32 head = minf(len * 0.25f, 0.5f);
    vec3 t, u;
    basis_from_normal(d, &t, &u);
    vec3 base = to - d * head;
    f32 w = head * 0.35f;
    dd_line(dd, to, base + t * w, color);
    dd_line(dd, to, base - t * w, color);
    dd_line(dd, to, base + u * w, color);
    dd_line(dd, to, base - u * w, color);
}

void dd_box(DebugDraw* dd, vec3 center, vec3 half_extents, quat rotation, vec4 color) {
    vec3 corners[8];
    for (u32 i = 0; i < 8; ++i) {
        vec3 local = V3((i & 1) ? half_extents.x : -half_extents.x, (i & 2) ? half_extents.y : -half_extents.y,
                        (i & 4) ? half_extents.z : -half_extents.z);
        corners[i] = center + quat_rotate(rotation, local);
    }
    // Each edge joins two corners whose indices differ in exactly one bit.
    for (u32 i = 0; i < 8; ++i)
        for (u32 bit = 1; bit < 8; bit <<= 1)
            if (!(i & bit)) dd_line(dd, corners[i], corners[i | bit], color);
}

void dd_grid(DebugDraw* dd, vec3 center, f32 half_size, f32 step, vec4 color) {
    if (step <= 0.0f) return;
    i32 n = (i32)(half_size / step);
    for (i32 i = -n; i <= n; ++i) {
        f32 o = (f32)i * step;
        dd_line(dd, center + V3(o, 0, -half_size), center + V3(o, 0, half_size), color);
        dd_line(dd, center + V3(-half_size, 0, o), center + V3(half_size, 0, o), color);
    }
}

f32 dd_char_width(const DebugDraw* dd) { return dd->font ? (f32)dd->font->cell_w * dd->text_scale : 8.0f; }
f32 dd_line_height(const DebugDraw* dd) { return dd->font ? (f32)dd->font->cell_h * dd->text_scale : 16.0f; }

static void dd_text_pass(DebugDraw* dd, f32 x, f32 y, u32 color, const char* text, f32 scale = 1.0f) {
    const FontAtlas* f = dd->font;
    f32 cw = dd_char_width(dd) * scale, ch = dd_line_height(dd) * scale;
    f32 inv_w = 1.0f / (f32)f->width, inv_h = 1.0f / (f32)f->height;
    f32 pen_x = x, pen_y = y;
    for (const char* c = text; *c; ++c) {
        if (*c == '\n') {
            pen_x = x;
            pen_y += ch;
            continue;
        }
        u32 code = (u8)*c;
        if (code < f->first_char || code >= f->first_char + f->char_count) code = '?';
        if (code != ' ') {
            if (dd->text_count + 6 > dd->text_capacity) {
                dd->dropped += 1;
                return;
            }
            u32 index = code - f->first_char;
            f32 u0 = (f32)((index % f->cols) * f->cell_w) * inv_w;
            f32 v0 = (f32)((index / f->cols) * f->cell_h) * inv_h;
            f32 u1 = u0 + (f32)f->cell_w * inv_w;
            f32 v1 = v0 + (f32)f->cell_h * inv_h;
            f32 x0 = pen_x, y0 = pen_y, x1 = pen_x + cw, y1 = pen_y + ch;
            TextVertex* v = dd->text + dd->text_count;
            v[0] = {x0, y0, u0, v0, color};
            v[1] = {x1, y0, u1, v0, color};
            v[2] = {x1, y1, u1, v1, color};
            v[3] = {x0, y0, u0, v0, color};
            v[4] = {x1, y1, u1, v1, color};
            v[5] = {x0, y1, u0, v1, color};
            dd->text_count += 6;
        }
        pen_x += cw;
    }
}

void dd_text_scaled(DebugDraw* dd, f32 x, f32 y, f32 scale, vec4 color, const char* text) {
    if (!dd->font || !text) return;
    f32 shadow = maxf(1.0f, std::floor(dd->text_scale * scale + 0.5f));
    dd_text_pass(dd, x + shadow, y + shadow, dd_pack_color(V4(0, 0, 0, color.w * 0.85f)), text, scale);
    dd_text_pass(dd, x, y, dd_pack_color(color), text, scale);
}

void dd_rect(DebugDraw* dd, f32 x, f32 y, f32 w, f32 h, vec4 color) {
    const FontAtlas* f = dd->font;
    if (!f || w <= 0.0f || h <= 0.0f) return;
    if (dd->text_count + 6 > dd->text_capacity) {
        dd->dropped += 1;
        return;
    }
    // The middle of the atlas's solid cell (the spare one after the last glyph; see font_atlas.cpp).
    u32 rows = (f->char_count + f->cols - 1) / f->cols;
    f32 u = ((f32)((f->cols - 1) * f->cell_w) + (f32)f->cell_w * 0.5f) / (f32)f->width;
    f32 v = ((f32)((rows - 1) * f->cell_h) + (f32)f->cell_h * 0.5f) / (f32)f->height;
    u32 c = dd_pack_color(color);
    TextVertex* q = dd->text + dd->text_count;
    q[0] = {x, y, u, v, c};
    q[1] = {x + w, y, u, v, c};
    q[2] = {x + w, y + h, u, v, c};
    q[3] = {x, y, u, v, c};
    q[4] = {x + w, y + h, u, v, c};
    q[5] = {x, y + h, u, v, c};
    dd->text_count += 6;
}

void dd_text(DebugDraw* dd, f32 x, f32 y, vec4 color, const char* text) {
    if (!dd->font || !text) return;
    f32 shadow = maxf(1.0f, std::floor(dd->text_scale + 0.5f));
    dd_text_pass(dd, x + shadow, y + shadow, dd_pack_color(V4(0, 0, 0, color.w * 0.85f)), text);
    dd_text_pass(dd, x, y, dd_pack_color(color), text);
}
