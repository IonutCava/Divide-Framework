# 0066 · Screen-space sun shadows

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

A cascade texel covers several centimetres of ground at best, and the cascades' filter widens that. Shadows between grass blades and under stones, logs and undergrowth are smaller than this, so small objects look pasted onto the ground. The display depth buffer does hold that detail, but alpha-tested foliage used to reach it only while it was being lit, too late for anything that lighting reads.

## Decision

- **March the depth buffer before lighting.** A [full-screen pass](../../Assets/Shaders/glsl/screenSpaceShadows.glsl) walks a short ray from each visible surface towards the sun and stores the light that arrives. Lighting takes the darker of this mask and the cascades, so an occluder both of them see counts once. The mask dims only the sun's direct light, never the finished colour.
- **Give alpha-tested geometry a depth pass of its own in the display stage.** It runs after occlusion culling, ambient occlusion and reflections, which keep reading opaque depth alone. The colour pass that follows then tests for equal depth and shades only visible samples.
- **Reuse the ambient occlusion target.** The mask is its second channel. That adds no descriptor slot, because the last per-frame slot belongs to cloud shadows. Either effect can run without the other, and each leaves the other's channel lit.
- **One light, main view only.** The mask belongs to the first visible directional light that casts shadows. Without one, as at night, the pass does not run. Every split-screen view marches its own depth. Reflections, blended surfaces and previews use the cascades alone, because the mask describes a different view or a different surface.
- **Scenes choose the look and the engine settings choose the cost.** A scene may override the strength and the reach. Sample count, thickness and fade distance stay [engine-wide](../../Source/Rendering/PostFX/Headers/ScreenSpaceShadowSettings.h).

## Consequences

The depth buffer knows only front faces, so every occluder gets one assumed thickness. An occluder outside the screen or hidden behind something casts no contact shadow. The effect fades out towards the screen edges, with distance and along the reach, so these gaps do not show as hard lines.

Coverage is decided in the depth pass. An alpha-tested colour shader must therefore reproduce its depth pass's position exactly and must not discard fragments itself.

The ray march follows McGuire and Mara, "Efficient GPU Screen-Space Ray Tracing" (JCGT, 2014). Its jitter is interleaved gradient noise (Jimenez, SIGGRAPH 2014 course on real-time rendering).
