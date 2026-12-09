# Agent codebase reference

<!-- Copyright (c) 2026 DIVIDE-Studio -->

These guides are task-scoped notes, not the framework's human-facing feature overview.
Start with the repository-wide instructions in [AGENTS.md](../../AGENTS.md), then read only the relevant guides.
Source paths below and in the guides are relative to the repository root.

| Guide | Scope and starting points |
|---|---|
| [Rendering](rendering.md) | `Kernel`, `GFXDevice`, `RenderPassExecutor`, `Renderer`, PostFX; stage dependencies, view pass order and transparency, clustered lighting, the LightEngine test scene, physically based shading, the TestPBR and TestGLTF test scenes, profiling and smoke diagnosis |
| [Decals](decals.md) | Planned: `DecalPool`, decal cull in `lightCull.glsl`, `decals.frag`; clustered decal storage, channel order, spawning and budgets |
| [Parallax occlusion mapping](parallax.md) | Planned: `parallax.frag`, `parallaxMath.cmn`, `parallaxMarch.cmn`; the shared march for meshes, terrain and decals, height convention, pass behaviour, silhouettes, depth offset, quality settings and budgets |
| [Shaders and descriptors](shader-descriptors.md) | `ShaderProgram`, `ShaderDataUploader`, `GLSLToSPIRV`, backend shader programs; bindings and cache compatibility |
| [GPU resources](gpu-resources.md) | `vkDevice`, `VKWrapper`, GL/Vulkan buffer and texture implementations; allocation, capabilities, coordinate/colour conventions |
| [Asset pipeline](asset-pipeline.md) | `MeshImporter`, `DVDConverter`, `VertexBuffer`, `Texture`, `ImageTools`; import, texture lookup, glTF import rules and gaps, cache, and upload |
| [Skeletal animation](animation.md) | `Animation::Skeleton`, `Animation::AnimationClip`, `PoseEvaluation.h`, `JointBounds.h`, `GreyboxCharacter.h`, `SceneAnimator`; pose pipeline, clip sampling, per-joint bounds, hit volume tags, planned compute skinning |
| [Physics](physics.md) | `PXDevice`, `PhysicsAPIWrapper`, `PhysicsJolt`, `RigidBodyComponent`/`RigidBodySystem`, `PhysicsAsset`; body creation, collision groups, per-scene settings |
| [Cameras and camera tracks](cameras.md) | `Camera`, `CameraTrack`, `CameraAnimator`, easing; rotation convention, keyframe playback, pause rules and depth of field |
| [Navigation meshes](navigation-meshes.md) | `NavigationMesh`, `DivideTileCache`, `AIManager`; tiled generation, cache validity, local geometry rebuilds |
| [Scene loading](scene-loading.md) | `StartupLaunch`, `ProjectManager`, `ScenePool`, `SceneGraph`, transform and bounds systems; launcher, project/scene startup API and flags, XML and activation |
| [Input and mouse capture](input.md) | `SDLEventManager`, `InputHandler`, `SceneInput`, `CameraLookLock`; device-to-player mapping, mouse grab and relative-mode ownership |
| [Window modes](window-modes.md) | `WindowManager`, `DisplayWindow`, splash startup; windowed, borderless and exclusive fullscreen, display modes and drawable size |
| [Editor windows](editor.md) | `Editor`, `DockedWindow`, property/undo handling, gizmos, output and persisted layouts |
| [Threading](threading.md) | `PlatformContext`, task pools, render preparation, resource synchronization, Vulkan queue usage |
| [Memory and allocation tracking](memory.md) | `AllocationTracker`, `GlobalAllocationObserver`, `dvd_allocator`, mid-frame tracking phases, worker tickets, smoke allocation gate, frame arenas (`LinearArena`, ring arena, `frame_vector`, `FrameFormat`), `ObjectPool` slot reuse |
| [Networking](networking.md) | `Client`, `Connection`; context ownership, heartbeat cancellation and loopback test initialization |
| [Scripting](scripting.md) | `Script`, `GameScript`, `SceneScriptBindings`; Luau VMs, bindings, function handles, sandbox, errors, hot reload and generic scene-node calls |
| [Audio](audio.md) | `SFXDevice`, `SDL_API`, `EnsureAudioLoaded`; music playlists, simulation pause, clip loading and failure policy, scene selection sound |

## Assertions and fatal calls

`Source/Platform/Headers/PlatformDefines.h` routes assertions through
`Assert::Callback`, which may continue after a Debug assertion. The
`DIVIDE_UNEXPECTED_CALL` and `DIVIDE_UNEXPECTED_CALL_MSG` macros instead report
the source and message, flush the console when available, and abort in every
build even when assertions can continue. They do not perform normal shutdown.
Expected-call and GPU-validation macros retain their existing assertion and
validation-gating behavior. Use a recoverable assertion or explicit error
return when a fallback is intended; changing the unexpected-call contract
affects all its callers.

Engine code uses `DIVIDE_ASSERT` rather than `assert`. Its condition is
evaluated in every build and tested inline, so `Assert::Callback` runs only on
failure and the check stays usable in `constexpr` functions. Raw `assert`
remains only in the numeric conversion checks in `PlatformDefines.h` and
`PlatformDataTypes.h`, the VMA heavy-assert hook, and the standalone project
manager executable, which never installs the engine's assertion callback.
Unit tests use Catch2 checks.

## File system access

`Source/Platform/File/Headers/FileManagement.h` is the only route to the file
system for engine code, tools built from `Source/` and tests:

- Wrappers report failures through `FileError` codes, a `bool`, or an empty
  `ResourcePath`, and never throw. They call the `std::error_code` overloads of
  `std::filesystem` internally.
- Outside `Source/Platform/File/`, `std::filesystem::path` is allowed as a value
  type for joining and inspecting paths (`extension()`, `lexically_normal()`).
  Every other `std::filesystem` name, a namespace alias of it, and including
  `<filesystem>` outside `Source/EngineIncludes_pch.h` is not.
- `ResourcePath{ std::filesystem::path }` keeps the native path, and `/` and
  `append` no longer round-trip through the narrow encoding, so names the
  Windows ANSI code page cannot represent survive.
- `listDirectory` returns entries relative to the listed directory with their
  `FileSystemEntryType`. Types follow symlinks, a recursive listing does not
  descend into directory symlinks, and a listing that stops early keeps what it
  read and returns `FILE_READ_ERROR`. `FILE_NOT_FOUND` means the path does not
  exist or is not a directory; a path whose type cannot be read, for example
  behind a directory without search permission, returns `FILE_READ_ERROR`
  instead. `getEntryType` distinguishes "nothing there" (`NONE`, no error) from
  "cannot tell" (`FILE_READ_ERROR`).
- Write times are signed `I64` counts on the file system clock: seconds from
  `pathLastWriteTime`, `fileLastWriteTime` and `fileSystemTimeNow`, and
  microseconds from `pathLastWriteTimeMicroseconds` for change detection that
  must see two writes in one second. The clock's epoch differs between standard
  libraries (libstdc++ places it in 2174), so compare these values only with
  each other and never persist them as wall-clock times.
- `movePath` renames a file or directory and replaces an existing target file,
  for writes that go to a temporary sibling first.

The `Engine and test code reach the file system only through FileManagement`
test in `Source/UnitTests/Test-Platform/FileManagement.cpp` scans `Source/`,
except `Source/ThirdParty/` and `Source/Platform/File/`, and fails naming each
file that breaks the rules above. It reads source text, so it does not see
unqualified calls found through argument-dependent lookup. File streams and
`fopen` on a path are outside its scope.

## Command-line arguments

`Util::FindCommandLineArgument()` checks for a bare flag in an `argc`/`argv`
array using the same matcher; an argument with an `=` value is not a flag.
`Util::MatchCommandLineArgument()` matches one argument against a name and
prefix, reporting whether it is absent, a bare flag, or has an `=` value.
Matching is ASCII case-insensitive; a value is returned verbatim as a view into
the supplied argument, including an empty value. An empty target name does not
match. The caller owns duplicate, value-validation and error-reporting policy
and must keep the argument alive while using the view. `Engine::Run()` parses
shared engine flags and `StartupLaunch::Options` into `EngineCommandLine`; smoke
options remain owned by `RenderSmokeTest`.

## Debugging routes

- Both GL and Vulkan fail: start in shared `GFXDevice`, `ShaderProgram`, `RenderPassExecutor`, and descriptor setup.
- GL only: inspect persistent mapped buffers, locks/sync, allocation churn, and GL binding/state translation; the [smoke runner](rendering.md#framework-smoke-diagnosis) can capture a same-GPU comparison.
- Vulkan only: inspect usage flags, image layouts, staging lifetimes, and descriptor/push-descriptor state; the opt-in [smoke runner](rendering.md#framework-smoke-diagnosis) captures first-failure evidence.
- Imported assets only: inspect cache formats, attribute presence, LoD/index partitions, and array/cubemap ordering.

## Maintaining these notes

- Every PR/change must review and update the relevant documentation alongside the implementation; keep one authoritative explanation and cross-link related guides.
- If the affected subsystem has no guide or entry, create one using the existing pattern: scope and entry points, ownership/data flow, invariants, safe-change guidance, and known limitations. Add new guides to this index and the routing table in `AGENTS.md`.
- Preserve invariants, ownership, data flow, debugging entry points, and limitations rather than exhaustive file inventories.
- Add decision records under `docs/decisions/` only for durable choices with meaningful rationale, not session logs.
