# 0027 · Offline capture timing

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Readback and PNG encoding can stall a frame. Wall-time catch-up then advances scripted scenes faster than a camera indexed by counted presents.

## Decision

For opt-in offline [smoke captures](../../Source/Core/RenderSmokeTest.cpp), use counted presents as the shared clock for simulation, camera playback and [post-processing](../../Source/Rendering/PostFX/PostFX.cpp). Otherwise readback stalls change exposure even when the scene and camera agree. Keep the [Kernel](../../Source/Core/Kernel.cpp) fixed tick and render the current pose. Keep application time real for window handling, the editor and supervision.

## Consequences

This limits recording to the simulation rate. Capture runs cannot measure performance or establish acceptance. Load-time randomness and effects driven by application time can still vary.
