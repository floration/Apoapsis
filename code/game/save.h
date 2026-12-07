#pragma once
// Save data and settings (handoff "Persistence"): own binary files under %LOCALAPPDATA%\Apoapsis\,
// written atomically by the engine (EngineApi::write_save).
//
//   settings.bin       Settings (shared by all slots)
//   slot0.bin .. 2     SaveSlot: Cores found per level, unlocked powerups, where you were
//
// Every file is a fixed-size struct that starts with a BlobHeader: a magic, a version, the size
// and an FNV-1a checksum of the rest. A file that fails any of them is ignored (and the game says
// so), never half-read. Bump the version when a struct changes; old files then read as missing.

#include <cstring>

#include "core/core_types.h"
#include "core/level_list.h"
#include "game/trials.h"

struct BlobHeader {
    u32 magic, version, size, checksum;
};

inline u32 blob_fnv(const void* data, u64 size) {
    const u8* p = (const u8*)data;
    u32 h = 2166136261u;
    for (u64 i = 0; i < size; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

// Fills the header of a struct of `size` bytes that starts with a BlobHeader.
inline void blob_seal(void* blob, u32 size, u32 magic, u32 version) {
    BlobHeader* h = (BlobHeader*)blob;
    h->magic = magic;
    h->version = version;
    h->size = size;
    h->checksum = 0;
    h->checksum = blob_fnv(blob, size);
}

inline bool blob_check(const void* blob, u64 got, u32 size, u32 magic, u32 version) {
    if (got != size || size < sizeof(BlobHeader)) return false;
    const BlobHeader* h = (const BlobHeader*)blob;
    if (h->magic != magic || h->version != version || h->size != size) return false;
    static u8 copy[65536];
    if (size > sizeof(copy)) return false;
    memcpy(copy, blob, size);
    ((BlobHeader*)copy)->checksum = 0;
    return blob_fnv(copy, size) == h->checksum;
}

// --- settings ------------------------------------------------------------------------------------

enum Action : u32 {
    ACT_FORWARD = 0,
    ACT_BACK,
    ACT_LEFT,
    ACT_RIGHT,
    ACT_JUMP,
    ACT_CROUCH,
    ACT_SPIN,
    ACT_POUND,
    ACT_USE,      // powerup
    ACT_RESPAWN,
    ACT_COUNT,
};

inline const char* action_name(u32 a) {
    static const char* names[ACT_COUNT] = {"Forward", "Back", "Left", "Right", "Jump", "Crouch / slide", "Spin", "Ground pound", "Use powerup", "Respawn"};
    return a < ACT_COUNT ? names[a] : "?";
}

#define SETTINGS_MAGIC 0x54535041u  // "APST"
#define SETTINGS_VERSION 3u

struct Settings {
    BlobHeader h;
    f32 fov_deg;          // horizontal FOV (owner default 120)
    f32 sensitivity;      // camera.cfg mouse_sensitivity
    f32 master_volume;    // 0..2 (engine)
    f32 sfx_volume;       // 0..1, every game sound
    f32 gravity_turn;     // comfort: x body_up_slew (how fast the view rights itself after a gravity change)
    f32 bloom;            // comfort: x bloom strength (0 = off)
    u32 tearless;         // present mode: 0 TEARING, 1 TEARLESS
    u32 fullscreen;
    u32 invert_y;
    u32 auto_hop;         // accessibility: holding jump hops on landing
    u32 crosshair;
    u32 show_debug;       // the engine and movement debug text
    u32 skip_title;       // start straight in the last slot
    u32 last_slot;
    // Comfort and controller (camera.cfg names): pad_invert_y, fov_kick (deg per m/s), gravity_indicator, rumble 0..1.
    u32 pad_invert_y;
    f32 fov_kick;
    u32 gravity_indicator;
    f32 rumble;
    u32 msaa;     // graphics.cfg: 1, 2 or 4
    u32 shadows;  // graphics.cfg: sun shadows
    u32 binds[ACT_COUNT][2];  // Win32 virtual-key codes (mouse buttons included), 0 = unbound
};

inline void settings_default(Settings* s) {
    memset(s, 0, sizeof(*s));
    s->fov_deg = 120.0f;
    s->sensitivity = 2.0f;
    s->master_volume = 1.0f;
    s->sfx_volume = 1.0f;
    s->gravity_turn = 1.0f;
    s->bloom = 1.0f;
    s->crosshair = 1;
    s->show_debug = 1;
    s->gravity_indicator = 1;
    s->rumble = 0.6f;
    s->msaa = 4;
    s->shadows = 1;
    const u32 VK_SPACE_ = 0x20, VK_CONTROL_ = 0x11, VK_LBUTTON_ = 0x01, VK_RBUTTON_ = 0x02;
    const u32 defaults[ACT_COUNT][2] = {{'W', 0},         {'S', 0},           {'A', 0},  {'D', 0},           {VK_SPACE_, 0},
                                        {VK_CONTROL_, 'C'}, {'E', VK_RBUTTON_}, {'Q', 0}, {VK_LBUTTON_, 'F'}, {'R', 0}};
    memcpy(s->binds, defaults, sizeof(defaults));
}

// A readable name for a virtual key ("Space", "Mouse 1", "F", ...).
inline const char* key_name(u32 vk) {
    static char buf[8][16];
    static u32 next;
    char* out = buf[next++ % 8];
    switch (vk) {
        case 0: return "-";
        case 0x01: return "Mouse 1";
        case 0x02: return "Mouse 2";
        case 0x04: return "Mouse 3";
        case 0x05: return "Mouse 4";
        case 0x06: return "Mouse 5";
        case 0x08: return "Backspace";
        case 0x09: return "Tab";
        case 0x0D: return "Enter";
        case 0x10: return "Shift";
        case 0x11: return "Ctrl";
        case 0x12: return "Alt";
        case 0x14: return "Caps Lock";
        case 0x20: return "Space";
        case 0x25: return "Left";
        case 0x26: return "Up";
        case 0x27: return "Right";
        case 0x28: return "Down";
        case 0xA0: return "Left Shift";
        case 0xA1: return "Right Shift";
        case 0xA2: return "Left Ctrl";
        case 0xA3: return "Right Ctrl";
        case 0xA4: return "Left Alt";
        case 0xA5: return "Right Alt";
    }
    if ((vk >= '0' && vk <= '9') || (vk >= 'A' && vk <= 'Z')) {
        out[0] = (char)vk;
        out[1] = 0;
    } else if (vk >= 0x70 && vk <= 0x87) {
        out[0] = 'F';
        u32 n = vk - 0x70 + 1;
        if (n >= 10) {
            out[1] = (char)('0' + n / 10);
            out[2] = (char)('0' + n % 10);
            out[3] = 0;
        } else {
            out[1] = (char)('0' + n);
            out[2] = 0;
        }
    } else {
        const char* hex = "0123456789ABCDEF";
        out[0] = 'k', out[1] = 'e', out[2] = 'y', out[3] = ' ', out[4] = hex[(vk >> 4) & 15], out[5] = hex[vk & 15], out[6] = 0;
    }
    return out;
}

// --- save slots ----------------------------------------------------------------------------------

#define SAVE_MAGIC 0x56535041u  // "APSV"
#define SAVE_VERSION 1u
#define SAVE_SLOTS 3
#define SAVE_MAX_LEVELS 64

struct LevelProgress {
    char name[LEVEL_NAME_MAX];
    u32 cores_mask;   // bit k: the level's k-th Core (in level order) has been found
    u32 cores_total;  // Cores the level has
    u32 visited;
    u32 shards_best;  // most shards collected in one visit
};

struct SaveSlot {
    BlobHeader h;
    u32 used;
    u32 unlocked_powers;    // PowerState::unlocked bits
    f32 play_time;          // seconds
    char level[LEVEL_NAME_MAX];  // where you were (resume there)
    u32 level_count;
    LevelProgress levels[SAVE_MAX_LEVELS];
    u32 trials_size;   // speed-challenge best times: trial_book_serialize output (game/trials.h)
    u8 trials[sizeof(TrialBook) + 64];
};

inline u32 popcount32(u32 v) {
    u32 n = 0;
    for (; v; v &= v - 1) ++n;
    return n;
}

inline u32 save_total_cores(const SaveSlot* s) {
    u32 n = 0;
    for (u32 i = 0; i < s->level_count && i < SAVE_MAX_LEVELS; ++i) n += popcount32(s->levels[i].cores_mask);
    return n;
}

inline LevelProgress* save_level(SaveSlot* s, const char* name, bool create) {
    for (u32 i = 0; i < s->level_count && i < SAVE_MAX_LEVELS; ++i)
        if (strcmp(s->levels[i].name, name) == 0) return &s->levels[i];
    if (!create || s->level_count >= SAVE_MAX_LEVELS || !name || strlen(name) >= LEVEL_NAME_MAX) return nullptr;
    LevelProgress* l = &s->levels[s->level_count++];
    memset(l, 0, sizeof(*l));
    memcpy(l->name, name, strlen(name) + 1);
    return l;
}

// Records Core `ordinal` (0-based, in level order) of `level`. Returns true if it is new.
inline bool save_mark_core(SaveSlot* s, const char* level, u32 ordinal, u32 cores_in_level) {
    LevelProgress* l = save_level(s, level, true);
    if (!l || ordinal >= 32) return false;
    l->cores_total = cores_in_level;
    u32 bit = 1u << ordinal;
    if (l->cores_mask & bit) return false;
    l->cores_mask |= bit;
    return true;
}

inline void slot_file_name(u32 slot, char* out) {  // "slotN.bin"
    memcpy(out, "slot0.bin", 10);
    out[4] = (char)('0' + (slot % 10));
}
