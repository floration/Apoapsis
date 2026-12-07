#pragma once
// The M1 flat-ground test map: a big checkered floor with stations for every movement case
// (steps, stairs, ramps either side of the walkable limit, a surf ridge, gap jumps, ledges for
// crouch-jumps, a crouch tunnel, corners, a quarter pipe and a hill). Built in code for now;
// levels move to Blender + the baker in M4.
//
// Every piece is an oriented box, drawn with the cube mesh and added to the collision world as
// 12 triangles. Rebuilt on every game.dll load, so editing this file and running
// `build.bat debug game` hot reloads the map.

#include "core/pak.h"
#include "game/player_move.h"

enum MapKind : u32 {
    MAP_PLAIN = 0,
    MAP_STEP,  // coloured by whether its height is within step_height
    MAP_RAMP,  // coloured by whether its slope is walkable
};

struct MapBox {
    u32 mesh;    // MESH_CUBE (half = half extents), MESH_SPHERE / MESH_TORUS (half.x = radius)
    i32 kin;     // moving platform index (pose from TestMap::kin), -1 if static
    u32 coll_flags;  // CollFlag bits of its triangles (phase wall, water)
    vec3 center, half;
    quat rot;
    vec4 color;  // linear RGB; a = checker strength in the shader
    u32 kind;
    f32 value;   // step height or ramp angle (degrees)
};

#define MAP_MAX_BOXES 240

enum MapId : u32 {
    MAP_FLAT = 0,     // M1: flat ground, one uniform gravity
    MAP_PLANETS,      // M2: planetoids with gravity fields
    MAP_ORBIT,        // M4: the Blender level assets/levels/orbit.pak
    MAP_GARDEN,       // World 1: the Blender level assets/levels/garden.pak
    MAP_BOSSES,       // boss test arenas: assets/levels/bosses.pak (keys 1-6 warp to each)
    MAP_COUNT,
};

struct TestMap {
    u32 count;
    MapBox boxes[MAP_MAX_BOXES];
    vec3 spawn_pos;
    f32 spawn_yaw;
    bool has_gravity;      // false: uniform default gravity along -Y
    GravityWorld gravity;
    KinSet kin;  // moving platforms
    // Baked levels (M4): one GPU mesh, drawn per submesh (one per Blender material/primitive).
    u32 level_mesh;  // MESH_INVALID when the map is built in code
    u32 submesh_count;
    PakSubmesh submeshes[128];
    // Gameplay entities as placed in the level (the live copies are in GameplayState).
    u32 entity_count;
    Entity entity_defs[MAX_ENTITIES];
};

// Fills the map and the collision world.
void test_map_build(TestMap* map, CollWorld* world);
// The M2 planetoid map: a start platform, two round planets, a cube planet and a pillar.
void planet_map_build(TestMap* map, CollWorld* world);
void map_build(u32 id, TestMap* map, CollWorld* world);
const char* map_name(u32 id);
// Builds a map from a baked level (.pak bytes). Fills the collision world, gravity, spawn and
// submeshes; the caller uploads the render mesh. Returns false (and why) if the data is unusable.
bool level_build(const u8* pak, u64 size, TestMap* map, CollWorld* world, char* why, u32 why_cap);
// The draw colour of a box under the current tuning (steps and ramps show their pass/fail).
vec4 test_map_color(const MapBox* b, const MoveTuning* m);
