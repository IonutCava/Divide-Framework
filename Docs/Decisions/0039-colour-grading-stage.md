# 0039 · Colour grading in the tone map pass

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Tone mapping compressed luminance only, so a bright saturated colour kept its full saturation up to the display limit. Scenes also had no way to shape their look: white balance, contrast and saturation could only change through lights, materials or the sky. A grading stage needs a fixed place in the post-processing chain, because every control gives a different result before and after the tone curve, and scenes author values against that order.

## Decision

Grading lives inside the [tone map pass](../../Assets/Shaders/glsl/toneMap.glsl). It adds no full-screen pass and no render target, and it runs after bloom and light shafts are composited, so they are graded with the scene. [Settings](../../Source/Rendering/PostFX/Headers/ToneMapSettings.h) resolve like the tone map function: the configuration holds the defaults, and a scene overrides single fields.

The controls run in a fixed order, in two spaces:

1. **Scene-referred, on the exposed scene-linear colour, before the curve:** white balance, exposure offset and saturation as one matrix, then vibrance, then contrast as a power around mid-grey. These are physical or proportional changes, and here the curve still rolls off whatever they produce, so no control can clip a colour.
2. **The tone curve.** A per-channel filmic curve joins the luminance curves. It desaturates highlights on the way to white, at the cost of small hue shifts that its input matrix limits. The luminance curves keep hue exactly.
3. **Display-referred, on the gamma-encoded result, after the curve:** lift, gamma and gain per channel. They shape the shadows, midtones and highlights of the image the viewer sees, so they work on the encoded signal and stay inside the display range. The pass still outputs linear values, as the anti-aliasing that follows expects.

White balance scales cone responses rather than RGB channels, so a neutral surface stays neutral at every brightness. Grading is skipped with the tone curve: material debug views and the `NONE` function show ungraded values.

A group of controls at its neutral values is skipped, not multiplied through, so an ungraded scene on a luminance curve renders bit for bit as it did before the stage existed.

**The defaults are a look, not neutral.** Every scene starts from one outdoor look: a bright sky with some clouds, saturated colours that stay sharp near the camera, and a slight haze in the distance. Its four parts are tuned together: the sky, the height fog, the per-channel curve and the grade. They live where each setting already has its default: the [configuration](../../Config/Config.xml) and its [built-in copy](../../Source/Core/Headers/Configuration.h), the [atmosphere](../../Source/Environment/Sky/Headers/Sun.h), the [sky's exposure](../../Source/Environment/Sky/Headers/Sky.h), the [far-water colour](../../Source/Environment/Water/Water.cpp), the [cloud drift](../../Source/EngineConfig.h) and the `Default` scenes, which new scenes copy. Scenes may repeat or override any of them. The default cloud drift keeps to a narrow range around the default sky's cover, so a scene does not turn overcast by itself; a scene with a different cover sets its own range. Fog and far water are tuned to match the sky at the horizon, because a brighter fog lays a grey veil over the scene and a different one draws a line under the sky.

A scene whose sun sets can author a second set of the same controls for the night. Single fields replace the day's, and dusk and dawn blend the two by how dark the sky is. Exposure adaptation would otherwise lift a moonlit night to the brightness of a day.

Scenes that judge exact brightness, colour or transparency, and scenes set at night, author every grading control as neutral, with their own curve, fog and atmosphere. Exposure adaptation still follows the configuration.

## Consequences

A look is tied to its tone curve: switching a scene between a luminance curve and the per-channel curve changes saturation and contrast, and the grade needs retuning. Retuning the default look changes every scene that inherits it, so it needs captures of several scenes, and the sky, fog and far-water colours have to move together. Grading by lookup texture would allow arbitrary looks at one fetch, but needs an authoring path and a resource per scene; the analytic controls fit in the pass's push constants. That block has four scalars left, so a larger control set has to move the settings to a buffer. See the [settings tests](../../Source/UnitTests/Test-Engine/XMLSerializerTests.cpp).
