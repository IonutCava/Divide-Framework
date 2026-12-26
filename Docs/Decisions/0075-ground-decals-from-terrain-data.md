# 0075 · Ground decals from terrain data

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Trunks, rocks and roads meet the ground in a hard line. Leaves, twigs and gravel laid over that line hide it. A forest has tens of thousands of plants, and the [decal store](0007-clustered-decals.md) holds a few thousand decals. Placing them by hand as scene nodes would need as many nodes, and each would go stale when the vegetation's placement changes.

## Decision

A terrain descriptor lists its ground decals in one `<groundDecals>` element. Its [rules](../../Source/Environment/Terrain/Headers/GroundDecals.h) lay decals round the feet of the plant meshes they name and along the outline of what a map paints. The terrain reads the rules and knows where the ground is. Vegetation only says where its plants stand and how large they grew. It never learns that decals exist, and no code names a leaf, a species or a map.

Placement runs once while the terrain loads. Every plant and edge site draws from its own position, so the result is the same on every run and moving one plant leaves the others alone. Nothing is cached, because the rules are cheap next to the placement they follow.

The scene's decal pool takes the whole set and [streams](../../Source/Rendering/Decals/Headers/DecalScatter.h) it: only decals within their definition's fade distance of a viewer hold a slot. The pool sees positions, sizes and definitions and does not know what they lie around. A streamed set has its own limit inside the authored slots, and the nearest win when it is full. Decals that the scene places as nodes when it loads take their slots first.

A definition used this way needs a distance fade. The fade hides the moment a decal gains or loses its slot.

## Consequences

The GPU sees the same bounded number of decals however large the forest is. The full set costs some memory per decal on the terrain and again in each scene that shows it. The slots change only after a viewer has moved some distance, and streaming allocates nothing.

Rules follow the vegetation and the painted maps, so a changed map or a reseeded forest brings its decals along. Decals that must stand in one exact place, such as a puddle in a dip, remain scene nodes.

If the area round a viewer needs more than the limit, the furthest decals appear before they have faded. Lower the shares or fade distances in the data before raising the limit. A plant removed while the scene runs keeps its decals.
