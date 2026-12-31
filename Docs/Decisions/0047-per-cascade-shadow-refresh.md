# 0047 · Per-cascade directional shadow refresh

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted. Extends [0026](0026-cached-directional-shadow-coverage.md).

## Context

A directional light used to redraw every cascade whenever the player camera moved or any dynamic caster moved. Cascades snap to a grid, so most camera moves leave most cascade views unchanged, and most casters overlap only one or two cascades. A static base also costs a second pass and a copy, which only pays off when a later refresh reuses it.

## Decision

Refresh each [cascade](../../Source/Rendering/Lighting/ShadowMapping/CascadedShadowMapsGenerator.cpp) for its own reasons. The [light pool](../../Source/Rendering/Lighting/LightPool.cpp) gathers them and the [refresh plan](../../Source/Rendering/Lighting/Headers/ShadowPassState.h) keeps them apart.

- A camera move asks about every cascade and forces none. A cascade is redrawn only when the view it was last drawn from has changed.
- A moved dynamic caster redraws the cascades that its bounds overlap across the light and that draw casters of its size. Its old shadow can be in any cascade whose last refresh drew a dynamic caster, so those are redrawn too.
- A caster still waiting for its shader asks again for its own cascade only.
- A static base is written to the cache only after the same base is requested twice in a row with nothing invalidating it in between. Until then the cascade draws every caster in one pass.
- A change to a static caster, or to whether a caster is static, invalidates every cached static base. A change to a dynamic caster invalidates none. World AO also draws dynamic casters, so it tracks its changes separately.

Spot and point lights keep their whole-light refresh.

## Consequences

- Cascades of one light can hold content from different frames. Anything that changes what a cascade draws must mark that cascade, or the whole light, dirty. Camera movement no longer hides a missing invalidation.
- Between redraws a cascade keeps the casters and detail levels it was last drawn with. Range and detail culling follow the player camera, so a dynamic caster that does not move can come into range on screen before its shadow appears. Static casters already behaved this way with a cached base, and now do without one.
- The reach test uses the bounds reported with the move. A caster drawn outside those bounds can miss a cascade until its next report.
- A new view pays one uncached refresh before its base is cached. Views that change on every refresh, such as camera cuts and cascades with casters animated every frame, never pay for a cache they cannot reuse.

See the [renderer tests](../../Source/UnitTests/Test-Engine/RendererTests.cpp).
