# 0080 · Water in the navigation bake

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

The navigation bake reads solid geometry, and an agent can stand on whatever has room above it. A water surface is not solid. Treated as geometry it is a ceiling: it closes the shallows and leaves the bed under deep water walkable.

## Decision

Water is a volume in the [bake](../../Source/AI/PathFinding/NavMeshes/NavMeshLoader.cpp), the same world-space box the engine uses to tell whether a point is under water. Ground in that volume deeper than the wading depth is left out of the mesh. The wading depth is a navigation setting beside the other agent settings, and it defaults to a fraction of the agent's height.

Leave the ground out instead of giving it a flag. Each path filter, crowd and random point search would otherwise have to exclude that flag, and the unused polygons would cost memory and file space.

A water node that asks for its full geometry still adds its surface as swimmable polygons. Crowds use those, so that option is for scenes whose agents swim.

## Consequences

- The wading depth holds for every agent of a mesh. Changing it bakes the mesh again.
- Agents keep their radius from deep ground, as they do from walls and ledges. A strip between two deep areas is closed when it is narrower than an agent.
- The bake measures depth in whole cells. Ground at the wading depth is always kept, and ground up to one cell height deeper can be kept too.
- Water that is set to be ignored by navigation blocks nothing.
- The box is axis aligned, so rotated water also blocks deep ground in the corners around it.
