# Physics

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Entry points and ownership

- `Source/Physics/Headers/PXDevice.h` and `Source/Physics/PXDevice.cpp`: the physics
  device facade. It is a `PhysicsAPIWrapper` plus a `FrameListener`, selects a backend
  (`Jolt` or `None`) from `apiID`, and forwards every call to the backend. Owns the
  backend instance.
- `Source/Physics/Headers/PhysicsAPIWrapper.h`: the backend-neutral interface
  (`initPhysicsAPI`, `closePhysicsAPI`, per-frame step, `createRigidActor`,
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
- `Source/Core/Kernel.cpp` (line 767) selects `PXDevice::PhysicsAPI::Jolt`.

## Current state

The Jolt backend now simulates: primitives get real bodies, and flipping a body
to dynamic makes it fall under gravity.

- `PhysicsJolt::initPhysicsAPI` creates the `JPH::PhysicsSystem`, the job-system thread
  pool, and the temporary allocator, registers two object layers (`NON_MOVING`,
  `MOVING`) with their pair/broad-phase filters, and sets explicit gravity
  (`(0, -9.81, 0)`, Y-up). Contact/activation listeners are registered but inert.
- `PXDevice::initPhysicsAPI` initialises the fixed time step via `updateTimeStep`;
  without this the accumulated-time gate in `PhysicsAPIWrapper::frameStarted` never
  steps the simulation.
- `PhysicsAPIWrapper::frameStarted` accumulates game time and runs one fixed step per
  whole `1 / simulationFrameRate` accumulated (`ConsumeFixedSteps`), at most
  `g_maxPhysicsStepsPerFrame` (4) per frame. Beyond the cap the backlog is dropped, so
  below that rate the simulation runs slower than real time instead of spiralling. Each
  step simulates `timeStep * simSpeed`; a speed of 0 pauses the simulation.
  `PhysicsJolt::frameStartedInternal` uses one collision step per 1/60 s of the step.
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
  step rather than every step. Terrain, water, and mesh nodes get no body yet.
- `PhysicsAssetJolt::physicsCollisionGroup` switches bodies between static and dynamic
  via `SetObjectLayer` + `SetMotionType`. Dynamic bodies use
  `EMotionQuality::LinearCast` (continuous collision), so fast small bodies do not tunnel
  through thin colliders such as quads (0.01 half-extent boxes); kinematic bodies use
  `Discrete`. Kinematic is mapped; ragdoll and vehicle are simulated as plain dynamic
  bodies for now. A body is in the world unless its group is `GROUP_IGNORE` or its node
  is too small for a collider (`CreateShapeForNode` returns null, e.g. a sphere scaled
  to almost nothing); otherwise it is removed (`RemoveBody`, kept created) so nothing
  collides with it. Removal, including when the asset is destroyed, wakes the moving
  bodies around the old bounds, since they lost their support. Before a body rejoins,
  its shape and pose are refreshed from the node's pending world transform, because
  sync skips bodies outside the world.
- `RigidBodyComponent` registers a Collision Group dropdown (default Static, read-only
  for terrain). The field is a `UINT` dropdown, so the group is saved with the scene
  XML. The setter only records the group; the body is not touched until frame start.
- `RigidBodySystem::OnFrameStart` creates bodies only for nodes the backend accepts
  (`PhysicsAPIWrapper::supportsRigidActor`), so unsupported nodes are not retried every
  frame. For nodes that already have a body it first calls
  `PhysicsAsset::syncFromSceneNode`, then applies a changed collision group. Sync reads
  one pending world transform snapshot per body (`PendingWorldTransform`; the resolved
  world transform can be a frame behind at frame start) and uses it for shape and pose:
  - A changed world scale, or changed local bounds of the primitive (e.g. a new sphere
    radius), rebuilds the shape (`SetShape`, mass properties updated) for any motion
    type; write-back never changes scale, so this only follows node edits.
  - Static and kinematic bodies follow the node's world position and orientation
    (`SetPositionAndRotation`, only when the pose changed since the last push; the pose
    cache is invalidated while the simulation owns the body). Jolt does not wake bodies
    sleeping on a static body that moves or changes shape, so after either change
    `ActivateBodiesInAABox` wakes the moving bodies around the old and new bounds
    (padded by 5 cm for resting contacts). Moving kinematic bodies wake what they touch
    on their own.
  - Dynamic bodies are owned by the simulation, but a node edit still wins: when the
    node's pending world pose and the body pose disagree (`IsSamePose`, 1 mm / ~0.5°),
    the body is teleported to the node and woken. Write-back keeps awake bodies in
    agreement, so this fires only for editor moves or a moved scene parent, including
    for sleeping bodies that write-back never visits. Velocity is kept.
  - Switching to dynamic pushes the node's pending world pose before `SetMotionType`, so
    the body starts where the node is even on the frame it was created.
- The `SceneGraph` frame listener (call order 1) runs before `PXDevice` (order 2), so
  these changes land before the frame's physics step, and write-back runs after
  `ECS::OnFrameEnd`.
- `PhysicsJolt::frameEndedInternal` writes dynamic body transforms back into the owning
  node's `TransformComponent`, only on frames that ran at least one step:
  - It covers the bodies active now plus those active last frame, so a body that fell
    asleep during the step still gets its final pose.
  - Bodies are processed parents first (scene-graph depth), so a child converts against
    its parent's already written-back pose.
  - A scene edit made after this frame's sync wins: if the node's pending local
    transform changed, or its parent's pending world transform changed without a
    simulated ancestor, the body is skipped and the next sync moves it to the edit.
  It converts the body's world pose to the node's
  local space against the parent's pending world transform (the same one
  `syncFromSceneNode` composes next frame) with
  `TryReparentTransform(bodyWorld, nullptr, &parentWorld, ...)`, the
  inverse of `ComposeWorldTransform` (`Source/ECS/Systems/Headers/TransformHierarchy.h`),
  so both rotation modes are honoured. Only position and rotation are written. A
  Jolt-specific `PhysicsAssetJolt` (defined in `Jolt.cpp`) holds the `BodyID` and is
  found through the body's user data.
- The `RIGID_BODY` component bit is set on primitives (`BOX_3D`, `SPHERE_3D`,
  `QUAD_3D`), terrain and water in `Source/Scenes/Scene.cpp`, on every submesh in
  `Mesh::addSubMeshNode` (`Source/Geometry/Shapes/Mesh.cpp`), and on WarScene units.
  Nodes the backend does not support keep the component but get no body.

## Design decisions

These record the agreed direction; the first increment is implemented and the rest is
planned.

- **Per-scene physics settings.** Gravity and other simulation settings (time step,
  body/pair/contact capacities, solver iterations) are per-scene configuration read
  from the scene's XML description, not hard-coded in `initPhysicsAPI`. They flow
  through `Scene::load` / `initPhysicsScene(Scene&)` into the Jolt backend, which
  applies `SetGravity` per scene. The engine is Y-up (`MathVectors.h`, `WORLD_Y_AXIS`),
  so gravity points along `-Y`.
- **Default static.** Every node that should collide starts as a static rigid body.
  Static bodies use `EMotionType::Static` and the `NON_MOVING` object layer; changing a
  body to dynamic (below) flips it to `EMotionType::Dynamic` on the `MOVING` layer so it
  falls under gravity.
- **Collision shape selection.** Shape is derived from the node: primitives use
  `BoxShape`/`SphereShape`; meshes use a convex hull by default with an optional
  triangle `MeshShape` for specific nodes (an editor toggle); terrain uses Jolt's
  `HeightFieldShape` with height data plumbed in.
- **Terrain is static and read-only.** The terrain node's collision-group option is
  `_readOnly` in the editor, and its body is always static.
- **Instanced vegetation.** Trees are instanced, so per-node `RigidBodyComponent`s do
  not apply. Collision against vegetation requires a dedicated instanced-collider
  system that emits static bodies (or an equivalent batched representation) for
  instances.
- **Kinematic / ragdoll / vehicle, and a character controller.** Kinematic, ragdoll,
  and vehicle bodies are wanted but deferred: ragdoll and vehicle are simulated as
  plain dynamic bodies for now, kinematic maps to `EMotionType::Kinematic` and follows
  the node pose by teleporting. The body/layer design keeps room for a Jolt character controller.

## Remaining work

- Mesh and other 3D object nodes: convex-hull (or opt-in `MeshShape`) colliders plus
  the `ComponentType::RIGID_BODY` masks in `Scene.cpp`, so every appropriate node gets
  a body.
- Terrain: `HeightFieldShape` with height data plumbed in, replacing the current
  no-body fallback.
- Water: a suitable collider (currently returns no body).
- Per-scene physics settings (gravity, capacities) read from the scene XML instead of
  the explicit default.
- Instanced vegetation colliders (a dedicated system).
- Kinematic body driving, ragdoll, vehicle, and a Jolt character controller.
- `intersect` ray casts through the Jolt broad phase (still a stub).

## Invariants

- Keep the backend boundary generic. The wrapper interface exposes only what both
  backends implement; Jolt-specific types stay inside `Source/Physics/Jolt/`.
- Physics owns its per-frame step. Scene code requests changes (add/remove body, change
  group, move or scale a node) rather than mutating the world mid-step; the change is
  applied in `RigidBodySystem::OnFrameStart`, before the step, mirroring the
  [scene-loading frame phases](scene-loading.md#frame-phases).
- Write-back must not change a node's scale: `syncFromSceneNode` treats any scale
  change as a node edit and rebuilds the shape.
- Static bodies stay on `NON_MOVING`; only moving bodies live on `MOVING`, and the pair
  filter already prevents static-static contacts.
- The fixed time step must stay initialised (`updateTimeStep` after `initPhysicsAPI`),
  otherwise the accumulated-time gate never steps the simulation. The gate uses the
  real step length; `simSpeed` only scales the simulated time per step.
- The Jolt body user data is a raw `PhysicsAssetJolt*`. Assets must not outlive the
  physics system; `PXDevice` owns both and outlives scene assets.
- Terrain and instanced vegetation must never become dynamic.

## Safe-change guidance

- When adding a body shape, reuse `BoundsComponent` and the node `SceneNodeType` rather
  than reaching into rendering geometry directly.
- When changing gravity or body capacities, route the value through the scene XML
  settings so it stays per-scene and serializable.
- Preserve the object-layer mapping (`PhysicsGroup` → `NON_MOVING`/`MOVING`) unless a
  new layer is introduced deliberately; adding a layer means updating all three filter
  tables and the broad-phase mapping.

## Known limitations / open items

- Bodies exist for primitives only; mesh convex hulls, terrain height fields, and water
  colliders are pending (see [Remaining work](#remaining-work)).
- Kinematic, ragdoll, and vehicle motion are deferred: ragdoll and vehicle simulate as
  plain dynamic bodies, and kinematic bodies are teleported to the node pose
  (`SetPositionAndRotation`) rather than moved with `MoveKinematic`, so they impart no
  velocity to bodies they push.
- Every body composes its node's pending world transform each frame (a walk up the
  hierarchy) and reads its primitive's local bounds; cost grows with body count and
  hierarchy depth.
- A scene edit to a child of a simulated body, made mid-frame while that ancestor is
  also written back, cannot be told apart from the ancestor's motion and is not
  detected as an edit.
- Write-back reads body user data at frame end. This is safe only while scene unloads
  finish on the calling thread (`Project::switchSceneInternal` runs its load/unload
  task `REALTIME`, and threaded scene load is disabled).
- The terrain group is read-only only in the editor. Code and XML can still set a
  non-static group (deliberately, for experiments); `RigidBodyComponent` logs a warning
  when they do.
- Body capacities (1024 bodies/pairs) are hard-coded until per-scene settings land.
- A Jolt character controller is anticipated but not designed in.
