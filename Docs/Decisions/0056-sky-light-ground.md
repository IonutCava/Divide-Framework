# 0056 · Ground in the sky light

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Everything outside a local reflection probe takes its indirect light and its reflections from one capture of the sky. That capture holds no scene geometry. Sky colour below the horizon lights undersides as brightly as tops, which flattens shapes and makes metal look like it hangs in fog.

## Decision

The sky light shows flat ground below the horizon. The [sky shader](../../Assets/Shaders/glsl/sky.glsl) draws it only into the sky light's own capture, so the visible sky, planar reflections and local probes do not change. The scene's [ground albedo](../../Source/Environment/Sky/Headers/Sky.h) reflects the sun and the sky above it with the [formula](../../Assets/Shaders/glsl/common/skyGround.cmn) that a rough material follows under the same lights.

The sun's intensity is resolved through the lighting snapshot of [0028](0028-scene-lighting.md), which this record does not change. The lights and the ground read the same value, so both fade together at sunset. The sky light is captured again when the sun has moved a step or its light is edited, not on every change of the faded intensity.

Below 2 degrees the sky keeps the light of a 2 degree sun and [dims it](../../Assets/Shaders/glsl/common/skyTwilight.cmn) until the night is complete, so the atmosphere's curves never reach their steep end at the horizon. The least light of a cloud follows the clear sky and falls to half of it by then, so sky, clouds and the ground light taken from them fade together and the clouds stay readable at night.

Distant water ends in the capture's colour at the horizon behind it, so sea and sky meet at every time of day. Water seen from below keeps its own fog colour, because the sky above it is not what lies behind it. The capture's alpha holds the [brightness of the horizon](../../Assets/Shaders/glsl/common/skyHorizon.cmn) it was taken at, which scales that colour to the present sun between two captures and takes out the scene's night strength. An alpha of 0 means that there is no sky, so the capture keeps at least 1% of the night sky's light.

The albedo is one authored value for the whole scene, separate from the tint of the visible sky below the horizon. The default is a dark mix of soil and grass, with a reflectance of about 0.13. A scene on snow, sand or concrete should set its own.

## Consequences

- The ground is part of the captured maps, so shading a pixel costs one lookup of the [cloud shadows](0060-cloud-shadow-map.md) more than before. It takes the light that the clouds keep from the ground out again.
- Colour bounced from below is an average. A concrete yard in a forest still receives forest colour. Local probes and diffuse global illumination cover those places.
- Apart from the clouds, nothing shades the ground. In dense shade the light from below is too bright, though weaker than the sky colour it replaces.
- Scenes without terrain get the same ground. A scene with nothing below it, such as one in space, sets the albedo to black.
- Rooms inside a local probe do not use the sky light. Covered places without a probe keep the flat ambient light that [0031](0031-world-ao-levels.md) selects.
- A scene without a sky has no sky to light the ground and is unaffected.
