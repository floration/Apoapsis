#pragma once
// The M1 flat-ground test map: a big checkered floor with stations for every movement case
// (steps, stairs, ramps either side of the walkable limit, a surf ridge, gap jumps, ledges for
// crouch-jumps, a crouch tunnel, corners, a quarter pipe and a hill). Built in code for now;
// levels move to Blender + the baker in M4.
//
// Every piece is an oriented box, drawn with the cube mesh and added to the collision world as
// 12 triangles. Rebuilt on every game.dll load, so editing this file and running
// `build.bat debug game` hot reloads the map.

#include "game/player_move.h"

enum MapKind : u32 {
    MAP_PLAIN = 0,
    MAP_STEP,  // coloured by whether its height is within step_height
    MAP_RAMP,  // coloured by whether its slope is walkable
};

struct MapBox {
    vec3 center, half;
    quat rot;
    vec4 color;  // linear RGB; a = checker strength in the shader
    u32 kind;
    f32 value;   // step height or ramp angle (degrees)
};

#define MAP_MAX_BOXES 240

struct TestMap {
    u32 count;
    MapBox boxes[MAP_MAX_BOXES];
    vec3 spawn_pos;
    f32 spawn_yaw;
};

// Fills the map and the collision world.
void test_map_build(TestMap* map, CollWorld* world);
// The draw colour of a box under the current tuning (steps and ramps show their pass/fail).
vec4 test_map_color(const MapBox* b, const MoveTuning* m);
