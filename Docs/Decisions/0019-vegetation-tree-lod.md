# 0019 · Vegetation tree LoD

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Card LoDs are in use on the WarScene trees. Per-tree LoD bands were built and measured, and wait until they cost less CPU time and memory.

## Context

Alpha-tested tree foliage is the largest GPU cost on WarScene, and most of it comes from distant trees. Each vegetation [`Mesh`](../../Source/Environment/Vegetation/Vegetation.cpp) node draws every tree of one species in one terrain chunk. A whole node picks one mesh LoD from the distance to its box centre, so every tree of a chunk changes level together, whatever its own distance. The importer's simplifier leaves separate leaf cards almost whole, so the existing coarse levels save little. Measured on throwaway branches: per-tree selection with today's meshes saves nothing, card LoDs selected per node save at most 0.5 ms, and per-tree selection with card LoDs saves 0.9 to 1.7 ms.

## Decision

Deliver two pieces. Each is opt-in, and assets and scenes without the new data render as before.

**Card LoDs in the importer.** An optional `<cardLoD>` element in the model's import sidecar lists the materials whose submeshes are built from separate alpha-tested cards, such as foliage or debris. A position-only connected-component pass finds the cards, and components are never merged. Coarser levels keep a nested, deterministic subset of cards, chosen evenly among neighbouring cards and ranked there by area and a hash of each card's centroid, so no part of a crown goes bare. Kept cards are scaled about their centroids to preserve their neighbours' summed area up to a cap, using copied vertices in the same vertex buffer. An optional `fullness` raises that area level by level, up to the given multiple at the coarsest. Real crowns hold many more leaves than the models, and against a far sky the missing ones make a forest look bare. A card that would leave LoD 0's box moves back inside, so that box covers every level and nothing derived from it, such as the tree height that scales wind sway, changes. LoD 0 renders exactly as before. Trunks, larger connected pieces between the cards, and skinned submeshes keep the simplifier. Card submeshes pick their level from the nearest point of their box, because a coarse card level is easy to see up close. The card settings join the geometry cache name. A sidecar without the element keeps its current cache name.

**Per-tree LoD bands.** The vegetation cull shader picks a band per tree from its horizontal distance to the viewer. It dithers band edges by a hash of the instance position, and it applies the per-stage policy that reflection and refraction skip LoD 0 and shadows triple the distances. Compaction ranks survivors so that each band is contiguous and in band order. A header of `(start, count)` buckets at the front of the bound tree buffer tells each draw where its band lies, and the per-bucket visible counts patch each draw's instance count. Only card submeshes split into one node per band, each locking its LoD. Other submeshes keep one node with nearest-point selection. Range culling gains a second minimum, measured against the box's farthest point, so a band node is not culled while its chunk still holds trees in its band. Wind sway gets its own distance, so it no longer depends on bands.

Tree LoD distances are vegetation data, editable at runtime. A rendering setting scales every node's LoD distances, which is the per-tier knob. Outside shadows the distances also scale with the camera's field of view against the scene's authored field of view. At the defaults nothing changes. Editing the distances invalidates cached shadow layers and World AO.

## Consequences

The budget for both pieces together is at least 1.0 ms less `tree_material` time on Vulkan with MSAA 4. Cull compute may cost at most 0.05 ms more, CPU frame time at most 0.2 ms more, and band nodes at most 8 MB. Error is measured against an all-LoD 0 run. Each leaf submesh gains three nodes per chunk. If the saving is under 0.5 ms, far-tree impostors get their own decision.

Measured on WarScene, the card levels alone take 0.6 to 0.9 ms off `tree_material` and the foliage depth pass together, at no CPU cost. The bands take another 0.2 ms off, but the longest render stage needs 0.2 to 0.25 ms more CPU time, and their nodes take 8 MB plus 4 MB of render packages.

Rejected alternatives:

- Several draws on one node: instanced multi-draw is unavailable, and `baseInstance` already carries the indirection index.
- A fixed sub-range per band: it multiplies the instance buffer by the band count.
- Spatial sub-ranges or smaller chunks: a whole cell still changes LoD at once.
- Cross-fading levels: it writes transition instances twice. It remains a follow-up if band edges pop.
- Impostors first: baking, atlas memory and lighting consistency make it the larger change.
- Mesh shaders: not every Vulkan 1.4 device has them.
