# 0002 · Physics step coupling

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

A second physics clock tied to presentation let game logic and collisions disagree after a hitch or an editor step.

## Decision

Use the [Kernel](../../Source/Core/Kernel.cpp) fixed tick for both. Keep collision substeps independent of display rate. A paused edit may move a collider without advancing simulation. A single editor step advances exactly one tick. A scene may let ticks come slightly more or less often, to fall in step with another machine. That never changes what one tick simulates. Reserve structural changes for frame boundaries.

## Consequences

Catch-up frames can cost several physics steps. A shared [Jolt world](../../Source/Physics/Jolt/Jolt.cpp) needs global capacity limits. Apply [scene-specific gravity and solver settings](../../Source/Physics/Headers/PhysicsSceneSettings.h) on activation, including defaults, so retained scenes cannot inherit another scene's tuning.
