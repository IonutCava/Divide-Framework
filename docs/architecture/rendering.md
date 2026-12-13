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

## Frame capture diagnosis with RenderDoc

A screenshot shows what a frame looks like. A RenderDoc capture shows why: the
exact draw parameters, index and vertex data, pipeline state, bound resources,
and each render target after any event. Choose the tool by the question.

- Use screenshots for quick visual checks, behaviour that changes across many
  frames (animation, weather, input-driven UI), and after-the-fact confirmation.
- Use a capture when a draw is missing, misplaced, or has the wrong geometry,
  blend, depth, or target. Also switch to one once a screenshot loop needs more
  than one or two rebuild-and-tweak rounds. One capture usually separates "bad
  data" from "bad state" from "never drawn" without a rebuild.

Captures work on both backends. The smoke harness injects RenderDoc only on
Vulkan (`-RenderDocInjectExe`), so OpenGL captures go through RenderDoc
directly.

There are two ways to drive RenderDoc:

- **Agentic RenderDoc MCP server.** The agentic-renderdoc project
  (github.com/EdenLabs/agentic-renderdoc) provides `Eval`, `Get-Texture`,
  `Instance`, and `Search-API` tools when the agent harness has the server
  configured and its extension is enabled in `qrenderdoc`.
- **Scripted `qrenderdoc`, no MCP.** `qrenderdoc.exe --python <script.py>` runs
  a script in RenderDoc's embedded interpreter and needs no extra setup. The
  Windows install has no standalone `renderdoc` Python module, so plain
  `python` cannot import it.

A capture script does the following:

1. Launch the editor with
   `rd.ExecuteAndInject(exe, workingDir, args, [], captureTemplate, rd.CaptureOptions(), False)`.
   There is no `GetDefaultCaptureOptions`.
2. Connect with `rd.CreateTargetControl('', ident, name, True)`.
3. Keep calling `ReceiveMessage` until the scene has loaded, then call
   `TriggerCapture(1)`.
4. Wait for a `NewCapture` message, then end the target through `GetPID()`.

An analysis script does the following:

1. Open the capture with `rd.OpenCaptureFile().OpenFile(...)`, then `OpenCapture(rd.ReplayOptions(), None)`.
2. Walk `GetRootActions()` by marker name. Render passes push their
   `BeginRenderPassCommand` name, such as `DO_IN_SCENE_UI_PASS`. Objects push
   their `BeginDebugScopeCommand` name, such as an `IMPrimitive`'s name.
3. Call `SetFrameEvent` on the draw you are inspecting.
4. Read `GetPipelineState()`: `GetIBuffer`, `GetVBuffers`, `GetVertexInputs`, and `GetOutputTargets`.
5. Pull data with `GetBufferData` and `SaveTexture`.

Script gotchas:

- Write results to a file. Script stdout is not visible.
- End the script with `os._exit(0)` so `qrenderdoc` closes.
- Use forward slashes in `SaveTexture` paths.
- Captures run to hundreds of megabytes, so keep them outside the checkout.
- Know the scene's dynamic elements before you compare targets across captures.

Example: the drag-selection box never showed on OpenGL. One capture showed
correct vertex data, but the draw read indices `[4,1,5,6,7,5,7,8]` at
`indexOffset` 36 when the batch's indices start at 18. That pointed straight at
the doubled index offset described in
[OpenGL resources](gpu-resources.md#opengl-resources). A capture after the fix
confirmed both the indices and the scene geometry.

## Framework smoke diagnosis

`Tools/FrameworkSmokeTest.ps1` runs a supervised local build, focused tests,
and one renderer attempt. It keeps logs and captures outside the checkout.
Smoke mode does not change ordinary editor behavior or persist diagnostic
configuration changes.

Vulkan validation warnings and errors stop the attempt and preserve the first
failure. The [Vulkan advisory exclusions](gpu-resources.md#vulkan-validation-advisory-exclusions)
apply before smoke records validation output. Vulkan
[loader warnings](gpu-resources.md#vulkan-loader-warnings) about the installed
drivers and layers are recorded as `VULKAN_LOADER_WARNING` and printed in the
timeline without failing the attempt; loader errors still fail it.
The timeline also lists every GPU, whether it is supported, the saved GPU
choice and the one the renderer selected (see
[GPU selection](gpu-resources.md#gpu-selection)). A saved choice that cannot be
honoured fails the attempt with `kind=gpu_preference`.
The runner owns and bounds the renderer process; it must not terminate
unrelated applications. Captures and crash evidence remain local.

After a successful capture the harness allows about 60s for clean process exit.
`Kernel` shutdown joins task pools and runs `ResourceCache::PrintLeakedResources`
before terminating threads; empty pools skip their O(capacity) walk via
`ResourcePool::_liveCount`, and remaining live pools emit one INFO summary with
console I/O off the pool lock. `PrintLeakedResources` flushes once before the
scan so summaries are not charged for the session backlog; ERROR/WARN are avoided
here because they flush per line. Per-resource refcount and remove console lines
(`RESOURCE_CACHE_REM_RES_DEC`, `RESOURCE_CACHE_GET_RES_INC`,
`RESOURCE_CACHE_REM_RES`) are Debug-only so Release mass unload does not flood
console I/O.

After device loss or a suspected GPU hang, retain the evidence and verify that
a fresh device on the same GPU can submit work and complete a fence before
starting another renderer attempt. A present count or a completed capture does
not prove that the rendered image is correct; inspect the captured output.

`-MaterialDebugView NORMALS` shows `abs()` of the world-space normal
(`fragmentatoms/debug.frag`), so a face whose normal points the wrong way along
an axis looks the same as a correct one. To confirm a normal's sign, check
`LIGHTING` or `SSAO` as well: an inverted normal makes an open face dark in
both, because lighting and the SSAO kernel hemisphere point into the surface.

Smoke runs keep scene music off by overriding `audio.enableMusic` in memory.
Pass `-Music` on `Tools/FrameworkSmokeTest.ps1` (or `--smokeMusic` directly on
`Divide-Framework`) to play music during the run. The `START` event in
`events.log` records the choice as `music=0|1`. See
[Audio](audio.md#music-configuration).

Pass `-MSAASamples <0|2|4|8|16>` on `Tools/FrameworkSmokeTest.ps1` (or
`--smokeMSAASamples=<n>` directly on `Divide-Framework`) to override
`rendering.MSAASamples` for one run. Like music, the override is in memory
only and `config.xml` is not written. The `START` event records the requested
value as `msaa=<n>`, or `msaa=config` when the run keeps the configured value,
and the runner adds `msaaSamples` to `environment.json`. The renderer still
clamps the value to what the device supports, so on a device that supports at
most 8 samples a 16-sample request renders at 8; check the device limit before
comparing sample counts.

`-OpenGLShaderInput GLSL|SPIRV` (with `-Backend OpenGL`) passes
`--disableSPIRVForOpenGL` or `--enableSPIRVForOpenGL` to the renderer and
records the choice as `openGLShaderInput` in the attempt's `environment.json`.
Without it the run uses `debug.renderer.useSPIRVForOpenGL` from
`XML/config.xml`. An output directory keeps the input it was created with. A
`SPIRV` run is rejected unless `events.log` records a `GL_SPIRV_SUPPORT` level
that lets at least some programs use SPIR-V. See
[OpenGL SPIR-V input](shader-descriptors.md#opengl-spir-v-input).

Use the runner's preflight mode before relying on local debugger or process
supervision. The runner starts the engine under `cdb` with `-hd`, so the engine
does not get the Windows debug heap that a debugger-started process gets by
default. With that heap, Debug start-up took 13 to 57 s instead of about 1 s, and
a cold TestGLTF geometry import took 493 s instead of 65 s. Compare load times
only between runs launched the same way. See [GPU resources](gpu-resources.md#vulkan-smoke-readback-and-recovery)
for readback and recovery behavior.

Mid-frame allocation tracking is off by default. It can be enabled in smoke runs with
`-MidFrameAllocations Report|Gate` on `Tools/FrameworkSmokeTest.ps1` (or
`--smokeMidFrameAllocs=report|gate` directly on `Divide-Framework`), or for ordinary runs
with `debug.enableAllocationTracking` in `XML/config.xml`. Both work only in Debug and
Profile builds; Release compiles tracking out and ignores the setting. When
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

### Scripted camera and frame sequences

View-dependent artifacts, such as shadow shimmer while the camera moves, need
a moving camera and a sequence of frames. These smoke options are opt-in. A run
without them behaves exactly as before: same camera, same `events.log` lines
and the same `result.txt` keys.

| Runner (`FrameworkSmokeTest.ps1`) | Engine (`Divide-Framework`) | Meaning |
|---|---|---|
| `-CameraScript <name or file>` | `--smokeCameraScript=<name or file>` | Play a camera track on the first player's camera from the first present after `SCENE_READY`. |
| `-CameraStepUS <n>` | `--smokeCameraStepUS=<n>` | Track microseconds per counted present, 1 to 1000000. Default 16667 (1/60 s). Requires a camera script. |
| `-FreezeSimulation` | `--smokeFreezeSimulation` | Freeze game time for the whole run. |
| `-CaptureEvery <n>` | `--smokeCaptureEvery=<n>` | Save every n-th counted present as a PNG. |
| `-CaptureRange <first>-<last>` | `--smokeCaptureRange=<first>-<last>` | Only capture presents `first` to `last`, inclusive. Alone, it captures every present in the range. |

The runner accepts these only with `-DiagnosticPresents`, because full
acceptance renders the scene's own camera. It resolves a `.camtrack` path to an
absolute path before launch and, when frames are captured, checks that
`frame_captures` matches the PNGs in `frames/`.

Camera scripts:

- A built-in name or a `.camtrack` file. The only built-in is `orbit`: it
  starts at the scene's start pose, rises 20 m over 2 s while turning to look
  at a point 25 m ahead at the start eye height, then orbits that point at
  7.5 degrees per second for one full turn (50 s of track time). At the default
  step of 16667 µs, present `K` shows `(K - 1) * step`, so the duration is first
  reached on present 3001 (`CAMERA_SCRIPT_END`); a 3000-present run stops just
  short of a closed loop. A run may stop before the track ends; a track shorter
  than the run holds its final pose. Paths are absolute or relative to the
  working directory (the repository root). `.luau` scripts are reserved for the
  Luau camera bindings and are rejected for now. The file format is in
  [Cameras](cameras.md#smoke-camera-tracks); an example is
  `Tools/SmokeCameraTracks/rise-and-look-down.camtrack`.
- The file is read and validated at startup. A bad script fails startup with
  the line number and reason, before any window opens.
- Playback is deterministic per present, not per wall-clock second. Present
  `K` (the `PRESENT count=K` line) shows the track at `(K - 1) * step`. The
  smoke code starts a paused `CameraAnimator` playback (owner
  `RenderSmokeTest::SMOKE_CAMERA_OWNER`) and seeks it each frame before
  `CameraAnimator::Update`, so a frame that is rendered but not counted repeats
  the same pose. Debug builds running at 2 fps and Release builds at 200 fps
  show the same pose at present `K`.
- The track ends on the present whose time reaches its duration
  (`CAMERA_SCRIPT_END`). The camera then holds the final pose until the run
  stops.

Simulation:

- Without `-FreezeSimulation`, game time keeps running at the real frame rate.
  In WarScene the point lights move and take random colours, and weather,
  animated units and physics keep moving. Consecutive frames then differ in
  those regions too.
- `--smokeFreezeSimulation` holds game time at zero delta for the whole run,
  the same as pausing the simulation in the editor, but the scene stays in
  play mode. Only the scripted camera moves, so differences between
  consecutive frames in one run come from the view alone. Random colours and
  spawn positions chosen at load still differ between runs, so compare frames
  within one run, not across runs.

Frame sequences:

- Present `K` is saved when `first <= K <= last` and `K % every == 0`.
  `first` defaults to 1 and `last` to the `--smokeFrames` target. The image is
  the scene colour target, the same one `scene.png` uses, written to
  `frames/frame-KKKKKK.png` (zero-padded to six digits) in the output
  directory. Captures need Vulkan.
- At most `Config::SmokeCapture::MAX_FRAMES` (1000) frames per run. Startup
  rejects options that select more. When the PNGs written reach
  `Config::SmokeCapture::MAX_BYTES` (4 GiB), later captures are skipped and
  `frame_capture_truncated=1` is recorded; the run still reports its render
  result.
- Each capture waits for the GPU to finish the frame and then encodes the PNG
  on the main thread. The staging buffer, command pool, command buffer, fence
  and pixel array are created on the first capture and reused; they are
  recreated only if the scene target's size changes. The PNG encoder still
  allocates its own compression buffers. Captures stall the frame they read,
  so they cannot be combined with `--smokePerfMode`, and they are excluded from
  mid-frame allocation tracking (`--smokeMidFrameAllocs`). A camera script
  cannot be combined with `--smokeMidFrameAllocs=gate`.
- `events.log` records `CAMERA_SCRIPT_START source=<name> keys=<n>
  duration_us=<n> step_us=<n> freeze=<0|1>`, `CAMERA_SCRIPT_END present=<K>`,
  one `FRAME_CAPTURE present=<K> file=frames/frame-KKKKKK.png bytes=<n>
  track_us=<n>` per saved frame and `FRAME_CAPTURE_LIMIT present=<K>
  bytes=<n>` when the byte limit stops captures. `track_us` is the camera
  track time shown, or `none` without a camera script.
- With any of these options, `result.txt` adds `camera_script` (`none` when
  not set), `camera_step_us`, `freeze_simulation`, `frame_captures`,
  `frame_capture_bytes`, `frame_capture_truncated`, `frame_first` and
  `frame_last` (`0` when no frame was saved).

On Linux and macOS, pass the engine flags directly, for example
`--frameworkSmokeTest=Vulkan --smokeOutput=<dir> --smokeRun=orbit-01
--smokeFrames=600 --smokeProject=Games --smokeScene=WarScene
--smokeCameraScript=orbit --smokeFreezeSimulation --smokeCaptureEvery=10`.

`Tools/SmokeFrameDiff.ps1 -Directory <attempt>\frames` compares consecutive
captures and writes `frame-diff.csv` next to them: per pair, the changed pixel
count, the mean and maximum absolute channel difference, and the fraction of
pixels above `-Threshold` (default 8 of 255). `-Mask x,y,w,h` excludes a
screen rectangle and can be repeated, for example to hide the editor overlay
or a known dynamic region. `-HeatmapDirectory <dir>` also writes one
grey-scale difference image per pair. The tool is Windows-only like the runner
and is not a unit test.

`-ReferenceDirectory <dir>` compares across two runs instead: each capture in
`-Directory` against the same-named capture in the reference directory, for
example a run before and after a change with the same camera script,
`-FreezeSimulation` and capture settings. It writes `reference-diff.csv` with
one row per present. Captures that exist in only one directory are listed as
warnings and skipped; no matching names is an error. `-MaxChangedFraction <f>`
makes either mode exit with code 1 when any comparison changes more than that
fraction of its compared pixels, so a stated tolerance becomes a pass or fail.
Mask the scene's known dynamic regions first.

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

### CPU particle revival contract

The particle revival uses the existing `ParticleEmitter` scene node, fixed game
tick, packed live prefix in `ParticleData`, and indexed instanced translucent
draw. Each emitter owns its mutable simulation state. Game simulation finishes
before render preparation reads positions, sizes, and colours. World-space
particle positions and bounds use the same coordinates. On spawn, apply the
emitter's scale, rotation, and translation to local positions. Rotate
velocities and preserve world-space particle size. Within each tick, emit,
retire expired particles, apply forces, integrate, resolve plane contacts
when enabled, and update colour. Particle gravity comes from the active scene
physics settings.

Reserve particle simulation and draw storage during emitter setup. Weighted OIT
can share a camera-independent instance upload for a frame. Each instance
interleaves position, size, and colour in one vertex binding. Forward
transparency reserves one sorted view direction per frame. Additional forward
directions use the shared upload and increment the overflow counter. Draw
commands retain the selected buffers through the last consumer on both GL and
Vulkan. A full particle pool drops excess whole emissions and retains
fractional carry.

Particles fade where they meet opaque geometry (soft particles). Each emitter
authors `softDistance` in world units (default 0.25, 0 turns it off, at most
`Config::Particles::MAX_SOFT_DISTANCE`); `ParticleEmitter::prepareRender`
passes it in `PushData0[0].x`. In `MAIN_DISPLAY_PASS` variants the fragment
shader reads the scene depth bound at `PER_PASS` binding 1, converts it and
the fragment depth to view distance with `ViewDistanceFromDepth`, and scales
alpha by their gap over `softDistance`. On the display stage that binding is
the Hi-Z base level, so depth includes only pre-pass geometry. Its 3x3 max
dilation reads the farther neighbour at silhouettes, so edges fade up to one
texel late and objects two or fewer pixels wide, such as wires, do not fade.
Other stages, such as reflections, draw particles without the fade. The cost
is one texel fetch per particle fragment.

The Rendering Experiments project has `test-particles` and
`test-particles-stress`, with simultaneous peaks of 8,192 and 32,768 live
particles. Both scenes use the same four emitters. The fountain uses a floor
plane, the transformed parent holds a periodic burst, and the two overlapping
emitters exercise solid occlusion and textured and untextured transparency.
Smoke performance mode logs particle counts, uploaded bytes, and forward-view
overflow. Particle-owned per-frame heap allocations and render-time GPU
resource creation are failures. World collision is a separate follow-up.

Provisional budgets at 1080p, to be confirmed against the first measured
baseline: at 8,192 live particles, at most 0.75 ms p95 particle CPU work,
0.75 ms p95 added transparency GPU time, 1.5 MiB CPU and 1 MiB GPU of
particle-owned data and upload buffers; at 32,768, 2.0 ms CPU, 2.0 ms GPU,
6 MiB CPU and 4 MiB GPU. Shared textures are accounted separately.

A settings rebuild in `ParticleEmitter::initData` replaces the geometry,
index, and instance `GPUBuffer`s at frame start and drops the old ones. That
is safe while earlier frames are in flight: Vulkan's `VMABuffer` destructor
queues the allocation on the transient deletion queue, which releases it
`Config::MAX_FRAMES_IN_FLIGHT + 1` frames later, and OpenGL's `glBufferImpl`
destructor waits for the buffer's locked ranges first. The rebuild keeps the
material template and only updates its texture and that of the node's material
instance.

`RenderPassExecutor` prepares transform, material, indirection, and indirect
draw data in shared GPU buffers. Dirty-range updates allow partial uploads.
Keep CPU records aligned with their shader-visible layouts and test those
layouts when changing the records.

Repeated views or passes must not overwrite data still referenced by recorded
commands. Each consumer captures the selected frame/player slot; upload and
retirement follow that same selection. Join preparation workers before
uploading their writes.

### Node-count sizing

No constant limits how many nodes a frame can draw (`Config::MAX_VISIBLE_NODES`
no longer exists). Every container sized by a node count starts at
`Config::NodeCapacity::INITIAL_NODE_CAPACITY` and follows the high-water mark of
the demand it has seen. `HighWaterCapacity` (`Source/Core/Headers/HighWaterCapacity.h`)
returns the current capacity while it holds the demand, and otherwise the demand
plus `GROWTH_HEADROOM_PERCENT`, rounded up to `GROWTH_GRANULARITY`. Capacities
never shrink: a steady scene performs no allocation from these containers after
warm-up, and a camera turning back and forth reallocates nothing. Memory is
proportional to the peak demand seen since startup: the scene graph's node count
for culling lists, and the visible node count for each render bin. Each growth is a single
reallocation, so the frame-time cost sits in the frame that raises the demand.

Growth is legal only where no worker writes into the storage:

| Container | Owner | Sizing point |
|---|---|---|
| Culling output | `VisibleNodeList` (`RenderPassExecutor::_visibleNodesCache`, `ProjectManager` lists) | `reserveForAppend` before the parallel cull with the scene graph's node count (or the candidate list size) |
| Render bin items | `RenderBin::_renderBinStack` | `RenderQueue::reserveForAppend` before the parallel fill in `prepareNodeData` and `prepareRenderQueues` |
| Indirect command pages | `IndirectCommandBufferTracker::passCapacity()` | `beginFrame()`, from the demand of earlier frames |
| Transform and indirection tables | `s_transformBuffer`, `s_indirectionBuffer` | `RenderPassExecutor::PrepareGPUBuffers`, at the start of the render phase |
| Sorted queues, packages, sort scratch, draw commands, moved shadow volumes | `RenderBin`, `RenderPassExecutor`, `LightPool` | Serial code, where `vector` growth keeps its capacity across frames |

`VisibleNodeList::append` is lock-free. A node appended beyond the reserved
bound (for example one added to the scene while it was being culled) goes to a
locked spill list. `settle()` merges the spill after the join and grows the list
to the demand, so nothing is dropped and the next frame does not spill.

Which bin a node belongs to is decided during the parallel fill, so every bin
selected for the fill reserves the full visible node count. `RenderBin::addNodeToBin`
asserts that bound. A bin therefore costs `capacity * sizeof(RenderBinItem)`
even when nearly empty, and the visible node count is the bound that matters.

The indirect command buffer gives each pass a slice of `passCapacity()` entries
per page. A pass that needs more (commands plus instance-count patch records)
uses an exact-size overflow page and raises the demand; the next `beginFrame()`
grows the capacity, and `RenderPassExecutor::prepareCommandBuffers` drops the
regular pages so they are recreated with the new stride. The device's storage
buffer limit caps the growth; demand beyond it keeps using overflow pages.

A slot in the transform and indirection tables belongs to one `RenderingComponent`
for its lifetime. Creating a component takes the first free slot, or extends the
free list by the high-water policy; it never reallocates `_gpuData`. A slot
created after the frame's `PrepareGPUBuffers` is not backed by `_gpuData` yet:
`processVisibleNodeTransform` and `processVisibleNodeMaterial` skip it, its
indirection-to-transform link waits in `_pendingTransformLinks`, and the next
`PrepareGPUBuffers` grows `_gpuData`, applies the links and recreates the GPU
buffers. `prepareNodeData` and `prepareRenderQueues` keep such a node out of the render
bins until both of its slots are backed, so it is first drawn on that frame.
The tables are backed one after the other, so a component created in between can own a
backed slot in one table and an unbacked one in the other; the guard checks both.

`Source/UnitTests/Test-Engine/RendererTests.cpp` covers the sizing policy, the
tracker, the render bin reservation and concurrent `VisibleNodeList` fills,
including demand past the old 8,192 node limit. Three fixed limits stay outside this
contract:

- `MAX_CONCURRENT_MATERIALS` is a separate fixed table.
- The ECS component arena (`ECS_GLOBAL_MEMORY_CAPACITY` in
  `Source/ThirdParty/EntityComponentSystem/include/ECS/Memory/ECSMM.h`) is 128 MB
  and a `RenderingComponent` chunk of 512 takes about 8 MB, so a scene cannot hold
  much more than 8,000 renderable nodes. Raising it is a memory-budget decision
  that has not been made; with it raised locally to 512 MB, a 10,648 box scene
  rendered 9,923 display bin items without error.
- Box selection in `ProjectManager::getNodesInScreenRect` stops at 1,024 nodes.

## View pass order and transparency

`RenderPassExecutor::doCustomPass` draws a non-shadow view in this order:

1. Depth pre-pass for the opaque bins. The display stage also writes normals
   and velocity. The main pass reads its normals from this G-buffer, so the
   display pre-pass skins normals and tangents (`boneTransforms.vert`), even
   though it compiles with `DEPTH_PASS` like every other depth-only variant.
2. Hi-Z culling, light culling, and display pre-render effects such as SSAO
   and SSR. Their results are bound for the main pass even when the effect is
   off; `PreRenderBatch::ssaoTexture()` and `ssrTexture()` then bind a 1x1
   fallback (white for SSAO, transparent black for SSR), because a disabled
   effect never writes its result target.
3. Alpha-tested pass for the `ALPHA_TESTED` bin, grouped by pipeline state and
   sorted front to back within each group. It writes depth, and on the display
   stage it writes velocity and resolves it again under MSAA. As the first
   colour pass, it applies the main pass colour clears.
4. Opaque main pass over the pre-pass bins. Its `EQUAL` depth test shades each
   visible sample once and skips samples that alpha-tested geometry covers.
5. Translucent pass: weighted, blended OIT, or sorted forward blending when the
   view has no OIT target. Weighted OIT weights fragments by linear view depth
   (McGuire and Bavoil 2013, eq. 8) so nearer layers dominate. Accumulation
   draws set the OIT coverage stencil bit on every sample they cover
   (`RenderPassExecutor::ConfigureOITCoverageMark`), and the full-screen
   composite runs only where that bit is set
   (`RenderPassExecutor::ConfigureOITCompositeStencilTest`). The OIT pass owns
   its stencil state, so material stencil settings do not apply to it.
   `Projects/Rendering Experiments/Scenes/TestOIT` is the validation scene:
   overlapping panels at staggered depths, a faint panel, a translucent sphere
   cutting into an opaque block, and an opaque occluder in front of a panel.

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

- Cut at the material's `alphaCutoff` (`dvd_AlphaCutoff` in
  `nodeDataDefinition.cmn`), the same cutoff that shadow passes and
  coverage-preserving mipmaps use. Materials default to
  `Config::ALPHA_DISCARD_THRESHOLD`; glTF `MASK` materials use their own.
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

Every display-stage reader of the pre-pass normals (SSAO, SSR, the opaque main
pass, and the `Normals` debug view) gets them from
`GFXDevice::displayNormalsAttachment()`. With screen MSAA it returns the
single-sample `NORMALS_RESOLVED` copy that `resolveMainScreenTarget` writes after
the pre-pass; without MSAA it returns `SCREEN`'s `NORMALS` attachment, because
nothing writes `NORMALS_RESOLVED` then. Both use the nearest-filter, clamped
screen sampler, so SSAO, SSR and the main pass, which all run before
transparency, see the same unblended packed normals at every MSAA level. The
`Normals` debug view is drawn at the end of the frame: without MSAA it also shows
the normals `OITComposition.glsl` writes where translucent coverage hides the
surface (revealage below 0.5), while with MSAA it shows the pre-pass copy. The
helper reads the live sample count, so a runtime MSAA change switches the source
on the next frame. The SSR result is sampled with its own attachment sampler by
both the main pass and post-processing.

`RenderTarget::create()` reuses each slot's `RTAttachment` object when it
recreates the target, so targets that borrow another target's attachments, such
as OIT borrowing `SCREEN`'s, keep valid pointers across resizes and MSAA
changes. The textures inside are still recreated, so `GFXDevice` debug views of
render-target attachments set `DebugView::_attachmentSource` and read the
current texture and sampler from it every frame instead of keeping a handle.
The preview shader reads single-sample textures, so a view whose texture is
multisampled is skipped: the OIT accumulation and revealage views appear only
without MSAA, because those attachments are never auto-resolved.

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
    [decision 0006](../decisions/0006-luau-scripting-runtime.md).
  - *Memory:* the script VM, logged at load as `LightEngine: light animation
    script VM uses [ N ] bytes` (about 410 KB in the smoke run: about 330 KB
    for the VM and its libraries, the rest for the script and its 100-light
    tables), plus 40 bytes per light for the binding handle entry. Budget:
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

The sky-probe test is binary: `ApplyIBL` in `fragmentatoms/IBL.frag` drops sky
lighting wherever `getWorldAO()` is below 1, which is wherever the fragment is
lower than the coverage height stored in the map. Under cover the flat ambient
colour (`dvd_AmbientColour`) stands in for both the irradiance and the
reflected radiance, and screen-space reflections still apply. Two rules keep
that boundary at the occluder instead of metres below it:

- The coverage map is not blurred. A blurred height near a roof edge is an
  average of the roof and the ground beside it, so walls under a shallow
  overhang kept sky lighting far below the eaves.
- The depth bias is a world distance that depends on the surface's geometric
  normal (`WORLD_AO_DEPTH_BIAS_FOR_FACING` in `common/shadowStrength.cmn`).
  Up-facing surfaces may be the coverage surface itself and get
  `WORLD_AO_DEPTH_BIAS` metres, which covers map error on slopes and in
  creases. Walls and undersides are never the coverage surface and get
  `WORLD_AO_UNDERSIDE_DEPTH_BIAS`, a few centimetres the other way, so they
  lose sky lighting right up to the occluder. A bias in normalised
  depth would grow with the scene's height range.

Directional, spot and point shadows are variance shadow maps. The per-scene
`minShadowVariance` (scene XML `shadowing` element, editor "Scene Shadow
Settings") is the variance floor in normalised depth, referenced to cascade 0;
`CSM_MIN_VARIANCE_FOR_SCALE` keeps the same world-space floor in the other
cascades. Its square root times the cascade 0 depth range is the distance behind
an occluder over which the shadow fades in, so a large floor detaches shadows
from their casters. Cascades store 32-bit float moments and accept a small
floor. Spot and point maps store half floats and never go below
`SHADOW_HALF_FLOAT_MIN_VARIANCE` (`common/shadowStrength.cmn`).

#### Soft directional shadows (VSSM)

Directional shadows use variance soft shadow mapping (VSSM): the penumbra grows
with the distance between the occluder and the receiver, so a shadow is sharp
at its caster and softens further away. Spot and point shadows keep a fixed
filter width; soft spot and point shadows are planned, not implemented.

- **Light parameter.** `DirectionalLightComponent` has a "Source Angle" in
  degrees: the angular diameter of the light as seen from the scene. The
  default is the sun's diameter
  (`SUN_ANGULAR_DIAMETER_RAD` in `Environment/Sky/Headers/Sun.h`). 0 gives
  hard-edged VSM. The editor field is saved with the light node.
- **Global switch.** `rendering.shadowMapping.csm.softShadows` in
  `XML/config.xml` (default `true`) turns soft shadows off for every
  directional light when more performance is needed. `LightPool` then uploads a
  zero width per metre, and the shader takes the single hard-filtered sample
  without the blocker search. The value is read every frame.
- **GPU data.** `CSMShadowProperties` (`LightPool.h`, `shadowUtils.frag`)
  carries `dvd_shadowLightSoftness`. Its x is the penumbra width per metre of
  occluder-to-receiver distance, `2 * tan(angle / 2)`, its y is the blocker
  search distance in metres, and its z is the penumbra cap in metres (see
  Cascades). w is reserved.
- **Algorithm** (`sampleDirectionalShadow` in `fragmentatoms/shadowMapping.frag`,
  maths in `common/softShadows.cmn`), per cascade sample:
  1. Read the mip-filtered moments over the search footprint, the penumbra a
     blocker at the full search distance would cast.
  2. Estimate the mean blocker depth from those moments. Chebyshev's bound `p`
     is the lit fraction, so the mean is `(mean - p * receiver) / (1 - p)`.
     The search sees no blocker when the receiver is at or in front of the
     mean, or when `(receiver - mean)^2` is within the variance floor: a lit
     surface reading back its own depth with rounding noise.
  3. The penumbra width is the blocker-to-receiver distance in metres times the
     light's width per metre, clamped to the shared cap below.
  4. Read the moments again over the pixel's own footprint, widened to at least
     the penumbra along each of its principal axes (`sampleMomentsOverWidth`), so
     anisotropic filtering at grazing angles cannot narrow the penumbra on the
     footprint's short axis. Then apply the usual Chebyshev test, variance floor
     and light-bleed reduction.
- **Cascades.** Widths are computed in metres and converted with each cascade's
  texels per metre. Both widths are capped in metres at
  `Config::Lighting::SOFT_SHADOW_MAX_FILTER_TEXELS` texels of the light's
  coarsest active cascade, so every cascade clamps to the same world size and a
  penumbra keeps its width across cascade transitions. Finer cascades span more
  texels for the same cap, so they filter from finer mips. `LightPool` computes the cap once per light
  (`DirectionalLightComponent::ShadowSoftness`, `CascadeTexelsPerMetre`) and
  uploads it as `dvd_shadowLightSoftness.z`; z is 0 for a hard light. A penumbra smaller than a texel falls back to the pixel
  footprint, which is plain VSM.
- **Budget.** One extra moment fetch per cascade sample (two in the cascade
  blend band). Both filter widths are bounded by the cap, so their mip level
  and cost are bounded. Measured with a Release `-PerfMode` A/B on WarScene at
  1080p on an RX 9070 XT (median of frames 192-576): about 0.2-0.3 ms of
  summed GPU pass time and 0.03-0.14 ms of GPU frame time over hard VSM, mostly
  in the alpha-tested tree pass. Keep per-light values such as the penumbra cap
  on the CPU: computing the cap per pixel from the cascade array cost about
  4.5 ms of GPU frame time in the same test.
  Projects that need the time back turn it off with the global switch above.
  Memory: 16 bytes per directional light in the shadow buffer and no new
  textures.
- **Inspection.** The `SHADOW_PENUMBRA` material debug view shows the
  directional penumbra width as a fraction of the shared cap on a turbo colour
  map: blue is hard, red is the cap. The scale is the same in every cascade.
- **Limits.** Mip filtering is a box filter, so very wide penumbrae look
  blocky. The blocker estimate averages every occluder in the search footprint,
  so a thin near caster under a far one (a trunk under its canopy) gets the far
  one's wide penumbra and does not harden at its base. A second, contact-scale
  blocker search (2 m, at least 4 texels wide, nearer estimate wins) was tried
  on WarScene at a 4 degree source angle and made no visible difference, so it
  was not kept. Fixing this needs per-tap blocker depths (PCSS-style point
  samples) rather than filtered moments.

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

Frustum planes and the Hi-Z view-projection come from the pass camera. Distance
culling and LoD come from the viewer, as node range culling does
(`NodeCullParams::_rangeCameraEyePos`): `VegetationRangeEye()` picks the main
view's eye (`Scene::playerCamera()`, which returns the editor camera while the
editor renders the scene) in every stage, and the pass eye only in the editor
node preview. Shadow passes therefore keep trees near the viewer in range, and
their LoD matches the display pass, even when the light's camera is far away. Reflection, refraction and environment-probe passes also range from
the main view, so instance culling agrees with node culling, which already
dropped chunks outside the viewer's range.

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
stay out of the fit, which would otherwise deepen cascades (rebuilding the
static shadow cache) whenever a chunk enters or leaves them.

A cascade's lateral extents come only from its camera slice: a bounding sphere
whose radius does not change under camera motion, centred on a light-space grid
and texel-snapped. `ShadowMap::CascadeSliceSphere()` builds that sphere in view
space from near-plane corners scaled to the slice depths, so the radius depends
on the projection alone and is bit-identical for every view. Do not rebuild the
slice corners from the inverse view-projection: its float error changes with
the view, the rounded radius then flips between steps on most frames of camera
motion, and each flip changes the texel size, moves the snap grid and rebuilds
the static shadow cache. The scene-AABB fit
(`ShadowMap::CascadeCasterDepthExtension()`) may only move the cascade's near
plane towards the light so that tall casters are not clipped. It never changes
the texel size, because a texel size that followed the visible casters made
every shadow edge jump as the camera moved.

Besides the camera and settings triggers above, a shadow caster that moves redraws
the dynamic shadows of the lights it affects (`LightPool::onVolumeMoved()`).
Rendered poses are interpolated between the last two simulation ticks, so a
caster whose transform changed on the latest tick is drawn at a new pose on every
frame until the next tick, and once more at the pose that tick settles it at.
`SceneGraphNode` reports transform changes with `poseInterpolates` set; `LightPool`
keeps those casters in an `InterpolatingShadowCasters` list (`ShadowPassState.h`),
re-queues them in `FinishShadowMovementFrame()` at the end of each frame, and
clears the list at the start of each tick (`LightPool::onSimulationTick()`,
called from `Scene::updateSceneState()`). Other spatial changes, such as
animation frames, bounds updates, shader swaps, and flag changes, do not
interpolate and still redraw once. Without the re-queue, only the first frame
after a moving tick redrew the shadow, so shadows lagged moving casters by up to
one tick.

Budget: transform movement adds no shadow redraws once casters stop moving. In
TestPhysics, where some body moves on every tick, the re-queue measured
+0.9 ms GPU frame median and +0.14 ms CPU in the shadow stage (Release,
RX 9070 XT, about 300 FPS). Memory:
`Config::Lighting::INTERPOLATING_SHADOW_CASTERS_INLINE` entries are stored
inline; a larger list grows on the heap and `clear()` keeps that capacity, so
steady motion does not reallocate.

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

### Grass camera push

`common/vegetationCameraPush.cmn` bends grass away from the active render
camera, so moving through a patch in the editor or as the player parts it and
the blades spring back behind the camera. Trees never use it, and shadow passes
draw grass unbent.

**Bend.** A pushed blade bends along a circular arc. The card's centreline,
straight up from the instance origin, follows the arc: the root stays upright,
the tip leans by up to the node's bend angle, and the centreline keeps its
length. The rest of each vertex's offset (half the card width, plus wind sway)
turns rigidly with the blade's surface, so the card keeps its width. An edge
that reaches along the push drops as it turns, so on a short, wide or offset
card it turns only until it is level with the root, and never sinks below it.
`grassCameraPushBend()` also returns that turn as a quaternion, and `grass.glsl`
applies it to the normal and tangent frame, so bent blades are lit as bent.
The push points horizontally away from the camera and falls off between a
quarter of the push radius and the full radius. The camera's height above the
root fades it out between half the push height and the full push height, so a
camera flying over the terrain does not carve a hole.

**Spring.** Each blade behaves like a damped spring driven by the camera, with
no per-blade state. `GFXDevice::recordCameraTrail()` keeps a `CameraTrail` per
local player: `Config::Camera::TRAIL_SAMPLE_COUNT` eye positions, one every
`Config::Camera::TRAIL_SAMPLE_INTERVAL_US` of application time, interpolated so
the spacing does not depend on the frame rate. `RenderPassManager::render()`
records the rendering camera once per view, before the passes are built. The
trail restarts when the camera changes, after a long gap, when time runs
backwards, or when the eye moves faster than
`Config::Camera::TRAIL_TELEPORT_SPEED` between two frames, such as the editor
jumping to a node. `VegetationGrassCameraPushWeights()` samples the spring's
impulse response at each sample's age, fades it out over the trail's length,
and normalises the weights. The vertex shader sums the push of every trail
sample with those weights, which is the spring's response to the camera's
recent path. A camera at rest gives the plain push; released grass swings back
past upright and settles. The spring uses application time, so it also runs
while the simulation is paused.

**Release.** A moving camera pushes what is ahead of and beside it and lets go
of what is behind it. Each trail sample scales its push down for roots behind
its direction of travel, fully once the camera moves faster than
`g_grassCameraPushReleaseSpeed` (`Vegetation.cpp`). A camera standing still
parts the grass evenly all around.

**Settings.** `GrassCameraPushSettings` lives on each vegetation node and
starts from the terrain descriptor's `<vegetation cameraPush="..." ...>`
attributes. The node exposes **Camera grass push**, **Camera push radius**
(metres), **Camera push bend angle** (degrees from upright), **Camera push
height** (metres), **Camera push spring frequency** (oscillations per second),
and **Camera push spring damping** (damping ratio). The frequency and damping
ranges on `GrassCameraPushSettings` are the ones the trail's length and sample
interval can represent. Disabling the push sends a zero bend angle, so the
toggle takes effect without a shader rebuild.

Broken tuning never stops a terrain from loading. `ReadVegetationTuning()` logs
a value that is not a number and uses the default; `ClampVegetationTuning()`
logs a value outside its range and clamps it.

Generated vegetation nodes are not serialized themselves, so the parent terrain
node writes `Vegetation::saveSettingsToXML()` into its own saved XML. The scene
applies that XML to the terrain before the terrain's asynchronous load has
created its vegetation, so `Terrain::loadFromXML()` keeps the vegetation part
(`VegetationSavedSettings()`) under `Terrain::_vegetationLock`.
`Terrain::createVegetation()` applies it over the descriptor values before
creating the vegetation, and again afterwards in case the XML arrived during
creation.

**Bounds.** No vertex of a bent blade moves further than
`VegetationGrassCameraPushFactor()` times its distance from the root: the
centreline and the sideways offset each move at most `2 sin(turn / 2)` of their
length, and their lengths add up to at most `sqrt(2)` times that distance.
`VegetationGrassReach()` and the cull shader's `grassCameraPushFactor()` both
pad by that factor, and `CameraTrailTests.cpp` checks it against corners whose
stem and edge both swing rigidly through the full bend. `Vegetation::prepareRender()` sends the bend angle only to
chunks that `VegetationGrassCameraPushBounds()` shows the trail can reach; every
other chunk gets a zero angle, so its vertices skip the trail loop and its cull
adds no padding.

**Budget.** GPU: 16 trail samples for each grass vertex at LoD 0 and 1 within
the trail bounds; every other grass vertex pays two comparisons. CPU: one trail
update per rendered view, plus 16 weights for each chunk within reach of the
trail. Memory: one `CameraTrail` per local player, and 288 bytes of
uniform data per grass render package (`dvd_grassCameraPush`,
`dvd_grassCameraTrailBounds`, and the 16-entry `dvd_grassCameraTrail`).
Frame-time targets, with the camera standing in grass:

| Tier | GPU | CPU (main thread) |
|---|---|---|
| Reference (RX 9070 XT class) | 0.10 ms | 0.02 ms |
| Minimum (Vulkan 1.4 integrated GPU) | 0.50 ms | 0.05 ms |

Verify the reference tier with a Release `-PerfMode` A/B smoke from a camera
standing in grass, with `cameraPush` on and off in the terrain descriptor,
comparing the median `[PerfMetrics] gpuMS` of frames 192 to 576. A worst case
that keeps every LoD 0 and 1 grass vertex in the trail loop sets
`cameraPushRadius` and `cameraPushHeight` to 300. Measured on the reference tier
(WarScene default camera, 1200 presents, frames 192 to 1152): 10.97 ms with the
push off and 11.04 ms in that worst case, a 0.07 ms difference within frame
noise. CPU cost has not been measured separately.

### GPU instance-count patch

Some backends reject zero-instance indirect draws before GPU execution. When
GPU culling determines the visible count, preserve a valid CPU-side draw record
and apply the count before submission. The patch records follow the draw
commands in the same indirect command page, so they count towards the pass's
indirect command demand ([Node-count sizing](#node-count-sizing)) and no frame
skips patching because a page is full.

### Custom-pass Hi-Z

Custom passes build Hi-Z from their own depth target and camera. Keep Hi-Z
history and scratch resources scoped to the views that produce them. Bounds
that cross the near plane or viewport remain visible unless the full projected
footprint can be tested conservatively.

## Physically based shading

`SHADING_MODE_PBR_MR` materials follow the glTF 2.0 metallic-roughness model,
and `SHADING_MODE_PBR_SG` materials the glTF specular-glossiness model. Both
share every lighting term below. `FLAT` (unlit) and `TOON` are the only other
shading modes; legacy Blinn-Phong content is converted to metallic-roughness
(see [Legacy materials](#legacy-materials)).
The shader chain is `material.glsl` → `fragmentatoms/BRDF.frag`
(`getPixelColour`) → `fragmentatoms/IBL.frag` (`ApplyIBL`) →
`fragmentatoms/lightingCalc.frag` (`getLightContribution`) →
`fragmentatoms/pbr.frag` (`GetBRDF`). Every stage below uses the same
conventions; change them together.

### Material inputs

- `initMaterialProperties` (`fragmentatoms/materialData.frag`) derives
  `_diffuseColour = albedo * 0.96 * (1 - metallic)` and
  `_F0 = mix(0.04, albedo, metallic)`.
- Specular-glossiness (`PBR_SG`, `KHR_materials_pbrSpecularGlossiness`):
  `_F0` is the material's specular colour times the RGB of the specular
  texture, roughness is `1 - glossiness * texture alpha`, and
  `_diffuseColour = albedo * (1 - max(F0))` with metallic 0
  (`SpecularGlossinessRoughness` and `initMaterialProperties` in
  `assets/shaders/glsl/fragmentatoms/materialData.frag`). The specular texture is sRGB. Glossiness comes
  from `Material::Properties::specGloss().y`; `specGloss().x` is unused.
  Depth passes bind the specular texture, because the pre-pass writes the
  roughness it decides.
- Roughness is perceptual. The GGX width is `alpha = roughness²` in the direct
  BRDF, the BRDF LUT and the probe prefilter alike. A stage that uses another
  mapping makes highlights and reflections disagree about how rough a surface
  is.
- A colour metalness texture with no separate roughness texture is read with
  the glTF layout: G is roughness and B is metallic, and each scales the
  material factor (`getTextureOMR`). Occlusion comes from the red channel of
  the occlusion slot only, which may hold the same image. See
  [Asset pipeline](asset-pipeline.md#material-textures).
- Material occlusion and SSAO describe blocked indirect light. They attenuate
  probe and ambient lighting, never direct light: shadow maps are the
  visibility term for lights.
- Emission is the emissive texture multiplied by the material's emissive
  colour (`getEmissiveColour`), as in glTF. Without a texture the colour is the
  emission. The colour is a factor, not a display colour: it may exceed one,
  and it has to exceed the bloom threshold
  (`Configuration::Rendering::PostFX::Bloom`) for a display or a lamp to glow.
  The editor's material panel edits it as unclamped floats, with a strength
  field that scales all three channels, and has no colour picker for it: a
  picker would clamp the value back to one.

### Material extension blocks

Optional per-material data that most materials do not need lives in one
shared GPU buffer of `float4`, not in `NodeMaterialData`, so a material that
uses none of it pays nothing per node. Texture transforms
(`KHR_texture_transform`, see [glTF import](asset-pipeline.md#gltf-import))
are the first section and the transmission factor (see
[Transmission fallback](#transmission-fallback)) the last. Later glTF
material extensions (sheen, clearcoat, specular) are planned as further
sections of the same block. Sections follow the order of their feature bits.

- **Owner:** `MaterialExtensionPool` (`Material::ExtensionPool()`), filled by
  `Material::updateExtensionBlock` when a material's textures, UV sets,
  transforms or transmission change, never per frame. Identical blocks are shared and
  reference counted; released space is reused first fit, and the tail
  shrinks.
- **Offset:** `NodeMaterialData::_factors.w` holds the block's offset in
  `float4` units as uint bits (`dvd_ExtensionOffset`). 0 means no block:
  offset 0 of the buffer is a reserved zero header.
- **Header** (one `float4`, uint bits): `x` = feature bits
  (`MaterialExtensions::Feature`: `TEXTURE_TRANSFORMS` = 1, bit 1 reserved
  for dielectric specular, `TRANSMISSION` = 4), `y` = mask of
  texture slots with a transform (one bit per `TextureSlot`), `z` and `w`
  reserved, 0.
- **Transforms:** after the header, two `float4` per set bit of the mask, in
  ascending slot order: `(row0.xyz, 0)` and `(row1.xyz, 0)` of the 2x3
  affine `ToAffine` builds (`u' = dot(row0.xy, uv) + row0.z`, the same with
  `row1` for `v'`). A slot's pair is at `offset + 1 + 2 * bitCount(mask &
  ((1 << slot) - 1))`. Identity transforms and slots without a texture get
  no entry.
- **Transmission:** one `float4`, `(factor, 0, 0, 0)`, after the transforms
  and any section of a lower feature bit, at `offset + 1 + 2 * bitCount(mask)`
  while no such section exists. A factor of 0 gets no section; `y`, `z` and
  `w` are reserved.
- **UV sets:** not in the block. One bit per texture slot in the top 16 bits
  of `NodeMaterialData::_textureOperations.w` (`dvd_UVSetMask`) selects the
  second set (`VAR._texCoord1`).
- **GPU buffer:** `NODE_MATERIAL_EXTENSIONS`, `PER_BATCH` binding 6, fragment
  stage, ring-buffered like the material buffer.
  `RenderPassExecutor::SyncMaterialExtensionBuffer` copies the changed range
  in `PrepareGPUBuffers` and `FlushBuffersToGPU` uploads it.
- **Shaders:** `SLOT_UV(uv, slot)` (`fragmentatoms/materialData.frag`) picks
  the slot's set and applies its transform. It compiles to the plain UV unless
  the material defines `USE_SECOND_UV` (the mesh has a `TEXCOORD1` attribute)
  or `USE_TEXTURE_TRANSFORM` (the material has a block), so other materials
  keep their shaders and their cost.
- **Inspection:** the editor's material panel lists each texture slot's UV set
  and transform under "Texture UV mapping".

Budget: no frame time or memory for scenes whose materials use neither
feature. A transformed material costs 16 bytes of header plus 32 bytes per
transformed slot, shared between identical materials, and the buffer starts
at 64 `float4` (1 KiB) per ring slot and doubles when it fills. A mesh that
samples the second set stores 8 more bytes per vertex. In the shader, a
transformed texture costs one storage buffer read pair and two dot products
per sample; the second set costs one more interpolated `vec2`.

### Transmission fallback

The engine has no refraction pass yet. A material with a glTF
`KHR_materials_transmission` factor above 0 (`Material::Properties::transmission`,
`<transmission>` in its XML, "Transmission" in the editor's material panel)
is drawn as a blend instead, which keeps the parts of the extension that do
not bend light:

- **Import:** `LoadSubMeshMaterial` reads the factor
  (`Import::MaterialData::transmission`). `Import::AlphaModeWithTransmission`
  turns an opaque material into a blended one; a `MASK` material stays a
  cutout and ignores its transmission. Each transmissive material logs
  `MATERIAL_TRANSMISSION_BLEND_FALLBACK` once when it is built.
- **Transparency:** `Material::SelectTranslucencySource` gives an opaque
  transmissive material the `ALBEDO_COLOUR` source, so it draws in the
  translucent pass even though its alpha is 1. A material whose transparency
  is turned off, or an alpha-tested one, gains no transparency from it.
- **Shading:** only the translucent colour passes define `USE_TRANSMISSION`.
  `material.glsl` reads the factor `t` from the
  [extension block](#material-extension-blocks) (`getTransmission`), scales
  the diffuse colour by `1 - t`, and passes
  `t * (1 - metallic) * baseColour.rgb` as the transmission coefficient.
  Reflections and highlights are unchanged.
- **Weighted OIT:** `writePixel` (`fragmentatoms/output.frag`) multiplies the
  background by `1 - alpha * (1 - coefficient)` through the modulate target,
  so it shows through tinted by the base colour, and lowers the coverage by
  the coefficient's average without dimming the reflected colour: the result
  is premultiplied, `reflected + background * tint`. Coverage stops at
  `MIN_TRANSMISSION_COVERAGE` (0.01) so the composition can still recover the
  reflections of fully clear glass. Both paths divide the lit colour by the
  coverage, so `material.glsl` first caps it at `MAX_LIT_RADIANCE * coverage`
  to keep the result within half-float range.
- **Sorted forward blending** (views without an OIT target): there is no
  modulate target, so `writeScreenColour` outputs `rgb / coverage` with alpha
  `alpha * coverage`, and the background shows through untinted, scaled by
  the coefficient's average.

Gaps: no refraction, thickness or volume attenuation; `transmissionTexture` is
ignored (`MATERIAL_TEXTURE_NOT_SUPPORTED`), so the factor covers the whole
surface; masked transmissive materials stay opaque cutouts; the specular
reflection does not reduce the transmitted light (no Fresnel weighting);
transmissive materials cast shadows like opaque ones; and weighted OIT blends
overlapping transmissive layers regardless of depth. Behind or in front of
another translucent layer, clear glass also loses most of its reflection: its
low coverage gives it little weight in the OIT average.

Budget: nothing for materials without transmission, which keep their shaders.
A transmissive material costs one 16-byte section (32 bytes with its header
when it has no transforms), one storage buffer read per fragment, and the
translucent pass instead of the opaque one.

### Specular anti-aliasing

A highlight narrower than a pixel flickers as the camera or the surface moves.
A material that sets `Material::Properties::specularAntiAliasing`
(`<specularAntiAliasing>` in its XML, "Specular Anti-Aliasing" in the editor's
material panel) widens its roughness where the surface normal turns quickly
across a pixel, after Tokuyoshi and Kaplanyan 2019:

```text
kernel    = min(2 * SPECULAR_AA_PIXEL_VARIANCE * (|dFdx(N)|² + |dFdy(N)|²), SPECULAR_AA_MAX_KERNEL)
roughness = (roughness⁴ + kernel) ^ (1/4)
```

- **Opt-in, off by default.** The filter cannot tell a highlight that would
  flicker from a mirror that is meant to be sharp: at the TestPBR camera and
  a 1080-line output it raises a roughness-0 sphere of radius 0.42 m to about
  0.15, and more at a lower resolution. Enable it on thin, small or distant
  shiny geometry, not on a surface that has to stay a mirror.
- **Vertex normal only.** `applySpecularAA` (`fragmentatoms/materialData.frag`)
  takes the squared screen-space derivatives of the interpolated vertex
  normal (`vertexNormalDerivativesSq`). Callers compute that value before any
  conditional discard: GLSL leaves derivatives undefined after a nonuniform
  discard, which would break the filter at alpha-test and transparency mask
  boundaries. A normal map's derivatives change from pixel to pixel and show
  up as noise in the roughness, so they stay excluded. The result therefore
  steps at triangle edges on coarse meshes, and it does nothing for highlights
  that come from normal-map detail.
- **One roughness for every reader.** The display pre-pass writes the widened
  roughness to the G-buffer, so the opaque display pass and SSR read the same
  value. Colour passes that shade from the material instead apply the same
  filter: the alpha-tested, OIT and transparency passes of the display stage,
  and every colour pass of the other stages. `Material::ComputesRoughness`
  names those passes.
- **Cost:** the setting adds the `USE_SPECULAR_AA` shader define to those
  passes only, so a material that leaves it off compiles the same shaders as
  before, and the opaque display pass is shared either way. A material that
  turns it on gets its own variants of the other passes and pays two
  derivatives and two square roots per pixel in them.
- **Constants:** `Config::SPECULAR_AA_PIXEL_VARIANCE` and
  `Config::SPECULAR_AA_MAX_KERNEL` (`Source/EngineConfig.h`) are the values of
  the paper. The maths is `FilterRoughness` in
  `assets/shaders/glsl/common/pbrTerms.cmn`, checked by the unit tests.
- **Standard materials only.** Terrain, water and the sky pass their own
  roughness to `writeGBuffer`, so the G-buffer value stays unfiltered for
  them. Do not enable the setting on a terrain or water material: its other
  colour passes go through `initMaterialProperties` or `getRoughness` and
  would filter, and the two would disagree on a surface that curves.
- **Inspecting it:** the `ROUGHNESS` debug view shows the filtered value. The
  TestPBR scene has a row of spheres for it.

### Legacy materials

Blinn-Phong content (OBJ, Collada, 3DS and FBX materials) is converted to
`PBR_MR` when it is imported, and saved node XML that still names
`BLINN_PHONG` is converted when it loads. There is no Blinn-Phong shader path.
The contract is [decision 0013](../decisions/0013-legacy-material-conversion.md):

- base colour is the diffuse colour, metallic is 0;
- roughness is `(2 / (n + 2))^¼` for the Blinn-Phong exponent `n`
  (`LegacyMaterial::BlinnPhongExponentToRoughness`,
  `Source/Geometry/Material/Headers/LegacyMaterialConversion.h`), which gives
  a GGX lobe of the same width as the old highlight;
- a specular intensity `k` below 1 widens the lobe rather than dimming it:
  `n` becomes `max(k (n + 8) - 8, 0)`, the white lobe with the same normalised
  peak (`LegacyMaterial::EffectiveExponent`). Black specular, which meant no
  highlight, and dim highlights give roughness 1;
- a specular map multiplies `k` by its mean stored RGB
  (`ImageTools::AverageColour`) and is never bound, so a nearly black map
  gives a matte surface;
- the specular colour, shininess maps and the ambient colour are dropped.

Converted content is darker under direct light than it was: the old path had
no `1 / π` on diffuse. Tune scene lights for the physically based result
rather than brightening materials.

### Direct lighting

`GetBRDF` evaluates the GGX distribution, the height-correlated Smith
visibility term (`SmithGGXSchlickVisibility`, which includes
`1 / (4 NdotL NdotV)`) and Schlick Fresnel, plus the renormalised Burley
diffuse term (`BurleyDiffuse`). The terms live in
`assets/shaders/glsl/common/pbrTerms.cmn`: pure functions that
`Source/UnitTests/Test-Engine/ShaderCompilerTests.cpp` compiles as C++ and
integrates over the hemisphere to check the roughness mapping and energy
conservation.

`getGGXAlpha` floors `alpha` at 0.002 (perceptual roughness 0.045) so the
distribution stays finite on a perfectly smooth surface. The highlight of a
bright light on such a surface still exceeds what the half-float screen target
can store, so `getPixelColour` (`fragmentatoms/BRDF.frag`) caps lit radiance at
`MAX_LIT_RADIANCE`. Without the cap an infinity reaches the bloom chain and the
history that SSR reads, and turns into NaN there.

Light colour times intensity is irradiance on a surface facing the light, in
the same unit as sky radiance. A white diffuse surface facing a light of
intensity 1 therefore has radiance `1 / π`. The procedural sky is not
calibrated against the sun light: with the default sky exposure a directional
light needs an intensity of about 8 for a clear-day sun to sky ratio near 6:1.
Scenes own that balance.

### Image based lighting

`SceneEnvironmentProbePool` captures each probe into a cube map, then
`irradianceCalc.glsl` produces the three inputs `ApplyIBL` samples:

- **BRDF LUT** (`Compute.LUT`): the Karis split-sum scale and bias, indexed by
  `(NdotV, roughness)` at texel centres.
- **Prefiltered radiance** (`Compute.PreFilter`): one GGX-convolved mip per
  roughness step. Roughness 1 maps to the mip
  `SceneEnvironmentProbePool::RoughnessMipCount()` above the base, which leaves
  `Config::REFLECTION_PROBE_ROUGHNESS_TAIL_MIPS` smaller mips unused: a 1×1 or
  2×2 face cannot hold a wide lobe. Shaders pick a mip with
  `roughness * REFLECTION_PROBE_MIP_COUNT`, which is the same count.
- **Irradiance** (`Compute.Irradiance`): a cosine-weighted hemisphere sum over
  a 3° grid, read from the source mip whose texels are about that size.

`ApplyIBL` combines them with the multiple-scattering split sum of
Fdez-Agüera 2019: single-scattered specular from the prefiltered radiance, and
the energy single scattering loses on rough surfaces returned through the
irradiance term. Do not add `getIBLAmbient` on top of probe lighting. The flat
ambient colour is the stand-in for bounced light only where no probe data
applies: under world-AO cover and when IBL is compiled out. `FLAT` materials
take no indirect light at all, so they look the same under cover and in the
open.

The sky probe holds the sky alone. Nothing bounces light off scene geometry
(no GI), so surfaces facing the ground receive the sky's below-horizon colour
(`Sky` "Ground Colour") rather than the lit ground.

### Screen-space reflections and occlusion

`ApplySSR` replaces reflected radiance, and only that: `ApplyIBL` passes it the
prefiltered probe radiance before the Fresnel weight, so a hit can never tint
or replace diffuse lighting. Any other caller must pass reflected radiance too.
The hit fades out between roughness 0.3 and 0.6 because blurred screen mips do
not widen into a GGX lobe (`getSSRWeight`).
`ScreenSpaceReflections.glsl` asks the same function before it marches, so
pixels at roughness 0.6 and above cost one depth and one normal fetch and no
ray.

The march settings (`maxSteps`, `maxDistance`, `stride`, `zThickness`, the
fades) have one source: `Configuration::Rendering::PostFX::SSR`.
`SSRPreRenderOperator::parametersChanged` sends them when the operator is
created and whenever the editor changes one. The shader declares the uniforms
without defaults, so a value cannot drift from the configuration.

`ScreenSpaceReflections.glsl` marches the ray in strides and samples depth at
the end of each one. Four rules keep its hits honest:

- A stride holds a crossing only when its sampled end is behind the depth
  buffer (`IsBehindScene`). The binary search then keeps that end behind the
  scene. Testing a whole stride against a single depth sample reports a hit
  one stride early for rays that travel towards the camera.
- The refined hit must be no deeper behind the surface than the ray and the
  surface move across the final bracket (`HitConfidence`). A deeper ray is
  passing behind the surface and misses. The march does not search on past
  it: later crossings depend on where the strides land and show up as noise.
- `zThickness` is the most any surface is assumed to extend behind the depth
  buffer. A ray deeper than that behind a surface marches on, and the value
  caps the tolerance above. It does not decide what counts as a hit.
- The surface at the hit pixel must face the ray.

The hit depth and facing tests are confidences that fade to zero, not
cut-offs, so the edge of a reflection does not flicker between neighbouring
pixels. A hit keeps its full weight until the last fifth of `maxDistance`: a
reflection does not dim with distance.

`getIndirectOcclusion` is the smaller of material occlusion and SSAO.
`getSpecularOcclusion` converts it for the specular lobe, and applies to probe
radiance only: a screen-space hit already traced visibility.

The composition maths lives in `assets/shaders/glsl/common/iblComposition.cmn`
(`combineIBL`, `getSSRWeight`, `getSpecularOcclusion`). It holds pure functions
with no texture or uniform access, so
`Source/UnitTests/Test-Engine/ShaderCompilerTests.cpp` includes the same file
and asserts energy conservation, occlusion and the SSR weight. Change the
maths there, not in `IBL.frag`.

### Bloom

`BloomPreRenderOperator` keeps the upsample tent taps within 1.5 texels of the
mip being read. A wider tent skips texels and draws separate copies of a small
bright highlight instead of a glow, so the configured `filterRadius` only takes
effect on the mips coarse enough for it.

### Tone mapping

`toneMap.glsl` maps luminance only and keeps chromaticity, so a saturated
colour can come back with one channel above the display range.
`FitDisplayRange` blends such a colour towards grey of the same luminance
until its strongest channel fits. Do not clip instead: clipping flattens the
shading on bright saturated surfaces and shifts their hue.

### Cost

The shading chain adds no render target, pass or buffer to the frame, and the
budget is that it stays that way: a change here must not raise the frame time
or memory of a scene that does not use the feature it adds.

- **Per pixel:** `ApplyIBL` reads the BRDF LUT, the irradiance cube and the
  prefiltered cube once each, and the SSR and SSAO results once each where
  those passes are enabled. The multiple-scattering term is arithmetic on those
  reads.
- **SSR:** the ray march runs only below roughness 0.6. Above it the pass
  costs two fetches per pixel.
- **Probes:** each probe layer holds a 32×32 irradiance cube face
  (`s_IrradianceTextureSize`), a quarter of the texels of the 64×64 it
  replaced. The cosine convolution removes detail finer than that.

These are structural limits, not measured timings. Measure with the
[performance diagnosis](#performance-diagnosis) steps before relying on a
number.

### TestPBR test scene

`TestPBR` (`Projects/Rendering Experiments/Scenes/TestPBR`) is the dedicated
material test scene. Its contract:

- **Sphere grid:** 7×7 spheres named `Sphere_M<row>_R<col>`, radius 0.42 m on a
  1 m pitch, linear base colour (0.6, 0.02, 0.02). Metallic rises with the row
  from 0 at the bottom to 1 at the top; roughness rises with the column from 0
  on the left to 1 on the right.
- **Helmet:** `DamagedHelmet`, the glTF reference model for base colour,
  normal, packed metallic-roughness, occlusion and emissive textures. It is
  the same file TestGLTF loads
  (`assets/models/glTF-Sample-Assets/Models/DamagedHelmet/glTF/`), and is not
  under the repository's MIT licence: see that model's `LICENSE.md`
  (non-commercial use only). The submesh node
  (`nodes/DamagedHelmet_DamagedHelmet_0.xml`) turns it 90 degrees about X to
  stand it upright. The model authors an emissive factor of one, which stays
  below the bloom threshold, so the same node overrides the material's
  emissive colour with 12 to make the display glow as in the reference
  renders of the model.
- **Specular anti-aliasing rows:** above the helmet, two rows of five mirror
  spheres (metallic 1, roughness 0) with radii from 0.24 m down to 0.03 m,
  named `SpecularAA_Off_<n>` and `SpecularAA_On_<n>`. Only the lower row sets
  `specularAntiAliasing`. Nothing else in the scene does, so the grid keeps
  its true roughness.
- **Floor:** a static grey box, roughness 0.9.
- **Lighting:** one shadow-casting sun of intensity 8 and the procedural sky
  at its engine defaults. The scene `dayNight` date, time and location place
  the sun behind the camera to its left; the day/night cycle stays disabled.
  The sun position follows the host time zone (see
  [Sun date and time](scene-loading.md#sun-date-and-time)).
- **Camera:** a 35° field of view from 17.5 m, so the spheres stay round at the
  edges of the grid.
- **No fog**, so measured values depend on shading alone.
- **World AO:** the spheres and the helmet are excluded
  (`World__AO__Participation` 2). The mask is for roofs; a floating prop would
  remove sky lighting from everything below it.

Nothing in the scene moves. The procedural clouds do, so mask the sky when
comparing captures, and expect the mirror-like spheres and the helmet visor
to change with it.

Expected results, as checks for the conventions above:

- Highlights tighten and brighten from right to left along a row, and stay the
  same size across rows.
- Metals have no diffuse: the top row shows only tinted reflections.
- Rough metals are no darker than smooth ones overall (multiple scattering).
- Smooth dielectrics show their base colour with a faint untinted reflection,
  never a mirror shell.
- The lit side of every sphere keeps its shading: no flat, clipped red.
- The helmet visor is a dark, tinted mirror, and the trim reads as worn metal.
  The display glows: its ring has a soft halo and its brightest lines turn
  white. A display that is visible but has no halo means the emissive colour
  is not multiplying the texture (`EMISSIVE` debug view). A matte, pale visor
  means its metallic-roughness texture is not being read as packed: check the
  `METALNESS` and `ROUGHNESS` debug views, on a second run as well, when
  textures come from the DDS cache.
- The lit floor is about six times brighter than the floor in shadow.
- In the `ROUGHNESS` debug view the `SpecularAA_Off` row is black and the
  `SpecularAA_On` row gets lighter as the spheres shrink. In the lit view
  every sphere of the `On` row shows the sun as a soft spot, while the `Off`
  row shows it as a single pixel or not at all.

Validate with `Tools/FrameworkSmokeTest.ps1 -Project "Rendering Experiments"
-Scene TestPBR -DiagnosticPresents 120`, and inspect single terms with
`-MaterialDebugView` (`IBL`, `LIGHTING`, `SSR`, `SSAO`, `ROUGHNESS`,
`METALNESS`, `EMISSIVE`).

### TestGLTF test scene

`TestGLTF` (`Projects/Rendering Experiments/Scenes/TestGLTF`) loads every model
of the Khronos glTF Sample Assets that the engine can show
(`assets/models/glTF-Sample-Assets/`, see its `README.md` for the licences, the
stored variants and the models left out). It is the import and shading
regression scene for glTF, and a load test: 137 models, about 536 MB of source
files. `BrainStem`, `CesiumMan` and `Duck` are stored Draco-compressed, so the
scene fails if a build loses the Draco decoder. Its contract:

- **Sponza:** the hall, drawn at twice its authored size (node scale 0.016) so
  the other models fit on its floors with room between them.
- **Models:** the 136 other models stand on Sponza's ground floor (76) and
  first gallery (60). Each is scaled to fit a cylinder 1.5 m wide and 2.4 m
  tall, stands on the floor and is turned towards the camera, within 30
  degrees. Positions and turns come from a fixed seed, so the scene looks
  scattered and is the same on every run. Slots keep 1.8 m between centres and
  stay clear of walls, columns and props. Models added later take free slots
  from the same seeded set, so the earlier models keep their places.
- **Node files:** one `nodes/ROOT_<Name>.xml` per model, written by a generator
  script that is not in the repository. The node transform replaces the
  transform of the model's root node (`Mesh::postLoad` applies the root
  transform, then `Scene::loadAsset` loads the XML over it), so each file folds
  the root node's own translation, rotation and scale into its values.
- **Level of detail:** the scene's LoD distances are far beyond the hall, so
  every model shows its full-detail geometry.
- **Lighting:** the sun and procedural sky of `TestPBR`. Most of the hall is
  lit by the sky; the sun reaches the floor through the open roof.
- **Camera:** eye height at one end of the ground floor, looking down the
  hall, 70 degree field of view.
- **No fog.**

What moves: the skinned models play their animation (`BrainStem`, `CesiumMan`,
`Fox`, `RiggedFigure`, `RiggedSimple`, `SimpleSkin`), and the procedural clouds
drift. Everything else is static. Models that animate nodes or morph targets
stand in their rest pose (see
[glTF import](asset-pipeline.md#gltf-import)). Mask the skinned models and the
sky when comparing captures.

Budgets, measured on a Radeon RX 9070 XT with the Debug editor build and warm
caches (`Tools/FrameworkSmokeTest.ps1 -DiagnosticPresents 120`). The machine
was running other builds, so treat them as upper bounds:

- Load to first scene frame: 30 to 40 s. A cold geometry cache adds about
  15 s.
- Frame time: 130 to 320 ms, against 60 to 110 ms for `WarScene` in the same
  build and under the same load. Release timings are not recorded yet.
- Peak process memory: 5 GB.
- A cold texture cache does not block the run: the scene draws from the
  source images while about 600 textures compress in the background, and
  conversions still pending at shutdown are cancelled and resume on the next
  run. A cold run took 90 s from start to exit.

Expected results:

- `errors.log` is empty and nothing in the hall is missing: a model that fails
  to load logs `ERROR_SCENE_MODEL_NOT_LOADED` and its node is left out.
- Sponza's plants and chains are cutouts with clean edges, its curtains keep
  their colours, and the relief of its walls and floor is lit from the correct
  side (the tangent sign, see [glTF import](asset-pipeline.md#gltf-import)).
- Text and logos on the test models read the right way round.
- Texture transforms and UV sets: every arrow of `TextureTransformTest` points
  at a green marker, every cell of `TextureTransformMultiTest` shows a tick,
  `MultiUVTest` shows the glTF logo from its second UV set, and the fabric of
  `GlamVelvetSofa`, `SheenChair` and `SheenCloth` is tiled finely, not
  stretched. The sheen models are drawn without their sheen lobe.
- Transmissive models show what is behind them, tinted by their base colour
  and without refraction, for example the coloured panels of
  `TransmissionTest`, the vase of `GlassVaseFlowers` and the dial glass of
  `ChronographWatch`. Masked glass, such as `GlassBrokenWindow`, stays an
  opaque cutout. See [Transmission fallback](#transmission-fallback).
- Models that test a feature the engine lacks are drawn with the fallback the
  format defines, for example the IOR grid's spheres keep the default index.
  [glTF import](asset-pipeline.md#gltf-import) lists those features.

Validate with `Tools/FrameworkSmokeTest.ps1 -Project "Rendering Experiments"
-Scene TestGLTF -DiagnosticPresents 120`. The unit tests tagged
`[gltf_samples]` fail and name the model when a sample model has no licence
file, is stored in two variants, or has no node in this scene.

### TestLegacyMaterials test scene

`TestLegacyMaterials` (`Projects/Rendering Experiments/Scenes/TestLegacyMaterials`)
validates [legacy material conversion](#legacy-materials) and
specular-glossiness shading against `PBR_MR` references. Every sphere has
radius 0.42 m on a 1 m pitch and, unless stated, linear base colour
(0.6, 0.02, 0.02). Columns 0 to 6 use the Blinn-Phong exponents 1, 5, 20,
60, 150, 400 and 1000, left to right. Rows, from the top:

1. **OBJ** (`LegacyObj`, `assets/models/legacymaterials/LegacySpheres.obj`):
   Blinn-Phong materials with white specular, `Ns` set to the column's
   exponent. Converted at import.
2. **Reference** (`Ref_MR_<n>`): `PBR_MR` spheres, metallic 0, roughness from
   the formula for the column's exponent.
3. **Collada** (`LegacyDae`, `assets/models/legacymaterials/LegacySpheres.dae`):
   `<phong>` effects with the same exponents. Converted at import.
4. **Specular-glossiness** (`SG_<n>`): `PBR_SG` spheres, specular 0.04,
   glossiness `1 - roughness` of row 2.
5. **Edge cases**, left to right:
   - three OBJ spheres with black specular and exponents 10, 100 and 1000
     (all convert to roughness 1);
   - a `PBR_MR` reference with roughness 1 (`Ref_MR_Matte`);
   - a `PBR_SG` gold sphere (`SG_Gold`): black base colour, specular
     (1.0, 0.71, 0.29), glossiness 0.7;
   - a `PBR_MR` gold sphere (`MR_Gold`): base colour (1.0, 0.71, 0.29),
     metallic 1, roughness 0.3;
   - an OBJ sphere with a checker `map_Kd` and a `map_Ks` of half-white
     stripes (`Legacy_Checker_Ks_Ns60`). The map's mean, 0.5, halves the
     intensity, so it converts to exponent `0.5 × 68 - 8 = 26`.
6. **Dim highlight and textures**, left to right:
   - an OBJ sphere with specular 0.25 and exponent 60 (`Legacy_Dim_Ns60`),
     which converts to exponent `0.25 × 68 - 8 = 9`;
   - its `PBR_MR` reference with roughness `(2 / 11)^¼ ≈ 0.653`
     (`Ref_MR_Dim`);
   - in column 5, a `PBR_MR` reference with the `map_Ks` sphere's roughness,
     `(2 / 28)^¼ ≈ 0.517` (`Ref_MR_SpecularMap`);
   - in column 6, under the `map_Ks` sphere, an OBJ sphere with the same
     checker `map_Kd` and no specular map (`Legacy_Checker_Ns60`).

Existing repository models stand on the floor beside the spheres as a sanity
check on real legacy content. None has a submesh XML, so each renders its
imported, converted materials:

- left: `Dwarf` (`assets/models/dwarf.x`) and `Bob`
  (`assets/models/Bob.md5mesh`), both animated, turned to face the camera;
- right: `Teapot` (`assets/models/teapot.obj`, black specular, so matte;
  its `map_Kd` file is not in the repository, so it shows its flat diffuse
  colour), then `RifleObj` (`assets/models/rifle.obj`) behind `RifleAse`
  (`assets/models/Rifle2.ase`), the same rifle in two formats.

The floor, sun, sky, camera, fog and world AO settings are those of
[TestPBR](#testpbr-test-scene). Only `Dwarf` and `Bob` move: run with
`-FreezeSimulation`, or mask them and the sky when comparing captures.

The models, textures and node XML are generated, not authored:
`Tools/GenerateLegacyMaterialScene.py` writes them with the Python standard
library alone. Change the generator and re-run it rather than editing its
output.

Expected results:

- Rows 1 to 4 match column by column, in the lit view and in the `ROUGHNESS`
  debug view: each pair of rows is the same material reached by a different
  path. A difference between rows 1 and 3 points at the importer reading an
  exponent differently per format; between rows 2 and 4, at specular-glossiness
  shading.
- Roughness falls from left to right, as the exponent rises; the leftmost
  column is almost matte.
- The three black-specular spheres look like `Ref_MR_Matte`.
- `Legacy_Dim_Ns60` matches `Ref_MR_Dim`.
- `SG_Gold` and `MR_Gold` match.
- The checker sphere with `map_Ks` is rougher than the one below it, and no
  stripes show in its highlight. In the `ROUGHNESS` view it matches
  `Ref_MR_SpecularMap`.
- The existing models are textured, lit and shadowed like the spheres: no
  black, white or missing surfaces, and the two rifles match.

Validate with `Tools/FrameworkSmokeTest.ps1 -Project "Rendering Experiments"
-Scene TestLegacyMaterials -DiagnosticPresents 120 -FreezeSimulation`, plus
`-MaterialDebugView ROUGHNESS` and `-MaterialDebugView SHADING_MODE`.

## Text rendering (fontstash)

Implemented. `GUI` (`Source/GUI/GUI.cpp`) owns a fontstash context
(`Source/Platform/Video/Headers/fontstash.h`) that draws `GUIText`,
`SceneGUIElements` labels and the debug view labels from `GFXDevice`
through `GUI::drawText`. Text goes into the back buffer after the scene,
inside the "Backbuffer GUI overlays" pass of `RenderPassManager`. CEGUI and
ImGui have their own font paths and are out of scope.

- **Rasteriser:** FreeType, linked through `Freetype::Freetype` in
  `EXTERNAL_LIBS` (`Source/CMakeHelpers/ImportPackages.cmake`). `GUI.cpp`
  defines `FONS_USE_FREETYPE` before including `fontstash.h`. Glyphs load with `FT_LOAD_TARGET_LIGHT`, which
  hints vertically only. Advances and kerning stay unhinted font units and
  fontstash rounds each advance to a whole pixel. The size passed to
  `fonsSetSize` spans ascender to descender and is converted to a 26.6 em
  size. The stb_truetype branch in `fontstash.h` stays as the fallback
  (remove the define); only that branch generates SDF glyphs.
- **Atlas:** one `R8` texture without mips, created with region updates,
  `Config::Font::ATLAS_INITIAL_SIZE` square (512) and doubling up to
  `Config::Font::ATLAS_MAX_SIZE` (2048). `fonsExpandAtlas` is never called
  while text is recorded: fontstash skips a glyph that does not fit and reports
  `FONS_ATLAS_FULL`, `GUI` raises a flag, and `GUI::frameStarted` grows the
  atlas before the next frame records any text (`NextFontAtlasSize`). A
  glyph can therefore be missing for one frame. At the maximum size
  `GUI` logs `WARN_FONT_ATLAS_FULL` once and keeps dropping glyphs. A grown
  atlas re-creates the texture; `vkTexture::loadDataInternal` re-creates its
  persistent staging buffer when the new texture needs a larger one.
  `fonsExpandAtlas` allocates the new CPU atlas before calling `renderResize`,
  so a failed allocation or GPU resize leaves both sides on the previous
  matching size; `GUI` upload stride comes from the GPU texture.
- **Pixel snapping:** `fons__getQuad` truncates every glyph origin to a whole
  pixel, quads have integer size and their UVs sit on texel edges, so each
  atlas texel lands on one pixel of the 2D utility camera. Only the label
  start (`textX`, `textY` in `GUI::drawText`) is fractional. Do not scale text
  by a non-integer factor; request another font size instead.
- **Sampler:** `LINEAR` min and mag, no mip sampling, `CLAMP_TO_EDGE`, no
  anisotropy. With the 1:1 mapping this equals point sampling. Linear is kept
  so an unexpected scale degrades softly. Each glyph has a pad of
  `blur + 2` texels and quads are inset by one, so neighbours never bleed.
- **Colour space:** `TextLabelStyle` colours are authored in sRGB. The back
  buffer is an `NORMALIZED_SRGB` target (see
  [Render targets](#render-targets-and-feature-insertion-points)), which
  encodes on write and blends in linear space. `Fragment.GUI` in
  `ImmediateModeEmulation.glsl` therefore converts the colour with
  `ToLinearAccurate` and outputs `coverage * colour.a`. Coverage is stored
  linearly in the atlas and is never decoded.
- **Budget:** text must not allocate per frame. The atlas and the vertex ring
  persist; a frame writes one vertex slot per label line (one draw each).
  Memory: the atlas is 0.25 MiB at start and 4 MiB at most, once on the CPU and
  once on the GPU. The vertex buffer holds `Config::Font::VERTEX_SLOTS_INITIAL`
  (64) slots of `FONS_VERTEX_COUNT` (1024) vertices of 20 bytes, ringed over
  `MAX_FRAMES_IN_FLIGHT + 1` entries: 5 MiB at start, 80 MiB at the
  `VERTEX_SLOTS_MAX` (1024) ceiling. `FontVertexSlots` hands out each slot at
  most once per frame, because the GPU still reads the slots of earlier draws
  of that frame. A frame that runs out of slots therefore drops all its
  remaining lines, and the buffer doubles at the start of the next frame. At
  the ceiling `GUI` logs `WARN_FONT_VERTEX_RING_FULL` once and leaves the
  buffer alone.
  Frame time: a cached 94-glyph line took 12 to 16 us in a Debug build
  (`Divide-Test-Engine`, measured while choosing the rasteriser; stb_truetype
  measured the same); rasterising a glyph for the first time took 15 to 20 us
  with either rasteriser. The target is at most 0.1 ms of CPU per frame for 64
  lines on a Release build; that figure has not been measured in a Release
  build.
- **Verification:** the `[font]` tests in
  `Source/UnitTests/Test-Engine/RendererTests.cpp` cover the vertex format,
  atlas creation and growth, and the vertex slot ring. Label styles, whole-pixel
  quads and glyph coverage are checked in captures: run `Tools/FrameworkSmokeTest.ps1`
  on `-Project Games -Scene WarScene` (labels at the top left) and compare
  `scene.png`; the sky changes between runs, so compare only the label area.
  A label of `UColour4( 164, 50, 50 )` must reach exactly that colour in a
  fully covered pixel.

## Render targets and feature insertion points

`GFXDevice` owns targets shared across rendering stages. `PreRenderBatch` and
PostFX operators own feature-local scratch targets. Add a shared target only
when multiple stages need the same persistent output.

Keep target formats, sample counts, usage flags, and transitions consistent
with their consumers. MSAA resolve and retained attachment contents are
separate choices. Synchronize writes before later passes sample or copy the
resource.

Depth slots clear with `DEFAULT_DEPTH_CLEAR_ENTRY` (depth 1, stencil 0). The
screen target's depth is a `D32_SFLOAT_S8_UINT` depth-stencil attachment; the
stencil bit allocation and highlight channels follow
[0008: Stencil buffer](../decisions/0008-stencil-buffer.md).

MSAA depth resolves use sample zero on Vulkan (`VK_RESOLVE_MODE_SAMPLE_ZERO_BIT`
in `vkRenderTarget::begin`), so a resolved depth texel is always a depth one of
its samples had, never a blend of foreground and background at a silhouette.
OpenGL resolves depth with a multisample blit (`glFramebuffer.cpp`); the blit
filter is ignored and the per-sample conversion is implementation-defined, so
blended depths at silhouettes are possible there.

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

HDR operators run in `FilterType` order, so an operator that adds radiance must
precede depth of field, motion blur, and bloom. The luminance histogram is built
before the HDR operators, so their output does not affect auto-exposure.

`PostFX::setFilterState` is the user-facing toggle used by the editor's PostFX window and menu.
It also writes the filter's enabled setting under `rendering.postFX` in the configuration, so
toggles persist: anti-aliasing stores quality level 0 when off. `pushFilter` and `popFilter` are
for scene- and runtime-driven state, such as the underwater filter, and do not touch the
configuration. Filters without a configuration setting (LUT correction, underwater, noise,
vignette) do not persist.

### Volumetric scattering

`VolumetricScatterPreRenderOperator` (`FILTER_VOLUMETRIC_SCATTERING`) adds
shadowed in-scattering from directional lights. It marches each view ray at
reduced resolution through the cascaded shadow maps
(`getVolumeShadowDirectional` in `shadowMapping.frag`), optionally blends the
result with reprojected history, and adds it to the HDR target with a
depth-aware upsample in `volumetricScatter.glsl`. Geometry fog stays in
`ApplyFog`; the operator adds light and does not attenuate the scene.

Samples are spaced quadratically along the ray, so steps near the camera are
short enough to resolve shafts through nearby occluders such as foliage, while
distant steps only carry smooth haze. The march stops at
`rendering.postFX.volumetricScattering.maxDistance`, 60 m by default: a longer
march adds brightly lit open-air haze that washes out shafts near the camera.

Inspection:

- Material debug view `VOLUMETRIC_SCATTERING` (editor debug menu, or smoke
  `-MaterialDebugView VOLUMETRIC_SCATTERING`) shows only the resolved scattered
  light, compressed with `1 - exp(-4x)` because debug views skip tonemapping.
  Every other material debug view skips the composite, so scattering never
  tints diagnostic colours.
- The march clamps its RGB to `MAX_STORED_RADIANCE` (65000), and the
  composite clamps the scene-plus-scatter sum to the half-float maximum, so
  extreme density and intensity settings cannot overflow the half-float targets.
- With `useSceneFog` on, the medium comes only from the active scene's height
  fog. When fog is disabled or the scene has none, nothing scatters; the
  standalone `density` applies only when `useSceneFog` is off.
- The GFXDevice debug view grid lists "Volumetric Scatter (raw march)": the
  reduced-resolution march before temporal filtering, scaled by 4.
- `VolumetricScattering::GetCounters()` keeps marched and skipped frames,
  history resets, the march resolution and the scattering light count. Smoke
  runs write them to `events.log` before `RESULT` as `VOLUMETRIC_SCATTERING
  marched=<n> skipped=<n> history_resets=<n> march=<w>x<h> lights=<n>`.
  GPU time appears under the `VOLUMETRIC_SCATTERING` debug scope with
  `-PerfMode -GpuScopeTimings`.

The shadow pass records in parallel with PostFX, so the operator cannot know
this frame's shadow slots when it records. `LightPool::generateShadowMaps`
therefore writes each directional slot's scattering colour and direction into
`CSMShadowProperties` next to its matrices, and clears the colour of unused
slots. A light scatters only when it casts shadows and its
`DirectionalLightComponent::volumetricScattering` toggle is on.
`LightPool::VolumetricScatterLightCount` lets the operator skip all passes when
no slot scatters; it can lag by one frame. Global settings live under
`rendering.postFX.volumetricScattering` and are clamped by
`VolumetricScattering::Sanitise`.

## Planned/incomplete feature integration

Treat planned or partially implemented features as unsupported until the full
path exists in current source. Shader-stage mapping or extension detection
alone does not establish a usable runtime feature.

Mesh shaders, hardware ray tracing, and clustered geometry require complete
capability checks, pipeline creation, dispatch/submission, resource lifetime,
and unsupported-device behavior before clients can depend on them.
