# 0074 · Sky openness map of a terrain

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Ground under trees gets much less light from the sky than open ground. World AO works this out from the depth of large solid shapes seen from above. Leaves are cut-out cards, so trees stay out of it, and without another source the floor of a forest is as bright as a meadow in the shade.

Trees do not move, and placement already knows the crown of every tree.

## Decision

A terrain can hold one [map](../../Source/Environment/Terrain/Headers/Terrain.h) of the share of the sky light that reaches its ground. Whoever knows what covers the ground fills it once while the terrain loads. The terrain does not know what that is. Vegetation fills it from the crowns it placed, softened because sky light also comes in from the side.

The terrain and the grass read the [map](../../Assets/Shaders/glsl/common/skyOpenness.cmn) and scale only their sky light with it. Direct sunlight keeps its shadow maps. Rocks, fallen wood and undergrowth are drawn as instances, and many of their materials have no texture slot to spare, so placement stores the shade at each one's root in its instance data. Trees store how closed the forest around them is, their own crown left out. It dims the sky light on their lowest metres and mutes its blue, because that light has met other leaves.

By night the moon does not reach under the crowns either. Their shade then eases off and the sky light fills in, as it does everywhere at [dusk](0063-sun-and-moon-share-a-light.md), so the woods stay readable.

Solids such as rocks, logs and bark often leave three material slots unused. Where they do, the [material](../../Assets/Shaders/glsl/fragmentatoms/groundedSurface.frag) borrows them for this map, the ground's colour map and a growth texture: moss grows where little sky light arrives, and the foot of the solid takes the colour of the ground, cover layer included. A material with maps of its own in those slots keeps its bare look.

The same map decides where ground changes its kind. A terrain can name one [cover layer](../../Source/Environment/Terrain/Headers/TerrainDescriptor.h), such as fallen leaves and soil, that takes over from the painted layers where little sky light arrives. The painted maps stay as they are, so the forest floor follows the trees when their placement changes. Each painted layer says how much of it gives way, because leaves gather on grass but hardly on rock.

## Consequences

One small texture per terrain and one more lookup per ground pixel, whatever the number of trees. Nothing is updated per frame.

The map is as coarse as the other placement fields and holds one value for each spot, so it cannot shade the ground below a bridge differently from the top. A tree added or removed while the scene runs does not change it, nor the cover layer. Characters and buildings under trees do not read it yet.
