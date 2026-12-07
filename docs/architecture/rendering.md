# Rendering

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Entry points and ownership

- `Source/Core/Kernel.cpp` registers render stages and their dependencies.
- `Source/Managers/Headers/RenderPassManager.h` owns stage passes.
- `Source/Rendering/RenderPass/RenderPassExecutor.cpp` prepares render data and records draws.
- `Source/Platform/Video/GFXDevice.cpp` owns shared GPU state and submits command buffers.
- `Source/Rendering/Renderer.cpp` prepares clustered lighting.
- `Source/Rendering/PostFX/` contains post-processing and pre-render operators.

## Cross-system boundaries

Rendering owns generic mechanisms, not scene or game policy. Features submit
bounds, masks, capabilities, and invalidation requests through shared
interfaces. Do not add feature-specific names or policies to backend APIs,
lights, or render-pass infrastructure.

Shadow invalidation follows renderable caster bounds and visibility changes.
Feature systems translate their own changes into those generic requests.
Preserve pending invalidations until the affected maps have been refreshed.

## Command flow

Systems record backend-neutral commands. `GFXDevice::flushCommandBuffer()`
queues them for a window; `flushWindow()` translates and submits them through
the active backend. Recording and GPU execution are separate phases.

Window flushing and command translation run on the application main thread.
Render workers prepare data and record into their stage-owned command buffers.
See [Threading](threading.md) for task ownership and [GPU resources](gpu-resources.md)
for resource lifetime.

Present pacing differs by backend. Vulkan `queuePresent` returns quickly; the
CPU wait is the next frame-slot fence in `VKSwapChain::waitForFrameSlot`.
OpenGL often blocks inside `SDL_GL_SwapWindow` (vsync/adaptive) and waits on
aged end-frame fences in `GL_API::frameStarted`. Before either backend wait,
`GFXDevice::frameStarted` asks `RenderAPIWrapper::frameSlotBusy()` (a
non-blocking fence query) and, if the GPU still owns the slot, runs one
`PlatformContext::idle(fast)` before any per-frame GPU state is set up. Idle work
never runs inside the backend wait itself, so backend timeouts and error paths
stay unchanged. `Kernel` runs the full idle after `FRAME_EVENT_ENDED`.

Frame pacing budget:
- **Query cost:** one `vkGetFenceStatus` per window on Vulkan, or one
  zero-timeout `glClientWaitSync` on OpenGL. It never allocates.
- **Idle work per frame:** at most one fast idle at frame start, in addition to
  `Kernel`'s idle.
- **Frame-start idle time:** it should finish well within the GPU wait it
  overlaps. On the WarScene reference run (Release, RX 9070 XT) each idle took
  at most 0.01 ms. A shader hot-reload recompile in `ShaderProgram::Idle` or a
  burst of task callbacks during loading can exceed that. Both also happen in
  `Kernel`'s idle.
- **Memory:** a fixed `FrameSlotIdleStats` in `GFXDevice` and one present-mode
  report per swapchain.

Perf mode logs `[FramePacing] frames= slotBusyIdles= idleSumMS= idleMaxMS=` with
the other perf metrics. `frames=` is the `GFXDevice::FrameCount()` delta since the
previous log (not render-call count), so it stays aligned with the idle stats.

Vulkan present modes follow the OpenGL swap interval policy
(`VKSwapChain::PresentModePreference`): vsync off requests `IMMEDIATE`, vsync
on requests `FIFO`, and adaptive sync requests `FIFO_RELAXED`; each falls back
to `FIFO`. The granted mode is logged only when it or the request changes, so
swapchain recreation on resize stays quiet.

Vulkan may combine adjacent compatible indirect draws at submission. The draws
must preserve buffer, pipeline, render-state, and per-draw data requirements.
Batching must not reorder commands or change indirect records. OpenGL keeps its
backend submission path.

Hi-Z culling is optional. Reject padded workgroups before indexing commands,
and keep out-of-range or unsupported workloads on the normal draw path rather
than issuing invalid GPU work.

## Performance diagnosis

Compare the same scene, camera, GPU, resolution, settings, and cache state.
Measure Debug and optimized builds separately. CPU profiler scopes include
waits, validation, and driver work; they do not measure GPU execution.

Use CPU profiling and GPU timestamps as separate measurements. Do not sum
overlapping scopes or treat individual captured frames as independent runs.
Keep validation and profiling settings consistent within a comparison, and
account for warmup and capture overhead.

The opt-in performance mode reports frame and GPU pass timing, plus each stage
task's CPU recording time (`[PerfMetrics] cpuStageMS`), without changing
ordinary editor logging. Stage tasks run in parallel, so their sum is CPU work
rather than frame latency. Instrumentation has a cost, so use it to answer a
specific question and compare repeated runs against a non-instrumented baseline.

For scene startup, separate cold and warm resource loading from steady-state
frame time. A resource load may include synchronous work and waits that do not
appear in GPU timing.

## Framework smoke diagnosis

`Tools/FrameworkSmokeTest.ps1` runs a supervised local build, focused tests,
and one renderer attempt. It keeps logs and captures outside the checkout.
Smoke mode does not change ordinary editor behavior or persist diagnostic
configuration changes.

Vulkan validation warnings and errors stop the attempt and preserve the first
failure. The [Vulkan advisory exclusions](gpu-resources.md#vulkan-validation-advisory-exclusions)
apply before smoke records validation output.
The runner owns and bounds the renderer process; it must not terminate
unrelated applications. Captures and crash evidence remain local.

After device loss or a suspected GPU hang, retain the evidence and verify that
a fresh device on the same GPU can submit work and complete a fence before
starting another renderer attempt. A present count or a completed capture does
not prove that the rendered image is correct; inspect the captured output.

Use the runner's preflight mode before relying on local debugger or process
supervision. See [GPU resources](gpu-resources.md#vulkan-smoke-readback-and-recovery)
for readback and recovery behavior.

Mid-frame allocation tracking can be enabled in smoke runs with
`-MidFrameAllocations Report|Gate` on `Tools/FrameworkSmokeTest.ps1` (or
`--smokeMidFrameAllocs=report|gate` directly on `Divide-Framework`). When
enabled, `RenderSmokeTest` emits a `MID_FRAME_ALLOC` record in `events.log`
before `RESULT` and matching keys in `result.txt` (`version`, `mode`,
`coverage`, `mimalloc`, `global_new`, `optick_capture`, `warmup`,
`measured_frames`, `measured_presents`, `fixed_steps_total`,
`minimized_frames`, `disallowed_*`, `allowed_*`, `origin_*`, `ext_*`,
`unticketed_waits`, `late_admissions`, `first_offending_epoch`,
`first_offending_present`, `failure_reason`, `render_outcome`,
`alloc_outcome`). `Gate` failures classify as `mid_frame_alloc_coverage` or
`mid_frame_alloc_budget` without running GPU recovery. See
[Memory and allocation tracking](memory.md#smoke-usage-schema-and-budgets) for
the full protocol and budgets.

## Command memory

Command pointer lists, draw records, buffer locks, and texture layout changes
keep their inline capacity. Their overflow allocations use the thread-safe
`GFX::CommandMemory` pool, so a payload can be released on a different thread
or in a later frame. The payload remains owned by its container.

The pool retains at most 64 MiB of free blocks. It uses 64-byte-aligned
power-of-two classes up to 1 MiB and frees larger requests directly. New
classes, demand beyond cached capacity, and requests above the largest class
can reach the heap. A thread's first return to a size class can also allocate
queue metadata. `GFXDevice::frameEnded` trims unused blocks against the
last 120 frames of demand, retaining that peak as free capacity independently
of blocks still in use. Each frame frees at most 16 blocks per size class.
Free queues reserve producer capacity for at least 64 threads, increasing with
the reported CPU thread count. Larger producer populations or bursts can still
exhaust their finite capacity. Performance smoke logs report block heap misses,
retained bytes, and live usage.

Each `CommandBuffer` owns stable linear chunks for its command objects.
Chunks start at 4 KiB, grow to 64 KiB, and return to `CommandMemory` on
`clear()`. Empty buffers acquire no chunks. The next recording uses a bounded
size hint from the previous recording. Steady-state command recording has a
zero heap-allocation budget once the block pool and pointer lists are warm.
Chunk growth and producer registration remain visible allocation sources.

`batch()` destroys removed commands immediately and clears their pointer
slots. Chunk bytes remain reserved until `clear()`, which releases each
remaining command and chunk once. `insert()` transfers chunk ownership while
preserving command addresses and order. Copying a buffer constructs independent
command values. CPU command lifetime can span frames and threads, and ends
after submission has consumed their contents. It is independent of GPU
execution lifetime.

## Stage dependencies

`Kernel.cpp` registers the coarse stage graph. `RenderPassManager::setRenderPass`
accepts GPU submission dependencies and CPU recording dependencies. Recording
dependencies must be a subset of submission dependencies.

Stage tasks record into their own command buffers and never wait for other
stages. After recording work joins, `RenderPassManager::render` submits buffers
in topological GPU order, applies deferred light data, and uploads prepared
buffers.

Add a CPU recording dependency only when a stage reads CPU state written by
another stage. GPU producers and consumers still require the correct submission
order and resource barriers. Audit render-target inputs, depth, lighting, and
post-processing when changing the graph.

Views that share mutable cameras, packages, buffers, or uniform data need
separate snapshots or serialized ownership. Keep view data alive through
recording, submission, and any deferred translation that retains pointers.

## Per-node GPU preparation

`RenderPassExecutor` prepares transform, material, indirection, and indirect
draw data in shared GPU buffers. Dirty-range updates allow partial uploads.
Keep CPU records aligned with their shader-visible layouts and test those
layouts when changing the records.

Repeated views or passes must not overwrite data still referenced by recorded
commands. Each consumer captures the selected frame/player slot; upload and
retirement follow that same selection. Join preparation workers before
uploading their writes.

## View pass order and transparency

`RenderPassExecutor::doCustomPass` draws a non-shadow view in this order:

1. Depth pre-pass for the opaque bins. The display stage also writes normals
   and velocity.
2. Hi-Z culling, light culling, and display pre-render effects such as SSAO
   and SSR.
3. Alpha-tested pass for the `ALPHA_TESTED` bin, grouped by pipeline state and
   sorted front to back within each group. It writes depth, and on the display
   stage it writes velocity and resolves it again under MSAA. As the first
   colour pass, it applies the main pass colour clears.
4. Opaque main pass over the pre-pass bins. Its `EQUAL` depth test shades each
   visible sample once and skips samples that alpha-tested geometry covers.
5. Translucent pass: weighted, blended OIT, or sorted forward blending when the
   view has no OIT target. Weighted OIT weights fragments by linear view depth
   (McGuire and Bavoil 2013, eq. 8) so nearer layers dominate.

`RenderQueue::PopulateQueueParams::ForPass` maps each `RenderBinContent` to its
bins. Shadow passes draw every bin in one depth pass. The alpha-tested and
translucent passes are skipped when their bins are empty. Both colour passes
bind the same per-pass inputs through `bindColourPassResources`.

Materials opt in with `Material::Properties::alphaTested`; it takes effect only
when the material has transparency (`Material::isAlphaTested`). Use it for
binary cutouts such as foliage. Weighted OIT cannot make opaque layers hide one
another, so overlapping cutouts in the translucent pass blend regardless of
depth. Vegetation marks its grass and tree materials as alpha tested.

Alpha-tested materials:

- Cut at `ALPHA_DISCARD_THRESHOLD`, the same cutoff that shadow passes and
  coverage-preserving mipmaps use.
- Render without back-face culling in the colour pass and flip back-face
  normals, like blended transparency.
- Must not force early fragment tests in their colour shader. Forced early tests
  write depth before the alpha test can discard the fragment.
- Use alpha-to-coverage on multisampled targets: the display stage with screen
  MSAA, and CSM or spot shadow maps with shadow MSAA. `alphaTestCoverage()` in
  `fragmentatoms/alphaTest.frag` sharpens alpha around the cutoff and is a plain
  alpha test elsewhere. `alphaTestFade()` fades coverage without moving the
  cutoff. Shaders and pipelines must agree, so turning MSAA on or off for those
  targets recompiles material shaders.

Alpha-tested geometry is absent from the pre-pass depth and normals, so Hi-Z
occlusion, SSAO, and SSR do not see it. Alpha-tested fragments skip SSR and
SSAO, which would otherwise apply occlusion or reflections from the surfaces
behind them.

## Clustered lighting

`Renderer` builds light data and cluster inputs for each view. The compute
stages construct cluster bounds, reset counters, and assign eligible lights.
The shading code uses the same viewport, depth, and cluster conventions as the
builder.

Validate camera depth ranges and device workgroup limits before dispatch.
Shaders that write images must reject invocations outside the target. Keep
shader limits supplied by the owning C++ subsystem rather than duplicating
feature capacities in shared shader code.

### LightEngine test scene

`LightEngine` (in `Projects/Rendering Experiments/Scenes/LightEngine`, code in
`Source/Scenes/LightEngine/`) is the dedicated clustered-lighting test scene.
Its contract:

- **Layout:** one static, colour-neutral 400 m quad centred on the origin as
  the floor; a cluster of boxes near (40, 0, 40); a cluster of spheres near
  (−40, 0, −40). The light field is WarScene's geometry scaled 4× down (grid
  spacing 115 m → 28.75 m, orbit radius 150 m → 37.5 m, bob 25 m → 6.25 m) so
  the full field fits inside the default 1000 m camera far plane and adjacent
  light ranges actually overlap within a cluster — otherwise each Forward+
  cluster would see about one light and the per-cluster limits would never
  engage. Grid and orbits stay over the quad.
- **Light inventory:** a 10×10 grid of 100 point lights (28.75 m spacing,
  centred on the origin, 8 m height, 15 m range, no shadows) above the quad; 4
  non-shadow spotlights and 2 shadow-casting omni point lights near the boxes;
  2 shadow-casting spotlights over the spheres. All counts stay within
  `Config::Lighting` limits (`MAX_SHADOW_CASTING_POINT_LIGHTS`,
  `MAX_SHADOW_CASTING_SPOT_LIGHTS`). The scene XML sets the time of day to
  20:00 so the sun does not wash out the local lights.
- **Camera:** `LightEngine::load()` poses the `DEFAULT` utility camera at
  (0, 110, 230) looking at the origin, which frames the whole field. The player
  camera starts from it and the editor camera copies the player camera on scene
  load (see [Cameras](cameras.md#scope-and-ownership)).
- **Animation ownership:** C++ owns the static grid layout and passes it to
  the script as `lightGridRows`, `lightGridCols`, `lightGridStart`,
  `lightGridSpacing` and `lightGridHeight`. The script derives each light's
  home position from these, never from the light's current position. Motion,
  colour and their tuning values live in the scene-specific Luau script
  `Projects/Rendering Experiments/Scenes/LightEngine/scripts/lightEngineAnimation.luau`,
  run by `LightEngine::postLoadMainThread()` once every scene node exists. The
  script resolves each light by name once with the generic
  [scene-node script calls](scripting.md#scene-node-calls).
  `LightEngine::postLoadMainThread()` resolves the script's `animateLights`
  function with `Script::findFunction()`, and
  `LightEngine::updateSceneStateInternal()` calls it with `Script::call()` on
  every fixed simulation step with that step's game-time delta, so speed does
  not depend on frame rate. Each step makes two calls per light
  (`setPosition`, `setLightColour`). Missing or broken script content is logged
  once and the lights stay where they are; scene load never fails on script
  content.
- **Tuning and hot reload:** orbit radius, bob height, spin rate and colour
  rate are locals at the top of the script. Saving the file in a non-shipping
  build reloads it at the next `Script::idle` (frame start, outside the scene
  update); the reload callback resolves `animateLights` again and the
  animation restarts from the grid layout. A broken edit keeps the previous
  version running, and a script that failed to compile or run at load starts
  animating once the fix is saved. A script file missing at load is not
  watched; reload the scene after restoring it (see [Scripting](scripting.md#hot-reload)).
- **Budgets:**
  - *Allocations:* zero heap allocations per fixed step from the script and its
    bindings. A Debug `-MidFrameAllocations Report` run over 86 fixed steps
    measured `origin_script_vm=0` and 172 `simulation`-tag allocations, the
    same 172 as a run with the script removed; those come from the engine, not
    the animation. The scene does not pass `-MidFrameAllocations Gate` yet: the
    rest of the frame (mostly `render_recording` and `editor_ui`) still
    allocates about 120 times per frame, with or without the script.
  - *Frame time:* at most 0.1 ms of CPU per fixed step for the 100-light grid
    on any supported CPU. The same animation with 100 lights ran at about
    21 µs per step in Release in the out-of-tree runtime benchmark recorded in
    [decision 0004](../decisions/0004-luau-scripting-runtime.md).
  - *Memory:* the script VM, logged at load as `LightEngine: light animation
    script VM uses [ N ] bytes` (about 410 KB in the smoke run: about 330 KB
    for the VM and its libraries, the rest for the script and its 100-light
    tables), plus 32 bytes per light for the binding handle entry. Budget:
    512 KB for the VM and 64 bytes per light on the C++ side.
- **Tests:** `Source/UnitTests/Test-Engine/ScriptingTests.cpp` covers the
  runtime and the scene-node calls without a scene graph, including a
  coverage guard that fails when `SceneScriptBindings::registerWith()` and
  `SceneScriptBindings::CallNames()` disagree. Calls against real scene nodes
  are checked by a smoke-only self-check: when `RenderSmokeTest::Enabled()`,
  `LightEngine::load()` adds four nodes without lights (`BindingCheck_Yaw`,
  `BindingCheck_Pitch`, `BindingCheck_Roll`, `BindingCheck_Destroyed`) and
  `LightEngine` runs `scripts/bindingSelfCheck.luau` on the first fixed
  steps. It checks:
  - `getPosition` after `setPosition`;
  - that light calls on a node without a light raise no error and leave its
    position alone;
  - that `setRotation(yaw, pitch, roll)` turns a positive quarter turn about
    Y, X and Z respectively by the right-hand rule (one angle at a time, so
    the order in which combined angles compose is not covered);
  - that a destroyed node's handle reads as the origin and ignores calls
    while other handles keep working.

  The check registers with `RenderSmokeTest::BeginSceneCheck()`, and the run
  does not stop while it is pending, so even a few-present diagnostic run
  finishes it (it needs about three fixed steps). A mismatch, or a run that
  stopped some other way with the check still pending, fails the run with
  `kind=scene_check` in `failure.txt` (exit code
  `RenderSmokeTest::SCENE_CHECK_FAILURE_EXIT`). A pass logs
  `LightEngine: binding self-check passed`. `-EditorPaused` runs take no
  fixed steps, so they skip the check and log that they did.
- **Inspection:** the smoke allocation record (`origin_script_vm`,
  `tag_simulation_count`), the script VM memory line above, the light count
  the script prints at load
  (`[ Scripting ] Script output: [ LightEngine: animating 100 lights ]` in
  `console.log`), and
  `Script::errorCount()` for script errors. Lights are visible in the scene,
  so stalled animation shows up in captures.
- **WarScene** keeps its XML-defined lights and light-type toggle (L key) but
  no longer contains the animated test grid or its timer; that behaviour moved
  here.

Validate the scene with `Tools/FrameworkSmokeTest.ps1` against
`-Project "Rendering Experiments" -Scene LightEngine`.

### Shadow maps and spotlights

Directional, point, and spot shadows use cached render targets. Cache keys and
invalidation must account for light/view transforms, caster bounds, render
state, and resource readiness. Do not publish a cache as valid while required
casters or shaders are unavailable.

The world-AO mask is a top-down coverage map used to prevent global sky-probe
lighting from leaking beneath overhead geometry. SSAO handles general
screen-space occlusion. World-AO eligibility uses the generic per-instance draw
mask; keep category policy in the owning feature and invalidate old coverage
when policy changes.

Camera, frustum, and light data are captured per view. Do not share mutable
utility cameras across concurrently recorded passes. Defer cache finalization
until all recording work that can update it has joined.

### Vegetation culling data

The vegetation subsystem owns instance generation, visibility policy, and
shader inputs. Render infrastructure sees generic buffers, bounds, and draw
commands rather than tree- or grass-specific policy.

Compute culling reads source instances and writes compacted visible instances
and counts. Each draw uses the matching compacted range and count. An in-place
compaction pass must finish reading a source range before overwriting it.
Synchronize compute writes before draws consume them.

Frustum, distance, and Hi-Z culling operate per view. A later view must not
reuse another view's visibility results. Shadow, reflection, refraction, and
display passes may use different policies, but those policies belong to the
vegetation subsystem.

Node culling runs first, on one box per grass chunk and one per tree species in
each chunk. `Vegetation::updateChunkBounds()` sets these boxes through
`BoundsComponent::setWorldBoundsOverride()` when a chunk is finalized. Each box
holds the chunk's instance origins, padded by the reach the cull shader tests
(`VegetationGrassReach()`, `VegetationTreeReach()`). The padding grows only when
stronger wind needs more. Nodes outside a view or the vegetation range are not
prepared, and a chunk dispatches its per-instance compute cull only when its
grass or one of its tree nodes is visible. Range tests on vegetation nodes use
horizontal distance, as the cull shader does. Grass package LoD picks the
billboard-plane partition from the chunk's nearest point (6, 3, then 2 planes;
levels past the last partition reuse it), and the cull shader fades instances
out near the visibility range, so distant grass thins instead of cutting off.
Tree nodes carry `VEGETATION_TREE` for vegetation policy: horizontal range,
reflection filters, static-geometry bounds and the CSM scene-AABB fit. Shadow
passes draw trees in every cascade they intersect, but their chunk-sized boxes
stay out of the fit, which would otherwise widen cascades and change their size
(rebuilding the static shadow cache) whenever a chunk enters or leaves them.

### Vegetation wind

`common/vegetationWind.cmn` defines the tree and grass sway used by
`tree.glsl`, `grass.glsl`, the cull shader and the unit tests. The sway combines
a steady downwind lean, a gust that rolls downwind across instances with a
cross-wind wobble, and a faster flutter. The scene wind scales all three. Trees
bend with the cube of the vertex height over the species height
(`VegetationTreeHeight()`, in the tree instance's `data.w`). Roots stay fixed,
trunks barely move, and canopies sway most at the top. Grass cards are split
into rows, and the texture's V gives each row's fraction up the card. The bend
is the vertex height times that fraction, so roots stay fixed and the sway grows
quadratically towards the tip. The last grass LoD partition draws only the root
and tip rows, because grass that far away does not sway. Keep the sway inside
`TREE_WIND_PADDING` and the `VegetationGrassReach()` padding.
`TerrainTests.cpp` checks both bounds.

### GPU instance-count patch

Some backends reject zero-instance indirect draws before GPU execution. When
GPU culling determines the visible count, preserve a valid CPU-side draw record
and apply the count before submission. If optional patch storage is exhausted,
fall back to the full count rather than corrupting or dropping the draw.

### Custom-pass Hi-Z

Custom passes build Hi-Z from their own depth target and camera. Keep Hi-Z
history and scratch resources scoped to the views that produce them. Bounds
that cross the near plane or viewport remain visible unless the full projected
footprint can be tested conservatively.

## Render targets and feature insertion points

`GFXDevice` owns targets shared across rendering stages. `PreRenderBatch` and
PostFX operators own feature-local scratch targets. Add a shared target only
when multiple stages need the same persistent output.

Keep target formats, sample counts, usage flags, and transitions consistent
with their consumers. MSAA resolve and retained attachment contents are
separate choices. Synchronize writes before later passes sample or copy the
resource.

Screen-space effects that use existing inputs generally belong in PostFX or
pre-render operators. Stage-specific lighting and visibility preparation belong
in renderer or render-pass code. Preserve the shared
[coordinate and colour-space conventions](gpu-resources.md) across backends.

Screen-space god rays (`FILTER_GOD_RAYS`, `GodRaysPreRenderOperator`) build a
depth occlusion mask and radial-blur toward each directional light's projected
screen position. The mask keeps sky pixels (`depth >= INV_Z_TEST_SIGMA`, the
depth `sky.glsl` writes) weighted by `GOD_RAYS_SUN_FALLOFF`
(`common/godRays.cmn`) around the light. The halo radius follows the sky's
"Sun Disk Size" (`Atmosphere::_sunDiskSize`) through
`GodRays::SunHaloScreenRadius`. Per-light gating uses
`DirectionalLightComponent::enableGodRays` (default on). The half-res result (`GOD_RAYS_RESULT`) composites additively in
`toneMap.glsl` before the tonemap curve. This is independent of shadow-map
volumetric scattering.

## Planned/incomplete feature integration

Treat planned or partially implemented features as unsupported until the full
path exists in current source. Shader-stage mapping or extension detection
alone does not establish a usable runtime feature.

Mesh shaders, hardware ray tracing, and clustered geometry require complete
capability checks, pipeline creation, dispatch/submission, resource lifetime,
and unsupported-device behavior before clients can depend on them.
