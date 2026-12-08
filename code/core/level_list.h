#pragma once
// assets_src/levels/levels.txt (copied to assets/levels/): Blender level names in play order, one
// per line; '#' starts a comment. The baker uses the order to turn warp targets (apo_warp) into
// indices; the game uses it for M, the level select and warps.

#include <cstring>

#include "core/core_types.h"

#define LEVEL_NAME_MAX 24

#define LEVEL_TITLE_MAX 32

// Parses `text` (zero-terminated) into names. Returns the count. A line may give the level's
// display title after its name ("garden2  Thicket"); `titles` (optional) receives it, or the
// name itself when the line has none.
inline u32 level_list_parse(const char* text, char (*names)[LEVEL_NAME_MAX], u32 cap,
                            char (*titles)[LEVEL_TITLE_MAX] = nullptr) {
    u32 count = 0;
    for (const char* c = text; c && *c && count < cap;) {
        while (*c == ' ' || *c == '\t' || *c == '\r' || *c == '\n') ++c;
        const char* name = c;
        u32 n = 0;
        while (*c && *c != '\n' && *c != '\r' && *c != '#' && *c != ' ' && *c != '\t') ++c, ++n;
        if (n && n < LEVEL_NAME_MAX) {
            memcpy(names[count], name, n);
            names[count][n] = 0;
            if (titles) {
                while (*c == ' ' || *c == '\t') ++c;
                const char* title = c;
                u32 tn = 0;
                while (title[tn] && title[tn] != '\n' && title[tn] != '\r' && title[tn] != '#') ++tn;
                while (tn && (title[tn - 1] == ' ' || title[tn - 1] == '\t')) --tn;
                if (!tn) title = name, tn = n;
                if (tn >= LEVEL_TITLE_MAX) tn = LEVEL_TITLE_MAX - 1;
                memcpy(titles[count], title, tn);
                titles[count][tn] = 0;
            }
            count += 1;
        }
        while (*c && *c != '\n') ++c;
    }
    return count;
}

inline i32 level_list_find(const char (*names)[LEVEL_NAME_MAX], u32 count, const char* name) {
    for (u32 i = 0; name && i < count; ++i)
        if (strcmp(names[i], name) == 0) return (i32)i;
    return -1;
}
