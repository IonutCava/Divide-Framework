# 0056 · Ground in the sky light

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Everything outside a local reflection probe takes its indirect light and its reflections from one capture of the sky. That capture holds no scene geometry. Sky colour below the horizon lights undersides as brightly as tops, which flattens shapes and makes metal look like it hangs in fog.

## Decision

The sky light shows flat ground below the horizon. The [sky shader](../../Assets/Shaders/glsl/sky.glsl) draws it only into the sky light's own capture, so the visible sky, planar reflections and local probes do not change. The scene's [ground albedo](../../Source/Environment/Sky/Headers/Sky.h) reflects the sun and the sky above it with the [formula](../../Assets/Shaders/glsl/common/skyGround.cmn) that a rough material follows under the same lights.

The sun's intensity is resolved through the lighting snapshot of [0028](0028-scene-lighting.md), which this record does not change. The lights and the ground read the same value, so both fade together at sunset. The sky light is captured again when the sun has moved a step or its light is edited, not on every change of the faded intensity.

The albedo is one authored value for the whole scene, separate from the tint of the visible sky below the horizon. The default is a dark mix of soil and grass, with a reflectance of about 0.13. A scene on snow, sand or concrete should set its own.

## Consequences

- The ground is part of the captured maps, so shading a pixel costs the same as before.
- Colour bounced from below is an average. A concrete yard in a forest still receives forest colour. Local probes and diffuse global illumination cover those places.
- The ground counts as fully lit by the sun. In dense shade the light from below is too bright, though weaker than the sky colour it replaces.
- Scenes without terrain get the same ground. A scene with nothing below it, such as one in space, sets the albedo to black.
- Rooms inside a local probe do not use the sky light. Covered places without a probe keep the flat ambient light that [0031](0031-world-ao-levels.md) selects.
- A scene without a sky has no sky to light the ground and is unaffected.
