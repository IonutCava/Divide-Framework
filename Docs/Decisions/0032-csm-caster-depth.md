# 0032 · Unfiltered caster depth for directional shadows

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Directional [cascades](../../Source/Rendering/Lighting/ShadowMapping/CascadedShadowMapsGenerator.cpp) store blurred depth moments. The Chebyshev bound cannot tell a lit surface just in front of the receiver from the receiver itself. A floor behind a wall thinner than the blur therefore receives light from the floor on the far side, which sits on the same plane. No weighting of the blur removes this without darkening lit creases. Wider moment formats raise memory without separating depths that close.

## Decision

Keep each cascade texel's unfiltered depth in a 16-bit unorm channel beside the moments. The blur writes it, so static caching and MSAA need no extra copies. At lookup, gather the 2×2 depths around the receiver and test each against the receiver's plane. When more than half of that footprint lies in front of the plane, bound the moments' visibility towards shadow. Keep the lookup free of data-dependent branches, because alpha-tested passes pay heavily for divergent exits. Fade the bound out once the pixel footprint or the soft-shadow penumbra exceeds one texel, so mip filtering and wide penumbrae stay with the moments. Skip it when the cascade blur is disabled.

Move the lookup along the receiver's normal by the sine of the light's incidence, in texels of its cascade. The caster depths take the whole offset and the moments three quarters of it. A texel stores one depth for a patch of terrain or a rounded edge. In the coarse far cascades such a surface otherwise shades itself in scraps that jump whenever the light takes a step. The normal is the face's own, on the side towards the light. A steep triangle of a one-sided surface can lean away from a light that its smooth shading still faces. The shadow pass culls it, so it takes the side its shading normal points to. The other side lies inside the surface. Double-sided materials and materials with transparency never do this. The shadow pass draws a double-sided surface from behind as well, and a leaf card can be two one-sided sheets back to back. In both cases the outer side would move the lookup behind the depth of the surface itself. A closed one-sided model with transparency gains nothing from this rule and can still shade itself on such steep triangles.

## Consequences

The channel costs 2 bytes per texel for every directional layer, and the same again for the blur scratch layers. 16-bit unorm resolves a few millimetres over a near cascade's depth range, and the tolerance scales with each cascade's depth range, so far cascades separate surfaces more coarsely. Half floats lose centimetres near the far plane, so they suit neither the channel nor the moments. The offset pulls a shadow's outline in by up to a texel as the light sees it. Under a low sun that covers several texels of flat ground, so shadows in the far cascades get shorter and small casters can lose theirs. A smaller share for the moments keeps more of them but lets steep slopes shade themselves again. Umbra-side softening is limited to about one texel where the penumbra is narrower. The lit side of an edge keeps its blur. A receiver within a texel of a coplanar lit surface remains ambiguous and keeps the moments' answer. Receiver planes come from screen-space position derivatives, so the bound is approximate where a pixel quad spans a crease, and receivers nearly edge-on to the light keep the moments' answer. See the [shadow lookup](../../Assets/Shaders/glsl/fragmentatoms/shadowMapping.frag) and the [lighting tests](../../Source/UnitTests/Test-Engine/LightingTests.cpp).
