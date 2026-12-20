# NNNN · Colour grading in the tone map pass

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Tone mapping compressed luminance only, so a bright saturated colour kept its full saturation up to the display limit. Scenes also had no way to shape their look: white balance, contrast and saturation could only change through lights, materials or the sky. A grading stage needs a fixed place in the post-processing chain, because every control gives a different result before and after the tone curve, and scenes author values against that order.

## Decision

Grading lives inside the [tone map pass](../../Assets/Shaders/glsl/toneMap.glsl). It adds no full-screen pass and no render target, and it runs after bloom and light shafts are composited, so they are graded with the scene. [Settings](../../Source/Rendering/PostFX/Headers/ToneMapSettings.h) resolve like the tone map function: the configuration holds the defaults, which leave the image untouched, and a scene overrides single fields.

The controls run in a fixed order, in two spaces:

1. **Scene-referred, on the exposed scene-linear colour, before the curve:** white balance, exposure offset and saturation as one matrix, then vibrance, then contrast as a power around mid-grey. These are physical or proportional changes, and here the curve still rolls off whatever they produce, so no control can clip a colour.
2. **The tone curve.** A per-channel filmic curve joins the luminance curves. It desaturates highlights on the way to white, at the cost of small hue shifts that its input matrix limits. The luminance curves keep hue exactly and remain the default.
3. **Display-referred, on the gamma-encoded result, after the curve:** lift, gamma and gain per channel. They shape the shadows, midtones and highlights of the image the viewer sees, so they work on the encoded signal and stay inside the display range. The pass still outputs linear values, as the anti-aliasing that follows expects.

White balance scales cone responses rather than RGB channels, so a neutral surface stays neutral at every brightness. Grading is skipped with the tone curve: material debug views and the `NONE` function show ungraded values.

A group of controls at its defaults is skipped, not multiplied through, so an ungraded scene on a luminance curve renders bit for bit as it did before the stage existed.

## Consequences

A look is tied to its tone curve: switching a scene between a luminance curve and the per-channel curve changes saturation and contrast, and the grade needs retuning. Grading by lookup texture would allow arbitrary looks at one fetch, but needs an authoring path and a resource per scene; the analytic controls fit in the pass's push constants. That block has four scalars left, so a larger control set has to move the settings to a buffer. See the [settings tests](../../Source/UnitTests/Test-Engine/XMLSerializerTests.cpp).
