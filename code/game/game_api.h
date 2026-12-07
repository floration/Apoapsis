#pragma once
// The contract between the engine exe and game.dll.
//
// The exe owns the window, Vulkan device and all memory. game.dll owns gameplay state, which
// lives in a memory block the exe passes in, so reloading the DLL keeps the state. The game
// reaches the engine only through the EngineApi function table below. Bump GAME_API_VERSION
// whenever any struct in this file changes layout.

#include "core/core_log.h"
#include "core/core_math.h"
#include "core/core_types.h"

#define GAME_API_VERSION 15u

// ---------------------------------------------------------------------------------------------
// Input, sampled once per fixed tick.

enum PadButton : u16 {
    PAD_DPAD_UP = 0x0001,
    PAD_DPAD_DOWN = 0x0002,
    PAD_DPAD_LEFT = 0x0004,
    PAD_DPAD_RIGHT = 0x0008,
    PAD_START = 0x0010,
    PAD_BACK = 0x0020,
    PAD_LEFT_THUMB = 0x0040,
    PAD_RIGHT_THUMB = 0x0080,
    PAD_LEFT_SHOULDER = 0x0100,
    PAD_RIGHT_SHOULDER = 0x0200,
    PAD_A = 0x1000,
    PAD_B = 0x2000,
    PAD_X = 0x4000,
    PAD_Y = 0x8000,
};

struct PadState {
    u8 connected;
    u8 index;
    u16 buttons;   // PadButton bits held this tick
    u16 pressed;   // went down since last tick
    u16 released;  // went up since last tick
    vec2 left_stick;  // deadzoned, -1..1, +y = up
    vec2 right_stick;
    f32 left_trigger;  // 0..1
    f32 right_trigger;
};

// Keys are indexed by Win32 virtual-key code (VK_*; 'A'..'Z' and '0'..'9' are their ASCII
// codes). Mouse buttons use VK_LBUTTON / VK_RBUTTON / VK_MBUTTON.
struct TickInput {
    u64 tick_index;
    f32 dt;  // fixed tick length (1 ms by default; tick_hz in tuning/engine.cfg)
    u8 key_down[256];
    u8 key_pressed[256];   // went down at least once since the previous tick
    u8 key_released[256];  // went up at least once since the previous tick
    f32 mouse_dx;          // raw, unaccelerated counts since the previous tick (+x right)
    f32 mouse_dy;          // +y down (screen convention)
    f32 mouse_wheel;       // notches
    u8 mouse_captured;     // the game window owns the mouse (cursor hidden and clipped)
    PadState pad;
};

// ---------------------------------------------------------------------------------------------
// Per-frame render description produced by the game.

enum MeshId : u32 {
    MESH_CUBE = 0,    // unit cube centred on the origin
    MESH_SPHERE,      // unit-radius icosphere (core/mesh_gen.h), smooth normals
    MESH_TORUS,       // ring of radius 1 around Y, tube radius TORUS_MINOR (core/mesh_gen.h)
    MESH_ATMOSPHERE,  // sphere drawn as an additive atmosphere glow (color.rgb tint, color.a strength)
    MESH_COUNT,
};

struct DrawMesh {
    u32 mesh;         // MeshId, or an id from EngineApi::create_mesh
    u32 first_index;  // with index_count: a range of the mesh's indices (0, 0 = all of it)
    u32 index_count;
    mat4 model;
    vec4 color;  // linear RGB; a = strength of the world-space checker pattern (0 = plain)
};

#define RENDER_MAX_MESHES 256

// Placeholder sounds, synthesized by the engine at start (real assets arrive with the baker).
enum SoundId : u32 {
    SOUND_HUM = 0,  // low machine hum (moving platforms)
    SOUND_WHINE,    // bright buzzy tone; pitch changes make Doppler easy to hear
    SOUND_BEACON,   // short beeps twice a second, for judging direction
    SOUND_WIND,     // filtered noise loop; louder and brighter with speed
    SOUND_SLIDE,    // scraping noise loop while sliding
    SOUND_HOVER,    // Hover Pack thrust: hiss with a low buzz
    SOUND_ROLL,     // Shell Roll: rolling rumble
    // One-shots: played once from the start, kept alive to the end even after the emitter is gone.
    SOUND_JUMP,
    SOUND_LAND,
    SOUND_STEP,
    SOUND_HOP,      // a successful bunny hop
    SOUND_PICKUP,   // shard
    SOUND_CORE,     // core: a bright chord
    SOUND_HURT,
    SOUND_LAUNCH,
    SOUND_CHECKPOINT,
    SOUND_FIRE,     // Blast Launcher: rocket leaves
    SOUND_BLAST,    // explosion
    SOUND_GRAPPLE,  // grapple hooks on (a zip and a clack)
    SOUND_POWERUP,  // powerup equipped (pitch < 1: one ran out)
    SOUND_BOUNCE,   // springy boing (shell bounce, coil jump)
    SOUND_COUNT,
};
#define SOUND_FIRST_ONESHOT SOUND_JUMP


// A looping 3D sound. The engine renders each one through the owner's nanohrtf HRTF, relative to
// the camera's full orientation (so "up" follows gravity), and Doppler-shifts it from the
// emitter's and listener's velocities. `id` must stay the same from frame to frame for the same
// emitter; an id that disappears fades out.
struct SoundEmitter {
    u32 id;     // nonzero, stable
    u32 sound;  // SoundId
    vec3 pos;
    vec3 vel;   // m/s, for Doppler
    f32 gain;   // linear, at the reference distance (audio.cfg rolloff_ref_m)
    f32 pitch;  // playback rate multiplier, 1 = as synthesized
};

#define RENDER_MAX_EMITTERS 32

struct RenderFrame {
    vec3 camera_pos;
    // The camera's orientation is camera_basis * yaw about local +Y * pitch about local +X; the
    // camera looks down its local -Z. The engine builds it at the last moment before the view is
    // recorded, adding mouse motion that arrived after the game's latest tick (the CPU late
    // latch), so the aim on screen is as fresh as the newest raw mouse report.
    quat camera_basis;        // body frame (identity while "up" is world +Y)
    f32 camera_yaw;           // radians, as of the latest tick plus any extrapolation the game wants
    f32 camera_pitch;         // radians
    f32 look_rad_per_count;   // mouse counts -> radians (0 disables the late latch)
    f32 look_pitch_sign;      // -1 inverts mouse Y in the late latch (0 or 1: normal)
    f32 pitch_limit_rad;
    quat camera_rot;          // filled in by the engine
    f32 fov_x_deg;     // horizontal FOV
    f32 near_z;
    vec3 sun_dir;      // unit vector pointing toward the sun
    vec3 sun_color;
    vec3 ambient_color;
    vec3 clear_color;
    f32 bloom_strength;   // 0 = off
    f32 bloom_threshold;  // linear brightness where bloom starts
    f32 exposure;         // multiplier before the tonemap (0 means 1)
    u32 mesh_count;
    DrawMesh meshes[RENDER_MAX_MESHES];
    // Audio: the listener is camera_pos / camera_rot (after the late latch); this is its velocity.
    vec3 listener_vel;
    u32 emitter_count;
    SoundEmitter emitters[RENDER_MAX_EMITTERS];

    // Requests from the game to the engine, applied after the frame (menus and settings).
    u8 menu_open;           // a menu is up: free the cursor, and a click does not capture the mouse
    u8 capture_mouse;       // 1: capture the mouse now (a menu closed)
    u8 quit;                // 1: close the game
    u8 toggle_fullscreen;   // 1: toggle borderless fullscreen
    u8 hide_engine_hud;     // 1: hide the engine's debug lines (fps, GPU, tests) next frame
    i8 set_tearless;        // -1: no change; 0 / 1: present mode
    u8 set_msaa;            // 0: no change; 1, 2 or 4 samples
    i8 set_shadows;         // -1: no change; 0 / 1
    f32 set_master_volume;  // < 0: no change
};

struct FrameInput {
    f32 alpha;           // interpolation factor between the previous and the latest tick, 0..1
    f32 frame_dt;        // real seconds since the previous frame
    f32 screen_width;    // pixels
    f32 screen_height;
    f32 text_line_height;  // pixels, already DPI scaled
    f32 hud_top;         // first free y (pixels) below the engine's HUD lines
    u32 reload_count;    // how many times game.dll has been hot reloaded
    u8 paused;
    u8 mouse_captured;
    // Menus (game/ui.h): the cursor in client pixels, the left button, and the engine settings the
    // settings menu shows.
    f32 mouse_x, mouse_y;
    u8 mouse_down;     // left button held
    u8 mouse_clicked;  // left button went down since the previous frame
    u8 tearless;       // present mode: 0 TEARING, 1 TEARLESS
    u8 fullscreen;
    f32 master_volume;  // audio.cfg / settings, 0..2
    u8 msaa;            // graphics.cfg: 1, 2 or 4 samples
    u8 shadows;         // graphics.cfg: sun shadows on
    u8 pad_frame_[2];
};

// ---------------------------------------------------------------------------------------------
// Engine services available to the game.

struct EngineApi {
    void (*log)(LogLevel level, const char* message);
    void (*assert_failed)(const char* expr, const char* file, int line);

    // Debug draw. World-space lines, depth tested. Colors are linear RGBA.
    void (*draw_line)(vec3 a, vec3 b, vec4 color);
    void (*draw_arrow)(vec3 from, vec3 to, vec4 color);
    void (*draw_sphere)(vec3 center, f32 radius, vec4 color);
    void (*draw_capsule)(vec3 a, vec3 b, f32 radius, vec4 color);
    void (*draw_box)(vec3 center, vec3 half_extents, quat rotation, vec4 color);
    void (*draw_grid)(vec3 center, f32 half_size, f32 step, vec4 color);
    // Screen-space text at pixel position (x, y) from the top-left. Supports '\n'.
    void (*draw_text)(f32 x, f32 y, vec4 color, const char* text);

    // Files under <root>\replays\ (`name` is a plain file name, no folders). write_file writes
    // the parts back to back, atomically (temp file + rename). read_file returns the number of
    // bytes read into dst, or 0 if the file is missing or larger than `capacity`.
    bool (*write_file)(const char* name, const void* const* parts, const u64* sizes, u32 part_count);
    u64 (*read_file)(const char* name, void* dst, u64 capacity);

    // Baked assets under <root>\assets\ (path like "levels/orbit.pak"; no ".."). Returns the bytes
    // read into dst, or 0 if missing or larger than capacity.
    u64 (*read_asset)(const char* path, void* dst, u64 capacity);
    // Uploads a static mesh (6 floats per vertex: position, normal; u32 triangle indices) and returns
    // its id for DrawMesh::mesh, or MESH_INVALID. Calling again with the same key replaces it.
    u32 (*create_mesh)(const char* key, const f32* vertices, u32 vertex_count, const u32* indices, u32 index_count);
    // Last-write time of an asset (same paths as read_asset), 0 if missing. The engine re-bakes
    // assets_src\levels\*.glb in the background when they change, so polling this sees new levels.
    u64 (*asset_time)(const char* path);
    // Controller rumble (0..1 low / high frequency motors) for seconds; ignored without a pad.
    void (*rumble)(f32 low, f32 high, f32 seconds);

    // Menus: a filled rectangle and scaled text in screen pixels (drawn in call order with the text).
    void (*draw_rect)(f32 x, f32 y, f32 w, f32 h, vec4 color);
    void (*draw_text_scaled)(f32 x, f32 y, f32 scale, vec4 color, const char* text);
    // Save data under %LOCALAPPDATA%\Apoapsis\ (plain file names; same rules as write_file/read_file).
    bool (*write_save)(const char* name, const void* const* parts, const u64* sizes, u32 part_count);
    u64 (*read_save)(const char* name, void* dst, u64 capacity);
};

#define MESH_INVALID 0xFFFFFFFFu
#define MESH_DYNAMIC_BASE 64u
#define MESH_DYNAMIC_MAX 16u

// ---------------------------------------------------------------------------------------------
// Memory the exe hands to the game. Zeroed on first allocation.

struct GameMemory {
    void* storage;
    u64 storage_size;
};

// Everything game.dll exports, filled in by game_get_exports().
struct GameExports {
    u32 api_version;
    // Called after every (re)load before anything else. Must not reset state that already
    // exists in memory unless its layout version changed.
    void (*on_load)(GameMemory* memory, const EngineApi* engine);
    // Called when a tuning file is loaded or changes on disk. `file_name` is e.g. "camera.cfg".
    void (*on_tuning)(GameMemory* memory, const char* file_name, const char* text, u64 length);
    // One fixed simulation step.
    void (*tick)(GameMemory* memory, const TickInput* input);
    // Build this frame's render description; may also issue debug draw and HUD text.
    void (*frame)(GameMemory* memory, const FrameInput* input, RenderFrame* out);
};

typedef void GameGetExportsFn(GameExports* out);
#define GAME_GET_EXPORTS_NAME "game_get_exports"
