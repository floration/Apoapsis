# Apoapsis

A first-person 3D gravity platformer built on FPS movement tech (air-strafing, bunny hopping, slides, momentum), running on tiny planets. Original IP.

The engine is written from scratch in C++20 with MSVC on Windows, using only Vulkan 1.3, the C++ standard library and the Windows SDK. No other libraries. See [docs/handoff.md](docs/handoff.md) for the full spec, constraints and plan.

## Requirements

- Windows 10/11 x64
- Visual Studio 2022 Build Tools (MSVC, C++ workload, Windows SDK)
- Vulkan SDK 1.3 or newer (for `glslc` and the validation layers)
- Git LFS (`git lfs install`), for `assets_src/`

## Build and run

```bat
build.bat              :: debug build of everything
build.bat release      :: optimised build
build.bat debug game   :: rebuild only game.dll + shaders (hot reloads into a running game)
build.bat release package  :: release build copied to dist\Apoapsis\ (the weekly build)
build\debug\apoapsis.exe
play.bat               :: runs whichever of debug / release was built last
```

`build.bat` finds MSVC through `vswhere` and the Vulkan SDK through `%VULKAN_SDK%` (or the newest `C:\VulkanSDK\*`), so it works from a plain command prompt.

Every build also runs the headless test suite (`apoapsis.exe --test`), and every normal launch runs the same suite on a background thread while you play, with the result shown in the top-left overlay and in `logs\apoapsis.log`.

## Controls

| Input | Action |
| --- | --- |
| Mouse / right stick | look (the game captures the mouse on start; Esc releases it, click to recapture) |
| WASD / left stick | move |
| Space, mouse wheel / A | jump (the wheel is for bunny hopping) |
| Ctrl or C / B | crouch; at speed it is a slide; in the air it tucks your feet up (crouch-jump) |
| Left mouse or F / right trigger | use the equipped powerup (fire, hook, roll; see `tuning/powerups.cfg`) |
| Esc / Start | pause menu: resume, level select, back to the Waystation, restart, settings (FOV, sensitivity, key bindings, volumes, present mode, comfort), quit |
| R / Y | respawn |
| M | switch map: flat test map (M1; every powerup is lined up to the right of the spawn) / planetoids with gravity fields (M2) |
| N | noclip fly camera (N again drops you where you are) |
| F4 | debug overlay: contacts, ground normal, velocity, gravity |
| F7, F9, Shift+F9 | save the current run as `replays\last.rep`, instant replay of the current run, play the saved one |
| F11 or Alt+Enter | borderless fullscreen |
| F2 | present mode |
| F5, F6 | pause the simulation, step one tick (1 ms) |
| F8 | load test: adds 60 ms per frame to show the tick loop never spirals |
M, N, F4, F5-F9 and the boss-arena keys 1-6 are developer keys: they only work while **Debug text and keys** is on in the settings (the default), so a player who turns the debug text off cannot skip levels, noclip or freeze the game by accident. N and F9 still get you out of noclip and a replay.

The simulation runs fixed 1 ms ticks (1000 Hz). `tuning/engine.cfg` sets the rate and how much simulated time one slow frame may catch up (50 ms); both apply live.

## Latency

The frame loop follows the ideas in the owner's Quark latency report: the CPU waits for the GPU *before* reading input (never after), the mouse is summed by a TIME_CRITICAL raw-input thread, and the camera aim is latched from the newest mouse counts right before the view is recorded (so look is not held back by the 128 Hz tick or by interpolation). There are two present modes, both immediate flips with 3 swapchain images and the queue depth decided by the pacer: TEARING runs ULTRA pacing (input read scheduled so the frame reaches the GPU just as it goes idle, with a learnt safety margin), and TEARLESS runs LATENT SYNC (input read one learnt lead before the next vertical blank, read from `D3DKMTGetScanLine`, and the finished frame flipped inside the blank). The process runs ABOVE_NORMAL and the game thread HIGHEST while focused. The perf lines in the log report how old the oldest new mouse report was when the aim was latched.

## Levels (Blender)

Levels are made in Blender and exported as glTF binary (`.glb`) into `assets_src/levels/`. `build.bat` builds `bake.exe` and bakes every `.glb` into `assets/levels/*.pak`; while the game runs it also re-bakes a changed `.glb` in the background and reloads the level in place, so you can export from Blender and see the result straight away.

- Meshes are level geometry and collision (custom property `apo_collide = 0` makes one visual only). The material's Base Color is its colour; material property `apo_checker` sets the checker strength.
- Empties with custom properties are gameplay data: `apo_spawn = 1` (player start, facing the empty's +Y); `apo_gravity` = `point` / `inverted` / `planar` / `line` / `ring` / `box` / `directional` with `apo_radius`, `apo_strength`, `apo_priority`, `apo_blend`, `apo_length` (the empty's scale is the half size of planar, directional and box fields).
- Meshes with `apo_phase = 1` are phase walls (solid, but the Phase Cloak walks through them; keep them under 2 m thick). Meshes with `apo_water = 1` are water: not solid and they slow you, but with Frost Skates on they are ice you can stand and skate on.
- Empties with `apo_entity` are gameplay objects (the empty's +Z, Blender's up, is their up): `shard`, `core`, `checkpoint`, `hazard`, `launchpad` (`apo_speed`), `healthup`, `walker`, `flyer`, `anchor` (a grapple point; `apo_radius` is how far off the aim line it still snaps, default 2.5 m) and `powerup` with `apo_power` = `blast` / `grapple` / `skates` / `coil` / `hover` / `phase` / `shell` / `overdrive`. `apo_radius` overrides any trigger radius. Powerup pickups stay in the level, so a player who lost one can come back for it.
- Hub doors: an empty with `apo_warp = "<level name>"` (a name from `levels.txt`) and `apo_cores = N` opens once the save slot has N Cores; stepping in loads that level. Getting a Core in a level saves and brings you back to `waystation` a few seconds later. A warp to a level that is not in `levels.txt` yet stays shut (the baker says so).
- A cube with `apo_motion = "slide"` (`apo_axis`, `apo_amplitude`, `apo_period`) or `"spin"` (`apo_axis`, `apo_rate`) is a moving platform.
- `code/tools/blender/make_orbit_level.py` builds the test level "orbit" and shows all of the above: `blender -b --factory-startup --python code/tools/blender/make_orbit_level.py -- assets_src/levels/orbit.glb`
- `code/tools/blender/make_garden_level.py` builds World 1's first level, "Garden" (`garden.glb`), which the game starts in. M cycles flat -> planetoids -> orbit -> garden.

- `build\release\level_sim.exe assets\levels\<name>.pak` flies every launch pad with the game's own movement code (and the values in `tuning\movement.cfg` and `tuning\powerups.cfg`) and reports where each one lands (or that it respawns, keeps flying, or lands back on the pad). It also checks that no pickup, checkpoint, warp or goal is buried in solid geometry out of reach, and lists the ones floating in the void. `level_sim.exe <pak> tune <pad entity> <target field>` searches for a robust launch (still lands at +/-2 m/s) whose flight is closest to 2.2 s. Garden's pads are tuned this way (`PAD_TUNING` in `make_garden_level.py`).

- Levels play in the order of `assets_src/levels/levels.txt` (the game starts on the first; M steps through the list, then the test maps). The rest of a line after the level's name is its title, shown in the level select, the hub doors and the banners (`garden2  Thicket`). Current list: the Waystation hub, then World 1: garden (Garden), garden2 (Thicket), garden3 (Bloom), garden4 (Canopy).
- New levels use the toolkit `code/tools/blender/apo_level.py` (spheres, box/slab planetoids, log cylinders with line gravity, rings, peanuts, hollow shells with inverted gravity inside, domes, sliders, walls) and are built with `powershell -ExecutionPolicy Bypass -File code\tools\live\build_level.ps1 -Name <name>`: generate, bake, auto-tune every launch pad with level_sim, regenerate, and check (spawn, every pad, every checkpoint). Tuning lives in `code/tools/blender/tuning/`.

## Live level editing (play_live.bat)

`play_live.bat` starts the game with `--live`: once a second it saves a screenshot of the game's own
frame (read back from the GPU, never the desktop) to `live\shots\` with the player pose in a
`.txt` beside it, and keeps `live\player.txt` current. The title bar says LIVE EDIT while it runs.

Claude works the other end: `code\tools\live\live_take.ps1` collects each batch of 10 shots
(older unread shots are deleted), Claude reviews them, keeps running notes in `live
otes.md` and
edits the level with `code\tools\live\live_edit.ps1`, which runs
`code\toolslender\live_apply.py` in headless Blender. The game re-bakes and reloads the level in
place within a second. The edit script refuses anything within 4 m of the player or the spawn,
any gravity change that would act on the player right now, and more than 8 edits at once. Every
version of the level is kept in `live\history\`; `live_edit.ps1 -Ops undo` steps back one.
Everything under `live\` is local and ignored by git.

## Saves and settings

Save data lives in `%LOCALAPPDATA%\Apoapsis\`: `settings.bin` (all settings and key bindings) and `slot0.bin`..`slot2.bin` (Cores found per level, unlocked powerups, speed-challenge best times, where you were). Each file is a fixed-size struct with a magic, version, size and checksum (`code/game/save.h`); a damaged or older file is ignored, not half-read. The game starts on the title screen (three slots); the settings can skip it. Editing `tuning/camera.cfg` while the game runs copies its FOV and sensitivity into the settings.

## Debug tools, quality settings and performance

- `` ` `` (left of 1) opens the console: type a tuning name and a value to change it live (`jump_velocity 9.5`), a name alone to see it, `list <text>`, `map <n>`, `god`, `respawn`, `noclip`, `help`.
- F4: collision contacts, velocity, gravity fields and a speed graph of the last 5 s. The engine HUD shows GPU time per pass (shadow, scene, post) against the 144 fps budget and how many meshes were drawn or culled.
- In a replay (F9): Space pauses, Left/Right seek 2 s, Up/Down change speed, comma/period step a tick.
- `tuning/graphics.cfg`: MSAA, shadows and bloom, applied live (turn them down for integrated GPUs).
- `apoapsis.exe --perf` benchmarks the default level for 20 s with the camera sweeping, then writes frame-time percentiles, GPU pass times and a PASS/FAIL against the 144 and 60 fps budgets to `logs\perf.log`.
- `build.bat` checks the library rule: any `#include` that is not a project file, a C++ standard header, a Windows SDK header or `vulkan/vulkan.h` is reported (`code/tools/check_includes.ps1`).

## Logs

Every launch writes `logs\session_<date>_<time>.log` and a copy at `logs\latest.log` (the newest 30 sessions are kept). A session log has the build and commit, OS, CPU, RAM, displays and GPU; the test results; every Vulkan validation message; every key and mouse-button press, focus, resize, fullscreen and hotkey change; hot reloads; a performance summary every 5 seconds (fps, frame-time min/avg/max, hitches, ticks, dropped ticks, present mode, GPU memory); a gameplay snapshot every 5 seconds; and the shutdown summary. If the game crashes, the log ends with a symbolised call stack and a `.dmp` minidump is written next to it (`apoapsis.exe --crash-test` checks this). `apoapsis.exe --test` writes `logs\headless_tests.log`.

## Hot reload

While the game runs:

- Save any file in `tuning/` and it applies within a quarter second.
- `build.bat debug game` rebuilds `game.dll` and the shaders; the game swaps the DLL in and keeps its state (the tick counter and camera carry on).
- `build.bat debug shaders` rebuilds only the SPIR-V; pipelines are rebuilt live, and a shader that fails to compile leaves the old one running.

## Layout

```
build.bat     builds shaders, engine exe and game dll, then runs the tests
code/
  platform/   Win32 entry, window, Raw Input, XInput, timer, DLL hot reload
  core/       math, arenas, logging, asserts, config parsing, tests
  render/     Vulkan device, memory, swapchain, frame loop, debug draw, text
  game/       game.dll: gameplay (hot-reloadable)
  tools/      asset baker (later)
shaders/      GLSL, compiled to SPIR-V by build.bat
assets_src/   source art and audio (Git LFS)
tuning/       hot-reloaded .cfg files
docs/         handoff and design notes
```
