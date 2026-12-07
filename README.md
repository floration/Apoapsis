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
```

`build.bat` finds MSVC through `vswhere` and the Vulkan SDK through `%VULKAN_SDK%` (or the newest `C:\VulkanSDK\*`), so it works from a plain command prompt.

Every build also runs the headless test suite (`apoapsis.exe --test`), and every normal launch runs the same suite on a background thread while you play, with the result shown in the top-left overlay and in `logs\apoapsis.log`.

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
