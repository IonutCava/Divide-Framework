# Physics

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Entry points and ownership

- `Source/Physics/Headers/PXDevice.h` and `Source/Physics/PXDevice.cpp`: the physics
  device facade. It is a `PhysicsAPIWrapper` plus a `FrameListener` (present-end
  PerfMetrics only), selects a backend (`Jolt` or `None`) from `apiID`, and forwards
  every call to the backend. Owns the backend instance. Game ticks call
  `fixedUpdate` via `SceneGraph::tickPhysics`.
- `Source/Physics/Headers/PhysicsAPIWrapper.h`: the backend-neutral interface
  (`initPhysicsAPI`, `closePhysicsAPI`, `fixedUpdate`, `createRigidActor`,
  `supportsRigidActor`, `intersect`). Also defines `RigidBodyShape` and the `PhysicsGroup`
  enum.
- `Source/Physics/Jolt/Jolt.cpp` and `Headers/Jolt.h`: the Jolt backend. Owns the
  `JPH::PhysicsSystem`, `JPH::JobSystemThreadPool`, `JPH::TempAllocatorImpl`, the
  layer/object/broad-phase filter tables, and the contact/activation listeners. Defines
  `PhysicsAssetJolt`, the Jolt-specific `PhysicsAsset` holding the body ID (found
  through the Jolt body's user data).
- `Source/Physics/None/`: the no-op backend, used when no physics library is selected.
- `Source/Physics/Headers/PhysicsAsset.h`: the per-node body handle returned by
  `createRigidActor`, owned by a `RigidBodyComponent` through a `unique_ptr` (virtual
  destructor, so the backend removes its body).
- `Source/ECS/Components/RigidBodyComponent.{h,cpp}`: the per-node physics component.
- `Source/ECS/Systems/RigidBodySystem.{h,cpp}`: lazily materializes bodies for nodes
  that carry the `ComponentType::RIGID_BODY` bit, and applies queued node and group
  changes to existing bodies.
- `Source/ECS/Components/CharacterControllerComponent.{h,cpp}` and
  `Source/ECS/Systems/CharacterControllerSystem.{h,cpp}`: the character controller; see
  [Character controller](#character-controller).
- `Source/Core/Kernel.cpp` selects `PXDevice::PhysicsAPI::Jolt` via
  `PXDevice::apiID`.

## Ray queries and picking

`PhysicsQueryStatus::UNAVAILABLE` means the backend cannot query its world.
`EXECUTED` includes an empty result. Each query replaces its output vector,
including on unavailable or empty results. Jolt casts against collision shapes, not
their broad-phase boxes, over the requested ray interval. A hit at the interval
start represents a ray already inside the shape at that point. The `inside`
flag refers to the original ray origin, not the interval start.

`SceneGraph::intersect` appends sphere/OBB bounds hits to the physics hits for
nodes without an active collider. When the backend is unavailable, bounds cover
all nodes. Ignored collision groups, suspended degenerate shapes, unsupported
types, and nodes that could not obtain a body therefore remain pickable by
bounds. Active colliders never fall back to bounds after a shape miss, but an
active collider only excludes its own OBB test: its descendants are still
traversed under the existing bounding-sphere rule and are tested on their own
eligibility. `SceneGraphNode::intersect` takes `includeActiveColliders`, which
is true only when the backend query was unavailable. Results are filtered by
node type, deduplicated by GUID, and sorted by distance then GUID
(`FinalizeSceneRayHits`, which works in place on the output vector). Callers
control transform-node inclusion independently of the ignored-type list, which
takes precedence. Rays are expected to have normalized directions so their
parameters are world distances.

### Ray query scratch

Every `intersect` call takes a caller-owned `PhysicsRayQueryScratch`
(`Source/Physics/Headers/PhysicsRayQueryScratch.h`) next to its retained output
vector. The scratch holds the backend's temporary hit buffers so repeated
queries do not allocate:

- Each query clears the scratch sizes but keeps capacity, whatever the outcome
  (hit, miss, invalid ray, unavailable backend, backend re-initialised). First
  use and growth past the previous high-water mark may allocate; a warmed
  query that fits does not. Results are never capped.
- The storage is opaque, created lazily by the backend that first uses it, and
  tagged with that backend's storage type. It holds engine containers only, no
  backend world pointers or resources, so it can be destroyed after the backend
  closed. A different backend replaces the storage.
- Concurrent or nested queries need distinct scratch objects; sequential reuse
  of one is supported. `Scene` owns one scratch next to its retained result
  buffer (`Scene::_sceneSelectionCandidates`) and passes both to hover picking
  and to `ProjectManager::getNodesInScreenRect` (line-of-sight checks); those
  paths never overlap, so they share the pair. There is no static or
  thread-local scratch.
- Backend types stay private to the backend source (`JoltRayQueryScratch` in
  `Jolt.cpp`). Jolt collects all ray and origin-point hits into the scratch
  before taking any body lock, then resolves bodies.

### Selection picking (planned)

[Decision 0015](../decisions/0015-selection-picking.md) replaces the separate
hover and drag-selection paths with one pick service shared by the editor and
gameplay. It adds a query-only Jolt selection layer, decides occlusion from
collision shapes (visible-only by default, no GPU readback), keeps
`SelectionComponent` for gameplay only, and gives the editor a user-editable
node-type pick filter. None of it is implemented yet; the behavior above
remains current.

## Current state

The Jolt backend now simulates: primitives get real bodies, and flipping a body
to dynamic makes it fall under gravity.

- `PhysicsJolt::initPhysicsAPI` creates the `JPH::PhysicsSystem`, the job-system thread
  pool, and the temporary allocator, registers two object layers (`NON_MOVING`,
  `MOVING`) with their pair/broad-phase filters, and applies the default
  `PhysicsSceneSettings` (gravity `DEFAULT_GRAVITY`, Y-up, decision 0001). Each scene's settings
  replace it on activation (see Design decisions). Contact/activation listeners are
  registered but inert.
- `PXDevice::initPhysicsAPI` stores `simSpeed` (`runtime.simSpeed` in the config) via
  `updateTimeStep`. A speed of 0 pauses the simulation.
- Physics steps from the Kernel fixed tick (`FIXED_UPDATE_RATE_US`, 30 Hz), not from
  the frame listener. `Scene::updateSceneState` calls `SceneGraph::tickPhysics` after
  `updateSceneStateInternal` (game logic) and before `SceneGraph::sceneUpdate` (the ECS
  update): sync existing bodies → `PXDevice::fixedUpdate` (step, then write-back). The
  same tick's `TransformSystem` and `BoundsSystem` passes then resolve the written-back
  transforms, their children, and their bounds before anything renders. Each tick runs
  one `PhysicsSystem::Update` with the scaled tick quantized once to integer microseconds.
  `SceneGraph::tickPhysics` passes that same `simulatedStepUS` to pose sync and
  `PXDevice::fixedUpdate`. Jolt converts it to seconds and uses `CollisionStepsFor(dt, rate)`
  sub-steps (at most 1 / the active scene's `collisionStepsPerSecond` each, so two at the
  default 60 Hz and speed 1). Catch-up is capped by Kernel `MAX_FRAME_SKIP` (4). See
  [docs/decisions/0002-physics-step-coupling.md](../decisions/0002-physics-step-coupling.md).
- While paused (`freezeGameTime`, so the game tick is 0) or at `simSpeed` 0, ticks still
  sync bodies to their nodes but do not step or write back, so colliders follow editor
  moves while paused; `intersect` sees the synced colliders. Scenes without a
  `RigidBodyComponent` or `CharacterControllerComponent` skip `tickPhysics` entirely.
- An editor step (paused, `Editor::stepQueue` above 0) runs exactly one Kernel tick for
  its unpaused present, whatever real time has accumulated, so each step advances
  physics by one tick.
- `PhysicsJolt::createRigidActor` creates a static body for `BOX_3D`, `SPHERE_3D` and
  `QUAD_3D` nodes. The shape comes from `CreateShapeForNode` (in `Jolt.cpp`):
  `BoxShape`/`SphereShape` from the node's local bounds and world scale, wrapped in a
  `RotatedTranslatedShape` when the bounds are not centred on the pivot. Dimensions use
  the scale magnitude (`ScaledSphereRadius`, `ScaledBoxHalfExtents` in
  `PhysicsAPIWrapper.h`), so mirrored nodes keep their size; the centre offset keeps the
  signed scale. The body pose comes from the node's pending world transform
  (`PendingWorldTransform`, via `Attorney::TransformComponentPhysics`), because frame
  start runs before `TransformSystem` resolves a newly added node. Rotations handed to
  Jolt are normalized. Bodies are created with `mAllowDynamicOrKinematic` so they can
  become dynamic later. Creating a
  body marks the broad phase dirty, and `OptimizeBroadPhase` runs once before the next
  step rather than every step. Terrain and opted-in submeshes have static bodies.
- `PhysicsAssetJolt::physicsCollisionGroup` switches bodies between static and dynamic
  via `SetObjectLayer` + `SetMotionType`. Dynamic bodies use
  `EMotionQuality::LinearCast` (continuous collision), so fast small bodies do not tunnel
  through thin colliders such as quads (0.01 half-extent boxes); kinematic bodies use
  `Discrete`. Switching to kinematic zeroes linear and angular velocity
  (`SetMotionType` keeps them), so a body leaving dynamic does not keep drifting while
  the node owns its pose. Ragdoll and vehicle are simulated as plain dynamic bodies for
  now. A body is in the world unless its group is `GROUP_IGNORE`, its node is too small
  for a collider (`CreateShapeForNode` returns null, e.g. a sphere scaled to almost
  nothing), or its scene is inactive; otherwise it is removed (`RemoveBody`, kept
  created) so nothing collides with it. `Scene::onRemoveActive` / `onSetActive` call
  `ECSManager::sceneActive`, so a scene retained after a switch
  (`_unloadPreviousScene = false`) keeps no colliders in the shared world, and its
  `RigidBodySystem` neither syncs nor creates bodies until it is active again. Removal, including when the asset is destroyed, wakes the moving
  bodies around the old bounds, since they lost their support. Adding a static body
  (creation, or rejoining the world) wakes the moving bodies around its bounds, since
  they may now overlap it or rest on it. Before a body rejoins, its shape and pose are
  refreshed from the node's pending world transform, because sync skips bodies outside
  the world.
- `RigidBodyComponent` registers a Collision Group dropdown (default Static, read-only
  for terrain). The field is a `UINT` dropdown, so the group is saved with the scene
  XML. The setter only records the group; the body is not touched until frame start.
- `RigidBodySystem::OnFrameStart` creates bodies only for nodes the backend accepts
  (`PhysicsAPIWrapper::supportsRigidActor`), so unsupported nodes are not retried every
  frame, and applies a changed collision group (with a full `syncFromSceneNode` first
  so a body switching to dynamic starts where its node is). For every other existing
  body it runs `PhysicsAsset::syncShapeFromSceneNode`, the structural half of the sync:
  collider rebuilds and adding or removing the body from the world happen at frame
  start only, never inside the scene update. Each Kernel tick then runs
  `RigidBodySystem::syncExistingBodies` → `PhysicsAsset::syncPoseFromSceneNode` (pose
  only, bodies in the world only). Both halves read the node's pending world transform
  (`PendingWorldTransform`):
  - A changed world scale, or changed local bounds of the primitive (e.g. a new sphere
    radius), rebuilds the shape (`SetShape`, mass properties updated) for any motion
    type at the next frame start; write-back never changes scale, so this only follows
    node edits.
  - Static bodies follow the node's world position and orientation using
    `SetPositionAndRotation`, only when the pose changed since the last push.
    Kinematic bodies use `MoveKinematic` on every positive tick, even when the target
    has not changed. Its duration is the full simulated tick, not one collision
    sub-step. On a zero tick, kinematic velocity is cleared and the body is teleported
    to the pending node pose. Frame-start group changes use this zero-step sync too.
    Jolt does not wake bodies
    sleeping on a static body that moves or changes shape, so after either change the
    moving bodies around the old and new bounds (padded by 5 cm for resting contacts) are
    woken. The broad-phase query collects into a reused array (`BodyIDCollector`) rather
    than `ActivateBodiesInAABox`, which allocates per query. Moving kinematic bodies wake
    what they touch on their own.
  - Dynamic bodies are owned by the simulation, but scene edits win. In order:
    - if the node's own pending local transform differs from the one physics last saw
      or wrote, it was edited: the body is teleported to the node and woken, however
      small the change (velocity is kept).
    - otherwise, if the node's pending world pose and the body pose agree
      (`IsSamePose`: `PositionTolerance`, 1 mm near the origin and growing by 2e-6 of
      the distance for float32 round-trip error; ~0.5° rotation), nothing happens.
    - otherwise, if write-back moved an ancestor after this body's last sync (each
      write-back pass advances `PhysicsJolt::_writeBackGeneration`; assets record the
      generation they were last moved in, exposed as
      `RigidBodyComponent::simulationMoveGeneration`), the inherited change is the
      simulation's: the node is re-based onto the body, which stays put. This covers
      sleeping children that write-back never visits. A simulated ancestor that did
      not move, for example one asleep, is no evidence; ticks without a step (paused or
      `simSpeed` 0) do not advance the generation, so edits made while paused are
      honoured.
    - otherwise a parent or intermediate node was edited, and the body is teleported
      to the node and woken.
  - Switching to dynamic pushes the node's pending world pose before `SetMotionType`, so
    the body starts where the node is even on the frame it was created.
- Create/group run on `SceneGraph` frame-start (`OnFrameStart`). Write-back runs inside
  each game tick after the step and before that tick's ECS update, so render
  interpolation (`FrameInterpolationFactor`) sees one previous→current pair for the
  last completed tick of the present, with matching bounds.
- `PhysicsJolt::frameEndedInternal` writes dynamic body transforms back into the owning
  node's `TransformComponent`:
  - It covers the bodies active now plus those active after the previous tick, so a
    body that fell asleep during the step still gets its final pose.
  - Bodies are processed parents first (scene-graph depth, then body ID so the order is
    deterministic; an in-place `std::sort`, so nothing is allocated), so a child converts
    against its parent's already written-back pose.
  - A scene edit made after this tick's sync (or after a group change to dynamic) wins:
    if the node's pending local transform changed, or its parent's pending world
    transform changed while no ancestor was moved by write-back since the body's last
    sync, the body is skipped and the next sync moves it to the edit.
  It converts the body's world pose to the node's
  local space against the parent's pending world transform (the same one
  `syncPoseFromSceneNode` composes next tick) with
  `TryReparentTransform(bodyWorld, nullptr, &parentWorld, ...)`, the
  inverse of `ComposeWorldTransform` (`Source/ECS/Systems/Headers/TransformHierarchy.h`),
  so both rotation modes are honoured. Only position and rotation are written. A
  Jolt-specific `PhysicsAssetJolt` (defined in `Jolt.cpp`) holds the `BodyID` and is
  found through the body's user data.
- The `RIGID_BODY` component bit is set on primitives (`BOX_3D`, `SPHERE_3D`,
  `QUAD_3D`), terrain and water in `Source/Scenes/Scene.cpp`, on every submesh in
  `Mesh::addSubMeshNode` (`Source/Geometry/Shapes/Mesh.cpp`), and on WarScene units.
  Nodes the backend does not support keep the component but get no body.
- Once `GetMaxBodies()` (the configured body capacity, 4096 by default) is reached, `createRigidActor` returns before building a
  shape and logs one warning; the remaining nodes get no collider until bodies are freed.
  The warning re-arms once a body can be created again, so the next time the capacity is
  reached is logged too.

## Budget and inspection

Working targets for the desktop tier. The smoke harness can print the numbers; nothing
yet fails a run when they are missed.

- **Frame time (aspirational):** at most 1.0 ms mean and 2.0 ms max of physics CPU
  time per present (`stepMS`, `syncMS`, and `writeBackMS`, summed across Kernel ticks)
  with up to 4096 bodies. This bound has not been measured under a 4096-body load. The
  harnessed scene today is `TestPhysics` (about 35 rigid bodies with the colliding
  stacks). Sync and write-back scale with body count times hierarchy depth; no fail
  threshold is wired yet.
- **Memory:** a fixed 10 MiB `JPH::TempAllocatorImpl`, plus Jolt's body, pair and
  contact storage sized from `Configuration::Physics` (`maxBodies`, `maxBodyPairs`,
  `maxContactConstraints`, 4096 each by default) at `PhysicsSystem::Init`. Contact constraints share
  that cap: a dense
  pile can drop contacts and bodies fall through even when step time looks fine. Nothing
  grows per frame: the active-body, write-back and wake arrays are reused members of
  `PhysicsJolt`. Caps and temp-allocator size are logged on the PerfMetrics line
  (`bodyCap`, `pairCap`, `contactCap`, `tempAllocatorMiB`).
- **Scene-graph collision queries:** `SceneGraph::onNodeSpatialChange` queries the
  contiguous collidable rigid-body broadphase (`SceneGraph::updateCollisions` /
  `SceneGraphCollisionBroadphase`) only for a node with a rigid body and collisions enabled,
  at most once per node per fixed step. Shader readiness never reaches it; see
  [Node event notifications](scene-loading.md#node-event-notifications) and the
  `[PerfMetrics] sceneGraph` line (`collisionWalks`, `collisionNodesVisited`).
- **Counters:** with `RenderSmokeTest::PerfModeRequested()`,
  `PhysicsAPIWrapper::presentEnded` logs `[PerfMetrics] physics frames= steps= stepMS
  mean= max= syncMS mean= max= writeBackMS mean= max= bodies= activeBodies= bodyCap=
  pairCap= contactCap= tempAllocatorMiB= syncMatch= syncTeleport= syncRebase=
  writeBack= writeSkipEdit= writeSkipLocal= writeSkipParent= writeReparentFail=
  waterVolumes= buoyant= characters= grounded=` every
  64 presents, the same interval as the renderer's `[PerfMetrics]` lines. Each phase
  (`PhysicsPhaseTimer`) sums its Kernel ticks within a present; `mean` is over presents
  and `max` is the worst single present, so a hitch present that catches up four ticks
  reports all four. Budgets stay aspirational; the smoke harness does
  not fail on them. The sync/write-back outcome fields count since the previous line
  (teleport/skipLocal staying high while writeBack stays 0 means bodies are being
  pinned to the node instead of falling).
- **Validation scene:** `Projects/Feature Tests/Scenes/TestPhysics` uses
  greybox primitives. Materials are matte (`metallic` 0, `roughness` 1) so `ApplySSR`
  fades out fully and the floor/stacks stay readable:
  - a wide static quad ramp under the dynamic-body field; bodies slide or roll off
    its low edge onto the asymmetric terrain basin
  - a kinematic platform with three dynamic boxes stacked onto it
  - a five-box tower with a heavy breaker sphere, a 3-2-1 pyramid, a short domino row,
    and a mixed box/sphere cluster so bodies collide with each other as they settle
  - a dynamic sphere falling through an `Ignore` box
  - a mirrored-scale dynamic box
  - a dynamic sphere parented under a dynamic box
  - a small sphere spawned at world y = 120 above the ground centre at y = −7
    (about 127 m to contact, continuous collision)

  Run it with `Tools/FrameworkSmokeTest.ps1 -Project "Feature Tests" -Scene
  TestPhysics`. It has no animated or randomly coloured lights. To try the kinematic
  fixture, let the boxes settle, then move `Platform` in the editor while simulation is
  running. The scene has no automatic mover; paused edits teleport without pushing.

## Design decisions

These record the agreed direction; the first increment is implemented and the rest is
planned.

- **Global physics capacities.** The Jolt backend owns one shared world for every scene.
  Body, pair and contact capacities are backend-global engine configuration
  (`Configuration::Physics` in `Source/Core/Headers/Configuration.h`, XML `physics.maxBodies`,
  `physics.maxBodyPairs`, `physics.maxContactConstraints` in the global config file), read
  once in `PhysicsJolt::initPhysicsAPI`. They are never scene settings and stay out of scene
  XML, because one world cannot be resized per scene. Defaults are 4096 each, raised from 1024 so the
  play-mode tools can fill a scene with thousands of spawned bodies; the frame-time budget at
  that load is not measured yet. At Jolt initialization, each configured value is clamped
  to `[Config::Physics::MIN_CAPACITY, Config::Physics::MAX_CAPACITY]` (1 to 1,048,576) in the configuration itself and
  logged when out of range. XML serialization otherwise reads and writes these fields directly.
- **Per-scene physics settings (implemented).** `PhysicsSceneSettings`
  (`Source/Physics/Headers/PhysicsSceneSettings.h`) holds gravity, collision sub-steps per
  second, Jolt velocity steps and position steps. It lives in `SceneState::physicsSettings`,
  is read from scene XML in `Scene::loadXML` (`LoadPhysicsSceneSettings`), written in
  `Scene::saveXML` (`SavePhysicsSceneSettings`), and applied by `Scene::onSetActive` through
  `PXDevice::applySceneSettings` before the ECS re-adds bodies. Activation is the hook because
  retained scenes are reactivated without `postLoad`; nothing is applied during load.
  One shared world is reused, so a scene with missing values applies the defaults again.
  XML shape under `<physics>`: `<gravity x= y= z=/>`, `<collisionStepsPerSecond>`,
  `<velocitySteps>`, `<positionSteps>`. Defaults and ranges are in `Config::Physics`
  (`Source/EngineConfig.h`): 60 Hz in 1..480, velocity 10 in 2..128, position 2 in 1..64.
  Counts are parsed signed, so negatives clamp rather than wrap; malformed counts use the
  default; non-finite or malformed gravity resets to `DEFAULT_GRAVITY`; every correction is
  logged. The Kernel tick, `simSpeed` and capacities remain global. The engine is Y-up
  (`MathVectors.h`, `WORLD_Y_AXIS`), so default gravity points along `-Y`. Jolt does not wake
  sleeping bodies when gravity changes; scene activation is expected to re-add bodies.
- **Default static.** Every node that should collide starts as a static rigid body.
  Static bodies use `EMotionType::Static` and the `NON_MOVING` object layer; changing a
  body to dynamic (below) flips it to `EMotionType::Dynamic` on the `MOVING` layer so it
  falls under gravity.
- **Collision shape selection.** Shape is derived from the node: primitives use
  `BoxShape`/`SphereShape`. Eligible submeshes select no collider, an opt-in triangle
  `MeshShape`, or an opt-in `ConvexHullShape` using the selected LOD 0 partition.
- **Terrain is static and read-only.** The terrain node's collision-group option is
  `_readOnly` in the editor, and its body is always static.
- **Instanced vegetation.** Trees are instanced, so per-node `RigidBodyComponent`s do
  not apply. Collision against vegetation requires a dedicated instanced-collider
  system that emits static bodies (or an equivalent batched representation) for
  instances.
- **Kinematic / ragdoll / vehicle.** Kinematic bodies follow node targets through Jolt
  velocity. Ragdoll and vehicle bodies are plain dynamics for now.
- **Character controller (implemented).** A kinematic `JPH::CharacterVirtual` with an inner
  body, a capsule by default, Jolt's own stair walking and floor sticking tuned from data,
  and an engine component that moves and collides while the game owns movement policy. See
  [Character controller](#character-controller).

## Static submesh colliders

The **Submesh Collider** field is saved with the rigid-body component and defaults
to **None**. Eligible unskinned, single-instance submeshes in the Static collision
group may select **Triangle Mesh** or **Convex Hull**. Existing
`Static__Mesh__Collider` scene XML remains supported and maps `true` to
**Triangle Mesh**; triangle-mesh collision therefore remains explicitly opt-in.
Changing the collider mode or group takes effect at frame start.

Both shapes use only the selected LOD 0 partition, follow the node's pending world
transform, and use Jolt's scaled-shape wrapper for non-uniform and mirrored scale.
Triangle meshes retain their existing one-sided contact surfaces. Convex hulls
approximate the partition's referenced positions as a single convex volume; concave
recesses are filled. Jolt's hull limit is 256 output points: geometry that cannot be
cooked within that limit, or that is non-finite or degenerate, gets no collider and
logs a warning once for that collider mode. Rejection is mode-specific, so a failed
hull cook does not disable a triangle mesh collider.

Each enabled collider consumes one body slot and one cooked shape. Cook at frame
start and reuse the unscaled cooked shape for scale edits; do not cook or allocate
collider data per fixed tick. Inspect colliders with the physics debug renderer and
use the smoke body and physics timing counters to verify them. Nodes with no active
shape continue to follow the scene-graph bounds-picking fallback.

### Cooked shape cache

`JoltShapeCache` (`Source/Physics/Jolt/Jolt.cpp`) is owned by `PhysicsJolt` and used
only by `PhysicsJolt::createRigidActor`, so cooking and disk I/O happen at frame start
(`RigidBodySystem::OnFrameStart`) on the calling thread and never in a fixed tick. There is
no cache ID in `RigidBodyComponent` or scene XML.

- **Default.** Active whenever a terrain or static submesh collider is cooked. It is independent of
  `debug.cache.enabled` and `debug.cache.geometry`; there is no per-body cache ID in scene XML.
- **Key.** A 128-bit content hash of the canonical source: collider mode (triangle mesh or
  convex hull), the selected partition's triangles in extraction order (mesh) or the sorted,
  de-duplicated points (hull), and a signature of the cache format version, `COOKING_REVISION`,
  Jolt version id, `JPH::GetConfigurationString()` and `sizeof(JPH::Real)`. Instance scale is not
  part of the key because the cached shape is unscaled. Bump `COOKING_REVISION` when the cooking
  code or its settings change.
- **Memory.** Equal keys share one `JPH::ShapeRefC`. `PhysicsJolt::destroyPhysicsScene` schedules
  eviction for the next frame start, after scene-graph teardown has released body references.
  `closePhysicsAPI` destroys the cache before `JPH::UnregisterTypes` and the factory are torn down.
- **Disk.** `Paths::g_collisionMeshCacheLocation` (`Cache/CollisionMeshes`), one
  `<key>.jshape` file per shape: a 48-byte header (magic, format version, signature, key,
  payload size, payload checksum) followed by `Shape::SaveWithChildren` data. Files are written
  to a temporary sibling and renamed, so readers never see a partial file.
- **Validation and invalidation.** Jolt's serialized shape format is not backward compatible, so
  a restore is attempted only after the magic, format version, signature, key, exact payload size
  (capped at 256 MiB) and payload checksum all match. The restored shape must consume the whole
  payload, have the expected subtype (`Mesh`, `ConvexHull`, or `HeightField`) and finite, valid bounds.
  Restored heightfields must also match the expected sample count and block size.
  Any mismatch, including a Jolt upgrade or configuration change, logs one warning, recooks,
  and overwrites the file; the body is never failed by the cache. A failed disk write logs once and
  the shape stays memory-only. Stale files for old keys are not deleted; clear
  `Cache/CollisionMeshes` to reclaim space.
- **Threading.** Not thread-safe; touched only from the frame-start body-creation path.

Unit coverage lives in `PhysicsTests.cpp` (`[cache]`), using
`PhysicsJoltRayTestAccess::acquireCachedCube` and `shapeCacheCounters` (cooks, memory hits, disk
hits, disk writes, disk rejects), so tests assert on counters rather than timing.

## Terrain heightfield collision

The CPU terrain grid is the collision source. A valid terrain resource supplies
its row-major local positions to Jolt at frame start. The RAW decoder and render
texture use their existing origin conventions. The collider ends at the CPU grid
edge, and its triangle surface targets 1 cm local-space accuracy before node
scale. Texture filtering and render tessellation are checked separately.

Terrain bodies are static, use positive finite node scale, and consume one body
slot per node. A rectangular grid fits into a square heightfield with no-collision
padding. The padded side is capped at 2048 samples. Missing RAW data keeps the
terrain's fallback rendering and navigation geometry and disables collision.
Short RAW files keep every complete sample for CPU consumers (navigation and
height queries) and zero-fill the missing tail. Oversized RAW files keep the
leading sample prefix. Both still disable the Jolt collider until the file
matches the expected size exactly. Pose admission uses the cooked heightfield's
padded world bounds, not only the scene box.

Body creation checks the cheap pose rules (finite translation and orientation,
positive finite scale) before it acquires or scans the heightfield. A rejected
pose logs once and is not retried at frame start until the pending world
transform or `Terrain::collisionHeightRevision()` changes.

Implemented today, terrain height data loads once: `Terrain::loadResources()`
runs only from `Terrain::load()`, the resource cache calls `load()` only on newly
allocated resources, and a terrain body is created only after the terrain is
loaded with valid collision height data. A live body therefore never sees
`Terrain::collisionHeightRevision()` or `hasCollisionHeightData()` change, and
fixing a malformed RAW takes effect when the scene or terrain node is recreated.

Planned, not yet triggerable: in-place terrain height reload. The physics side is
already written for it. `loadResources()` clears collision validity before the
RAW open and advances the revision when it finishes. Frame-start sync recooks
when the revision advances, before target-pose rejection, so a shrinking reload
is not blocked by the previous padded field. It then re-validates the target
against the replacement field, checks each in-world intermediate against the
field actually on the body, and suspends the body when collision height data is
cleared or the post-recook target pose is non-finite. Unit tests exercise this
path only through the `ENABLE_UNIT_TESTING` height-data hooks in `Jolt.cpp`; a
test through a real `Terrain` must come with the reload trigger.

Cooked heightfields use the existing Jolt cache. The content key includes the
grid dimensions, local origin and spacing, heights, and cooking settings. Node
pose and scale are applied to each body independently. The 2048-square acceptance
targets on each hardware tier are at most 16 MiB retained and 64 MiB additional
peak collision memory, excluding the existing CPU grid, and zero steady-state
terrain collider allocations within the 16.66 ms frame budget. Measure cold cook
and disk restore separately from steady-state frames. These are unverified
targets: the hidden `[.terrain-budget]` test checks retained cooked shape size
only, not peak collision memory or steady-state allocations. TestPhysics places
its terrain beneath the dynamic-body field and the quad ramp, with the legacy
box ground below the heightfield's minimum. The collider overlay draws small
terrain grids and shows bounds for larger ones.

## Water buoyancy

Water is a buoyancy volume, not a solid collider. Bodies pass through the surface and
are pushed up and slowed by the fluid.

- **Volume source.** Every `WaterPlane` node (`TYPE_WATER`) that has a
  `RigidBodyComponent` and has finished loading gets a water volume. `PhysicsJolt::createRigidActor`
  returns a `PhysicsWaterVolumeJolt` for it instead of creating a body. The volume takes
  a slot in `JoltWaterVolumes` (`Source/Physics/Jolt/Headers/JoltWaterVolumes.h`). It
  does not use body capacity, does not collide, and is not hit by ray queries or picking.
- **Volume shape.** The volume is the node's world bounding box from `BoundsComponent`,
  the same box `WaterPlane::PointUnderwater` uses. The surface is the top of the box and
  the box extends `depth` below it. Volumes are axis-aligned: a rotated water node uses
  its bounding box, and the surface normal is always world `+Y` (decision 0001).
  `syncShapeFromSceneNode` refreshes the box and settings at frame start, so a moved
  water node takes effect at the next frame start. A box with a non-finite corner or a
  zero extent on any axis leaves the volume inactive.
- **Tuning.** `PhysicsFluidSettings` (`Source/Physics/Headers/PhysicsFluidSettings.h`)
  lives on the `WaterPlane`. It is edited through the water node's editor fields
  **Buoyancy**, **Linear drag**, **Angular drag** and **Flow velocity**, and saved in the
  node XML `<WATER>` block by the editor component. Defaults and ranges are in
  `Config::Physics` (`Source/EngineConfig.h`):
  - `buoyancy` is Jolt's buoyancy factor: 1 is neutral, below 1 sinks, above 1 floats.
    Default 1.1, range 0 to 2.
  - `linearDrag` default 0.5 and `angularDrag` default 0.01, each in 0 to 10.
  - `flowVelocity` is the fluid's velocity in m/s, default zero. A non-finite component
    resets to zero. Jolt clamps each tick's drag change to the body's current speed, so
    flow carries a body that is already moving but does not start one that is exactly at
    rest.

  Frame-start sync sanitizes the settings and logs a correction once per water node
  until the values become valid again. Tuning is per volume: every dynamic body in a
  volume uses the same buoyancy factor. Per-body density is not supported.
- **Force.** Once per Kernel tick, `PhysicsJolt::frameStartedInternal` calls
  `JoltWaterVolumes::applyBuoyancy` after broad-phase optimisation and before
  `PhysicsSystem::Update`. For each active volume it collects the bodies on the
  `MOVING` layer whose bounds overlap the box. For each awake dynamic body it calls
  `Body::ApplyBuoyancyImpulse` under a body write lock, with a surface point on the top
  of the box, normal `+Y`, the scene gravity and the tick's simulated time. Kinematic and
  static bodies are unaffected. This variant leaves the sleep timer alone, so a body that
  settles in the fluid can sleep, and sleeping bodies receive no impulse. When a volume's
  box, settings or active state changes, or its slot is released, the next tick first
  wakes every body in the old and new boxes (`BodyInterface::ActivateBodiesInAABox`) so
  they react to the change. Jolt measures the submerged volume against the
  infinite surface plane. A body that overlaps the box only at its side therefore gets
  buoyancy for its whole volume below the surface. A body inside two overlapping volumes
  receives both impulses. The impulse is applied once per Kernel tick, not once per
  collision sub-step.
- **Lifecycle.** A volume follows its scene: `sceneActive(false)` deactivates it and
  `sceneActive(true)` restores it. Like bodies, a water node whose collision group is
  `GROUP_IGNORE` is out of physics: its volume stays inactive until the group changes,
  whatever the scene state. Destroying the node or its component releases the
  slot. With `simSpeed` 0 or `freezeGameTime` there is no step, so no impulse is applied.
- **Budget.** Desktop tier, aspirational and not yet measured: at most 0.05 ms per
  Kernel tick for 8 volumes and 256 submerged bodies, counted inside `stepMS`. Memory is
  one slot per water node plus a reused body-ID scratch array that grows only to the
  largest overlap seen, so steady-state frames make no allocations.
- **Inspection.** The PerfMetrics physics line reports `waterVolumes=` (active volumes)
  and `buoyant=` (bodies that received an impulse since the previous line). The collider
  overlay draws each active volume as a blue wire box.
- **Validation.** `TestPhysics` has an 8 x 8 x 3 m water pool (`WaterPool`) with the
  dynamic `FloatBox_0`, `FloatBox_1` and `FloatSphere` dropped into it. Unit tests cover floating, sinking, drag, flow, inactive and invalid
  volumes, bodies outside the box, kinematic bodies, a floating body falling asleep and
  waking when the surface rises, and settings sanitizing.

## Character controller

A character controller moves a node through the world by collision sweeps instead of
simulating it as a rigid body. The engine moves and collides; the game decides how to
move. The split follows Godot's `CharacterBody3D`:

- **Engine** (`Source/`): `CharacterControllerComponent`
  (`Source/ECS/Components/Headers/CharacterControllerComponent.h`,
  `ComponentType::CHARACTER_CONTROLLER`, scene XML child `CHARACTER_CONTROLLER`) holds the
  tuning, the velocity and the ground state. `CharacterControllerSystem`
  (`Source/ECS/Systems/Headers/CharacterControllerSystem.h`) creates and syncs the backend
  character. `PhysicsCharacter` (`Source/Physics/Headers/PhysicsCharacter.h`) is the
  backend-neutral handle, created by `PhysicsAPIWrapper::createCharacter`. The Jolt backend
  implements it as `PhysicsCharacterJolt` (in `Jolt.cpp`), a `JPH::CharacterVirtual` with an
  inner body. The None backend creates no character.
- **Game project:** movement policy: walk and run speeds, acceleration, jumping, crouching
  (a shape change), air control, swimming and input mapping. It writes the component's
  velocity from the fixed simulation step, before the physics tick.

**Pose.** The node's origin is the character's feet: the bottom of the shape, centred
horizontally. The shape stays upright (world `+Y`, decision 0001). Capsules and cylinders
ignore the node's rotation; a box turns with the node's yaw only. The controller owns the
node's world position: after each step it writes the position back into the node's local
transform, converted against the parent's pending world transform as dynamic write-back
does, and never writes rotation or scale. The game turns the character by rotating the
node.

**Shape.** `PhysicsCharacterSettings` (`Source/Physics/Headers/PhysicsCharacterSettings.h`)
selects a **Capsule** (default), **Cylinder** or **Box**, with a radius (the half width for a
box) and a total height. Node scale does not change the shape. The inner body uses the same
shape at 90% size, so bodies resting against the character do not disturb its own sweeps.

**Tuning.** All of it is data: editor fields on the component, saved in the node XML
`CHARACTER_CONTROLLER` block, sanitized at frame start (out-of-range values are clamped,
non-finite values reset to the default, and a correction is logged once per node until the
values become valid again). Defaults and ranges live in `Config::Physics`
(`Source/EngineConfig.h`):

| Field | Default | Range | Meaning |
|---|---|---|---|
| Shape | Capsule | Capsule, Cylinder, Box | Collision shape |
| Radius | 0.3 m | 0.05 to 5 m | Capsule and cylinder radius; box half width |
| Height | 1.8 m | 0.1 to 10 m, and at least twice the radius for a capsule | Feet to top |
| Max slope | 50° | 0° to 89° | Steepest ground the character stands and walks on |
| Step height | 0.4 m | 0 to 2 m | Highest step walked up without jumping; 0 turns stair walking off |
| Floor stick distance | 0.5 m | 0 to 2 m | How far the character snaps down to stay on descending ground; 0 turns it off |
| Slide on steep | on | on, off | Whether gravity slides the character down ground steeper than Max slope |
| Gravity scale | 1 | 0 to 10 | Multiplier on the scene gravity |
| Mass | 70 kg | 1 to 10,000 kg | Weight pressed onto the body the character stands on |
| Push strength | 100 N | 0 to 100,000 N | Largest force the character uses to push dynamic bodies |

A shape edit replaces the character's shape and inner-body shape at the next frame start.
If the new shape would overlap geometry by more than the collision tolerance, for example
standing up under a low ceiling, the old shape stays and the component reports the change
as rejected until the settings change again. The candidate box is fit-checked at the yaw the
node will have, not the character's previous rotation. The last accepted shape survives
deactivation: on reactivation the requested shape is fit-checked again, and the accepted
shape stays (still rejected) while it is blocked, or the requested one is installed and the
rejection cleared once it fits.

**Velocity.** `CharacterControllerComponent::velocity` (m/s, world axes) is relative to the
ground the character stands on, and world velocity while it stands on nothing. It persists
between ticks. The game reads it, changes the parts it controls and writes it back, for
example the horizontal part from input and the vertical part when jumping. Non-finite
components are ignored. Each tick the controller then:

1. On ground, or on steep ground with Slide on steep off, and not moving up faster than
   0.1 m/s (`Config::Physics::CHARACTER_LEAVE_GROUND_SPEED`), zeroes the vertical part.
2. Adds the ground's velocity while supported, so a moving platform carries the character.
   It skips this in a tick where the node teleported the character (see Edits and lifecycle).
   A node parented under the moving platform it stands on has already moved with it, and
   adding the platform's velocity as well would move the character twice.
3. On steep ground, removes the part that would climb it.
4. Adds `gravity × gravityScale × tick`, except on steep ground with Slide on steep off,
   where the character holds still.
5. Moves with Jolt's `ExtendedUpdate`: the sweep, stair walking (Step height) and floor
   sticking (Floor stick distance).
6. Stores the velocity the sweep actually achieved (displacement over the tick, less the
   carried ground velocity) back into the component, so a character blocked by a wall or
   ceiling reports no phantom velocity. While held on ground the vertical part is zero, so
   stair steps and floor snaps are not reported as motion. A teleport is excluded because
   the step starts from the teleported position.

The ground velocity is refreshed (`UpdateGroundVelocity`) at the start of each step, after
rigid-body pose sync. A character recreated without a step keeps the component's velocity.

The tick is the same simulated step physics uses (the scaled Kernel tick), so a paused or
`simSpeed` 0 world leaves characters still.

**State.** After each step the component reports the ground state (On ground, On steep
ground, Not supported, In air, matching Jolt's `EGroundState`), the ground normal and
velocity, whether the last shape change was rejected, and the submerged fraction. Game code
reads them from the next fixed step; the editor shows the ground state read-only.

**Presence and pushing.** The inner body is a kinematic body on the `MOVING` layer that
follows the character. Ray queries and picking hit it and resolve to the character's node,
dynamic bodies collide with it, and fast `LinearCast` bodies do not tunnel through it. The
character's own sweeps ignore it. Other characters collide with each other's inner bodies.
The character pushes dynamic bodies it walks into with at most Push strength and presses
its Mass onto what it stands on. Kinematic and static bodies are never pushed. The node of a
character gets no rigid body of its own; give collidable children (for example a greybox
visual) the `Ignore` group, or the character collides with them.

**Water.** The controller does not float. Each tick it reports the submerged fraction: the
share of its height below the surface of the highest active water volume containing its
feet (`JoltWaterVolumes`), from 0 to 1. Swimming, wading speed and drowning are game policy.

**Edits and lifecycle.**

- `CharacterControllerSystem::OnFrameStart` creates the character for each component whose
  node has a `TransformComponent`, once the scene is active. It uses one body slot (the
  inner body); at the body capacity the character is not created, the existing capacity
  warning is logged, and creation is retried at the next frame start.
- Before each tick, a node whose pending world position differs from the position the
  controller last wrote (by more than `PositionTolerance`) was moved by an edit or by game
  code: the character teleports there, keeping its velocity, and refreshes its contacts.
  Moving a parent node counts too, so a character parented under a moving node follows it.
- When a scene becomes inactive its characters are destroyed, which removes their inner
  bodies from the shared world. They are created again from their nodes, which kept the last
  written position, when the scene is active again; the component keeps its velocity.
- Removing the component or destroying the node destroys the character and its inner body.

**Order within a Kernel tick.** Game logic (writes velocity) → `SceneGraph::tickPhysics`:
rigid-body pose sync and character teleport sync → `PhysicsJolt::frameStartedInternal`:
broad-phase optimisation, buoyancy, character updates (in creation order), then
`PhysicsSystem::Update` → write-back of dynamic bodies, then of characters. Characters move
before the rigid-body step, so bodies they push react in the same tick. Character write-back
runs parent before child (scene depth, then creation order) without changing the update order.
A stationary character is still written back when its node's world position drifted from the
character, for example because a parent moved.

**Budget.** Desktop tier, aspirational and not yet measured: at most 0.05 ms per character
per Kernel tick, so 16 characters stay within 0.8 ms, counted inside `stepMS`. Memory per
character is one `JPH::CharacterVirtual`, its shapes, and one body slot. Jolt's contact list
grows to the largest contact count seen and is then reused; sweeps use the existing
`TempAllocatorImpl`, so steady-state ticks allocate nothing.

**Inspection.** The PerfMetrics physics line reports `characters=` (characters in the
world) and `grounded=` (of those, how many are on ground or steep ground). The collider
overlay draws each inner body as a kinematic body. The component's editor fields show the
tuning and the ground state.

**Validation.** `TestPhysics` has a raised static yard (`CharacterYard`, top at y = 3) with
greybox characters, each a transform node with a controller and an `Ignore`-group box child
as its body: a capsule on the flat yard (`CharacterFlat`), a cylinder dropped onto the first
of three steps with 0.3 m risers (`CharacterStairs`), two capsules on a 60° ramp
(`CharacterSteepSlide` with Slide on steep on, `CharacterSteepHold` with it off), and a box
standing on the floor of the water pool (`CharacterSwimmer`, fully submerged). Nothing
drives them, so the smoke run checks landing, steep-ground behaviour and the counters;
walking is covered by the unit tests. Unit tests
(`[character]` in `PhysicsTests.cpp`) cover each tuning field's effect and its sanitizing,
walking on flat ground, walking up a step at and above Step height, the slope limit,
sliding and holding on steep ground, floor sticking, gravity scale, pushing a dynamic box,
ray hits on the inner body, the submerged fraction, teleporting on an edit, rejected
shape changes, the node write-back round trip (no teleport from the controller's own
write-back), and a moving kinematic platform carrying the character once, whether or not the
character's node is parented to it.

## Play-mode physics tools

A debug tool for poking at a running simulation: grab and drag bodies, push them with an
impulse, throw greybox boxes and balls, and set off timed grenades. It works in every scene that has physics, in
builds with `Config::Build::ENABLE_EDITOR`, and needs no scene code. The editor gizmo only
moves nodes while the simulation is paused; this tool acts on the simulation while it runs.

**Ownership.** `PhysicsPlayTools` (`Source/Scenes/Headers/PhysicsPlayTools.h`) is owned by
`Scene` and keeps one state per local player (`Config::MAX_LOCAL_PLAYER_COUNT`). Input
handlers only record what the player did. The tool acts in `Scene::updateSceneState` (the
fixed simulation step, before `SceneGraph::tickPhysics`) and spawns nodes in
`Scene::frameStarted`. The backend side is part of `PhysicsAPIWrapper`, forwarded by
`PXDevice`, implemented by `PhysicsJolt` and a no-op on the None backend:

- `applyImpulse(node, impulse, worldPoint)`: an impulse (N·s) at a world point on the node's
  dynamic body. It returns false when the node has no dynamic body in the world.
- `setLinearVelocity(node, velocity)`: sets the velocity of the node's dynamic body. Used to
  launch spawned bodies.
- `applyRadialImpulse(centre, radius, peakImpulse, maxSpeedChange)`: an explosion. Every
  dynamic body whose centre of mass is within `radius` gets an impulse at its centre of mass,
  away from `centre`, of `peakImpulse × (1 − distance / radius)`, capped so that its speed
  changes by at most `maxSpeedChange`. Characters in range get the same speed change added to
  their velocity (impulse / Mass, measured from the middle of the character). It returns the
  number of bodies and characters pushed.
- `beginDrag(slot, node, worldPoint)`, `dragTarget(slot, target, mode)`, `endDrag(slot)`: a
  drag per slot (`Config::Physics::PLAY_TOOL_MAX_DRAGS`, one per local player). The grab
  point is stored in the body's local space. `beginDrag` fails for anything that is not a
  dynamic body in the world. A drag ends by itself when its body leaves the world or stops
  being dynamic.

**Bindings.** Press `G` (`XML/keyBindings.xml`, action 36) to turn the tool on, and again to
turn it off. While it is on, the mouse buttons and wheel drive the tool instead of drag
selection, camera look and zoom. Turning it off ends any drag and drops pending requests.
While it is off, nothing changes.

| Input while the tool is on | Effect |
|---|---|
| Hold left mouse button | Grab the dynamic body or character under the cursor and drag it; releasing keeps its velocity, so it can be thrown |
| Right mouse button | Impulse at the point under the cursor, along the view ray |
| Wheel while dragging | Hold distance, ×1.1 per notch, 0.5 m to 200 m |
| Wheel otherwise | Impulse strength, ×1.25 per notch, 1 to 100,000 N·s, default 50 N·s |
| `T` | Toggle the drag mode between Spring (default) and Carry |
| `B` / `N` / `H` | Spawn a 0.5 m greybox box / a 0.25 m radius greybox ball / a 0.15 m radius red grenade (see Spawning) |

Picking casts the cursor ray through `PXDevice::intersect`, so it hits exactly what the
simulation collides with, including a character's inner body. The nearest hit that is not
`inside` wins. The grab starts at the hit distance; the drag target is the point at the
hold distance along the current cursor ray, recomputed every fixed step from the last
cursor position and the player's camera.

**Drag modes.** Both modes keep the body dynamic, so it still collides with the world and
pushes other bodies. The grab point is driven, not the centre of mass, so a body held by a
corner hangs from it.

- **Spring:** a critically damped spring (`PLAY_TOOL_SPRING_FREQUENCY_HZ` = 4 Hz, damping
  ratio 1) pulls the grab point toward the target, with gravity compensated at the grab
  point. Each tick the backend computes the wanted change of the grab point's velocity,
  `(ω²·error − 2ω·pointVelocity − gravity)·dt`, clamps it to
  `PLAY_TOOL_MAX_ACCELERATION` (200 m/s²) times the tick, and applies the impulse that
  produces it through the body's effective mass at that point, as a soft point constraint
  does. Angular velocity decays by `PLAY_TOOL_ANGULAR_DAMPING` (2 per second) while held,
  so a dangling body settles.
- **Carry:** the body follows the target rigidly. Each tick its angular velocity is zeroed
  and its linear velocity set so that the grab point reaches the target in one tick, with
  gravity compensated and the speed clamped to `PLAY_TOOL_MAX_CARRY_SPEED` (40 m/s). It
  still stops at walls; it does not pass through them.

**Characters.** A hit on a character's inner body resolves to the character's node, and
the tool drives `CharacterControllerComponent::velocity` instead of a body. The grab point
is kept as an offset from the feet. Spring adds the same clamped spring change to the
velocity, with gravity × Gravity scale compensated. Carry sets the velocity that reaches
the target in one tick. An impulse adds `impulse / Mass` to the velocity. The controller
then moves and collides as usual, so a dragged character still stops at walls.

**Spawning.** `B`, `N` and `H` queue a spawn. In editor builds the key is ignored unless the
cursor is over the scene view (`FocusedWindowState::_hoveredScenePreview`) or the editor is
closed. At the next frame start the tool adds a non-serialized dynamic `Box3D` or `Sphere3D`
node with a PBR material under the scene root. Where it goes depends on the simulation:

- **Running:** `PLAY_TOOL_SPAWN_DISTANCE` (2 m) from the camera along the cursor ray. Once its
  body is in the world, the next fixed step sets its velocity to 15 m/s along that ray.
- **Paused in the editor, or at Simulation speed 0:** against the surface under the cursor, backed off along the ray by
  the shape's bounding radius, with no velocity, so shapes can be stacked before the
  simulation starts. With nothing under the cursor, it goes `PLAY_TOOL_PLACE_DISTANCE` (10 m)
  along the ray.

A grenade's fuse (`PLAY_TOOL_GRENADE_FUSE_SECONDS`, 3 s) counts down in simulated time, so
it only burns while the simulation runs and follows the Simulation speed. When it runs out,
the grenade calls `applyRadialImpulse` with an 8 m radius, 20,000 N·s peak and a 40 m/s cap
(`PLAY_TOOL_EXPLOSION_*`), and is removed at the next frame start. It does not explode on
contact. The count shown on screen leaves out the grenade's own body.

At most `PLAY_TOOL_MAX_SPAWNED_NODES` (2048) spawned nodes exist per scene; when all are in
use, the oldest is removed to make room. A spawn is skipped while the physics world is at its
body capacity (`physics.maxBodies` in `config.xml`, 4096 by default), so filling the scene
past that needs a higher capacity; the None backend reports no capacity, so it spawns
nothing. A thrown spawn whose body never appears stops being retried after
`PLAY_TOOL_MAX_LAUNCH_ATTEMPTS` fixed steps. Spawned nodes are never saved with the scene.

**On-screen text.** A white `GUIText` at the top left of the screen always shows whether the
tool is on, the drag mode, the impulse strength, the spawned node count and the bindings, plus
the held node and its hold distance while dragging, or how many bodies the last grenade
pushed. The text is rewritten only when a shown value changes.

**Edits and lifecycle.** Losing focus (`Scene::onChangeFocus(false)`) ends the player's drag
but leaves the tool on. Removing the scene from the active set and removing the player end
the drag and turn the tool off. While the cursor is
over an editor window, mouse presses go to the editor, not the tool, as with drag selection.

**Simulated time.** Drags, pokes, character velocities and fuses use the simulated step
(`PXDevice::simulatedTickUS`), so they follow the Simulation speed. While the simulation is
paused or at speed 0, pokes are dropped, a pending grab waits, and held bodies stay put.

**Determinism.** Input is recorded as intents and applied only in the fixed step, so a
replayed input stream gives the same drags and impulses.

**Budget.** Per fixed step, O(local players) work with no allocation: one ray query per
grab or impulse, and one body lock and impulse per active drag. Memory is a fixed array of
drag slots in the backend and a fixed per-player state in the tool. Spawning allocates the
node and its resources, but only on a key press, and the node count is capped. The spawn
table is a fixed array of `PLAY_TOOL_MAX_SPAWNED_NODES` entries, walked once per fixed step
for launches and fuses. A grenade costs one broad-phase sphere query and one body lock per
body in range when it goes off.

**Tests.** `[physics_tools]` in `PhysicsTests.cpp`: the impulse changes a body's velocity by
impulse / mass; a spring drag brings the grab point to the target and holds it there without
oscillating; a carry drag reaches the target in one tick and keeps its velocity on release;
a drag ends when its body leaves the world; `beginDrag` refuses static and kinematic bodies;
a grenade blast pushes near bodies harder than far ones, away from the centre, leaves bodies
outside its radius and static bodies alone, and respects its speed cap; the tool's state
machine (toggle, mode toggle, wheel clamps, turning off ending the drag) and the character
spring and carry velocities.

## Simulation reset

The editor's Stop, or `Scene::requestSimulationReset()`, returns physics to its
start state without recreating bodies. The order and the scene side are in
[Simulation reset](simulation-reset.md#reset-order). The scene restores the
nodes' default transforms first, then:

- `RigidBodySystem::onSimulationReset` calls
  `PhysicsAsset::resetSimulationState` for every body. `PhysicsAssetJolt` puts
  the body on the node's pending world pose, zeroes the velocities of dynamic
  and kinematic bodies, wakes a dynamic body that is in the world, and records
  the sync state as if the body had just been created there: the move
  generation returns to 0 and the seen generation becomes the current
  write-back generation. The next sync therefore reads "poses agree", and a
  restored child is not re-based onto its body. Terrain colliders are skipped.
  Motion type, group, shape and world membership do not change.
- `CharacterControllerSystem::onSimulationReset` calls
  `PhysicsCharacter::resetSimulationState`. `PhysicsCharacterJolt` takes the
  node's pending pose, zeroes its velocity and refreshes its contacts. It
  records the new position as already written, so write-back does not rewrite
  the node. The component publishes zero velocity and `IN_AIR` until the next
  tick publishes the real ground state.
- `PXDevice::resetSimulationState` then clears `PhysicsJolt`'s active-body,
  previous-active and write-back lists, so no body is owed a final write-back
  from before the reset.

Not covered yet: Jolt's contact cache is kept, so two Plays from Stopped are
not guaranteed to produce identical poses.

## Remaining work

- Per-body buoyancy (density relative to the fluid) and non-axis-aligned or wave-driven
  water surfaces.
- Instanced vegetation colliders (a dedicated system).
- Ragdoll and vehicle.
- Character controller follow-ups: script bindings for the component, character-to-character
  collision through Jolt's `CharacterVsCharacterCollision` rather than inner bodies, and
  ground materials (ice, mud).

Planned-work constraints (not implemented; recorded so later phases stay consistent):
vegetation frees its CPU instance
candidates after upload, so tree colliders cannot read them later; the tree proxy strategy
should avoid one body per instance.

## Invariants

- Keep the backend boundary generic. The wrapper interface exposes only what both
  backends implement; Jolt-specific types stay inside `Source/Physics/Jolt/`.
- Physics steps in the Kernel fixed tick (`SceneGraph::tickPhysics`, called from
  `Scene::updateSceneState` before the ECS update). Scene code requests changes
  (add/remove body, change group, move or scale a node) rather than mutating the world
  mid-step; create/group apply in `RigidBodySystem::OnFrameStart`, and per-tick sync
  runs immediately before the step. Write-back must stay ahead of the tick's ECS
  update, or bounds and children lag a tick behind the rendered pose. See
  [0002-physics-step-coupling](../decisions/0002-physics-step-coupling.md).
- Write-back must not change a node's scale: `syncShapeFromSceneNode` treats any scale
  change as a node edit and rebuilds the shape.
- Static bodies stay on `NON_MOVING`; only moving bodies live on `MOVING`, and the pair
  filter already prevents static-static contacts.
- `simSpeed` scales simulated time per Kernel tick. Speed 0 or `freezeGameTime` skips
  the step and write-back but keeps the sync, so paused edits still move bodies.
- The editor Solution Explorer has a `Physics` header with a `Simulation speed` input
  (and a `1x` reset) that calls `PXDevice::updateTimeStep` (clamped to `[0, 1000]`) at
  runtime, applied on Enter/stepper or when editing finishes. It is session-only and
  does not write `runtime.simSpeed`. It scales physics only, not the game clock. High
  speeds raise the per-tick substep count (`CollisionStepsFor(dt)`), so cost grows.
- The Jolt body user data is a raw `PhysicsAssetJolt*`. Assets must not outlive the
  physics system; `PXDevice` owns both and outlives scene assets.
- Terrain and instanced vegetation must never become dynamic.

## Safe-change guidance

- When adding a body shape, reuse `BoundsComponent` and the node `SceneNodeType` rather
  than reaching into rendering geometry directly.
- When changing gravity or other simulation settings, extend `PhysicsSceneSettings` and its
  XML load/save so the value stays per-scene and serializable. Body/pair/contact capacities are
  the exception: keep them in the global `Configuration::Physics`, never in scene XML.
- Preserve the object-layer mapping (`PhysicsGroup` → `NON_MOVING`/`MOVING`) unless a
  new layer is introduced deliberately; adding a layer means updating all three filter
  tables and the broad-phase mapping.

## Known limitations / open items

- Bodies exist for primitives, opt-in static triangle meshes, and convex hull
  submeshes and terrain. Water nodes get buoyancy volumes, not bodies; see
  [Water buoyancy](#water-buoyancy) and [Remaining work](#remaining-work).
- Ragdoll and vehicle bodies simulate as plain dynamic bodies. Kinematic targets come
  from node transforms; there is no built-in movement driver. Jolt's discrete kinematic
  collision detection can miss contacts during fast motion.
- Physics runs in the Kernel fixed tick (see
  [0002-physics-step-coupling](../decisions/0002-physics-step-coupling.md)). Catch-up
  under hitch can run up to four Kernel ticks × two collision substeps per present;
  above 30 fps with short presents, sim tracks real time via the app accumulator.
- Every body composes its node's pending world transform once per present for the
  shape sync and once per Kernel tick for the pose sync, paused or not (a walk up the
  hierarchy each time), and reads its primitive's local bounds; cost grows with body
  count and hierarchy depth.
- The collision sub-step rate is per scene (`collisionStepsPerSecond`, default 60 Hz);
  higher rates raise the per-tick sub-step count and cost.
- A node animated every frame with the default Static group moves a static body (a
  broad-phase update plus a wake query) every frame. Use Kinematic for moving
  colliders.
  - An edit to an intermediate node between a dynamic body and a dynamic ancestor, made
  in a frame in which write-back also moves that ancestor, cannot be told apart from the
  ancestor's motion: the body is re-based instead of following the edit.
  - Write-back decides "the node was edited" with `TransformValues` / `quatf` equality.
  `Quaternion::compare` normalizes before `acos`, so a non-unit orientation still equals
  itself; without that, unchanged locals were treated as edits, write-back was skipped,
  and the next sync teleported dynamic bodies back to their spawn pose.
- Removing only the rigid-body component (editor Remove button,
  `SceneGraphNode::RemoveSGNComponent`) runs its destructor, which destroys the body:
  `ComponentManager::RemoveComponent` goes through `DestroyComponent` like whole-node
  teardown does.
- Write-back reads body user data at frame end. This is safe only while scene unloads
  finish on the calling thread (`Project::switchSceneInternal` runs its load/unload
  task `REALTIME`, and threaded scene load is disabled).
- Terrain collides through a Jolt `HeightFieldShape`, which `MustBeStatic()`, so terrain
  bodies are always static. The editor shows the terrain group read-only; a non-static
  group set from code or XML is ignored, the component keeps reporting `GROUP_STATIC`, and
  `RigidBodyComponent` logs one warning per terrain node.
- Body capacities default to 4096 bodies/pairs/contacts and are configurable through the
  global `physics.*` config values. Contacts past the contact capacity are dropped, so
  crowded stacks can fall through even under the body count limit. The 4096 defaults have
  no measured frame-time budget yet.
- The Solution Explorer's `Physics colliders` toggle is off by default and is not
  persisted. It draws Jolt collision shapes as depth-tested wireframes in the display
  pass, with Jolt's sleep colors (static grey, kinematic green, active dynamic yellow,
  sleeping red) and velocity arrows. It reflects bodies in the shared physics world,
  not rendered meshes. Suspended or removed bodies are absent. Text and contact
  diagnostics are not drawn. The None backend draws nothing. When disabled, the
  bridge does not collect geometry or create rendering resources.
- Characters collide with each other only through their 90%-size inner bodies, and the
  water hook reports depth without applying buoyancy. See
  [Character controller](#character-controller).
