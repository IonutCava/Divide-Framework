# Scene loading

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Scope and ownership

- `Source/EngineMain.cpp` parses shared engine arguments into `EngineCommandLine` once per run; `Source/Core/Kernel.cpp` selects and starts the project using `Source/Core/StartupLaunch.cpp` (see [Startup selection](#startup-selection-and-launch-flags)).
- `Source/Core/Headers/StartupLaunch.h` declares the shared selection interface; `Source/ProjectManager/ProjectManager.cpp` is the standalone launcher, distinct from the engine's `Divide::ProjectManager`.
- `Source/Managers/ProjectManager.cpp` discovers projects and coordinates scene switching and activation.
- `Source/Scenes/ScenePool.cpp` owns registered scene factories and scene lifetime. A C++ scene class registers through `BEGIN_SCENE` only when `ScenePool.cpp` includes its header; otherwise the linker can drop the scene's object file and the scene silently loads as a plain `Scene`.
- `Source/Scenes/Scene.cpp` loads scene settings and assets.
- `Source/Graphs/SceneGraph.cpp` and `SceneGraphNode.cpp` load the scene hierarchy and node components.
- `Source/ECS/Systems/TransformSystem.cpp` and `BoundsSystem.cpp` update world transforms and bounds.
- `SceneNodeEventQueue` and `SceneNodeRemovalQueue` defer graph work to safe processing points.

## Startup selection and launch flags

`Engine::Run()` parses the shared engine arguments once into `EngineCommandLine`, including `StartupLaunch::Options` and the renderer/copyright flags. It passes the immutable result through `Application` to `Kernel`; restarts reuse it instead of reparsing raw arguments. Startup parse errors are retained and reported from `Kernel::initialize()` after configuration loads so they continue to reach the normal engine error log. `StartupLaunch` matches individual arguments with the shared [`Util::MatchCommandLineArgument()`](index.md#command-line-arguments) utility, and the standalone Project Manager builds the same selection arguments with `StartupLaunch::BuildArguments()`. Render-smoke options remain owned by `RenderSmokeTest`; its compatibility checks consume the shared editor/debug flags. Explicit project, scene and editor-mode overrides apply to this launch rather than being written to `Configuration`, even when other settings are saved.

| Flag | Effect |
|---|---|
| `--project=<name>` | Start this project. The name must match a folder under `Projects/`. |
| `--scene=<name>` | Start this scene. Requires `--project`. |
| `--enableEditor` | Open the editor at startup. |
| `--disableEditor` | Start in game mode even in an editor build. |

- Each flag is one argv element, so names may contain spaces, punctuation and non-ASCII text. Values are not split, quoted or restricted to an ASCII whitelist. Keys are matched case-insensitively. Unknown arguments are ignored.
- A duplicate `--project` or `--scene`, an empty value, a name over `StartupLaunch::MAX_NAME_BYTES` (255, the engine's `Str<256>` limit), `--scene` without `--project`, or repeated/conflicting editor flags is a startup error (`ErrorCode::INVALID_STARTUP_ARGUMENTS`).
- An explicit `--project` or `--scene` that does not exist is an error (`MISSING_PROJECT_DATA`, `MISSING_SCENE_DATA`); the engine never falls back to another project or scene. Without a project flag the engine tries `startupProject`, then the first available project. Without a scene override it tries `startupScene`, then `Default`, then the first scene. Only the no-flag project fallback updates `config.startupProject`.
- `--scene` is passed directly to the initial project load. The queued project-switch request carries no scene override, so later editor switches use the target project's configured scene.
- Editor start (`StartupLaunch::ResolveEditorStartup()`): with no flag the editor opens if and only if `IS_EDITOR_BUILD`, as before, regardless of `runtime.enableEditor`. `--enableEditor` opens it when `ENABLE_EDITOR` is true and otherwise fails startup with an error. `--disableEditor` always starts in game mode.
- Smoke runs keep their own precedence (`StartupLaunch::ApplySmokeSelection()`): `--smokeProject` wins over a different `--project` with a warning, `--smokeScene` is the scene override, and a `--scene` that differs from `--smokeScene` (or is paired with a different project) is an error. `--disableEditor` stays prohibited in smoke mode.

### Framework selection API

Include `Core/Headers/StartupLaunch.h` and use the `Divide::StartupLaunch` namespace. The interface handles startup values, target selection and filesystem discovery; it does not create processes or load scenes.

| Interface | Contract |
|---|---|
| `Options`, `ParseOptions()` | Own the optional project/scene names and the `EditorOverride`. The span overload takes argument values only; the `argc`/`argv` overload skips the executable name. A `false` return supplies `errorOut` and leaves `optionsOut` unchanged. Successful parsing replaces the options rather than merging with previous values. |
| `ApplySmokeSelection()` | Apply smoke overrides after parsing and before choosing targets. Check its boolean return, log `warningOut` when present, and stop startup on `errorOut`. |
| `TargetChoice`, `ChooseProject()`, `ChooseScene()` | Return an optional `_index` into the caller's supplied names, or an `_error` with no index. Names are matched exactly, including case; the helpers do not query the filesystem. Preserve the supplied strings while passing their `string_view`s. `ChooseProject()` can update `Configuration::startupProject` only for the no-override fallback described above; `ChooseScene()` does not persist a selection. |
| `ResolveEditorStartup()` | Convert an `EditorOverride` plus build/editor availability into `OPEN`, `CLOSED` or `UNAVAILABLE`. The caller reports an unavailable explicit editor request as `INVALID_STARTUP_ARGUMENTS`. |
| `LaunchRequest`, `BuildArguments()` | Convert owned project/scene names and `_editorMode` into exactly three owned strings: `--project=...`, `--scene=...`, and one editor-mode flag. This formats a request; it does not validate names, check availability or spawn the engine. |

For example, a launcher or another process adapter can construct the same request as the standalone Project Manager:

```cpp
#include "Core/Headers/StartupLaunch.h"

const Divide::StartupLaunch::LaunchRequest request
{
    ._project = "Rendering Experiments",
    ._scene = "TestPBR",
    ._editorMode = true
};
const auto arguments = Divide::StartupLaunch::BuildArguments( request );
```

`arguments` excludes the executable name and any null terminator. `LaunchEngine()` in `Source/ProjectManager/ProjectManager.cpp` prepends the sibling engine path, appends the null pointer required by SDL, and keeps the strings alive through `SDL_CreateProcessWithProperties()`. Pass these strings as individual argv elements, not as a shell command or manually quoted values.

The engine consumes the interface in this order:

1. `Engine::Run()` parses command-line options; `Kernel::initialize()` applies smoke selection when enabled and resolves editor startup.
2. After project discovery, `ChooseProject()` selects a `ProjectID`. `Attorney::ProjectManagerKernel::loadStartupProject()` passes the optional scene directly to `ProjectManager::loadProjectInternal()`, which calls `ChooseScene()`.
3. After loading and warmup, `ProjectManager::initPostLoadState()` opens the editor if requested and logs the actual active project, scene and mode. Later `ProjectManager::loadProject()` calls do not reuse the initial scene override.

Treat parser return values and `TargetChoice::_index` as the success indicators; diagnostic output strings are not success flags. Use fresh or explicitly cleared diagnostic strings per call, since the helpers do not promise to clear prior messages on success. `StartupLaunchTests.cpp` under `Source/UnitTests/Test-Engine/` covers parsing, argv round trips, selection fallback, configuration persistence, smoke precedence and scene discovery with the `[startup_launch]` tag.

### Scene candidates

`StartupLaunch::DiscoverScenes(projectRoot)` takes the individual project directory, such as `Projects/Rendering Experiments`, and lists its `Scenes/` directory. A launch candidate needs both the folder `Scenes/<name>` and the sibling `Scenes/<name>.xml`. This checks their presence, not XML validity or whether the scene's assets load. `Deleted` is skipped.

The returned `SceneDiscovery::_scenes` is sorted by UTF-8 name for display. Incomplete folders and names over the byte limit remain visible as `SceneCandidate`s with `_launchable == false` and an explanatory `_issue`. Missing/unreadable directory diagnostics and orphan XML files appear in `SceneDiscovery::_error`; an orphan XML is not a scene tile. Keep valid candidates usable even when another entry produces a diagnostic.

The lower-level `ListFolderNames()` instead preserves filesystem enumeration order, which the engine uses for its legacy first-entry fallback. It skips `Deleted`, returns directory names and reports enumeration problems through `errorOut`; callers must handle diagnostics even if some names were returned. Do not substitute the display-sorted candidates for the engine's fallback order. `Utf8Name()` converts filesystem paths to UTF-8 strings without truncating names. On Windows the executables opt into the UTF-8 active code page so narrow filesystem paths agree with SDL's argv.

### Standalone launcher

The Project Manager finds the project root by looking for `Projects/` from the working directory upwards, then from its own executable directory. It starts its sibling `Divide-Framework[.exe]` with `SDL_CreateProcessWithProperties()`, passing an argument vector and the root as working directory. Spawn failures are shown in the status area and the manager stays open. On success a dialog shows the result and log guidance; Continue dismisses it, while Close Project Manager exits the launcher. A successful spawn does not confirm a scene load. After warmup, `Logs/console.log` identifies the active project, scene and actual editor state; startup failures are in `Logs/errors.log`. The separate VS Code action also uses an argument vector and stays disabled when no executable is detected. The launcher retains child handles and reaps exited processes without blocking, reports nonzero exits, and releases remaining handles on exit without terminating the children. Selection is stored by project and scene name and survives project-list refreshes; Game and Editor launch are disabled while no launchable scene is selected. The selected project's scenes are rescanned on project selection and before launch, updating displayed readiness; the launch callback runs only when the refreshed selection is launchable. New Project requires the `Projects/Default` template.

The borderless launcher header uses SDL hit testing for native window dragging, excluding the VS Code and close buttons. Platforms without hit-test support fall back to a native window border and log the reason. Scene tiles fill their responsive table columns; teal borders and a scene badge identify the current selection. The footer's left-aligned, bordered Editor/Game buttons select exactly one launch mode. Duplicate and Delete are outlined text actions pinned below the independently scrollable project list, disabled without a selection; the default project can be duplicated but not deleted. The interface uses the bundled Open Sans font with Unicode fallbacks. The close control is a light X with a transparent idle background.

Project logos fall back to the default icon or a drawn placeholder if image loading fails. Scene tile tooltips show full names and explain unavailable scenes. The launch-result dialog retains its own message while other process status changes.

## Loading flow

`Scene::load()` dispatches every root child of the scene graph XML as its own
`ASSET_LOADER` task (`ParallelForDescriptor::_partitionSize` of 1). A shared
partition would load heavy roots, such as the terrain and a large imported mesh,
one after the other on a single worker. The slowest root child sets the load
time, so split very large assets into separate root children rather than
nesting them under one.

Root children may share a resource, such as one mesh model used by several
nodes, and load it concurrently. While a loader holds a resource's
`ResourceLoadLock`, its waits do not run other root children (see
[Threading](threading.md#tasks-and-callbacks)). `Mesh::postLoad(SceneGraphNode*)`
builds a shared animated mesh's bone buffers and editor fields once, whichever
attachment arrives first.

Asynchronous resource loads finish in completion callbacks that run on the main
thread (see [Threading](threading.md#tasks-and-callbacks)). A scene load that runs
on a loader thread therefore depends on the main thread flushing those callbacks
at a steady rate; see [Asynchronous scene loading](#asynchronous-scene-loading).
Only a synchronous load (project switch) still has the main thread running root
children itself and flushing callbacks when it reaches a wait.

### Model hierarchies in saved scenes

`Mesh::postLoad(SceneGraphNode*)` adds a model's node hierarchy under the mesh
node itself: a `TransformNode` per child node of the model, named after that
child (`TransformNodeName`, which names an unnamed child `<parent>_<index>`), and
a submesh node per mesh (`<mesh>_<index>`). These transform nodes are created
with `SceneGraphNodeDescriptor::_generated`, so `SceneGraphNode::generated()` is
true for them.

Saving writes them into the assets file like any other node. Since scene graph
version 2 (`g_sceneGraphVersion` in `SceneGraph.cpp`), a generated node carries
`generated="true"`. On load, `Scene::loadAsset` finds the node the model already
created (`SceneGraphNode::findGeneratedChild`, by name and by its position among
siblings of the same name, `XML::SceneNode::sameNameIndex`) and applies its saved
node file to it. It never creates a node for such an entry. When the model no
longer has that node, it logs `WARN_SCENE_GENERATED_NODE_MISSING` once, skips
the entry and every generated entry below it, and loads the nodes that were
added below it by hand under the parent, from the node files they were saved
with (named after their saved parent). The next save writes them under their
new parent. `SUBMESH` entries likewise restore the existing submesh node.

Node files are named `<parent>_<name>.xml`, so siblings that share a name share
one node file, and the last one saved sets the state all of them load. Two glTF
nodes both named `Wheel` under `Car` are each found by their `sameNameIndex`
but load one transform. A hand-added node moved up from a missing generated
node joins its new parent's children, so it shares a file with a child of the
same name already there.


Version 1 files have no `generated` marks, so every `TRANSFORM` entry in them,
including the copies of a model's hierarchy that old saves wrote, still creates a
new, empty transform node. Loading them is unchanged. Before version 2, each
save and load of a scene added one more such copy; the copies in WarScene's
`assets.xml` were removed.

### CPU particle authoring contract

An ordinary scene can save and load a `PARTICLE_EMITTER` node. Save authored
settings in the node XML alongside the existing transform and editor data.
Loading and editor creation share the emitter configuration path. The visual
node uses transform, bounds, rendering, and selection components. Each instance
has its own mutable runtime state and starts from the saved seed.

Particle collisions default to Off. An emitter can enable a plane at its own
authored world-space height. Both modes use the active scene gravity. Apply
resource-changing edits at an existing frame boundary and retain the current
configuration if replacement setup fails. Keep runtime particles, emission
carry, and GPU buffers out of the saved node data.

The resource cache shares a resource between every request with the same
name, so no two live emitters may share a resource name.
`Scene::addParticleEmitter` builds a base name `<node>_particle_<identity>`
with `ParticleEmitterIdentityHash`. The identity hashes the node name, its
ancestors' names and, for nodes loaded from scene XML, the node's child-index
path in that XML. `ReserveParticleEmitterName` then tries the base name, then
`_1`, `_2`, and so on, up to `Config::Particles::MAX_EMITTER_NAME_PROBES`.
Each try creates the resource and treats a cache hit as taken. The cache's
lookup-or-allocate runs under its pool lock, so a claim is atomic even while
sibling XML nodes load in parallel. XML-loaded emitters get distinct identities
from their XML positions, so their names do not depend on load order. Editor
creation runs on one thread, so the same sequence of edits always produces the
same names. A destroyed emitter's name becomes reusable once the cache's
deferred deletion queue releases it. The emitter's material and GPU buffer
names derive from its resource name.

1. `Project` discovers scenes under `Projects/<project>/Scenes/`.
   `ProjectManager` selects the startup project and scene.
2. `ScenePool::getOrCreateScene()` creates the registered scene type or a generic `Scene`.
3. `Scene::load()` reads the scene settings and graph file.
4. `SceneGraph::loadFromXML()` reads the hierarchy. `Scene::loadAsset()` creates
   resources and loads per-node XML on the asset-loader pool.
5. After required asset work finishes, the scene performs post-load work and
   becomes active. `LoadSave::loadScene()` may then apply saved state.

Asset loading uses the bounded pool described in [Threading](threading.md).
Scene activation waits for required resources and a render warmup before
exposing the editor; later shader work may continue asynchronously.

### Node editor settings in XML

A scene node's editor settings are saved in its node XML under a block named
after the node type (`<SKY>`, `<WATER>`, `<TERRAIN>`). `SceneNode::saveToXML()`
writes every serialised field of the node's `EditorComponent`, and
`SceneNode::loadFromXML()` reads them back.

Nodes may register their editor fields as late as `postLoad(SceneGraphNode*)`
(`Sky` and `Terrain` do), while `Scene::addSky()`, `Scene::addWater()` and
`Scene::addTerrain()` call the resource's `loadFromXML()` before inserting the
node. So the load order contract is:

- Before the node's first post-load, `SceneNode::loadFromXML()` keeps a copy of
  the node type's block and does not touch the editor component. A missing or
  empty block (such as `<MESH/>`) is ignored and nothing is kept.
- A shared resource, such as one `Mesh` behind several scene nodes, can receive
  `loadFromXML()` from parallel asset-loader tasks, so the kept block and the
  registered flag are guarded by a load-time-only mutex.
- `Attorney::SceneNodeSceneGraph::postLoad()` runs the node's
  `postLoad(sgn)`, then `SceneNode::finishPostLoad()`. That marks the fields as
  registered and applies the kept block. This runs whether the node was already
  loaded when it was inserted (`SceneGraphNode::addChildNode()`) or finished
  loading later (`SceneGraphNode::sceneUpdate()`).
- After that, `loadFromXML()` applies the block immediately.
- `SceneNode::onEditorFieldsLoaded()` runs after each application. `Sky` uses it
  to make the loaded atmosphere the "Reset To Scene Default" target; `WaterPlane`
  uses it to keep the fog distances ordered.

Values a derived `loadFromXML()` reads outside that block, such as
`WaterPlane`'s `<dimensions>`, still apply immediately. Particle emitters
override `loadFromXML()` and keep their own settings path.

## Asynchronous scene loading

Implemented: the startup scene and editor scene switches load on a loader thread
while the main thread keeps pumping window events and presenting. Project
switches (`ProjectManager::loadProject`) still load synchronously at frame start
(`SwitchSceneTarget::_loadInSeparateThread == false`): the old project and all its
scenes are destroyed first, so no scene is left to update or render while the new
one loads. Moving them needs a loading screen owned by the frame loop.

### Why it was disabled

The repository history starts with one squashed import (`02990076fe`), so no
commit records the reason. The code that remained shows what a non-inline run broke:

- `Project::switchSceneInternal()` captured `scene` and `sceneToUnload`, locals of the
  calling function, by reference in the task and its completion. Only the inline
  `REALTIME` run was safe.
- The task ran on `HIGH_PRIORITY`, whose threads have no OpenGL context
  (`PlatformContext::onThreadCreated` prepares only `ASSET_LOADER` and `RENDERER`).
- Nothing could run while no scene was active: `Kernel::onLoop()`,
  `ProjectManager::frameStarted()` and the render path dereference the active scene,
  and `Kernel::initialize()` required `loadComplete()` straight after the load call.
- Scene construction creates GUI elements (`GUIInterface::addElement` asserts the main
  thread) and an `IMPrimitive`, and activation touches CEGUI.
- Resource completion callbacks only run on the main thread, which was busy running
  the load, so workers waiting on a task counter stalled until it reached a wait.

### Threads and phases

| Step | Thread |
|---|---|
| `ScenePool::getOrCreateScene()` (scene constructor) | main |
| `Scene::prepareLoadMainThread()`: DEFAULT camera projection and speeds, far plane captured for the loader | main |
| `SceneLoadState::begin()`, queue the loader task | main |
| `Scene::load()`: scene and graph XML, `loadAsset` fan-out, sky and sun setup, input actions, `postLoad()`, the owning scene's `load()` override | one `ASSET_LOADER` thread, queued as `TaskPriority::DONT_CARE_NO_IDLE` |
| Per root child `loadAsset` partitions and resource `Build` | `ASSET_LOADER` workers, as before |
| Resource completion callbacks (`postLoad`, counter decrement) | main, flushed by `PlatformContextIdleCall()` each loading frame or each fixed update |
| `unloadScene(previous)`, `postLoadMainThread()` (GUI, scene camera placement), `setActiveScene()`, `LoadSave::loadScene()` | main, in `Project::completeSceneLoad()` |

The loader runs on `ASSET_LOADER` because those threads own graphics contexts
and `Scene::load()` already fans out over that pool. `DONT_CARE_NO_IDLE` keeps a
task wait from stealing the whole load and running it nested inside the wait.
While `Scene::load()` waits for `_loadingTasks` on a loader thread it calls
`TaskPool::threadWaiting()`, so a pool whose other workers are busy still makes
progress; on the main thread (synchronous load) it services callbacks instead.
The loader never holds a `ResourceLoadLock` while it waits.

While a scene loads, other main-thread work must not touch it:

- `SceneGraph::frameStarted()` and `frameEnded()` return at once unless the owning scene is
  `RES_LOADED`, which `postLoadMainThread()` sets on the main thread. The graph's frame listener is
  registered when the scene is constructed, so without this the main thread would walk the node
  list, run ECS frame start and drain parent-change and deletion queues while the loader builds them.
- ECS systems rebuild their component caches from `ECS::ComponentMonitor<U>::s_ComponentsGeneration`,
  a per-type counter that each system compares with the last value it saw. The loading scene's
  components are therefore picked up by its own systems after activation, however many frame starts
  the previous scene's systems ran in between.
- The DEFAULT utility camera is shared with the main thread (`GFXDevice::onResolutionChange()`), so
  neither `Scene::load()` nor a scene's `load()` override reads or writes it. Scene-specific camera
  placement goes in `postLoadMainThread()`; the loader reads the far plane from
  `Scene::_loadCameraFarPlane`.
- `ResourcePool<T>` registers itself with `ResourceCache` only at the end of its constructor, so
  `ResourceCache::OnFrameStart()` on the main thread never walks a pool a loader thread is still building.

### State machine

`SceneLoadState` (`Source/Scenes/Headers/SceneLoadState.h`) is the contract between
the threads: `IDLE -> LOADING` (`begin()`, main), `LOADING -> SUCCEEDED | FAILED`
(`finish()`, loader, ignored in any other phase), `-> IDLE` (`consume()`, main,
returns the outcome once). `begin()` fails while a result is unconsumed, so only
one load per `Project` exists. Everything the loader needs (`Project::_pendingSceneLoad`)
lives in the `Project`, not in captured locals.

### Startup

`Kernel::initialize()` starts the project with `ProjectManagerKernel::loadStartupProject()`
(async) and calls `Kernel::loadStartupSceneBehindSplash()`. Each iteration of that loop
(`Kernel::presentLoadingFrame()`):

1. pumps SDL events,
2. flushes main-thread task completions,
3. presents one splash frame through `GFXDevice::frameStarted()` / `frameEnded()` with
   `ResourceCache` and `Memory` frame hooks, and
4. sleeps the rest of `Config::Startup::LOADING_FRAME_TARGET_MS`.

No scene is updated or rendered. The loop ends when `Project::pollSceneLoad()` reports
`ACTIVATED` (initialize continues) or `FAILED` (initialize returns `MISSING_SCENE_DATA`).
Everything after the load, including `Kernel::warmup()`, the splash reveal gate and
`RenderSmokeTest::MarkSceneReady()`, is unchanged, so readiness still means a scene
frame was drawn and presented.

### Splash frame contract

`Kernel::renderSplash()` is the single place that draws the splash. `Kernel::startSplashScreen()` (the first
draw), `Kernel::presentToScreen()` (warmup frames) and `Kernel::presentLoadingFrame()` (every frame while the startup
scene loads) all call it, and it calls `GUISplash::render()` once per presented frame.

- **Time base:** `GUISplash::render()` takes `elapsedAppTimeUS`, application time in microseconds since
  `startSplashScreen()` (`Time::App::ElapsedMicroseconds()`, stored in `Kernel::_splashStartUS`). It is never game
  time: `Kernel::warmup()` freezes game time (`_timingData.freezeGameTime`), so a game-time input would stop
  advancing during exactly the frames where a loading animation must move. The splash window has no scene to
  tick, so app time is the only clock available.
- **Use:** `GUISplash` stores the value (`elapsedAppTimeUS()`) and turns it into animation seconds with
  `SplashAnimationSeconds()`, which wraps at `Config::Startup::SPLASH_ANIMATION_WRAP_S` (600) so the float
  stays precise. After ten minutes of splash, the animation phase resets.
- **Artwork:** `Config::Startup::SPLASH_IMAGE_NAME` (`divideSplash.jpg`, 1152 x 864, no baked text) from the images
  folder. `SPLASH_STILL_RECT` describes its layout and reaches the shader as the `stillRect` uniform: the centre and
  half size of a rectangle that contains the title, in image UVs with v pointing up. Its centre x is also the line
  between the two wings; the title sits slightly right of that line, so the rectangle is wider than the title.
  Replacing the artwork means updating both.
  The `None` and `NRI` backends draw `divideSplash.bmp` (the same artwork at 576 x 432) as their static backdrop.
  The images folder keeps the other variants of the artwork. The engine loads none of them at the moment:
  - `divideSplashMobile.jpg` (427 x 320) and `divideSplashMobileCustom.jpg` (400 x 300): no text.
  - `divideLogo.png` (1224 x 864) and `divideLogoHeader.png` (113 x 80): transparent background.
  - `divideLogo.jpg` (576 x 432): "LOADING ..." and the website address baked in.
  - `divideLogo.bmp` (576 x 432): the website address baked in.
  - `divideLogoMobile.jpg` (90 x 68): no text. It is the Doxygen project logo (`PROJECT_LOGO` in
    `ToolConfig/Doxyfile`).
- **Flames:** the splash draws with its own fragment shader, `splash.glsl` (`-- Fragment`), not `fbPreview`. The
  logo's two wings (orange and yellow on the left, cyan and blue on the right) burn like fire while the title and
  the body of the wings stay where they are:
  - **Wing mask:** per pixel, the sRGB saturation (`max - min` of the channels) through a smoothstep. Neutral
    pixels (white, grey, black) are not flame. The mask comes from the image itself, so any splash artwork with
    coloured regions works without an authored mask.
  - **Tip sway:** the last stretch of each wing drifts up and down by at most `TIP_SWAY` (0.0168 image heights, about
    5 pixels in the default window). The wings wrap around the title, so the angle around the still rectangle's
    centre, mirrored left to right, says how far along a wing a pixel is: 0 at the root below the title, pi above
    it. The sway starts at `TIP_SWAY_FROM` and is complete at `TIP_SWAY_TO`, so a tongue moves as if hinged where
    it leaves the wing. The lower feathers fan out sideways below the title, so there the sway grows with the
    distance from the centre line instead and reaches `LOWER_TIPS` (0.8) of the upper tips' amount at their outer
    ends. It is a vertical offset of the sampled position, applied to background pixels too, so the
    outlines move. Its value is value noise over time that barely changes over space: a tongue moves as one
    piece and nothing travels along it. It fades to zero toward the still rectangle and the centre line between
    the wings. Without it the tips read as a still picture with flames stuck on top.
  - **Flame licks:** flame grows upward out of the wings' edges and tips and falls back. A pixel looks straight
    down from its (swayed) sample position over its current lick length (`LICK_TAPS` samples). Each sample is
    weighted by how much more flame it is than the pixel itself, less the further away it is, and the sample with
    the largest weight is blended over the pixel. A lick therefore
    only ever adds flame above an edge and never reshapes the artwork. Larger warps were tried and rejected: gated
    by the wing mask they pin the outlines and read as noise scrolling over a still picture, and as wide bends
    travelling along the wings they read as the whole logo wobbling.
  - **Lick length:** at most `LICK_LENGTH` (0.015 image heights, under 5 pixels in the default window) near the top of
    the image, a little less (0.87 of it) on the outer ends of the lower feathers and about a third of it around
    the root at the bottom centre. It is zero inside `stillRect` and reaches full length `STILL_FADE` away from it,
    so no lick is ever drawn over the title. The
    length follows a flicker pattern of narrow, tall value-noise cells in two layers that rise at different
    speeds. Their overlap changes all the time, so licks flare up and die in place rather than slide along an edge.
  - **Burning pulse:** each masked pixel, licks included, throbs between an ember colour and a hot flame colour in
    its own hue: deep red-orange to hot yellow on warm pixels, deep blue to pale cyan on cool pixels. Warmth fades
    smoothly with `red - blue`, so the palettes blend where the artwork already blends the wings. Fine rising
    noise, a little coarse noise and a slow beat drive the heat. The burn uses the pixel's value, modulates it
    with heat, and blends up to 60% of the burn colour into the pixel.
  - **Filtering:** the artwork is larger than the default splash window, so the sampler is trilinear and the shader
    picks the mip from the pixel's own footprint (`textureGrad`), for the lick samples too.
  - **Output:** the shader then linearises like `fbPreview` unless `skipLinearisation` is set (screen without sRGB
    encoding), so both swapchain formats look the same.
- **Strength:** `Config::Startup::SPLASH_FLAME_STRENGTH` (1) scales every effect; 0 draws the image unchanged. It is
  a compile-time default; the configuration XML has no splash section. The splash has no brightness pulse; the flame
  effect replaced it.
- **Verification:** the splash has no unit tests. A smoke run covers the splash frames and the handoff to the
  scene. The effect itself is verified by capturing the splash window during a load: the wing tips and the pixels
  above the wings' edges change between frames, and the neutral pixels of the title never do.
- **Cost:** two push-constant stores per frame on the CPU and no allocations for the animation. Per pixel the shader
  reads the texture once and evaluates four value-noise samples; pixels with a lick in progress add `LICK_TAPS` (6)
  texture reads, and colourful pixels add three noise samples for the heat. The GPU budget is 0.1 ms for the
  default 400 x 300 splash window. The animation adds no persistent buffers or textures.
- **Handoff:** see [Startup splash handoff](#startup-splash-handoff) for the window opacity and reveal sequence.
- **Progress:** not provided. `Scene::_loadingTasks` counts requests in flight, with no total, so a 0..1
  fraction would be a guess. Add a progress argument next to `elapsedAppTimeUS` once a loader reports a real
  total, and document its semantics (including "unknown") here.

### Runtime scene switch

`Project::onFrameStart()` starts a deferred switch with the existing fade-out, queues the
load and returns. The previous scene keeps updating and rendering, faded, until
`SceneLoadState` reports a result at some later frame start. Then `completeSceneLoad()`
unloads the previous scene, runs `postLoadMainThread()`, activates the new scene and fades
in. A further switch request waits in `_sceneSwitchTarget` until the running load has been
applied. A synchronous switch runs the same body on the calling thread and applies it at once.

### Failure, cancellation and shutdown

- A scene that is deleted without `unload()`, because its load was cancelled before it started or
  failed before `RES_LOADING`, still releases the selection callbacks its constructor registered:
  `Scene::~Scene()` removes any left in `_selectionCallbackIndices`.
- A failed load (`Scene::load()` returns false, or the scene cannot be found) logs
  `ERROR_SCENE_LOAD`, unloads and deletes the half-built scene, and keeps the previous scene
  active. At startup there is none, so initialize fails with `MISSING_SCENE_DATA`.
- Shutdown or restart requested during the startup load calls `cancelSceneLoad()`. A load
  that has not started its work returns failed at once. One already running cannot be
  interrupted and finishes first; the loading loop keeps presenting until it does. A load
  abandoned this way is a clean exit: `Kernel::initialize` returns `NO_ERR` without a scene,
  `Application::start` skips warmup because the request is pending, and `Application::step`
  reports stop or restart.
- Window and input listeners run while a load is in flight, before the project has an active
  scene. Everything reachable from the event pump (`ProjectManager::onChangeFocus`,
  `onResolutionChange`, `mouseMovedExternally` and the input `*Internal` handlers) goes through
  `ProjectManager::activeSceneOrNull()` and does nothing without a scene. New listeners that
  touch the scene must do the same.
- A project switch never replaces the `Project` under a running loader task. `ProjectManager::frameStarted`
  keeps `_projectSwitchTarget` pending while `sceneLoadInFlight()` is true, and `loadProjectInternal`
  calls `Project::drainSceneLoad()` (cancel, wait for the loader while flushing main-thread
  completions, apply the result) before the old project is destroyed.
- `Kernel::shutdown()` waits for all pools, which includes a runtime load, before tearing
  down.

### Budget

The main thread presents a loading frame at least every `Config::Startup::LOADING_PRESENT_BUDGET_MS`
while a scene loads. Smoke runs log `SCENE_LOAD_PRESENTS` in `events.log` (presents, load time,
average and maximum gap, frames over budget). A frame counts as presented only when
`GFXDevice::lastFramePresented()` is true, so a present the swapchain rejected (for example
`VK_ERROR_OUT_OF_DATE_KHR`) widens the gap instead of hiding it. Re-measure after changing what the main thread does
in a task completion callback.

Measured on the development machine (AMD GPU, warm shader and texture caches, Debug-instrumentation
build, 120-present smoke). Before this change the startup load blocked the main thread for the whole
load, so no events were pumped and no frame was presented; the longest gap equalled the load time.

| Scene | Backend | Load | Presents during load | Average gap | Maximum gap | Over budget |
|---|---|---|---|---|---|---|
| WarScene | Vulkan | 7672 ms | 474 | 16 ms | 40 ms | 0 |
| WarScene | Vulkan, cold `Cache/Shaders` | 7176 ms | 446 | 15 ms | 40 ms | 0 |
| WarScene | OpenGL | 8734 ms | 540 | 16 ms | 38 ms | 0 |
| TestPBR | Vulkan | 760 ms | 43 | 16 ms | 49 ms | 0 |

The loop targets `Config::Startup::LOADING_FRAME_TARGET_MS` between presents. The 250 ms budget leaves
room for one slow completion callback (for example a large texture upload) between presents.

### Upload staging retirement

Texture uploads keep the GPU busy at most frame ends during a load. On Vulkan, each staging buffer
records the submit serials of the immediate command contexts when it is retired, and ages towards
deletion as soon as those submissions have completed, even while newer uploads are still pending.
See [Transient deletion and immediate submit serials](gpu-resources.md#transient-deletion-and-immediate-submit-serials)
for the contract and its budget. Smoke runs log `SCENE_LOAD_DEFERRED_DELETES` after
`SCENE_LOAD_PRESENTS`, with the Vulkan transient deletion backlog peaks up to the end of the load. Backends that record no backlog
(OpenGL) omit the line.

### Known limits
- The startup path is covered by the smoke harness. The runtime switch path (editor scene switch with
  `_loadInSeparateThread`) shares `runSceneLoad()` and `completeSceneLoad()` but has no smoke hook yet.
- Project switches stay synchronous; `loadProjectInternal()` only requests an asynchronous scene load
  for the startup project.
- `unloadScene(previous)` and the GUI creation in `postLoadMainThread()` run in one frame start, so a
  switch can still hitch for that frame.

## Startup splash handoff

`Kernel::startSplashScreen()` shows a small, undecorated splash window while the
rest of startup runs. `Kernel::warmup()` then owns the handoff:

1. Where supported, `Kernel::hideMainWindowForHandoff()` sets the window opacity
   to zero. `Kernel::restoreMainWindowGeometry()` then restores decoration,
   dimensions, position, type and maximize state. Fullscreen and maximize can
   apply asynchronously, so warmup checks the drawable size before revealing
   the scene. Keeping the window mapped lets the maximize and resize proceed.
   If the platform rejects opacity changes, the window stays visible during resize.
2. `Kernel::warmupSplashUntilSceneReady()` runs warmup frames. Each frame still
   renders the scene to warm shaders and resources, but `Kernel::presentToScreen()`
   re-presents the splash at the current drawable size and
   `GFXDevice::frameEnded()` skips its back-buffer blit while the splash is
   presenting, except for the selected scene frame that performs the handoff,
   so the unready scene/clear colour/UI never reaches the screen.
3. The readiness gate (`Config::Startup::ShouldPresentSceneFrame`) selects a scene
   frame only when the drawable size has been stable for
   `SPLASH_REVEAL_STABLE_FRAMES` consecutive frames **and** the DISPLAY stage
   recorded a real scene draw that frame (sky qualifies).
   `RenderPassManager::getLastTotalBinSize(RenderStage::DISPLAY)` counts visible
   nodes with draw commands, excluding UI, background blits and debug draws.
   Draw submission is a readiness proxy, not proof of visible pixels. The
   selected frame goes through the normal presentation path. After presentation
   succeeds, the kernel restores the previous opacity and releases the splash.
   On Vulkan this is a queued present. A compositor can restore visibility
   before it displays the queued frame.
4. If no scene frame is ready within `SPLASH_REVEAL_TIMEOUT_MS`, warmup stops
   waiting synchronously, logs a warning and restores the window opacity.
   The splash remains active.
   The main loop keeps checking for a ready scene frame and performs the handoff
   once one is presented, so an empty or broken scene does not reveal a blank
   clear-colour frame or block the application loop indefinitely.

`GUISplash::render()` draws `divideSplash.jpg` aspect-preserving in the temporary
windowed splash, with its surrounding letterbox/pillarbox cleared to the
background colour. When the restored window is fullscreen, it clears the display
to the editor's `ImGuiCol_WindowBg` colour, or a neutral charcoal before the
editor context exists and in builds without an editor. Editor and game paths
share this handoff; the editor is enabled by
`ProjectManager::initPostLoadState()` after synchronous warmup returns; if
warmup timed out, editor rendering remains suppressed behind the splash until
the scene handoff succeeds. Render-smoke runs call
`RenderSmokeTest::MarkSceneReady()` only after the scene frame has been
presented, so splash presents are excluded from scene-present accounting.

## Frame phases

`Kernel::onLoop()` runs each frame in this order (brackets mark the
[mid-frame allocation tracking window](memory.md#mid-frame-window-phases)):

1. **Frame start** *(outside tracking window)*. `ResourceCache::OnFrameStart()`,
   then `FRAME_EVENT_STARTED`. `SceneGraph::frameStarted()` rebuilds the node
   list if nodes were added or removed. Minimized/no-present loops exit before
   arming the window.
2. **Fixed update loop** *(inside tracking window)* (`Kernel::mainLoopScene()`,
   up to four steps). It flushes threaded task callbacks (untracked), then runs
   `Scene::processInput()` and `Scene::processTasks()`.
   `ProjectManager::updateSceneState()` follows: the ECS updates, per-node
   `sceneUpdate()`, queued node events, `Scene::flushDirtySceneData()`,
   static-geometry bounds, and AI.
3. **Render** *(inside tracking window)*. `Kernel::presentToScreen()` records
   and submits the frame.
4. **Frame end** *(suspended except swapchain presentation)*.
   `FRAME_EVENT_PROCESS` and `FRAME_EVENT_ENDED` run with tracking suspended,
   except `GFXDevice::frameEnded()`, which resumes tracking solely for its
   presentation work. `SceneGraph::frameEnded()` applies queued parent changes
   and node deletions. Tracking closes before `Kernel::idle()`, which lets
   `ProjectManager::idle()` apply queued player additions and removals and lets
   the scene poll its tasks. Finally `ResourceCache::OnFrameEnd()` runs outside
   the window.

The fixed update loop is simulation only. Loading, unloading, and validating
resources or graph structure belong in a queue that frame start or frame end
drains, so that work overlaps GPU rendering instead of stretching the update.
Scene code should request the change (`SceneGraph::removeNode()`, parent-change
and event queues, player queues) rather than apply it during the update.

`SceneGraph::frameEnded()` drains the removal queue through
`SceneGraphNode::destroyChild`, which detaches the child from its parent under
the parent's child lock and destroys it after releasing that lock. Destruction
callbacks reach the selection reset: for each player of the node's scene,
`ProjectManager::onNodeDestroy` resets the active scene's selection, and
`Scene::resetSelection` looks the selected nodes up through `SceneGraph::findNode`,
which walks the graph from the root taking each node's child lock. The thread
that destroys a node must therefore hold no child lock of any node still
reachable from the root. Unloading a scene destroys the root while holding its
child lock; that is safe only because `Project::unloadScene` removes the scene's
players (`Scene::onRemoveActive`) first, so the reset does not run. If
destruction is refused, the child goes back to its old position among its
siblings.

Saves follow the same split. `ProjectManager::saveActiveScene()` serializes the
scene on the calling thread, into a `ByteBuffer` for the cache or an
`XML::SaveSnapshot` for the editor's XML save, and its low-priority task only
writes files. `ProjectManager::updateSceneState()` queues the periodic autosave;
`ProjectManager::frameEnded()` serializes it.

While a scene loads at startup (before any scene is active), the main thread does not run
these phases. It runs the loading frames described in
[Asynchronous scene loading](#asynchronous-scene-loading) instead. During a runtime switch
the phases above run for the previous scene, and the switch result is applied in frame start
(`Project::onFrameStart()`), never inside the fixed update.

Known exceptions to this rule:

- Threaded task callbacks, including asset-load completions, are flushed at the
  start of every fixed update step rather than once at frame start.
- `Scene::flushDirtySceneData()` runs inside the update and performs one-time
  vegetation instance finalization (`Vegetation::finalizeInstance()`).

## Node event notifications

Components queue `ECS::CustomEvent`s on their node (`SceneGraphNode::SendEvent`), and
`SceneGraph::sceneUpdate` drains each queued node once per fixed update step
(`SceneGraphNode::processEvents`, a parallel pass). This is the contract for what a drained event
may cost (`Source/Graphs/Headers/SceneNodeNotifications.h`):

- `NotificationsForEvent` maps every event type to the notifications it raises:
  `SPATIAL_CHANGED` (bounds, animation, and the `ACTIVE`/`LOADING` flags),
  `POSE_INTERPOLATES` and `MOVED` (a transform change), and `SHADER_READY`
  (`NewShaderReady`). Every event type is listed in the unit test, so a new type fails
  `Every node event type has a declared notification` until its notifications are decided.
- Notifications accumulate in `NodeNotifications` while the node's events drain and apply once
  afterwards: `onNodeMoved`, `onNodeShaderReady`, then `onNodeSpatialChange`. A node therefore
  gets at most one spatial change per step however many events asked, and
  `POSE_INTERPOLATES` is the OR of its events. A frame that runs several fixed steps still
  processes a node once per step, because each step is a distinct simulated pose.
- A ready shader moves nothing. `SceneGraph::onNodeShaderReady` refreshes world AO, probes and
  the shadow volume of a shadow caster (the node now draws into shadow maps built without it),
  and nothing else: no collision query (`SceneGraph::updateCollisions`), no
  `Scene::onNodeSpatialChange` dirty-flush or editor gizmo refresh. Hundreds of shaders arriving
  after load must not cost spatial work.
- The pass changes no graph structure and loads nothing; it only records invalidations that
  render, probes and the intersection pass consume later in the same frame.
- Inspection: in smoke perf mode (`-PerfMode`, `RenderSmokeTest::PerfModeRequested()`),
  `SceneGraph::frameEnded` logs `[PerfMetrics] sceneGraph presents= updates= eventNodes=
  shaderReady= spatialRequests= spatialProcessed= collisionWalks= collisionNodesVisited=
  eventQueueMS total= max=` every `Config::SmokeCapture::SCENE_GRAPH_STATS_INTERVAL_PRESENTS`
  (8) presents that drained at least one node. Outside perf mode the counters are not
  incremented at all, so ordinary runs pay nothing for them. `eventNodes` is
  nodes drained, `shaderReady` the raw ready events, `spatialRequests` the events that asked
  for a spatial change and `spatialProcessed` the calls made after coalescing;
  `collisionWalks` and `collisionNodesVisited` are the rigid-body collision walks and the nodes
  they touched; `eventQueueMS` is the wall time of the drain pass per update (`max` is the
  slowest single update). Budget: a shader becoming ready adds no `collisionWalks`.

## XML backend

Implemented: scene, config, key binding, project manager, and editor XML go through `XML::Document` and `XML::Node` in `Source/Utility/Headers/XMLNode.h`, backed by pugixml, per [ADR 0004](../decisions/0004-xml-backend.md). Serializers take a `const XML::Node&` and write into it or read from it; headers forward-declare `XML::Node`.

- `XML::readXML` and `XML::writeXML` in `Source/Utility/XMLParser.cpp` load and save a whole document. `readXML` returns `false` on a failed read and leaves the document unchanged. `FileSnapshot::_document` holds each file of a `SaveSnapshot`, and `writeSnapshot` writes them off-thread in order.
- `SerializerContext` in `Source/Utility/Headers/XMLParser.h` holds the case-insensitive configuration document. Its `GET_PARAM` and `PUT_PARAM` macros map member expressions to element paths (ADR D2).
- Element names come from `Util::MakeXMLSafe` where they derive from editor field or resource names, so names with spaces, brackets, or a leading digit stay valid XML. Indexed lists use an `index` attribute: `<RenderStates><State index="N">` and `<SamplerDescriptors><Sampler index="N">` in materials. Matrix fields write attributes `m00` through `m33`.

- `XML::Document` owns one parsed document. `load` and `parse` read into a new document and replace the old one only on success; a failure leaves the document unchanged and logs `ERROR_XML_INVALID_FILE` once with the line and column. `load` takes an optional error string; when one is given, the error goes there instead of the log, for callers such as the project manager that have no localisation loaded. `save` and `toString` write with a tab or four-space indent.
- `XML::Whitespace::TRIM` trims text and collapses inner whitespace runs to one space, as Boost's `trim_whitespace` does. `XML::Whitespace::KEEP` keeps text as written. Attribute values are never changed in either mode, including tabs and line breaks.
- `XML::KeyCase::INSENSITIVE`, chosen when the document is constructed, makes every element and attribute lookup through its nodes ignore ASCII case, as Boost's `iptree` did.
- `XML::Node` is a non-owning handle with typed reads: `child`, `firstChild`, `children`, `attribute`, `text`, `textOr(fallback)`, `value(fallback)`, and `tryValue`/`tryAttribute` returning `std::optional`. Reads never throw. Writes are `appendChild`, `ensureChild`, `appendCopy`, `setText`, `setValue`, `setAttribute`, `appendComment`, and `removeChild`. Tagged scalars such as `Angle::DEGREES_F` read and write their underlying value.
- `XML::InstallAllocator` routes pugixml's allocations through the engine allocator. `PlatformInit` calls it before any thread starts, because the allocation functions are global and assimp shares the library.
- `XML::ParseValue` and `XML::FormatValue` convert values without the locale. Bools read `1`, `0`, `true`, and `false` and write `true`/`false`. `F32` writes 9 and `D64` 17 significant digits, matching Boost.

## Sun date and time

The scene sun's position comes only from scene data, never from the wall clock. Scene XML authors it in `<dayNight>`:

```xml
<dayNight enabled="false">
    <timeOfDay hour="14" minute="30" day="21" month="6" timeFactor="1"/>
    <location latitude="51.4544983" longitude="-2.58789992"/>
</dayNight>
```

- `Scene::loadXML` and `Scene::saveXML` read and write `day` and `month` next to `hour` and `minute`. A scene without them uses `Config::DayNight::DEFAULT_SUN_DAY` and `DEFAULT_SUN_MONTH` (21 June, the northern summer solstice) from `Source/EngineConfig.h`.
- The year is not authored. Every scene sun uses `Config::DayNight::SUN_YEAR`, a non-leap year, and `Scene::processTasks` normalizes every sun update with `NormalizeSunDateTime`, which wraps a cycle that crosses 31 December (or 1 January, with a negative time factor) back into that year before the sun is computed.
- Until the scene applies its date, the `Sky` constructor seeds the sun with the default date at noon, not the wall clock.
- `MakeSunDateTime` (`Source/Environment/Sky/Headers/Sun.h`) builds the `std::tm` that `Scene::processTasks` hands to `Sky::setDateTimeAndLocation`. It clamps out-of-range fields (month to 1-12, day to the month's length, hour to 23, minute to 59).
- This applies whether or not the day/night cycle is enabled. `enabled="false"` only stops time from advancing; the sun still overrides the directional light's authored `<Direction>`.
- When the cycle runs past midnight, the stored date advances with it, so a save keeps the date the scene reached.
- The editor's Day/Night Settings panel edits the date with `Scene::setSunDate`.
- Remaining host dependence: `SunPosition::CalculateSunPosition` converts the authored local time to UT with the machine's current time zone, so the same scene data can place the sun differently on machines in different time zones. The `mktime` normalisation in `Scene::processTasks` also uses the host zone: an authored time inside that zone's daylight-saving gap (for example 01:30 on the last Sunday of March in Europe/London) shifts forward an hour and is written back to the scene's time.

## Invariants and safe changes

- Keep scene selection, scene XML, graph XML, and per-node component data in sync. Update readers and writers together when serialized data changes.
- Preserve parent-child transforms and per-node overrides when loading imported hierarchies. Resource-specific loaders restore resource properties; `SceneGraphNode::loadFromXML()` restores graph components.
- Register a node's editor fields no later than its `postLoad(sgn)`. Field values saved in the node XML apply only to fields that exist when `SceneNode::finishPostLoad()` runs (see [Node editor settings in XML](#node-editor-settings-in-xml)).
- Asset tasks must not access a resource before it is ready. Independent assets may load in parallel; shared resources still require their existing synchronization.
- `TransformSystem` resolves parent transforms before descendants and propagates changes to affected bounds. `BoundsSystem` publishes synchronized snapshots for concurrent readers.
- Nodes whose geometry is placed per instance rather than by their transform can replace their scene-node bounds with `BoundsComponent::setWorldBoundsOverride()`. Set it from the node's scene update or the main thread; `BoundsSystem` applies it at the next ECS update, so culling sees it from the following frame.
- Reparenting must preserve world transforms when the new parent has a valid transform. Use the deferred removal queue for node destruction; do not destroy nodes from event callbacks.
- Bounds intersection records, which feed `RigidBodyComponent::onCollision` through `SceneGraph::HandleIntersection`, are gathered through `SceneGraphCollisionBroadphase` over active collidable rigid-body nodes (reachable from the root through ancestors with collision-enabled `BoundsComponent`s). Dynamic rigid bodies initiate broadphase queries on `SPATIAL_CHANGED`; static rigid bodies are tested as targets without initiating duplicate queries.
- Shadow and visibility systems consume bounds changes, including the last published bounds when a node is removed. Finish updates before concurrent readers use the new bounds.
- Check project selection and the relevant XML files before debugging a scene that does not load. Report missing or invalid resources instead of silently substituting another scene or asset.

Keep scene-specific behavior in the owning scene or feature subsystem. Shared
loading code should not encode policies for a particular project, terrain, or
water setup.
