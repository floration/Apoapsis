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
| R / Y | respawn |
| M | switch map: flat test map (M1) / planetoids with gravity fields (M2) |
| N | noclip fly camera (N again drops you where you are) |
| F4 | debug overlay: contacts, ground normal, velocity, gravity |
| F7, F9, Shift+F9 | save the current run as `replays\last.rep`, instant replay of the current run, play the saved one |
| F11 or Alt+Enter | borderless fullscreen |
| F2 | present mode |
| F5, F6 | pause the simulation, step one tick (1 ms) |
| F8 | load test: adds 60 ms per frame to show the tick loop never spirals |
The simulation runs fixed 1 ms ticks (1000 Hz). `tuning/engine.cfg` sets the rate and how much simulated time one slow frame may catch up (50 ms); both apply live.

## Latency

The frame loop follows the ideas in the owner's Quark latency report: the CPU waits for the GPU *before* reading input (never after), the mouse is summed by a TIME_CRITICAL raw-input thread, and the camera aim is latched from the newest mouse counts right before the view is recorded (so look is not held back by the 128 Hz tick or by interpolation). There are two present modes, both immediate flips with 3 swapchain images and the queue depth decided by the pacer: TEARING runs ULTRA pacing (input read scheduled so the frame reaches the GPU just as it goes idle, with a learnt safety margin), and TEARLESS runs LATENT SYNC (input read one learnt lead before the next vertical blank, read from `D3DKMTGetScanLine`, and the finished frame flipped inside the blank). The process runs ABOVE_NORMAL and the game thread HIGHEST while focused. The perf lines in the log report how old the oldest new mouse report was when the aim was latched.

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
