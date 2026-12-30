# 0065 · Depth pass for alpha-tested geometry

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Foliage is many overlapping cards with holes in them. It used to test its cutout and write depth in the same pass that lit it, so the GPU could not reject hidden fragments early, and one pixel was lit once for every card behind it. That made foliage the largest cost of a forest view.

## Decision

- **Depth first, in the display stage only.** Alpha-tested geometry draws [depth alone](../../Source/Rendering/RenderPass/RenderPassExecutor.cpp), then colour with an equal depth test and early fragment tests. Only visible samples are lit. Reflections, refractions, probes and previews keep the single pass, because their foliage is too sparse to repay a second one.
- **The depth pass owns the cutout.** For a material that has one, the alpha test, the distance fade and alpha-to-coverage happen [there](../../Assets/Shaders/glsl/fragmentatoms/alphaTestDepth.frag) and nowhere else in that stage. Other alpha-tested materials and stages cut out in their colour pass.
- **It stays out of the opaque pre-pass.** It runs after occlusion culling, ambient occlusion and screen-space reflections, which keep reading opaque depth. Foliage therefore neither culls other objects nor receives or casts ambient occlusion, as before.

## Consequences

Alpha-tested vertices are processed twice. A scene with little foliage overlap gains little, and one without alpha-tested geometry skips the pass.

An alpha-tested colour shader must reproduce its depth pass's position exactly and must not discard fragments. One that changes depth or discards on its own, such as a parallax silhouette, must do the same in its depth pass.

The equal test cannot tell two triangles at the same depth apart, and the colour pass has no cutout to fall back on. Where two cutout triangles share a plane but not their texture coordinates, the empty part of one can paint over the other. Foliage must therefore not stack cards in one plane. Doubled leaf faces with the same texture coordinates are safe.
