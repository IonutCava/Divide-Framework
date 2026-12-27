# 0026 · Cached directional shadow coverage

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Static shadow depths and moments share a texel grid with dynamic casters and receivers. A small absolute change in an orthographic matrix can shift a distant receiver by many texels or change its depth comparison.

## Decision

Keep the coverage radius of each [cascade](../../Source/Rendering/Lighting/ShadowMapping/CascadedShadowMapsGenerator.cpp) while it contains the slice and the loss of texel density stays bounded. Expand immediately when required and allow room for continued growth. Snap the centre using this radius. Reuse a static base only when the complete world-to-clip transform matches exactly. Use the same camera for both caster passes and the receiver transform.

Turn the texel grid about the last centre of the cascade when the light direction changes, not about the world origin. Keep one such [anchor](../../Source/Rendering/Lighting/Headers/CascadeGridAnchor.h) per light, view and cascade, and never move it under a still light.

## Consequences

Small zooms can retain the same grid at the cost of slightly lower texel density. Align centre steps to the padded map so moving one cell preserves texel alignment at mip levels with at least one texel per cell. Coarser levels can still shift. Under a moving light the texels at a receiver shift by its distance to the anchor times the angle, whatever its distance to the world origin. Crossing a coverage boundary or changing depth can require a redraw even when individual matrix entries barely change. See the [lighting tests](../../Source/UnitTests/Test-Engine/LightingTests.cpp).
