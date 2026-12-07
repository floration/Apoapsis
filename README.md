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

## Controls (M0 test scene)

| Input | Action |
| --- | --- |
| Click in the window | capture the mouse (Esc releases it) |
| Mouse / right stick | look |
| WASD / left stick | fly |
| Space, Ctrl / triggers | up, down |
| Shift / left stick click | fly faster |
| F11 or Alt+Enter | borderless fullscreen |
| F2 | toggle vsync (FIFO / mailbox) |
| F5, F6 | pause the simulation, step one tick |
| F8 | load test: adds 60 ms per frame to show the tick loop never spirals |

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
