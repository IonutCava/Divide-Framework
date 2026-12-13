# Agent Instructions for Divide-Framework

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Project overview

- Divide-Framework is a C++23 game engine and editor. Engine code is under `Source/`; assets are under `assets/`.
- The framework is 3D-first and must not limit the kinds of 3D games it can build, from side-scrollers, RTS, FPS, and racing games to open-world MMOs. 2D is not a focus, but never make changes that would prevent adding 2D support later. Keep engine systems genre-agnostic and leave genre-specific assumptions to game projects.
- `Source/EngineMain.cpp` starts the application. Executable entry points are `Source/Executable/main.cpp` and `Source/ProjectManager/ProjectManager.cpp`.
- CMake configuration lives in the repository root and `Source/CMakeLists.txt`. Dependencies use recursive submodules and vcpkg.
- Treat source code and build configuration as authoritative when notes disagree.

## Documentation

- Keep `README.md` focused on the project, dependencies, and human build/run instructions.
- Keep project-wide agent guidance here. Put subsystem details in `docs/architecture/` and reusable procedures in `.github/skills/`.
- Keep this file focused on stable concepts and coding standards. Omit temporary findings and one-off implementation details.
- Update relevant guides when a code change affects documented behavior. Link new architecture guides from `docs/architecture/index.md` and the routing table below.
- Record durable architectural decisions in `docs/decisions/` when needed. Keep temporary notes in session artifacts.
- Use source paths and symbols in documentation. Distinguish implemented behavior from planned work.

## Coding standards

- Performance is the top priority. Target frames of 16.66 ms or less; faster is better. Scale work to the available hardware: stay interactive on slow CPUs and on every Vulkan 1.4 capable GPU, and scale up to use high-end CPUs and GPUs fully when they are present.
- Memory is the exception to scaling. Be careful with RAM and VRAM regardless of how much is available, judge each allocation carefully, and avoid memory thrashing and per-frame allocation churn.
- Favor data-oriented designs, contiguous storage, batching, and parallel work where they fit. Keep hot paths simple and avoid unnecessary allocations.
- Keep system boundaries generic. Feature-specific policy belongs to the owning scene or subsystem, not shared infrastructure.
- Use EASTL only where it offers a real win over modern STL: per-instance allocators, fixed-capacity and intrusive containers, `vector_map`, `ring_buffer`, capacity controls, cheaper Debug iteration, and `eastl::fixed_function` for callbacks that must never allocate. Otherwise use `std` (`std::atomic`, `std::array`, `std::min`/`std::max`, `std::function` where allocation does not matter). Do not swap types for consistency alone. Use existing engine aliases where available, and preserve required ordering, lifetime, and thread-safety guarantees. See [EASTL versus the standard library](docs/decisions/0005-eastl-versus-std.md).
- Prefer lock-free handoff (`moodycamel::ConcurrentQueue`, atomics, per-worker output) over locks guarding STL or EASTL containers. When a lock is unavoidable, keep it off per-frame paths, hold it briefly, and never hold it across a task wait.
- Do not load, unload, or validate resources or scene-graph structure inside the per-frame scene update. Queue the work and apply it at frame start or frame end, while the GPU is busy rendering. See [Scene loading](docs/architecture/scene-loading.md#frame-phases).
- Use the `Attorney` pattern for controlled access to private or protected members. Attorney helpers must be declared as `class` and expose only the required operations.
- Keep code portable across Windows, Linux, and macOS on x64 and arm64. Guard platform-specific APIs and provide portable alternatives where needed.
- Reuse `APP_LIB_DIVIDE`, `APP_EXE_DIVIDE`, and `APP_EXE_PROJECT_MANAGER` in `Source/CMakeLists.txt`. Keep project and third-party compiler flags in their shared CMake lists.
- Go through `Source/Platform/File/Headers/FileManagement.h` for every file system access: reading, writing, replacing, moving, copying, deleting, listing, existence checks, and write times. Do not call `std::filesystem` directly outside `Source/Platform/File/`, in engine code or in tests. When no wrapper fits, add one there, with error codes rather than exceptions, and cover it in `Source/UnitTests/Test-Platform/FileManagement.cpp`. Older code that still calls `std::filesystem` directly is not a pattern to copy.
- Put engine constants in `Source/EngineConfig.h`, grouped under their subsystem's `Config` namespace; keep runtime configuration structures focused on data.
- Prefer engine numeric aliases (`U8`, `U16`, `U32`, `U64`, `I8`, `I16`, `I32`, `I64`, `F32`, `D64`) and `size_t` for container sizes and indices. In engine code, use numeric conversion helpers from `PlatformDataTypes.h` rather than unchecked numeric casts.
- Keep standard-library headers in `Source/EngineIncludes_pch.h`; do not include STL headers directly from engine source or header files. Add newly required standard headers to the PCH. Keep third-party and project headers in the files that use them. Avoid adding common or heavy headers outside the PCH to broadly included headers.
- Put opening braces on their own lines. Put copyright headers before include guards; files using `#pragma once` may keep it first. End source, configuration, and documentation files with a newline.
- Keep code self-documenting through clear function and variable names. Add comments only for obscure scenarios or genuinely complex algorithms, such as SIMD operations or hash steps; do not narrate straightforward code.
- Reserve assertions mostly for programming errors, not data paths. Temporary data validation is fine while debugging an issue, but remove it once the issue is resolved. See the [assertion contract](docs/architecture/index.md#assertions-and-fatal-calls).
- Do not add code or assets that were not created locally or are not owned by the project unless they carry attribution and a compatible license notice.
- Make behavior deterministic where possible: seeded randomness, fixed frame time, offline audio, and input routed through the game thread. Deterministic runs let agents reproduce failures and assert results.

## Agent workflow

- Ask the user when requirements or a specific implementation are unclear. If the user is unavailable, follow established industry practice and state the assumption.
- For new features that need reusable utility code (such as easing functions or conversion macros), submit the utility code in its own PR. Base the feature work and PR on the utility PR's branch; after the utility PR merges, update the feature PR to target the normal target branch.
- Write the contract before the code. Parallel agents merge cleanly only against shared, written decisions. Put contracts in the relevant `docs/architecture/` guide or in `docs/decisions/`, and change the contract in the same commit as the code that implements it.
- Make tests the specification for core engine functionality; [Build and validation](#build-and-validation) says what gets unit tests. Where such a feature has an enumerable surface, add coverage guards so "did we cover everything" becomes a test that fails and names what is missing. Trivial or purely utilitarian changes can skip this.
- Validate large features in a dedicated scene or project with purpose-built actors and assets, for example a physics scene with physics test actors, or overlapping translucent nodes for OIT correctness. Existing feature scenes include `Projects/Rendering Experiments/Scenes/TestPBR`, `Projects/Rendering Experiments/Scenes/TestLegacyMaterials` (Blinn-Phong conversion), `Projects/Rendering Experiments/Scenes/TestGLTF` (every supported Khronos glTF sample model, for import and material work), `Projects/Rendering Experiments/Scenes/TestReflections`, `Projects/Rendering Experiments/Scenes/LightEngine` (Forward+ light clustering), `Projects/Rendering Experiments/Scenes/TestOIT` (overlapping translucent panels for weighted OIT), and `Projects/Rendering Experiments/Scenes/TestDepthPrecision` (quad pairs 1 cm apart from 10 m to 900 m for depth precision). If a dedicated scene is not practical, use `Projects/Games/Scenes/WarScene` as the catch-all test scene and add the nodes and elements the feature needs.
- Analyse the scene you are working in fully before judging results. Know its dynamic elements, such as moving or randomly coloured lights, animation, and weather, so that expected per-run variation is not mistaken for a regression and does not send an agent into a retry loop.
- Treat the smoke harness (`Tools/FrameworkSmokeTest.ps1`, see [Rendering smoke diagnosis](docs/architecture/rendering.md#framework-smoke-diagnosis)) as the agent's hands, eyes, and ears. Agents may extend it as needed, for example with input injection or screenshots, to test functionality and performance.
- Before opening every PR, run a quick smoke on the affected scene (or `WarScene` when no dedicated scene exists): `Tools/FrameworkSmokeTest.ps1` with `-DiagnosticPresents` and the relevant `-Project` / `-Scene`. Do not open the PR until that run succeeds. Full acceptance (`-MinimumPresents 300`) stays for merge-ready validation when the change needs it.
  - `Tools/FrameworkSmokeTest.ps1` runs only on Windows. On Linux and macOS, run the engine's own smoke mode instead: build the editor Debug preset, then start `Divide-Framework` from the repository root with `--frameworkSmokeTest=Vulkan --smokeOutput=<new empty absolute directory> --smokeRun=<id> --smokeFrames=<presents> --smokeProject=<project> --smokeScene=<scene>`. The run passes when it exits cleanly and `events.log` in the output directory records `RESULT status=success` with at least the requested presents. This path has no supervisor, debugger capture, or GPU recovery, so a change that touches those, or that is Windows-specific, still needs a Windows run before merge.
- Every piece of agent work should be reviewed by a separate agent with fresh context. The worker must not approve its own work. Use the harness's review automation where available, for example delegated reviews in T3 Code.
- Reviewers may require a concrete failure scenario for every finding and discard findings that cannot provide one.
- Any reference to code, features, paths, or assets that do not exist in the repository or its documentation is an automatic review failure. Reference only existing code.
- Where a skill or any other instruction source mentions `origin/main`, read it as `origin/master`, or as the repository's default branch at the time. This repository's default branch is `master`.

## Game development

- Advance game state only in the fixed simulation step (`FIXED_UPDATE_RATE_US` in `Source/Core/Headers/LoopTimingData.h`, driven by `Source/Core/Kernel.cpp`). Rendering reads simulation state and never changes it. Keep gameplay logic runnable without a GPU or window so it can be tested headless.
- Design gameplay input so it can be recorded and replayed. A deterministic simulation plus recorded input makes bugs reproducible from a file, and a saved replay with asserted end state is a regression test. Such tests belong to the game project that owns the logic, not to the engine's unit tests; see [Build and validation](#build-and-validation).
- Ship every new system with a way to inspect it: a debug visualization, counters the smoke harness can read, such as counts, timings, and memory, and an editor view where it fits.
- State a frame-time and memory budget in each feature's contract, per hardware tier where scaling applies, and verify it with the smoke harness. Only critical low-level systems keep performance tests; see [Build and validation](#build-and-validation).
- Follow the [world conventions](docs/decisions/0001-world-conventions.md) for units, up axis, handedness, and position precision. Record any new convention in `docs/decisions/` before code depends on it.
- Keep gameplay tuning in data, such as scene XML or scripts, rather than compiled constants. Make tuning values editable in the editor and reloadable at runtime where practical.
- Start game-specific code in the game project. Promote it to `Source/` only when a second game or scene needs it.
- Make missing or broken content visible rather than fatal: show an obvious placeholder, log the problem once, and keep running. Assertions remain for programming errors.
- When comparing captures, mask or freeze the scene's known dynamic regions and compare within a stated tolerance instead of relying on exact matches.
- Build new features with greybox assets first: primitives or procedurally generated content, clearly marked as placeholders. This keeps test scenes cheap and avoids attribution problems.

## Build and validation

- Clone with `--recurse-submodules`. The project requires CMake 3.29.2 or newer, Ninja, and a C++23 compiler.
- Use a matching configure, build, and test preset from `CMakePresets.json`. Build the smallest affected target and run the relevant tests:

  ```shell
  cmake --preset <configure-preset>
  cmake --build --preset <build-preset> --target <target>
  ctest --preset <test-preset>
  ```

- Builds must be warning-free on every platform and compiler. Only vendored third-party code is exempt.
- Treat every GPU validation message as a failure, including OpenGL debug output and performance warnings.
- Engine unit tests use Catch2 under `Source/UnitTests`. Add unit tests only for core engine functionality: math, pipelines, construction and destruction, OS abstractions, and the like. Do not add unit tests for visual correctness, game logic, or a specific GUI element and its effect, such as an editor button for one action. Do test the general GUI framework: adding, removing, and reparenting elements, and so on. Check visual results with the smoke harness and captures instead. Do not add external-tool-driven test harnesses or tests for build scripts and CI orchestration.
  - Also skip unit tests for:
    - Tuning constants and configuration defaults. A range check on a constant only restates its value.
    - Third-party behaviour. Test the engine's own translation or policy on top of SDL, Jolt, Assimp, pugixml, and the like, not the library.
    - Trivial accessors and plain data structures: getters, setters, and default member values.
    - Anything that needs a real device or window, such as GPU backend calls, swapchain behaviour, cursor capture, and audio output. The smoke harness covers those.
    - Specific content, such as "scene X loads" or "asset Y imports". A smoke run on the scene covers that.
    - Wall-clock performance, outside of critical low-level systems such as the task pool and the arena allocators, which may keep performance tests. Timing assertions are flaky under load; everything else has its budget checked in a smoke run.
    - Editor workflows and debug tools: menu flows, one-off windows, and debug visualisations.
    - Tests that mirror the implementation. A test that repeats the code's own formula or table passes whenever the two copies agree, bug included, and only forces every edit to be made twice. Coverage guards are the exception: they exist to name what an enumerable surface is missing.
  - Keep these covered: serialization round trips (XML, saves, caches) and cache version handling; file system wrappers; the task pool and threading primitives; resource handles and lifetime; scene graph and ECS structure operations; command buffer and pipeline state logic; shader reflection parsing; coverage guards for script bindings; and the deterministic simulation step.
- Start with targeted checks and expand only when their results require it. Report which checks ran; local success does not establish success on other platforms or in CI.
- For runtime failures, inspect `Logs/errors.log` and `Logs/console.log` before concluding the cause.
- Platform CI workflows are `.github/workflows/Windows.yml`, `.github/workflows/Linux.yml`, and `.github/workflows/MacOS.yml`.

## Architecture guides

Start with [the architecture index](docs/architecture/index.md), then read the guide for the affected subsystem.

| Area | Guide |
|---|---|
| Rendering stages, command submission, lighting, and feature integration | [Rendering](docs/architecture/rendering.md) |
| View pass order, alpha-tested cutouts, and transparency | [Rendering](docs/architecture/rendering.md#view-pass-order-and-transparency) |
| PBR materials, legacy Blinn-Phong conversion, image based lighting, screen-space reflections, tone mapping, and the TestPBR and TestLegacyMaterials scenes | [Physically based shading](docs/architecture/rendering.md#physically-based-shading) |
| Text rendering: fontstash rasteriser, glyph atlas, pixel snapping, sampler, colour space, budget | [Rendering](docs/architecture/rendering.md#text-rendering-fontstash) |
| Renderer profiling and frame-time investigations | [Performance diagnosis](docs/architecture/rendering.md#performance-diagnosis) |
| RenderDoc frame captures, scripted capture analysis, and choosing captures over screenshots | [Frame capture diagnosis](docs/architecture/rendering.md#frame-capture-diagnosis-with-renderdoc) |
| Supervised graphics smoke tests and GPU recovery | [Rendering smoke diagnosis](docs/architecture/rendering.md#framework-smoke-diagnosis), [GPU resources](docs/architecture/gpu-resources.md#vulkan-smoke-readback-and-recovery) |
| Clustered decals, decal culling, channel blending, and runtime spawning (planned) | [Decals](docs/architecture/decals.md) |
| Depth convention (forward or reversed depth), depth helpers, and the depth precision scene | [Rendering](docs/architecture/rendering.md#depth-convention), [decision 0017](docs/decisions/0017-depth-convention.md) |
| Shader bindings, reflection, and caches | [Shaders and descriptors](docs/architecture/shader-descriptors.md) |
| Shader and pipeline warm-up, reveal gating, and cold-start PSO counters (planned) | [Shader and pipeline warm-up](docs/architecture/shader-descriptors.md#shader-and-pipeline-warm-up), [decision 0014](docs/decisions/0014-shader-pipeline-warmup.md) |
| GPU allocation, uploads, and device capabilities | [GPU resources](docs/architecture/gpu-resources.md) |
| Mesh import, LoD, vertex layout, and texture caching | [Asset pipeline](docs/architecture/asset-pipeline.md) |
| glTF import rules, known glTF gaps, and the TestGLTF scene | [glTF import](docs/architecture/asset-pipeline.md#gltf-import), [TestGLTF](docs/architecture/rendering.md#testgltf-test-scene) |
| Rigid bodies, collision shapes, and physics simulation | [Physics](docs/architecture/physics.md) |
| Selection, hover and drag picking, the selection layer, and editor pick filters (planned) | [Selection picking](docs/architecture/physics.md#selection-picking-planned), [decision 0015](docs/decisions/0015-selection-picking.md) |
| Navigation mesh generation, tile caching, and local geometry rebuilds | [Navigation meshes](docs/architecture/navigation-meshes.md) |
| Scene loading, transforms, bounds, XML, and saves | [Scene loading](docs/architecture/scene-loading.md) |
| Input routing, camera look, and mouse capture ownership | [Input and mouse capture](docs/architecture/input.md) |
| Window modes, fullscreen toggling, display modes, and drawable size | [Window modes](docs/architecture/window-modes.md) |
| Cameras, keyframe tracks, easing, and scripted camera motion | [Cameras](docs/architecture/cameras.md) |
| Editor windows, docking, properties, and output | [Editor windows](docs/architecture/editor.md) |
| Task pools, asynchronous work, and synchronization | [Threading](docs/architecture/threading.md) |
| Memory, mid-frame allocation tracking, smoke allocation gate, frame arenas, scratch allocation, frame-lifetime containers, and object pool slot reuse | [Memory and allocation tracking](docs/architecture/memory.md) |
| Client connections and heartbeat timers | [Networking](docs/architecture/networking.md) |
| Luau scripts, engine bindings, generic scene-node calls, script errors, and hot reload | [Scripting](docs/architecture/scripting.md) |
| Music playlists, sound effects, and audio loading | [Audio](docs/architecture/audio.md) |
| Assertions and fatal unexpected calls | [Assertion contract](docs/architecture/index.md#assertions-and-fatal-calls) |
| File system wrappers, native path names, write times and the coverage guard | [File system access](docs/architecture/index.md#file-system-access) |
