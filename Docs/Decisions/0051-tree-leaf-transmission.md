# 0051 · Tree leaves transmit sunlight

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

A leaf is thin. Part of the sunlight on one face leaves through the other, which is why a crown glows when the sun stands behind it and why sunlit foliage reads brighter than its surface colour alone. A surface that only reflects cannot produce that light, so sunlit crowns stayed dull next to grass, whose blades do pass light on, and leaves seen against the sun stayed dark.

## Decision

A sunlit tree leaf gives off a share of the sunlight that reaches it, on top of what it reflects. The share leaves in every direction and grows towards a viewer who faces the sun. It takes the leaf's colour and the sun's shadow, and it ignores the normal, because a leaf is lit from either side. A viewer below a leaf sees the sky light that came through it, in place of the sky light it reflects.

The [tree vertex shader](../../Assets/Shaders/glsl/tree.glsl) gives each vertex its share from the [canopy constants](../../Assets/Shaders/glsl/common/vegetationCanopy.cmn). Next to the trunk under the core the share is zero, because some meshes put trunk geometry in the leaf material.

Vegetation asks for this on its cutout tree materials. The [material shader](../../Assets/Shaders/glsl/fragmentatoms/lightingCalc.frag) only learns a generic capability: the vertex stage supplies the share of directional light that a thin surface passes on. It reuses the shadow lookup the reflected light already makes.

## Consequences

Sunlit leaves brighten from every side and brighten most against the sun. A leaf in shadow gets nothing, so the shade under the trees stays as dark as it was. Bark is unchanged.

The transmitted light is added and the reflected light is not reduced to pay for it. Point and spot lights do not pass through leaves. The cost is one interpolated value on lit passes and no vertex data.

Seen against the sun, a leaf can give off more light than it reflects at its brightest. A leaf facing away from the sun takes its shadow from the lookup made for reflected light, whose bias is widest there, so a leaf deep in the crown that another leaf shades can still pass light on. A lookup of its own would cost a second shadow sample per leaf.

Future: grass blades pass light on the same way. They are to take this capability, so that vegetation keeps one transmission path. See the [canopy tests](../../Source/UnitTests/Test-Engine/TerrainTests.cpp).
