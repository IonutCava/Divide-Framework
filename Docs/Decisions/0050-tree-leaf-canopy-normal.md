# 0050 · Tree leaves shade with the canopy's shared normal

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Tree leaves are cutout cards that lie in every direction. A card's normal says which way the card lies, not which way the foliage faces, and a two-sided cutout turns that normal to the face in view. On top of a sunlit crown part of the leaves then face away from the sun and the rest catch it at a slant, so crowns seen from above stay dark next to open ground.

Normals authored on the mesh do not settle this. Some packs author them in the card planes. Rebuilding them in the mesh data to face out of the crown brightened crowns by only a few percent, one mesh at a time, because the turn to the face in view still discards the direction.

## Decision

Leaf cards take their shading normal from the canopy shape that already gives them their [sky visibility](0031-world-ao-levels.md): up at the crown, out at the sides and down under the core. The [tree vertex shader](../../Assets/Shaders/glsl/tree.glsl) works it out from the tree's own proportions with the [canopy constants](../../Assets/Shaders/glsl/common/vegetationCanopy.cmn).

Both faces of a card use that normal, so a leaf shades by where it sits in the crown and not by which face is in view. A card keeps a minor share of its own normal, about a third, so neighbouring cards still differ. That share counts on the canopy's side whichever way the card points, because the side means nothing for a normal that both faces share, and so the two never cancel.

Next to the trunk under the core a vertex keeps its own normal. The canopy has no direction to give there, and some meshes put trunk geometry in the leaf material.

Vegetation asks for this on its cutout tree materials. The [material shader](../../Assets/Shaders/glsl/fragmentatoms/materialData.frag) only learns a generic capability: the vertex stage supplies one normal for both faces. It then skips the turn to the face in view. Where the face in view lies behind the shared normal, [image-based reflections](../../Assets/Shaders/glsl/fragmentatoms/IBL.frag) take their direction, N.V and Fresnel from the normal with its part along the view direction turned to the viewer. Diffuse light keeps the shared normal.

## Consequences

A crown takes direct and sky light as one surface: its top and its sun side are lit, and the leaves under the core face down and stay in shade, which keeps the ground under the trees dark. Normal maps add their detail around the shared normal. Shading no longer shows which way a single card lies beyond the share it keeps.

The shape is a dome around a core on the trunk. A tree that departs far from it, such as a narrow one with hanging branches, gets a direction that fits it loosely. A plant much wider than it is tall, such as a mat of ivy, has no underside: all its leaves face up. The light that passes through a leaf is a [separate choice](0051-tree-leaf-transmission.md). See the [canopy tests](../../Source/UnitTests/Test-Engine/TerrainTests.cpp).
