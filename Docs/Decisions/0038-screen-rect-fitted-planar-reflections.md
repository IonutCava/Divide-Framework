# 0038 · Screen-rect fitted planar reflections

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Planar reflectors such as water and mirrors render a mirrored view into a [fixed slot](../../Source/Platform/Video/GFXDevice.cpp), and the reflecting surface samples that slot at its own screen position. Every reflector drew the whole mirrored view and filled the whole slot, whatever part of the screen it covered. A small mirror cost as much as water across the screen, and its pass culled against the whole mirrored frustum.

## Decision

Planar reflection and refraction targets stay in screen space. They keep the render aspect ratio, and the texel at a screen position holds what the reflector shows there.

Each reflector renders only the rectangle of the target that its face covers on screen. [PlanarReflector](../../Source/Rendering/RenderPass/PlanarReflector.cpp) projects the face, the local +Y face of the node's bounds, into the view and clips it at the eye. It pads the result by how far the surface samples from its own pixel, for distortion, by the blur radius and by a texel or two for filtering, and snaps it to texels. The pass camera's projection is [cropped](../../Source/Rendering/Camera/Headers/Camera.h) to that rectangle, and the pass draws through a [render area](../../Source/Managers/Headers/RenderPassManager.h) covering the same texels. A reflector whose face is off screen renders nothing.

A cropped camera records its crop in its snapshot. Code that maps clip space to target texels without drawing, such as Hi-Z occlusion culling, maps through the full view. Clears still cover the whole target, so texels outside the rectangle hold the clear colour rather than an older view. Reflecting surfaces keep sampling at their own screen position.

The targets hold a single mip level. Water and mirrors sample the base level only, so a capture builds no mip chain. A reader that needs lower levels must add the chain and mip sampling together.

Planned: where the slot holds fewer texels than the screen, give small reflectors more texels than the slot's screen density, up to one per screen pixel. Reflecting surfaces would then need a per-reflector texture-coordinate transform.

## Consequences

Cost follows coverage. The pass culls against the cropped frustum and shades only covered texels. The blur still processes the whole target. Water that reaches the horizon still covers most of the screen.

Slot memory does not change: every slot still holds a whole screen at the configured resolution.

A surface that samples further from its own pixel than its margin reads the clear colour. Inside a render area the fragment position is relative to the target, not the area. Helpers that divide it by the viewport size, such as `SampleScreenTexture` in [utility.frag](../../Assets/Shaders/glsl/fragmentatoms/utility.frag), are wrong there, so shaders drawn in a reflection pass must not use them.
