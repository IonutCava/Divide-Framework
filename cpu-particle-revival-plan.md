# CPU particle revival plan

Restore CPU particle emitters as client-side scene nodes. Level authors can create, edit, save, and reopen emitters in ordinary scenes. The Rendering Experiments project gets a `test-particles` scene that uses the same saved nodes.

P1 delivers the revival in three checkpoints. It keeps the existing emitter, generators, updaters, translucent queue, and shared GPU buffer interfaces. It covers 8,192 live particles at the baseline and 32,768 under stress.

## How to read this

One box is one unit of work. Each box names the evidence to record. Check a box only when its evidence exists. Use the review and handoff portions of the poteto-mode `playbooks/autopilot-stack.md` if implementation proceeds. The user owns the merge.

Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

## Program checklist

### Arm the program

- [ ] Start implementation after the user accepts the plan. Record the starting SHA and check the current repository instructions.
- [ ] Write the particle contract in [rendering.md](docs/architecture/rendering.md) and [scene-loading.md](docs/architecture/scene-loading.md) before editing code. Record capacity, tick order, space, saved fields, pass coverage, retirement, and acceptance budgets.
- [ ] Confirm the minimum-spec test machine and screen settings. Use the provisional budgets below until the test machine is agreed.

The playbook's `git show origin/main:` and `/loop 1h` recipes assume a hosted rollout. For this single PR, use the installed skills and send a status message when a checkpoint passes or needs a decision.

### Spawn owners

- [ ] Assign one implementation owner for P1. Checkpoint order is simulation, authoring, then rendering and scene acceptance. Catch2 gates each of the first two checkpoints before the next begins.
- [ ] If the render probe proves a shared command or resource API change is required, put that backend-neutral change and its GL and Vulkan validation in a prerequisite PR. Base P1 on it and record the dependency.

### PR mechanics

- [ ] Run the target build and tests. Before opening P1, pass the two diagnostic smokes on `test-particles` in the boot recipe. Ask a fresh reviewer to check the diff and receipts.

### Verdict and merge

- [ ] Collect the lifecycle, image, validation, and performance results. Attach the target SHA, hardware, backend, capacities, settings, build configuration, and commands to the review.

### Boot recipe

- [ ] Start the Windows diagnostic run with an absolute fresh output directory. Use its selected Vulkan GPU UUID for OpenGL. Keep separate output directories for each backend and scenario.

```powershell
cmake --preset windows-msvc-editor
cmake --build --preset windows-msvc-debug-editor --target Divide-Test-Engine
ctest --preset test-windows-msvc-debug-editor
.\Tools\FrameworkSmokeTest.ps1 -Backend Vulkan -OutputRoot $particleVkOutput -Project 'Rendering Experiments' -Scene test-particles -DiagnosticPresents 120 -MidFrameAllocations Gate
.\Tools\FrameworkSmokeTest.ps1 -Backend OpenGL -ExpectedGPU $particleGpuUuid -OutputRoot $particleGlOutput -Project 'Rendering Experiments' -Scene test-particles -DiagnosticPresents 120 -MidFrameAllocations Gate
```

- [ ] Run 300 or more presents on each backend for merge-ready validation. Use the actual app and scene for editor actions and inspect captures and `events.log`. Repeat timing separately in a profiled release or release-like run. Use the smoke runner's documented capture and timing flags where supported. See [rendering smoke diagnosis](docs/architecture/rendering.md#framework-smoke-diagnosis) and [allocation tracking](docs/architecture/memory.md#smoke-usage-schema-and-budgets).

## Restore editable CPU emitters (P1)

**Depends on.** None with the existing renderer API.

**Files.**

- [ ] Edit the particle classes and affected concrete generators and updaters in [Particles](Source/Dynamics/Entities/Particles).
- [ ] Wire the descriptor through [Scene](Source/Scenes/Scene.cpp), [SceneNode](Source/Graphs/SceneNode.cpp), and the [Solution Explorer](Source/Editor/Widgets/DockedWindows/SolutionExplorerWindow.cpp). Follow the existing editor property and undo conventions.
- [ ] Repair the shared [particle shader](assets/shaders/glsl/particles.glsl) and add focused [engine tests](Source/UnitTests/Test-Engine). Extend the existing [rendering](docs/architecture/rendering.md) and [scene loading](docs/architecture/scene-loading.md) guides.
- [ ] Add `test-particles.xml` and its ordinary scene assets and node XML under [Rendering Experiments scenes](Projects/Rendering%20Experiments/Scenes). Follow the on-disk structure of [TestPBR](Projects/Rendering%20Experiments/Scenes/TestPBR/assets.xml).

**Build.**

- [ ] **Checkpoint 1. Fix the fixed-tick simulation.** Keep the packed live prefix in `ParticleData`. Give each emitter its own mutable state for sources, generators, updaters, live arrays, fractional emission, and seed. Preserve current C++ composition where practical and define its ownership contract. Make tests exercise the actual simulation with a fixed tick and without a graphics device. Use a serial path for small batches. Consider joined range work only above a measured crossover, with disjoint writes, deterministic seeded samples, and generator dependencies honored. In particular, box position generation must finish before velocity-from-position reads it.
- [ ] Keep fractional emission carry in each emitter's source state, replacing the lazy weak-pointer map and its mutex. Discard whole emissions that exceed capacity and count them. Recheck the particle moved into a vacated slot and initialize every required channel on reuse. Give size its own authored value or range and keep reciprocal lifetime separate. Define when burst, aging, integration, bounce, and colour updates run. Test consecutive deaths, saturation, repeated slot reuse, and the exact initial fill and drain. Validate capacity and required data channels at setup.
- [ ] Use the active scene's `PhysicsSceneSettings::_gravity` vector for both Jolt and particles. Read it once per particle tick, including when physics is disabled. Keep any effect-specific gravity multiplier or extra force in the emitter settings. Add gravity in world units per second squared and apply the timestep once to velocity. Compare the two simulations using the same elapsed simulation time, since Jolt currently scales its step through `PXDevice`.
- [ ] Make collision optional per emitter and default it to Off. Use the existing floor updater for the first collision mode, an authored plane with world-space height and bounce settings. Resolve penetration in position and apply restitution only when velocity points into the floor. Use the start and end positions with the particle's collision radius for the contact test. Verify gravity and plane contact with fixed-step tests before using the fountain as a visual check.
- [ ] Keep world-space simulation, drawing, and bounds consistent. Sample offsets and directions in local space before applying the emitter transform. Define scale semantics. Existing live particles stay in world space. Use the existing world-space bounds contract. Publish bounds before render culling can consume them. The current ECS bounds update precedes node simulation. Test the first visible tick of a burst, zero-particle transitions, paused rendering, and culling under transformed parents.
- [ ] **Checkpoint 2. Round-trip authored settings.** Give emitter configuration a versioned XML representation for capacity, enabled state, seed, rate or burst timing, shape and its parameters, velocity, lifetime, size, colour over lifetime, forces and bounce where applicable, and optional texture. Persist the ordered source and updater configuration needed by the supported editor UI and the experiment. Store authoring data only. Rebuild simulation state from the saved settings and seed. Reuse `SceneGraphNode` save/load and `Scene::loadAsset` so ordinary scenes can reopen editor-created emitters. Use one creation path for scene loading, editor creation, and `Scene::addParticleEmitter`. Restore transform, bounds, rendering, and editor selection through existing components. Omit the networking component from the visual node.
- [ ] Validate XML and editor changes before committing them. Use defined defaults for omitted fields and existing content diagnostics and fallback conventions for bad settings or missing textures. Apply cheap settings at a tick boundary. Stage capacity, layout, or texture changes through the existing frame-boundary work. Preallocate replacements before publishing the new settings, keeping the old emitter usable if setup fails. Retire its old buffers after their last draw. Give mutable emitter resources distinct identities even when scene node names match. Verify undo, redo, duplicate names, repeated edits, and save/reopen. Exercise the current C++ add path and editor entry as well as reopening XML.
- [ ] Apply the saved enabled flag when creating or reloading a node. Exercise the editor's per-node reload as well as full scene load. Stage replacement on the existing emitter during per-node reload, and keep disabled nodes editable and saveable.
- [ ] **Checkpoint 3. Restore rendering and author the experiment.** Keep the existing indexed instanced quad path, material, and translucent queue. Publish a packed, immutable position/size and colour snapshot of the live prefix after simulation. Reserve CPU scratch, view-specific command or sorting storage where needed, and GPU ranges before activation. Use the same camera-independent instance payload for all weighted OIT views when upload ownership and barriers permit. Keep any required forward sort in bounded per-view scratch and use view-space depth with a deterministic tie-break. Avoid sorting or copying full particle arrays per OIT view.
- [ ] Prove the renderer contract with a single asymmetric textured quad and an untextured quad before adding all presets. Trace which stage calls `prepareRender`, which package and indirect records carry the instance count, which shader stage reads depth, and how GL and Vulkan bind geometry, per-instance colour, and indices. Use the existing view/pass identities, buffer offsets, and retirement contracts. Verify last-consumer synchronization on both APIs. Keep command references stable when multiple views record and while earlier frames are in flight. Define a bounded overflow policy for views requiring alternate data. Expose overflow as a counter and require zero during supported use.
- [ ] Keep the main-pass preparation shared by the translucent draws. Use a stable handle or captured byte range per retired frame slot. Both backends resolve a GPU buffer's mutable ring index at draw time, so recording consumers must agree on the selected range. On OpenGL, extend the range lock through the last draw. On Vulkan, prove that preparation follows the frame-slot wait for every consuming window.
- [ ] Use weighted OIT where supplied by the view and support the existing sorted forward fallback, including editor node preview. Provide colour fragment variants for each supported colour stage. Use depth-tested billboards with depth writes off for the first pass. Enable soft intersections only with matching compile guards and readable scene depth in the appropriate view and pass. Compare linear view depths and test alpha-tested occluders and MSAA. The current generic pass binding can select Hi-Z in place of scene depth. Make auxiliary and shadow policy explicit through existing pass filters. Validate topology and set primitive restart before pipeline creation for supported strip geometry. Audit clipping, blend, alpha, colour normalization, and indirect instance count on both backends.
- [ ] Create four saved emitters in `test-particles` and repeat that layout at higher capacities in `test-particles-stress`. Use a continuous fountain with shared scene gravity and an explicit floor plane at the platform height, a seeded periodic radial burst with visible drain, and two overlapping differently coloured emitters with textured and plain quads. Leave collisions Off for the other emitters. Place a static opaque occluder and a rotated or translated parent in each scene. Use the saved camera and confirm 8,192 and 32,768 simultaneous live particles with the counters.
- [ ] Reuse existing bounds visualization and profiling scopes or counters. Surface live, emitted, retired, and dropped particles, bytes uploaded, upload or command slot overflow, and CPU and GPU timings. Sample diagnostics without allocating in the particle update or render path. Use current smoke telemetry or add the smallest required particle diagnostics through the existing smoke path.

**You see.**

- [ ] Save an emitter in an ordinary scene, reopen the scene, and inspect identical authored values and reproducible startup behaviour. Launch `test-particles` through the normal scene selector and smoke flags. Observe bounce, repeatable bursts, alpha overlap, and correct occlusion on both APIs.

**Verify, unit.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] Run `Divide-Test-Engine` through the matching CTest preset. Add headless cases for fractional rates, fixed seed replay across batch sizes, capacity and overflow, burst boundaries, adjacent expiration, reuse, generator dependency and ownership, size, bounds, and zero-live transitions.
- [ ] Test XML round trips against the authored descriptor, including ordered operations, defaults, malformed input, and a coverage guard for the supported editor and XML setting kinds. Verify that initial runtime state derives from the descriptor.
- [ ] Extend the existing [upload lifetime test](Source/UnitTests/Test-Engine/RendererTests.cpp) to preserve its many-view lifetime guarantee through shared immutable OIT snapshots. Test bounded storage, forward view isolation, frame rollover, first and last draw counts, and change or teardown while data is in flight. GPU validation and captures cover backend effects a unit test cannot see.

**Verify, live.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked. Ten lanes on `gpt-6.2-astra` at the PR head are the review checklist. Use a Windows GPU host and the recipe above. The lanes can share the host. Use the same fixed ticks or visual tolerance for captures.

- [ ] Lane 1. Regression lane against trunk. Probe editor creation on base and head at the same camera and settings, and record whether the base produces visible particles. Save `editor-baseline.png`. Pass when head creates, draws, and reopens a particle node and unrelated baseline rendering still passes.
- [ ] Lane 2. Run the Vulkan display scene. Save `vulkan-fountain.png`. Pass when the fountain bounces on its authored floor and validation reports zero messages.
- [ ] Lane 3. Run the same scene in OpenGL. Save `opengl-fountain.png`. Pass when both texture variants draw with the expected geometry and OpenGL reports zero debug messages.
- [ ] Lane 4. Record the burst peak and empty interval. Save `burst-peak.png`. Pass when two seeded runs agree and the empty interval has no stale draw.
- [ ] Lane 5. Move and rotate the emitter parent while emitting. Save `moved-emitter.png`. Pass when new particles follow the spawn transform and live particles keep their world trajectories.
- [ ] Lane 6. View the overlap and opaque occluder. Save `translucency.png`. Pass when sprites blend and the opaque object rejects hidden particles. Repeat in a supported forward-only view and verify its ordering and depth policy.
- [ ] Lane 7. Record multiple active views, including views with the same eye and different orientation if available. Save `multiple-views.png`. Pass when view-specific commands and transforms remain correct and GPU validation stays clean.
- [ ] Lane 8. Edit an emitter and save it in an ordinary scene. Save `reopened-emitter.png`. Pass when values, transform, and behaviour survive undo, redo, and reopen.
- [ ] Lane 9. Switch scenes and reopen or delete an emitter with work in flight. Save `scene-restart.png`. Pass when renders and live counts recover, retired allocations settle, and no stale handles appear.
- [ ] Lane 10. Drive the 32,768-particle case through saturation and drain. Save `stress-32768.png`. Pass when capacity is exact, intentional drops are counted, upload overflow stays zero, and no particle-owned frame allocates.

**Verify, perf.** Tests alone are not sufficient verification. A PR is verified only when its unit, live, and perf boxes are all checked.

- [ ] Metric. Measure p95 frame time, particle CPU simulation and submission, upload volume and waits, GPU transparency delta at fixed coverage, and peak particle-owned CPU and GPU memory. Inspect first visibility and newly enabled views separately from warmed timings.
- [ ] Probe. Interleave base and head with an identical particle-free scene and settings. On head, interleave scene-equivalent particles on and off at each capacity. Use paired runs after equivalent warmup on both APIs. Fix camera, resolution, MSAA, shader cache state, and OIT configuration. Run normal gameplay at the engine's fixed rate, record tick count per frame, and report a separate run of worst observed multi-tick catch-up. Trace any particle allocations, including workers, first visibility, or first access from a second view. The allocation gate's warmup can hide those, so corroborate with targeted tracking and storage-capacity checks.
- [ ] Baseline. Record actual hardware and driver, particle-free p95, and normal run-to-run variation before comparing head. If base cannot run the same particle workload, compare the identical particle-free builds and use absolute budgets for the added particle work.
- [ ] Rule. Provisional targets at 1080p with controlled and recorded quad coverage. At 8,192 live particles target at most 0.75 ms p95 particle CPU work, 0.75 ms p95 added transparency GPU time, 1.5 MiB CPU and 1 MiB GPU for particle-owned data and upload buffers. At 32,768 target 2.0 ms CPU, 2.0 ms GPU, 6 MiB CPU and 4 MiB GPU. Account for shared textures separately and include duplicate upload ranges and old resources pending retirement in peak reporting. Require zero particle-owned frame heap allocations and zero render-time resource creation, zero slot overflow, and no repeatable fence stalls in steady state. On the agreed minimum tier, require the baseline scene to stay within the engine's 16.66 ms p95 frame target. Run the stress case on the higher tier as well and report headroom, with overdraw as a separate workload. Confirm timing and memory thresholds from the first measured baseline before treating them as release gates.

**Review gate.** The operator reviews before merge.

- [ ] Give the operator a screenshot from each backend plus a video showing fountain, burst, overlap, and save/reopen. Include the independent review findings and measured budgets.

**Merge.**

- [ ] Hand off after the reviewer checks the exact head and the unit, live, perf, and editor acceptance evidence. The user lands P1.

## Close the program

- [ ] Record the accepted plan, review findings, base and head results, hardware, and remaining limits in the PR.

## Appendix A. Prototype evidence

- Source inspection at `659936bae` traces the fixed-step route through `Kernel`, `ProjectManager`, and `SceneGraph`, and confirms the existing GL and Vulkan GPU buffer update functions.
- Source inspection confirms the editor's creation dialog constructs a hardcoded emitter and `Scene::loadAsset` lacks a particle branch. `Scene::addParticleEmitter` requests the networking component. [Editor creation](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Editor/Widgets/DockedWindows/SolutionExplorerWindow.cpp#L1044), [scene helper](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Scenes/Scene.cpp#L633), [asset loading](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Scenes/Scene.cpp#L420).
- Independent simulation review checked the late generator wait, default-disabled editor path, updater math, and bounds publication order. `rg -n 'enableEmitter' Source` returned only the setter. `rg -n 'gen->generate|enqueueJoined|pool.wait' Source/Dynamics/Entities/Particles/ParticleSource.cpp` showed the only wait follows all generator calls. [Source scheduling](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Dynamics/Entities/Particles/ParticleSource.cpp#L74), [fixed scene update order](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Graphs/SceneGraph.cpp#L541), [Euler updater](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Dynamics/Entities/Particles/ConcreteUpdaters/ParticleEulerUpdater.cpp#L15), [floor updater](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Dynamics/Entities/Particles/ConcreteUpdaters/ParticleFloorUpdater.cpp#L26).
- Independent rendering review checked main-pass command reuse, missing non-display particle colour modules, mutable queue indices, Hi-Z binding, and primitive restart. `rg -n 'queueIndex\(|waitForFrameSlot' Source/Platform/Video/RenderBackend` confirmed the draw-time offset reads. [Main-pass command reuse](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/ECS/Components/RenderingComponent.cpp#L835), [GL offset](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Platform/Video/RenderBackend/OpenGL/GLWrapper.cpp#L1323), [Vulkan offset](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Platform/Video/RenderBackend/Vulkan/VKWrapper.cpp#L2153), [depth binding](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Rendering/RenderPass/RenderPassExecutor.cpp#L1473).
- No runtime prototype or GPU result is recorded in this planning turn. The first implementation checkpoint is a headless simulation probe and the first render checkpoint is the two-backend quad probe.

## Appendix B. Alternatives rejected

- A new particle subsystem would duplicate the existing fixed-tick node, authoring entry points, and instanced draw path. Keep those and change ownership and persistence where needed.
- A C++-registered experiment would bypass the ordinary node round trip. Use saved emitters in a standard scene so the same code supports both content paths.

## Appendix C. Risks

- Renderer command override and backend retirement need evidence across view/pass combinations. Include custom water clip planes if the pass matrix retains reflected or refracted particles.
- OIT and forward variants may bind different scene depth inputs. Use simple depth testing first.
- The test count is a global live count across emitters. Record sprite sizes, screen coverage, and per-view upload cost so the result is reproducible. Minimum hardware and timing and memory thresholds are open until measured.

## Appendix D. Links and reading list

- [Particles](Source/Dynamics/Entities/Particles), [render pass and transparency](docs/architecture/rendering.md#view-pass-order-and-transparency), [GPU resources](docs/architecture/gpu-resources.md), [shader descriptors](docs/architecture/shader-descriptors.md), [threading](docs/architecture/threading.md), and [frame phases](docs/architecture/scene-loading.md#frame-phases).

## Appendix E. Opt-in world collision

- Keep world collision as a follow-up after P1. Query static colliders through the existing physics-device boundary, outside the Jolt step. [Scene tick order](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Scenes/Scene.cpp#L1815) already steps physics before particle nodes run. Have the query return one closest hit with a travel fraction and normal. The existing [Jolt intersection path](https://github.com/IonutCava/Divide-Framework/blob/659936bae7771e1875ac0a31f9b3f8bb0d6fdb5e/Source/Physics/Jolt/Jolt.cpp#L1988) returns scene-node picking results. Start with a ray over the particle's motion segment. Evaluate a sphere sweep if visible particle radius requires it. Keep the bounce response client-side and leave rigid bodies untouched. [Jolt query API](https://jrouwe.github.io/JoltPhysics/class_narrow_phase_query.html).
- Gate world collision per emitter, with zero Jolt queries in Off and Plane modes. Filter out sensors and moving bodies first. Preallocate any worker scratch, cap casts per tick globally and per emitter, and count both attempted and skipped queries. On exhaustion, integrate skipped particles normally for that tick and record any visible misses. Verify slopes, steps, thin obstacles, backend unavailability, and allocation and timing budgets before considering moving colliders. Measure world queries as a separate workload from P1's 8,192 and 32,768 live-particle runs. [Unity's plane and world collision modes](https://docs.unity.com/en-us/engine/6000.0/manual/particle-collisions).
