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

### Grass camera bend

Grass near the camera bends away from it, so a camera moving through a patch
parts it. The bend is vertex work only: no extra pass, buffer, instance or
shader variant.

- **Camera.** `grass.glsl` bends around `dvd_CameraPosition`, the camera of the
  pass being drawn. In the colour view that is the editor camera while the
  editor renders the scene, and the player camera otherwise. The bend does not
  touch `dvd_cameraPosition`, the eye the vegetation cull uses for distance and
  LoD, so every LoD bends.
- **Passes.** Only `RenderStage::DISPLAY` bends (`GrassBendsInPass()`). Its
  pre-pass and main pass run the same vertex code on the same push constant, so
  their depths match exactly. Reflection, refraction and node-preview cameras
  are not the viewer and draw the rest pose. Grass does not draw in shadow
  passes.
- **Shape.** `grassBend()` in `common/vegetationBend.cmn` turns each vertex
  about its blade root, in the vertical plane through the camera, away from the
  camera. The angle is the configured tip angle times the vertex's fraction up
  the card, so roots stay put and the card curves over. It falls off with a
  smoothstep over the horizontal radius, and with the camera's height above the
  root between half the fade height and the full fade height, so a camera
  flying over the terrain does not carve holes. It runs after the wind sway and
  before the view displacement. `grassBendRotation()` returns the same rotation
  as a quaternion, which `grass.glsl` composes with the instance orientation
  before `computeLightVectors()`, so normals and tangents tilt with the blade.
- **Bounds.** A rotation about the root keeps every vertex at its distance from
  the root, so node bounds (`VegetationGrassReach()`) and the Hi-Z sphere,
  which is centred on the root, need no extra padding and never change with the
  bend. The frustum sphere sits half a blade above the root, so it grows by
  `GRASS_BEND_CULL_PADDING()` (half the blade height) while the bend is active.
  `TerrainTests.cpp` mirrors `grassBend()` and checks the distance, the cull
  sphere and the node box.
- **Settings.** `GrassBendSettings` lives in `TerrainDescriptor::_grassBend`,
  its single source of truth. The defaults are in `Config::Vegetation` in
  `Source/EngineConfig.h`. A scene's terrain node overrides them with
  `grassBend`, `grassBendRadius` (metres), `grassBendAngle` (degrees) and
  `grassBendFadeHeight` (metres). `LoadGrassBendFromXML()` reports values that
  do not parse or fall outside the `Config::Vegetation` ranges once and keeps
  the default. `GetHash(TerrainDescriptor)` includes these settings, so terrain
  nodes that differ only in bend tuning do not share a cached terrain, and
  `SaveToXML()` writes the current values back. The terrain node's editor
  fields (**Grass camera bend**, **Grass bend radius**, **Grass bend angle**,
  **Grass bend fade height**) edit the descriptor directly.
- **Per frame.** `Vegetation::prepareRender()` packs the settings into the
  `dvd_grassBend` push constant with `VegetationGrassBendUniform()`. The draws
  and the cull share it. Disabling the bend, or drawing a pass that does not
  bend, sets the angle to zero, so toggling never changes shader defines or
  rebuilds a shader, and nothing is queued for the scene update.
- **Budget.** CPU: one in-place `UniformData::set()` per grass package per
  pass, with no allocation after the first frame. Memory: 16 bytes in each
  grass package's push constants and 16 bytes per terrain descriptor; no VRAM.
  GPU: about 30 ALU operations and two `sin`/`cos` pairs per grass vertex inside
  the radius, and a distance, two smoothsteps and a branch for the rest. That
  is well under 0.05 ms per frame on every Vulkan 1.4 tier at the shipped
  density, so it does not scale with hardware.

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
