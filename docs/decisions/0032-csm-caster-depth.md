# 0032 · Unfiltered caster depth for directional shadows

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Directional [cascades](../../Source/Rendering/Lighting/ShadowMapping/CascadedShadowMapsGenerator.cpp) store blurred depth moments. The Chebyshev bound cannot tell a lit surface just in front of the receiver from the receiver itself. A floor behind a wall thinner than the blur therefore receives light from the floor on the far side, which sits on the same plane. No weighting of the blur removes this without darkening lit creases. Wider moment formats raise memory without separating depths that close.

## Decision

Keep each cascade texel's unfiltered depth in a 16-bit unorm channel beside the moments. The blur writes it, so static caching and MSAA need no extra copies. At lookup, gather the 2×2 depths around the receiver and test each against the receiver's plane. When more than half of that footprint lies in front of the plane, bound the moments' visibility towards shadow. Offset the lookup along the receiver's normal by up to one texel for grazing light, so a convex silhouette does not shadow itself through its own rim texels. Keep the lookup free of data-dependent branches, because alpha-tested passes pay heavily for divergent exits. Fade the bound out once the pixel footprint or the soft-shadow penumbra exceeds one texel, so mip filtering and wide penumbrae stay with the moments. Skip it when the cascade blur is disabled.

## Consequences

The channel costs 2 bytes per texel for every directional layer, and the same again for the blur scratch layers. 16-bit unorm resolves a few millimetres over a near cascade's depth range, and the tolerance scales with each cascade's depth range, so far cascades separate surfaces more coarsely. Half floats lose centimetres near the far plane, so they suit neither the channel nor the moments. Umbra-side softening is limited to about one texel where the penumbra is narrower. The lit side of an edge keeps its blur. A receiver within a texel of a coplanar lit surface remains ambiguous and keeps the moments' answer. Receiver planes come from screen-space position derivatives, so the bound is approximate where a pixel quad spans a crease, and receivers nearly edge-on to the light keep the moments' answer. See the [shadow lookup](../../assets/shaders/glsl/fragmentatoms/shadowMapping.frag) and the [lighting tests](../../Source/UnitTests/Test-Engine/LightingTests.cpp).
