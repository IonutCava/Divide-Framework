# 0074 · Sky openness map of a terrain

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Ground under trees gets much less light from the sky than open ground. World AO works this out from the depth of large solid shapes seen from above. Leaves are cut-out cards, so trees stay out of it, and without another source the floor of a forest is as bright as a meadow in the shade.

Trees do not move, and placement already knows the crown of every tree.

## Decision

A terrain can hold one [map](../../Source/Environment/Terrain/Headers/Terrain.h) of the share of the sky light that reaches its ground. Whoever knows what covers the ground fills it once while the terrain loads. The terrain does not know what that is. Vegetation fills it from the crowns it placed, softened because sky light also comes in from the side.

The terrain and the grass read the [map](../../Assets/Shaders/glsl/common/groundLighting.cmn) and scale only their sky light with it. Direct sunlight keeps its shadow maps. Rocks, fallen wood and undergrowth are drawn as instances with no texture slot to spare, so placement stores the shade at each one's root in its instance data.

## Consequences

One small texture per terrain and one more lookup per ground pixel, whatever the number of trees. Nothing is updated per frame.

The map is as coarse as the other placement fields and holds one value for each spot, so it cannot shade the ground below a bridge differently from the top. A tree added or removed while the scene runs does not change it. Characters and buildings under trees do not read it yet.
