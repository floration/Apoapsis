#pragma once
// .pak files (handoff "Assets and levels"): a header, a table of contents, then raw blobs that
// are copied straight into memory. Written by the offline baker (code/tools/baker_main.cpp),
// read by game.dll. All values little-endian, 4-byte aligned.

#include <cstring>

#include "core/core_types.h"

#define PAK_MAGIC 0x4B415041u  // "APAK"
#define PAK_VERSION 1u

struct PakHeader {
    u32 magic;
    u32 version;
    u32 entry_count;
    u32 reserved;
};

struct PakEntry {
    char name[24];
    u32 offset;  // from the start of the file
    u32 size;    // bytes
};

// Level blobs.
#define PAK_LEVEL_VERTICES "vertices"   // PakVertex[]
#define PAK_LEVEL_INDICES "indices"     // u32[], triangles
#define PAK_LEVEL_SUBMESHES "submeshes" // PakSubmesh[] (one per glTF primitive)
#define PAK_LEVEL_GRAVITY "gravity"     // PakGravity[]
#define PAK_LEVEL_SPAWN "spawn"         // PakSpawn
#define PAK_LEVEL_KINEMATIC "kinematic" // PakKinematic[] (moving boxes)
#define PAK_LEVEL_ENTITIES "entities"   // PakEntity[] (pickups, checkpoints, hazards, launch pads)

struct PakVertex {
    f32 pos[3];
    f32 normal[3];
};

struct PakSubmesh {
    u32 first_index;
    u32 index_count;
    f32 color[4];  // linear base colour; a = checker strength
    u32 collide;   // 0: visual only (the Blender object had apo_collide = 0)
    u32 flags;     // CollFlag bits for its triangles (apo_phase = 1, apo_water = 1)
    u32 pad[2];
};

struct PakGravity {
    u32 shape;  // GravityShape
    i32 priority;
    f32 center[3];
    f32 rot[4];     // quat x, y, z, w
    f32 half[3];    // planar / directional / rounded box
    f32 length;     // line half length, ring radius
    f32 radius;     // reach
    f32 strength;
    f32 blend;
};

struct PakKinematic {
    u32 motion;     // KinMotion: 0 slide, 1 spin
    f32 center[3];
    f32 rot[4];
    f32 half[3];    // box half extents
    f32 axis[3];    // unit
    f32 amplitude;  // slide: metres each way
    f32 period;     // slide: seconds per back-and-forth
    f32 rate;       // spin: radians per second
    f32 color[4];
};

struct PakEntity {
    u32 type;  // EntityType
    f32 pos[3];
    f32 dir[3];  // the empty's up axis (launch direction)
    f32 radius;
    f32 value;   // launch speed
};

struct PakSpawn {
    f32 pos[3];
    f32 yaw;
};

// Finds an entry in a loaded pak; returns null if missing or out of bounds.
inline const void* pak_find(const u8* data, u64 size, const char* name, u32* out_size) {
    if (size < sizeof(PakHeader)) return nullptr;
    const PakHeader* h = (const PakHeader*)data;
    if (h->magic != PAK_MAGIC || h->version != PAK_VERSION) return nullptr;
    if (sizeof(PakHeader) + (u64)h->entry_count * sizeof(PakEntry) > size) return nullptr;
    const PakEntry* e = (const PakEntry*)(data + sizeof(PakHeader));
    for (u32 i = 0; i < h->entry_count; ++i) {
        if (strncmp(e[i].name, name, sizeof(e[i].name)) != 0) continue;
        if ((u64)e[i].offset + e[i].size > size) return nullptr;
        if (out_size) *out_size = e[i].size;
        return data + e[i].offset;
    }
    return nullptr;
}
