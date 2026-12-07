# Gravity Platformer (title TBD) — Project Handoff

Dec 6, 2026 · @q

## Purpose of this handoff

You are taking over as project manager for a 3D gravity platformer in the spirit of Super Mario Galaxy, whose movement is built on FPS movement tech (air-strafing, bunny hopping, slides, momentum). The engine is written from scratch in C++ on Windows, using only Vulkan and Windows built-in APIs.

This doc is the single source of truth for scope, constraints, architecture and the plan. Nothing has been built yet; the project is at day zero.

- **Working title:** *TBD; shortlist under Open decisions, item 13*.
- **Your role:** break the plan into tickets, sequence the work, keep the constraints enforced, and bring the open decisions in this doc to the owner before the work that depends on them starts.
- **Owner:** the person who commissioned this doc. They make final calls on design direction, scope and anything listed under Open decisions.
- **How to use it:** read Vision and Hard constraints first, then Milestones. Update this doc as decisions land; do not let it drift from reality.

## Vision and pillars

The pitch: run, slide and bunny-hop around tiny planets, where gravity bends your momentum instead of killing it. Galaxy supplies the structure (hub, worlds, planetoids, collectibles, powerups, bosses); FPS games supply the feel (speed is earned through skill and kept through clever routing).

1. **Momentum is the reward.** Skilled players go faster through air-strafing, hop timing and slide chains. Nothing in the game silently clamps speed without a design reason.
2. **Gravity is a movement tool, not just a set piece.** Changing gravity redirects velocity. Slingshotting around a planetoid, dropping between gravity fields and surfing curved hulls are core techniques.
3. **Readable at speed.** The player always knows which way is down, where they are going to land and what will hurt them, even at high velocity.
4. **Small, dense levels.** Planetoids are compact playgrounds rich in routes, so mastery shows up as new lines through the same space.
5. **Tight engine, owned end to end.** Fixed-timestep, deterministic movement; no third-party code. Every system is small enough to understand and tune.

**Original IP only.** Galaxy and FPS games are reference points. No Nintendo or other third-party characters, names, music, assets or level layouts go into the game.

**Target platform:** Windows 10/11 x64, keyboard + mouse first, XInput controller supported. 1080p at 144 fps on a mid-range GPU (RTX 3060 class) is the performance target; 60 fps minimum on integrated graphics is a stretch goal.

## Hard technical constraints

The only libraries allowed are the Vulkan loader/headers and APIs that ship with Windows and the Windows SDK. Everything else is written in-house. Treat this as non-negotiable unless the owner changes it in writing.

- **Language:** C++20, compiled with MSVC (Visual Studio 2022 Build Tools). The C++ standard library is part of the language and is allowed, but keep it out of hot paths (no `std::function`, `std::shared_ptr` or per-frame heap allocation in the frame loop).
- **OS:** Windows 10/11 x64 only. No cross-platform abstraction layer beyond a thin `platform/` module.
- **Graphics:** Vulkan 1.3 core (dynamic rendering, synchronization2, descriptor indexing). Link `vulkan-1.lib` or load entry points via `vkGetInstanceProcAddr`.
- **Build-time tools are not libraries.** The Vulkan SDK's `glslc` (shader compiler) and validation layers, MSVC, RenderDoc, PIX and Blender are allowed as tools. Nothing from them is linked into the game.

| Need | Allowed approach | Not allowed |
| --- | --- | --- |
| Window, events | Win32 (`CreateWindowExW`, message loop) | GLFW, SDL |
| Mouse / keyboard | Raw Input (`WM_INPUT`) for unaccelerated mouse | DirectInput wrappers, SDL |
| Controller | XInput (`xinput1_4.dll`) | SDL\_GameController, GameInput redistributable |
| Timing | `QueryPerformanceCounter`, `timeBeginPeriod` | — |
| Threads, jobs | Win32 threads / `std::thread`, own job system | TBB, enkiTS |
| Math | Own vec/quat/mat library | GLM, DirectXMath (header-only but outside the rule; owner may allow) |
| GPU memory | Own suballocator over `vkAllocateMemory` | Vulkan Memory Allocator (ships with the SDK but is a separate library) |
| Shaders | GLSL compiled to SPIR-V offline with `glslc` | shaderc/glslang linked at runtime |
| Images | WIC (Windows Imaging Component) in the asset tool, then own binary format | stb\_image, libpng |
| Models | Own glTF 2.0 importer (own JSON parser) in the asset tool | Assimp, cgltf, tinygltf |
| Physics, collision | Own capsule/sphere/mesh collision and BVH | Jolt, PhysX, Bullet |
| Audio | XAudio2 (WAV, ADPCM, xWMA natively) | FMOD, Wwise, miniaudio, stb\_vorbis |
| Text, fonts | DirectWrite/GDI to bake a glyph atlas in the tool, own renderer | FreeType, stb\_truetype |
| UI, debug UI | Own immediate-mode UI | Dear ImGui |
| Compression | Windows Compression API (`cabinet.dll`) if needed | zlib, LZ4 |
| Save data | Own binary file under `%LOCALAPPDATA%` via `SHGetKnownFolderPath` | — |

Practical rule for reviews: any `#include` that is not a project header, a C++ standard header, a Windows SDK header or `vulkan/vulkan.h` fails review.

## Game design outline

The baseline is a hub, five themed worlds plus a finale, and about 60 collectible Cores. Counts below are planning targets for scoping, not commitments; the owner confirms them at the vertical-slice review.

### Structure

- **Hub: the Waystation.** A small, explorable space station built around its own planetoid. It is a movement playground too: players practise techniques there between levels. Domes on the station open as Cores are collected; each dome leads to one world.
- **Worlds (5 + finale).** Each world has a theme, 4 levels and a boss. Suggested themes: garden/tutorial, foundry, ice ring, gas giant moons, derelict fleet; the finale is a gauntlet combining all mechanics.
- **Levels.** A level is a cluster of 3–8 planetoids joined by launch pads and gravity rails. Each level has 2–3 Cores (the main collectible), each tied to a different objective in the same space.
- **Core count.** About 60 total. Boss doors need fixed counts (e.g. 8, 18, 30, 42, 55); the finale needs 55.
- **Secondary collectibles.** Shards (common pickups that refill health and count toward a bonus Core per level) and hidden Comet Medals for speedrun challenges.

### Objective types

1. Reach the goal (main route).
2. Speed challenge: reach the goal under a par time, with Bronze/Silver/Gold medals and a ghost of your best run.
3. Hunt: collect 5 scattered items across the planetoids.
4. Combat: clear an arena or defeat a mini-boss.
5. Hidden: a secret Core reached only through a movement trick (long slide, slingshot, wall-run chain).

### Powerups

All powerups are original. Each one changes how momentum works, which is the FPS twist on Galaxy's suits.

| Powerup | What it does | Movement interaction | Earliest world |
| --- | --- | --- | --- |
| Blast Launcher | Fires slow rockets that knock back enemies and the player | Rocket jumps, self-boost mid-air | 1 |
| Grapple Line | Hook to anchor points and surfaces | Gravity-aware pendulum swings, slingshots around planetoids | 2 |
| Frost Skates | Near-zero ground friction; freezes water | Surfing curved hulls, extended slides | 3 |
| Coil Boots | Charge a crouch to store a big jump | Each consecutive bunny hop adds extra speed | 2 |
| Hover Pack | Short, refuelling thrust | Air control and route recovery; limited fuel | 4 |
| Phase Cloak | Pass through phase walls; immune to some hazards | Shortcut routes through geometry | 4 |
| Shell Roll | Become a rolling ball | Momentum builds on slopes; bounces off walls | 3 |
| Overdrive | Short invincibility, no speed cap | Pure speed reward; usually placed before a long run | 1 |

### Bosses

One boss per world plus a final boss. Each boss tests the world's main technique, and each fight has 3 phases with a clear tell before each attack.

- World 1: a walker on a small planetoid that is weak to rocket jumps onto its back.
- World 2: a drill worm that burrows through a hollow planet, so the fight moves between the outer surface and the inside.
- World 3: an ice turret on a ring world, beaten by surfing the ring to outrun its beam.
- World 4: a gravity-shifting ship that flips which planetoid is "down" during the fight.
- World 5: a fleet commander fought across several moving hulls using grapple swings.
- Finale: a multi-phase fight that uses every powerup in sequence.

### Player state

Health is 3 pips (6 with a health-up), and touching a Shard restores one. Falling into a void (out of all gravity fields) costs one pip and respawns the player at the last checkpoint. Lives are not used; the owner can add them later.

### Persistence

Save data stores Cores, medals, best times, ghosts, settings and unlocked powerups. There are 3 save slots plus autosave on every Core.

## Movement and gravity spec

Movement is Quake/Source-style acceleration computed in the player's local gravity frame, at a fixed 128 Hz tick. Velocity is always stored in world space, so momentum is preserved automatically when gravity changes; only the up/tangent split is recomputed each tick.

### Local frame

- Each tick, sample the gravity field at the player's centre to get `g`. Physics up is `-normalize(g)`.
- Split velocity into a vertical part (along up) and a tangential part (in the tangent plane). Ground movement, friction and air-strafing act only on the tangential part; gravity acts on all of it.
- The *body* up (used for the capsule's orientation and the camera) slews toward physics up at a capped rate (start at 8 rad/s). That stops the view snapping when the player crosses between fields.
- Never store velocity in local coordinates. A world-space vector carried across a field change is what makes slingshots and gravity drops feel right.

### Acceleration and friction

The core accelerate function is the Quake one: add speed only along the wish direction, up to the wish speed.

```latex
\text{add} = \max\left(0,\ \min\left(a \cdot w \cdot \Delta t,\ w - \mathbf{v}\cdot\hat{\mathbf{d}}\right)\right), \quad \mathbf{v} \leftarrow \mathbf{v} + \text{add}\,\hat{\mathbf{d}}
```

Here a is the acceleration constant, w the wish speed, d the wish direction in the tangent plane and v the velocity. In the air, w is capped to a small value, which is what makes air-strafing possible: turning the view while strafing keeps v·d low, so speed keeps being added. Ground friction removes `max(speed, stop_speed) × friction × Δt` per tick, and is skipped on the landing tick when a jump is buffered (this is what lets bunny hopping work).

### Starting tuning values

Units are metres and seconds; 1 world unit = 1 m. These are first-pass values to tune in M1, kept in a hot-reloadable text file.

| Parameter | Start value | Notes |
| --- | --- | --- |
| Tick rate | 128 Hz | Fixed; rendering interpolates between ticks |
| Run wish speed | 8 m/s | Crouch-walk 3 m/s |
| Ground acceleration | 10 /s | Multiplied by wish speed |
| Ground friction | 6 /s |  |
| Stop speed | 2 m/s | Friction floor at low speed |
| Air acceleration | 12 /s |  |
| Air wish-speed cap | 0.6 m/s | Controls air-strafe gain |
| Default gravity | 25 m/s² | Per-field override |
| Jump velocity | 8.5 m/s | About 1.45 m jump height at default gravity |
| Jump buffer | 100 ms | Pressed before landing still counts |
| Coyote time | 80 ms | Jump allowed just after leaving a ledge |
| Walkable slope | 50° | Measured against current physics up |
| Step height | 0.4 m |  |
| Slide entry speed | 9 m/s | Below this, crouch is a crouch |
| Slide friction | 0.8 /s | Slopes add speed along gravity |
| Capsule | 1.8 m tall, 0.35 m radius | 1.0 m tall crouched/sliding |

### Techniques (must-have for M1–M2)

- **Air-strafe and strafe-jump:** speed gain from the accelerate function above. No hidden caps.
- **Bunny hop:** jump buffer plus friction skip on the landing tick. Auto-hop when jump is held is an accessibility option, off by default.
- **Crouch-jump:** crouching in the air pulls the capsule's feet up to clear ledges.
- **Slide and slide-hop:** low-friction slide from a run; jumping out of a slide keeps its speed.
- **Surf:** surfaces steeper than the walkable slope deflect velocity (Quake `ClipVelocity`, overbounce 1.001) instead of stopping it, so curved hulls and ramps can be surfed.
- **Wall-run and wall-jump:** wall-run for up to 1.2 s on near-vertical surfaces, then a wall-jump that kicks off along the wall normal.
- **Mantle:** automatic ledge climb when the player hits a ledge within 0.6 m of head height while holding forward.
- **Spin:** a melee spin (Galaxy's signature move) that stuns enemies and gives one small upward boost per airtime.
- **Ground pound:** a fast slam along gravity that bounces the player if jump is held as they land.

### Gravity fields

A gravity field is a volume with a shape, a strength, a falloff and a priority. At each point, the highest-priority field containing the point wins; fields of equal priority blend by weight (distance inside their boundary). Outside every field is void: falling into it costs health and respawns the player.

| Field | Pull direction | Used for |
| --- | --- | --- |
| Point (sphere) | Toward the centre | Round planetoids |
| Inverted sphere | Away from the centre | Walking inside a hollow planet |
| Planar (box volume) | One fixed direction | Flat platforms, "normal" areas |
| Line / cylinder | Toward the nearest point on a segment | Tubes, pillars, capsule planetoids |
| Ring / torus | Toward the nearest point on a circle | Ring worlds |
| Rounded box | Toward the nearest point on an inner box | Cube planetoids with walkable edges |
| Spline tube | Toward the nearest point on a curve | Gravity rails between planetoids |
| Directional zone | Fixed direction, overrides others | Gravity-flip switches, boss phases |

### Collision

- Player is a capsule; enemies are spheres or capsules; levels are static triangle meshes in a BVH, plus moving and rotating kinematic meshes.
- Movement is swept collide-and-slide (up to 4 iterations per tick), followed by a ground check swept along physics down.
- Ground snapping keeps the player on curved surfaces at walking speed, but at high speed the player should launch off a crest like a ramp. The snap distance shrinks as speed rises; tune this in M2.
- On moving or rotating platforms and planetoids, the player inherits the platform's velocity at the contact point and keeps it on jump-off.

### Camera

- First person is the default. Yaw rotates around body up; pitch is clamped to ±89° from body up.
- When body up changes, the camera frame is rotated by the minimal rotation from the old up to the new one (parallel transport). That keeps the player's aim stable instead of snapping or rolling.
- Comfort options: up-slew speed, FOV (80–120°), optional speed-based FOV kick, optional gravity indicator in the HUD, motion-blur off by default.
- A third-person camera (for showing off, bosses and a possible accessibility mode) is in scope but secondary. See Open decisions.

### Determinism and replays

The simulation is a pure function of the previous state and the tick's input. Inputs are recorded each tick, which gives replays and ghosts nearly for free and makes movement bugs reproducible. Ghosts also store positions every 8 ticks so they stay correct across builds when float results drift.

## Engine architecture

The engine is a small exe (platform, core, renderer, physics, audio, assets) with all gameplay in `game.dll`, built from scratch on Vulkan and Windows APIs. An offline asset baker turns Blender/glTF, images and fonts into `.pak` files the game loads directly.

&#91;embedded content: engine architecture · game DLL, 4 engine services, core, platform, offline baker\]

Each layer only calls the layers below it; the game DLL reaches the engine through one function table passed in at load, which is what makes hot reload safe.

### Frame loop

1. Pump Win32 messages; read Raw Input and XInput into this frame's input.
2. Add elapsed time to the accumulator and run 0–8 fixed ticks at 128 Hz. Each tick: sample gravity, move the player, resolve collision, update entities and triggers.
3. Render the scene interpolated between the last two tick states.
4. Send this frame's sound events to XAudio2.
5. Present. In debug builds, check for a new `game.dll` or changed tuning files.

### Renderer

- Vulkan 1.3 with dynamic rendering (no render-pass objects), synchronization2, 2 frames in flight.
- Bindless textures through descriptor indexing; one large vertex/index buffer per level.
- Passes: cascaded shadows from one sun, opaque forward pass with toon shading, starfield sky and planet atmosphere rims, transparents and particles, post (bloom, tonemap), then UI and debug overlay.
- Anti-aliasing: 4x MSAA first; revisit if it costs too much.
- GPU timestamps on every pass, shown in the perf HUD.

### Physics and gravity

- Level meshes are baked into a static BVH offline; moving parts are kinematic meshes with their own transforms.
- Gravity fields live in a uniform grid so a point query checks only nearby fields.
- All queries are swept (capsule and sphere casts), so nothing tunnels at bunny-hop speeds.

### Audio

XAudio2 mastering voice with music and SFX submixes, a pool of 64 source voices, and X3DAudio (part of the XAudio2 SDK) for 3D panning. Music streams from disk as xWMA or ADPCM.

### Assets and levels

- `.pak` = header, table of contents, then raw blobs ready to copy into GPU or game memory.
- Levels are authored in Blender. Gravity fields, spawn points, launch pads and splines are Blender empties with custom properties, exported in glTF `extras` and read by the baker.

### Entities

Fixed-size pools per entity type, addressed by generation-checked handles. Behaviour is plain update functions and small state machines; there is no generic ECS.

### Debug tools (built alongside, not after)

- Console with tunable variables, a free-fly camera and a pause/step-tick control.
- Overlays: gravity field shapes and directions, velocity vectors, speed graph, collision contacts and normals.
- Replay scrubber for recorded runs, and a perf HUD with CPU and GPU frame times.

## Repository layout, build and conventions

One repo, one `build.bat`, a unity build with MSVC, and the game logic in a hot-reloadable DLL so movement can be tuned without restarting.

### Layout

```
build.bat            builds tools, shaders, assets, engine exe, game dll
code/
  platform/          Win32 entry, window, Raw Input, XInput, timer, files, threads, DLL hot reload
  core/              math, arenas, containers, strings, logging, asserts, hashing
  render/            Vulkan device, memory, swapchain, frame loop, passes, materials, debug draw, text
  physics/           shapes, BVH, sweeps, collide-and-slide, gravity fields
  audio/             XAudio2 device, voices, mixer, WAV/ADPCM loading
  game/              (game.dll) player movement, camera, entities, enemies, powerups, bosses, levels, UI, save
  tools/             asset baker: glTF importer, WIC textures, DirectWrite font atlas, level export
shaders/             GLSL sources, compiled to SPIR-V by build.bat
assets_src/          Blender files, glTF exports, WAV, PNG (Git LFS)
assets/              baked .pak files (build output, not committed)
tuning/              movement.cfg, camera.cfg and other hot-reloaded text files
docs/                this handoff, design notes, technique write-ups
```

### Build

- `build.bat debug|release` calls `cl.exe` directly: one translation unit for the exe, one for `game.dll`, one per tool.
- Flags: `/std:c++20 /W4 /WX /EHs-c- /GR-`, with `/Zi` always and `/O2` in release.
- Shaders are compiled with `glslc` from the Vulkan SDK. The asset baker runs only when sources are newer than outputs.
- The exe owns the window, Vulkan device and memory; `game.dll` owns gameplay state in a memory block the exe passes in. Reloading the DLL keeps the game state.
- If the owner prefers a Visual Studio solution or CMake for debugging, they can be added later as build tools; no library rules change.

### Conventions

- No exceptions, no RTTI, no global constructors with side effects. Errors are return values plus asserts.
- Memory comes from arenas: permanent, per-level, per-frame. Nothing is allocated on the heap per frame.
- Vulkan validation layers are on in debug builds, and any validation error is a bug.
- Gameplay numbers live in `tuning/` files, never as literals in code.
- Git, trunk-based: short-lived branches, each merged with a one-paragraph description and a short clip for anything that changes feel.

### Definition of done (every ticket)

- [ ] Builds clean in debug and release with `/W4 /WX`
- [ ] Zero Vulkan validation errors in the test scene
- [ ] Holds frame-time budget in the perf test scene
- [ ] Tuning values in `tuning/`, not code
- [ ] No new `#include` outside the allowed set
- [ ] Demo clip or replay attached for movement or feel changes

## Milestones and roadmap

Nine milestones run in sequence, and nothing past M2 starts until the owner has signed off movement feel on flat ground (M1) and on planetoids (M2). The vertical slice (M6) is the one go/no-go point for full content production.

&#91;embedded content: roadmap · 9 milestones, each with its gate\]

No dates are set yet; they come after the owner answers decision 4 (schedule and budget). Plan sprints to milestone gates, not to dates, until then. Debug tooling ships inside each milestone, not as a later phase.

## Risks and mitigations

The biggest risk is that FPS speed and small-planet gravity fight each other; the second is the size of a from-scratch engine. Both are tackled first, in M1 and M2, before content production commits to anything.

| Risk | Why it matters | Mitigation |
| --- | --- | --- |
| Bunny-hop speeds exceed escape velocity on small planetoids | Skilled players fly off into the void; levels break | Prototype in M2 with real speeds. Options: stronger gravity on small bodies, per-field drag near the edge, or levels designed around orbits. Owner decides (see Open decisions). |
| Disorientation and motion sickness in first person with changing up | Players quit; reviews punish it | Up-slew rate, parallel-transport camera, comfort settings, gravity indicator, early playtests with people outside the team. |
| Custom collision is fragile (tunnelling, stuck capsules, jitter on curved meshes) | Movement feel depends on it entirely | Swept tests only, collision unit tests with recorded replays, a debug view of contacts and normals, and a stress map of curved and sharp geometry. |
| Raw Vulkan scope (sync, memory, swapchain resize) | Weeks lost to rendering plumbing | Vulkan 1.3 dynamic rendering and synchronization2; one simple forward renderer first; validation on always; RenderDoc captures in bug reports. |
| No content tools (no third-party editor or importer) | Level production stalls | Blender plus custom properties exported via glTF, own importer in M4, gravity fields authored as Blender empties. Revisit an in-engine editor after the vertical slice. |
| Audio formats limited to what XAudio2 handles | Music file sizes, no Ogg | ADPCM or xWMA; music streamed from disk. |
| Scope: 5 worlds, 6 bosses, 8 powerups | Typical solo or small-team overrun | Vertical slice first; full production only after the slice passes. Cut list agreed with the owner up front (World 5 and 2 powerups first to go). |
| Determinism drift breaks ghosts across builds | Speedrun features look broken | Ghosts also store sparse positions; replays tagged with a build hash. |

## Open decisions

These are not settled yet. Bring each to the owner before the milestone that needs it; the recommendation is the default if the owner has no preference.

| # | Decision | Options | Recommendation | Needed by |
| --- | --- | --- | --- | --- |
| 1 | Camera perspective | First person / third person / both | First person primary; third person as an option for bosses and accessibility | M1 |
| 2 | Team and who writes the code | Owner codes / Claude coding agents / mix | Claude coding agents on tickets, owner reviews and plays every build | M0 |
| 3 | Who makes art, audio and music | Owner / contractors / programmer art for now | Programmer art through the vertical slice, then decide | M3 |
| 4 | Schedule and budget | No dates given | Agree a date for the vertical slice first; plan the rest after it | M0 |
| 5 | High-speed behaviour on small planetoids | Truthful physics / stronger small-body gravity / edge drag | Truthful physics, with stronger gravity on small bodies; decide after M2 playtests | M2 |
| 6 | C++ standard library use | Allowed / banned | Allowed outside hot paths | M0 |
| 7 | DirectXMath (a Windows SDK header) | Allowed / own math only | Own math only, to keep the rule simple | M0 |
| 8 | Art direction | Stylised toon / low-poly flat / PBR | Stylised toon (cheap to render, readable at speed) | M3 |
| 9 | Level authoring tool | Blender + glTF / in-engine editor | Blender for the slice; revisit an in-engine editor after | M4 |
| 10 | Online features | None / leaderboards via WinHTTP | None; local ghosts and medals only | M7 |
| 11 | Lives system | Health only / lives + game over | Health only | M5 |
| 12 | Minimum hardware | Mid-range GPU / integrated graphics | Mid-range GPU required, integrated as a stretch goal | M0 |
| 13 | Final title | *Shortlist: Perigee, Slingshot, Escape Velocity, Tidal Lock, Hyperbolic, Moonhop, Apoapsis, Lagrange, Sidereal, Starstrafe* | Owner picks; run a trademark and Steam search before committing | M8 |

## First two weeks: PM action plan

Week 1 settles the M0 decisions and starts the foundation tickets. Week 2 should end with a window, a Vulkan-rendered cube, a fixed-tick loop and hot reload working, so M1 movement work can start in week 3.

### Week 1

- [ ] Walk the owner through this doc and settle open decisions 2, 4, 6, 7 and 12; also get a first answer on 1 (camera)
- [ ] Create the repo with the layout above, `build.bat`, `.gitignore` and Git LFS for `assets_src/`
- [ ] Turn M0 and M1 into tickets with acceptance criteria (starter list below)
- [ ] Agree a working cadence with the owner: one playable build and a short status note each week
- [ ] Start T-001 to T-004

### Week 2

- [ ] Finish T-005 to T-009
- [ ] First weekly build to the owner: window, spinning cube, debug text, hot reload demo
- [ ] Book the M1 feel review: the owner plays the flat-ground movement test once T-011 lands

### Starter tickets

| ID | Ticket | Acceptance criteria | Milestone |
| --- | --- | --- | --- |
| T-001 | Win32 window and message loop | Per-monitor DPI aware, borderless fullscreen toggle, clean shutdown | M0 |
| T-002 | Input: Raw Input and XInput | Unaccelerated mouse deltas, key states, controller sticks; sampled once per tick | M0 |
| T-003 | Fixed-tick main loop | 128 Hz simulation, render interpolation alpha, no spiral of death under load | M0 |
| T-004 | Core library | vec/quat/mat math with unit tests, arenas, logging, asserts | M0 |
| T-005 | Vulkan bring-up | Instance, device, swapchain, resize, validation in debug, frames in flight | M0 |
| T-006 | GPU memory and uploads | Suballocator over a few large blocks, staging ring buffer | M0 |
| T-007 | Shader pipeline and first mesh | `glslc` in `build.bat`, depth-tested cube with simple lighting | M0 |
| T-008 | Debug draw and text | Lines, spheres, capsules, arrows; GDI-baked font atlas for on-screen text | M0 |
| T-009 | Hot reload | `game.dll` reload keeps state; `tuning/*.cfg` reload on save | M0 |
| T-010 | Capsule collide-and-slide | Swept capsule vs boxes and triangle meshes, step-up, slope limit, unit tests | M1 |
| T-011 | Flat-ground FPS movement | Accelerate/friction/air-strafe/bunny hop/crouch/slide per spec; speedometer HUD | M1 |
| T-012 | Input recording and replay | Record and replay a run exactly within the same build | M1 |
