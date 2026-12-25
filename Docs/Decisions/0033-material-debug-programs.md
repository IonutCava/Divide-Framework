# 0033 · Material debug views in dedicated programs

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The material debug views (albedo, lighting, IBL, shadow and cluster views, and others) need the material's inputs, which each material shader computes in its own way. They used to sit behind a run-time switch inside every lit display program. Several views repeat the light loop, image-based lighting and shadow lookups, so every lit display program carried that code twice. It more than doubled the driver compile time of the most expensive pipelines, and every frame paid for the branch. Recompiling the display programs with the views when one is selected removes the cost. It also destroys the normal programs, so geometry vanishes until every program is rebuilt, and switching back pays the same again.

## Decision

Build a dedicated program for the selected material view on demand. Use the view as a compile-time constant so the driver can discard the other views and normal lighting. Keep the main program for normal rendering, post-processing views and fallback. Depth and non-display passes never request debug programs. OpenGL submits debug links on the context thread and polls for completion where supported. Only publish a debug program after successful linking. Smoke captures wait for the requested view and fail on build errors.

## Consequences

Normal rendering never compiles or branches on the views. The first selection of a view after a cold start pays the debug programs' compile time once. Until each debug program is ready its pass shows the normal lit colour, and tone mapping is already off for the view. Retain successfully built specializations until the material rebuilds or unloads. This trades memory proportional to the views used for stable pipeline handles when switching back. A new view must be added to the shared debug fragment code and, when post-processing draws it, to the list that excludes it from debug programs. See [Material](../../Source/Geometry/Material/Material.cpp), [debug.frag](../../Assets/Shaders/glsl/fragmentatoms/debug.frag) and the [material readiness tests](../../Source/UnitTests/Test-Engine/MaterialReadinessTests.cpp).
