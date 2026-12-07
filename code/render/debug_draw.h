#pragma once
// Debug draw (T-008): world-space line primitives and screen-space text, collected on the CPU
// each frame into fixed-capacity arrays, then copied to a per-frame GPU buffer.

#include "core/core_arena.h"
#include "core/core_math.h"

struct LineVertex {
    f32 x, y, z;
    u32 color;  // RGBA8, linear
};

struct TextVertex {
    f32 x, y;  // pixels from the top-left
    f32 u, v;
    u32 color;
};

// Glyph atlas for printable ASCII baked from a monospace GDI font.
struct FontAtlas {
    u32 width, height;
    u32 cell_w, cell_h;  // one glyph cell in the atlas, pixels
    u32 cols;
    u32 first_char, char_count;
    u32 baked_pixel_height;
    u8* pixels;  // width * height coverage, 0..255
};

struct DebugDraw {
    LineVertex* lines;
    u32 line_count, line_capacity;
    TextVertex* text;
    u32 text_count, text_capacity;
    const FontAtlas* font;
    f32 text_scale;  // atlas pixels -> screen pixels
    u32 dropped;     // primitives skipped this frame because a buffer was full
};

void dd_init(DebugDraw* dd, Arena* arena, u32 max_line_vertices, u32 max_text_vertices);
void dd_reset(DebugDraw* dd);

u32 dd_pack_color(vec4 c);

void dd_line(DebugDraw* dd, vec3 a, vec3 b, vec4 color);
void dd_arc(DebugDraw* dd, vec3 center, vec3 axis_a, vec3 axis_b, f32 radius, f32 angle0, f32 angle1, u32 segments,
            vec4 color);
void dd_circle(DebugDraw* dd, vec3 center, vec3 normal, f32 radius, vec4 color);
void dd_sphere(DebugDraw* dd, vec3 center, f32 radius, vec4 color);
void dd_capsule(DebugDraw* dd, vec3 a, vec3 b, f32 radius, vec4 color);
void dd_arrow(DebugDraw* dd, vec3 from, vec3 to, vec4 color);
void dd_box(DebugDraw* dd, vec3 center, vec3 half_extents, quat rotation, vec4 color);
void dd_grid(DebugDraw* dd, vec3 center, f32 half_size, f32 step, vec4 color);

// Pixel size of one character cell on screen (after text_scale).
f32 dd_char_width(const DebugDraw* dd);
f32 dd_line_height(const DebugDraw* dd);
// Screen-space text with a one-pixel drop shadow. Handles '\n'.
void dd_text(DebugDraw* dd, f32 x, f32 y, vec4 color, const char* text);
// The same at scale times the size (titles).
void dd_text_scaled(DebugDraw* dd, f32 x, f32 y, f32 scale, vec4 color, const char* text);
// A filled screen-space rectangle (pixels from the top-left), drawn with the text in order.
void dd_rect(DebugDraw* dd, f32 x, f32 y, f32 w, f32 h, vec4 color);

// Bakes printable ASCII from a monospace font with GDI. Pixels are allocated from `arena`.
bool font_bake_gdi(Arena* arena, const wchar_t* face, u32 pixel_height, FontAtlas* out);
