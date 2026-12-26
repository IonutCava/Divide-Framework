# 0063 · One directional light for the sun and the moon

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

A scene's sun fades out at the horizon, which left nights with sky light and lamps only: no direction, no shadows. A second directional light for the moon would need its own cascaded shadow maps and a second modulated light in the [lighting frame](0028-scene-lighting.md), although the two bodies never light the scene together.

## Decision

The [scene](../../Source/Scenes/Scene.cpp) turns its one directional light into the moon's while the sun is below the horizon. The moon stands opposite the sun, where the [sky](../../Assets/Shaders/glsl/sky.glsl) draws it. [Both fades](../../Source/Environment/Sky/Sun.cpp) reach zero at the horizon, so the light turns round while it is dark. The sky light carries the scene across that moment. Terrain and grass normally take only a small share of it, so [their share](../../Assets/Shaders/glsl/common/groundLighting.cmn) grows as the flat ambient light fades and falls again as the moon rises. It falls in a scene without moonlight too, whose nights stay dark.

Strength and tint belong to the [sky node](../../Source/Environment/Sky/Headers/Sky.h). The strength is a share of the sun light's intensity. The tint is multiplied by the moon's own colour, so a scene that hides its moon gets no moonlight. Every other scene with a sun and a sky gets a faint moonlight by default.

The scene's sun direction stays the sky's real sun, by day and by night. The colour in the shared scene data is the light's.

## Consequences

Moonlight has shadows, light shafts and everything else built on the directional light. Nights then cost as much as days, because the shadow maps are drawn again. Code that wants the light must ask the light for its direction; code that wants the sun must ask the scene. The moon is always full, and a scene cannot show the sun and the moon lighting it at once. Real moonlight is far too faint to display, so its strength is a matter of taste.
