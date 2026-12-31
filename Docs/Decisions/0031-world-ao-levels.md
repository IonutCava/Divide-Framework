# 0031 · World AO levels

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

World AO records which points have static geometry between them and the sky straight above. A single map wide enough for distant buildings has texels of about half a metre, so the boundary between covered and open ground is that coarse next to the camera. It also shared the directional shadow array, which tied its resolution, format and memory to the cascades.

## Decision

Keep world AO in its own depth-only target with one layer per [level](../../Source/EngineConfig.h). Give every local player's view its own target, because players can be far apart. Every level is a top-down depth map centred on the camera with the same resolution and a larger extent than the one before. A lookup uses the finest level that contains the point and hands over to the next level near the border. Beyond the last level a point counts as open.

Store depth and compare it in the [shader](../../Assets/Shaders/glsl/fragmentatoms/worldAO.frag). Interpolate the result of the comparison, never the depths. Test a wall at a point a fixed distance off its face, in metres, so that every level gives the same answer for the same wall.

Give the world AO pass its own [stage pass variant](../../Source/Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h). Materials keep one shader and one render state per variant, and the light types write moments to a colour target that world AO does not have.

A scene can set a [ceiling](../../Source/Scenes/Headers/SceneState.h) above which static geometry is left out. Without one, a roof over the whole scene marks everything below it as covered. Surfaces above the ceiling count as open to the sky, so set it above anything lit indoors.

Render at most one stale level per frame from the [generator](../../Source/Rendering/Lighting/ShadowMapping/WorldAOGenerator.cpp) and let stale levels take turns. Snap each centre to whole texels.

## Consequences

Sixteen bits per texel resolve a static height range of a few hundred metres to a few millimetres and stay finer than the lookup's depth bias up to several kilometres. Taller worlds need the 32-bit option. Unfiltered depth needs no mip chain and no second moment. A lookup reads every level, so each added level costs every shaded fragment one more fetch.

The extra variant adds one slot to every material's per-pass shader and render state tables. Saved render states for the cascade variant no longer apply to world AO.

A level can lag the scene by one frame per level after a change that invalidates all of them. A level is skipped until it has rendered for the current scene. Node types without a depth-only shadow shader stay out of world AO, whatever a node's override says.

Trees stay out of the map as casters, and tree materials do not sample it: a top-down test cannot resolve a canopy. They take their sky visibility from a per-vertex canopy term computed in the [tree vertex shader](../../Assets/Shaders/glsl/tree.glsl), which attenuates indirect light only. The map cannot tell how much sky the crowns hide from the ground either, so [terrain and grass](../../Assets/Shaders/glsl/common/groundLighting.cmn) take only a small share of the captured sky light. The flat ambient light makes up the rest.

The wall test cannot tell a wide overhang from a shallow room. Its reach is a trade between walls under eaves that read as covered and rooms that read as open. Levels agree on a wall except where its overhang is within a texel of that reach. World AO still renders in the shadow stage and is off when shadow mapping is off. See the [lighting tests](../../Source/UnitTests/Test-Engine/LightingTests.cpp).
