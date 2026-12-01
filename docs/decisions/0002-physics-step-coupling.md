# 0002: Physics step coupling

Status: implemented.

## Context

AGENTS.md requires game state to advance in the Kernel fixed simulation step
(`FIXED_UPDATE_RATE_US` in `Source/Core/Headers/LoopTimingData.h`, driven by
`Source/Core/Kernel.cpp`). The first Jolt integration stepped physics from
`PXDevice` as a `FrameListener` on `FRAME_EVENT_STARTED`, feeding one frozen
game delta per present into a separate 60 Hz accumulator. That made simulation
pace track presents rather than Kernel catch-up, and conflicted with the fixed-step
rule.

## Decision

- Physics steps once per Kernel fixed tick, inside
  `while (accumulator >= FIXED_UPDATE_RATE_US)`. `Scene::updateSceneState` calls
  `SceneGraph::tickPhysics(gameTickUS)` after `updateSceneStateInternal` (game logic)
  and before `SceneGraph::sceneUpdate` (the ECS update).
- Call path: `SceneGraph::tickPhysics` → `RigidBodySystem::syncExistingBodies` →
  `PXDevice::fixedUpdate(gameTickUS)` (step, then write-back). The same tick's
  `TransformSystem` and `BoundsSystem` passes resolve written-back transforms, their
  children, and their bounds, so render and culling see one consistent pose. Render
  interpolation (`GFXDevice::FrameInterpolationFactor`) blends the last two ticks.
- Each tick runs `PhysicsSystem::Update(dt, collisionSteps)` with
  `dt = SimulatedTickSeconds(gameTickUS, simSpeed)` (`FIXED_UPDATE_RATE_US` scaled by
  `simSpeed`) and `collisionSteps = CollisionStepsFor(dt, collisionStepsPerSecond)`, which keeps each sub-step at
  or under 1 / the active scene's `collisionStepsPerSecond` (default
  `Config::Physics::DEFAULT_COLLISION_STEPS_PER_SECOND`, two sub-steps at speed 1).
- Body create, collision-group apply, collider rebuilds and world add/remove
  (`PhysicsAsset::syncShapeFromSceneNode`) stay on `RigidBodySystem::OnFrameStart`
  (frame start only), keeping structural changes out of the scene update. Per-tick
  work is the pose sync (`PhysicsAsset::syncPoseFromSceneNode`), the step, and
  write-back.
- When `freezeGameTime` is set (game tick 0) or `simSpeed` is 0, the tick still syncs
  bodies to their nodes but skips the step and write-back. Editor moves made while
  paused therefore reach the colliders. Scenes with no `RigidBodyComponent`
  skip the tick entirely.
- An editor step (paused, `Editor::stepQueue` above 0) unpauses game time for one
  present. The Kernel sets the accumulator to exactly one tick for that present, so
  every step runs one physics tick regardless of frame rate, and renders that present
  with an interpolation factor of 1 so the stepped pose shows immediately.
- Catch-up is Kernel `MAX_FRAME_SKIP` (4): physics is tied to real time through the
  app accumulator, not "always two steps per present."
- The present-owned physics accumulator and the unused simulation frame-rate
  parameter of `initPhysicsAPI` / `updateTimeStep` are removed. `PXDevice` stays a
  `FrameListener` only to emit perf metrics at present end.

## Consequences

- Smoke and editor pause continue to gate via `freezeGameTime` / `simSpeed`.
- Hitch catch-up can run up to four Kernel physics ticks per present. Perf mode
  `stepMS` / `syncMS` / `writeBackMS` sum the ticks of each present
  (`PhysicsPhaseTimer`); `max` is the worst present.
- The collision sub-step rate is per-scene XML (`physics.collisionStepsPerSecond`), applied
  on scene activation; the Kernel tick stays fixed.
- Collider debug draw (Jolt `DebugRenderer`) is a separate follow-up and does not
  depend on this coupling.
