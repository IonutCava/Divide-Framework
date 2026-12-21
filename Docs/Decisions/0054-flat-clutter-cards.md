# 0054 · Flat clutter cards

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

Every grass clump draws the same mesh: a handful of upright cards crossed at different angles, bent by the wind and
the camera push. Clutter cards reuse it, which suits plants. Ground litter such as fallen leaves and twigs lies flat:
drawn upright, it reads as a strip seen from eye level and collapses into dark streaks seen from above. The terrain
has no layer for scattered objects, and a separate mesh or instance stream for litter would duplicate the clutter
cards' placement, culling and texture arrays.

## Decision

A clutter card can declare that it lies flat. A flat card is its upright card laid down on the ground: it keeps the
card's width, its length is the card's height, and it is centred on the clump's root. It follows the ground's normal
under the root with the clump's random spin, and takes none of the placement's lean, so it never stands off the
ground. Grass billboards stay upright: grass that lies flat is not something a terrain needs, and a `flat` on one is
reported and ignored.

The vegetation owns the policy. It tells the grass shaders which billboard layers are flat as a compile-time layer
mask. Terrains without flat cards compile the flat path out, and upright cards take the path they took before, so they
render unchanged. Per-vertex and per-instance data do not grow. A flat clump draws only the first card of the shared
clump mesh, laid flat in the vertex shader, and collapses the others. The first card is the one every level of detail
draws, so the quad keeps its size at any distance.

Flat cards do not move. Wind, the view lean and the camera push leave them alone, and gusts do not lighten them. They
have no root to fade into the ground and pass no light through to the viewer, because the ground lies behind them.
Their normal map tilts them along both of the card's axes, where an upright card's tilts only across it, and their
sheen lies evenly across them instead of growing towards a tip. They write depth like other grass and, like all
grass, cast no shadows. A flat card is lifted a little along the ground's normal, more with distance, so it does not
fight the terrain where the terrain's tessellation coarsens. The lift stops at 10 cm, so a card never shows floating.

Flat cards change where a clump points, so they change the grass placement caches' name. Terrains without flat cards
keep the name they had. The grass bounds and the cull radius grow to hold a flat card's corners.

## Consequences

A flat card needs art made for it: a texture seen from above that fills the card, since the card no longer has a root
edge. On uneven ground a flat card can sink at one corner or float at another, so flat cards suit small items and
gentle ground. The shared clump mesh must keep its first card along the clump's x axis and every other card off it;
the vegetation asserts this where it builds the mesh. Flat cards still pay for the vertices of the collapsed cards.

See the [clutter descriptor](../../Source/Environment/Terrain/Headers/TerrainDescriptor.h),
[vegetation descriptor](../../Source/Environment/Vegetation/Headers/VegetationDescriptor.h), the
[grass shader](../../Assets/Shaders/glsl/grass.glsl) and the [tests](../../Source/UnitTests/Test-Engine/TerrainTests.cpp).
