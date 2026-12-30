# 0066 · Screen-space sun shadows

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

A cascade texel covers several centimetres of ground at best, and the cascades' filter widens that. Shadows between grass blades and under stones, logs and undergrowth are smaller than this, so small objects look pasted onto the ground. The display depth buffer does hold that detail.

## Decision

- **March the depth buffer before lighting.** A [full-screen pass](../../Assets/Shaders/glsl/screenSpaceShadows.glsl) walks short rays from each visible surface towards the sun and stores the light that arrives. Lighting takes the darker of this mask and the cascades, so an occluder both of them see counts once. The mask dims only the sun's direct light, never the finished colour.
- **Several rays per pixel.** They spread over a cone wider than the sun's disc. A shadow is then sharpest near its caster and softens away from it, which hides the hard outline of foliage cards. The ray count is the main cost control.
- **Rays that leave the visible side of a surface start in front of it.** The pass rebuilds the surface's direction from the depth around the pixel and tests every ray against it. Such a ray counts an occluder from its first sample on, so the shadow joins its caster. Any other ray must first pass in front of the scene before it can pass behind an occluder, so that thin cards lit from behind mostly do not shadow themselves. Rays that start in front allow for the depth that one texel spans, and on surfaces turned towards the sun every ray does, so that open ground does not shade itself under a low sun.
- **March after the [alpha-tested depth pass](0065-alpha-tested-depth-pass.md).** The depth buffer then holds foliage, which both casts and receives. Ambient occlusion and reflections run earlier and keep reading opaque depth alone.
- **Cutout surfaces receive only a share.** Foliage cards stand in for finer, light-passing geometry, so cards that cross would otherwise shade each other in hard-edged patches. They still cast in full on the ground and on solid objects. A shader whose surface blends into the ground can set a larger share there, so that its foot matches the ground's shadow.
- **Reuse the ambient occlusion target.** The mask is its second channel. That adds no descriptor slot, because the last per-frame slot belongs to cloud shadows. Either effect can run without the other, and each leaves the other's channel lit.
- **One light, main view only.** The mask belongs to the first visible directional light that casts shadows. Without one, as at night, the pass does not run. Every split-screen view marches its own depth. Reflections, blended surfaces and previews use the cascades alone, because the mask describes a different view or a different surface.
- **Held items take no part.** [View-attached nodes](0055-view-attached-nodes.md) write a reserved depth range from which no position in the world follows. They receive no contact shadow, and a ray that passes behind one learns nothing from it.
- **Scenes choose the look and the engine settings choose the cost.** A scene may override the strength and the reach. Ray and sample counts, thickness and fade distance stay [engine-wide](../../Source/Rendering/PostFX/Headers/ScreenSpaceShadowSettings.h).

## Consequences

The depth buffer knows only front faces, so every occluder gets one assumed thickness. An occluder outside the screen or hidden behind something casts no contact shadow. On surfaces that the rebuilt direction places edge-on to the sun or turned away from it, a shadow can still thin out within one sample step of its caster. The rebuilt direction is a guess where a blade is only a texel wide. The effect fades out towards the screen edges, with distance and along the reach, so these gaps do not show as hard lines.

The ray march follows McGuire and Mara, "Efficient GPU Screen-Space Ray Tracing" (JCGT, 2014). Its jitter is interleaved gradient noise (Jimenez, SIGGRAPH 2014 course on real-time rendering).
