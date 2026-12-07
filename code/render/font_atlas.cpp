// GDI glyph-atlas baker for debug text (T-008). Runs at startup; no font library involved.

#include "platform/win32_include.h"
#include "render/debug_draw.h"

bool font_bake_gdi(Arena* arena, const wchar_t* face, u32 pixel_height, FontAtlas* out) {
    const u32 first = 32, count = 95, cols = 16;
    const u32 rows = (count + cols - 1) / cols;

    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    HFONT font = CreateFontW(-(int)pixel_height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, ANSI_CHARSET,
                             OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, FIXED_PITCH | FF_MODERN, face);
    if (!font) {
        DeleteDC(dc);
        return false;
    }
    HGDIOBJ old_font = SelectObject(dc, font);
    TEXTMETRICW tm;
    SIZE glyph = {};
    GetTextMetricsW(dc, &tm);
    GetTextExtentPoint32W(dc, L"M", 1, &glyph);
    u32 cell_w = (u32)glyph.cx;
    u32 cell_h = (u32)tm.tmHeight;
    u32 width = cols * cell_w;
    u32 height = rows * cell_h;

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
    bmi.bmiHeader.biWidth = (LONG)width;
    bmi.bmiHeader.biHeight = -(LONG)height;  // top-down
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = bitmap && bits;
    if (ok) {
        HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
        PatBlt(dc, 0, 0, (int)width, (int)height, BLACKNESS);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(255, 255, 255));
        for (u32 i = 0; i < count; ++i) {
            wchar_t ch = (wchar_t)(first + i);
            TextOutW(dc, (int)((i % cols) * cell_w), (int)((i / cols) * cell_h), &ch, 1);
        }
        GdiFlush();

        out->pixels = (u8*)arena_push(arena, (u64)width * height, 16);
        const u32* src = (const u32*)bits;
        for (u32 p = 0; p < width * height; ++p) {
            // Grayscale antialiasing: all channels match, take green.
            out->pixels[p] = (u8)((src[p] >> 8) & 0xFF);
        }
        // The spare cell after the last glyph is solid: filled rectangles sample its middle.
        for (u32 y = 0; y < cell_h; ++y)
            for (u32 x = 0; x < cell_w; ++x) out->pixels[(rows - 1) * cell_h * width + y * width + (cols - 1) * cell_w + x] = 255;
        SelectObject(dc, old_bitmap);
        out->width = width;
        out->height = height;
        out->cell_w = cell_w;
        out->cell_h = cell_h;
        out->cols = cols;
        out->first_char = first;
        out->char_count = count;
        out->baked_pixel_height = pixel_height;
    }
    if (bitmap) DeleteObject(bitmap);
    SelectObject(dc, old_font);
    DeleteObject(font);
    DeleteDC(dc);
    return ok;
}
