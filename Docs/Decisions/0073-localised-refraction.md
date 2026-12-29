# 0073 · Localised refraction

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Heat haze is adopted. Refractive glass is planned.

## Context

Hot air and thick glass bend what is seen through them. Rendering the scene again for every such object, or tracing rays through it, costs far more than either effect deserves. The finished picture already holds most of what they need.

## Decision

Bend the picture that is already on screen. Never add a scene pass for it.

- **Haze is a placed volume.** A [component](../../Source/ECS/Components/Headers/HeatHazeComponent.h) puts a box or sphere on any node, so haze can stand over a fire or be carried around. Emitters don't own it.
- **One full-screen pass draws every visible volume.** It reads a linear copy of the scene depth. If depth of field has not made that copy, haze makes it in a second pass. With no volume in view neither runs for haze. No extra render target is needed. Distant volumes fade out before they stop being drawn.
- **Only the background bends.** The [shader](../../Assets/Shaders/glsl/heatHaze.glsl) never takes colour from in front of a volume. The first metre of air stays still, so things held close do too. [View-attached nodes](0055-view-attached-nodes.md) have no rule of their own: their depth reads as at most about twice the near plane distance, which keeps them inside that metre while the near plane is below about 0.4 m. A surface inside a volume bends by the hot air in front of it.
- **Outlines and editor drawing stay still.** They [mark their pixels](../../Assets/Shaders/glsl/common/overlayAlpha.cmn) with a scene colour alpha above 1. New drawing of that kind should do the same.
- **Planned: glass uses the same idea.** Imported glTF glass will read a blurred copy of the picture behind it instead of the plain background it shows today. Rays and exact light paths stay out of scope.

## Consequences

Only things on screen can appear in the bent picture, so the effect fades out near the screen edges. Mirrors and probes show no haze. Screen-space reflections reuse the previous picture, so they can show it. Transparent surfaces write no depth, so haze behind one also bends the surface. The pass works on the whole screen even for a small volume, which keeps it simple and its cost predictable.
