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

- Physics steps once per Kernel fixed tick inside
  `while (accumulator >= FIXED_UPDATE_RATE_US)`, after
  `processInput` / `processTasks` / `updateSceneState`.
- Call path: `SceneGraph::tickPhysics` → `RigidBodySystem::syncExistingBodies` →
  `PXDevice::fixedUpdate(FIXED_UPDATE_RATE_US)` →
  `TransformSystem::flushPendingTransforms`.
- Each tick runs `PhysicsSystem::Update(dt, collisionSteps)` with
  `dt = FIXED_UPDATE_RATE * simSpeed` and `collisionSteps = ceil(dt * 60)`
  (two substeps at `simSpeed == 1`), then write-back, then a transform flush so
  render sees the last tick's previous→current pair via
  `GFXDevice::FrameInterpolationFactor`.
- Body create and collision-group apply stay on `RigidBodySystem::OnFrameStart`
  (frame-start only). Per-tick work is sync-only.
- When `freezeGameTime` is set, or `simSpeed` is 0, the Kernel tick skips physics
  entirely (no sync, step, or write-back).
- Catch-up is Kernel `MAX_FRAME_SKIP` (4): physics is real-time tied through the
  app accumulator, not “always two steps per present.”
- Present-owned stepping (`ConsumeFixedSteps` / `PhysicsAPIWrapper::frameStarted`
  accumulator) is removed. `gameTimeDeltaUS` remaining one FIXED per present is
  not the physics clock.

## Consequences

- Smoke and editor pause continue to gate via `freezeGameTime` / `simSpeed`.
- Hitch catch-up can run up to four Kernel physics ticks per present; PerfMode
  `stepMS` / `syncMS` / `writeBackMS` are summed per present.
- Collider debug draw (Jolt `DebugRenderer`) is a separate follow-up and does not
  depend on this coupling.
