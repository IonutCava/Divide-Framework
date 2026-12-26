# 0033 · Material debug views in dedicated programs

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The material debug views (albedo, lighting, IBL, shadow and cluster views, and others) need the material's inputs, which each material shader computes in its own way. They used to sit behind a run-time switch inside every lit display program. Several views repeat the light loop, image-based lighting and shadow lookups, so every lit display program carried that code twice. It more than doubled the driver compile time of the most expensive pipelines, and every frame paid for the branch. Recompiling the display programs with the views when one is selected removes the cost. It also destroys the normal programs, so geometry vanishes until every program is rebuilt, and switching back pays the same again.

## Decision

Compile the views only into separate debug programs. A debug program is the material's display colour program built with the views included. Each material builds its debug programs the first time a view is selected that the material shaders draw. Views drawn by post-processing need none. The main programs stay loaded and never contain the views. A pass keeps drawing with its main program until its debug program is ready, then switches. Clearing the view switches back without a rebuild. Depth passes and stages other than the main display stage never use debug programs. A smoke run that starts in a view waits for the debug programs: it captures no frame in which a debug program it draws is still building, and it fails when one fails to build.

A view can also belong to one material. That material alone then draws with its debug programs, and a view chosen for the whole scene wins over it. It is a tool rather than a material setting, so scenes and clones do not keep it. Its pixels carry a negative alpha in the screen target. Exposure ignores marked pixels, and volumetric scattering, depth of field, motion blur, bloom and tone mapping leave them alone, so the view shows raw values while the rest of the picture keeps its normal look. Bloom still spreads a view's bright colours to the pixels around it.

## Consequences

Normal rendering never compiles or branches on the views. The first selection of a view after a cold start pays the debug programs' compile time once. Until each debug program is ready its pass shows the normal lit colour, and tone mapping is already off for the view. Debug programs stay loaded until their material unloads, so later switches cost only a pipeline bind. A new view must be added to the shared debug fragment code and, when post-processing draws it, to the list that excludes it from debug programs. A new effect on the picture must skip marked pixels and keep their alpha. Blended and alpha-to-coverage draws need their real alpha, so their debug colours are tone mapped with the picture unless the view is on for the whole scene. Order-independent transparency keeps the mark of what is behind it, so glass or smoke in front of a marked pixel is not tone mapped there. See [Material](../../Source/Geometry/Material/Material.cpp), [debug.frag](../../Assets/Shaders/glsl/fragmentatoms/debug.frag) and the [material readiness tests](../../Source/UnitTests/Test-Engine/MaterialReadinessTests.cpp).
