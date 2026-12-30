# 0008 · Stencil buffer

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for screen rendering and order-independent transparency (OIT). Highlight channels drive hover, selection and team outlines.

## Context

OIT compositing across untouched samples wastes work. Outlines and games also need masks without competing over the same stencil bits.

## Decision

Share depth-stencil between screen and OIT targets. Prefer floating-point depth and retain stencil on fallback hardware. Keep other views depth-only. Respect the [game, highlight and OIT masks](../../Source/EngineConfig.h) on every read and write. Clear all stencil bits to zero independently of depth convention and previous write masks.

Outline highlighted nodes in the screen target after transparency, through whatever covers them, instead of tinting their materials. Hover and selection own the top channels. Games map teams or other groups to the rest. The highest channel wins where outlines meet, so draw order does not matter. The outline may reuse the OIT bit because OIT has already composited.

## Consequences

The [OIT pass](../../Source/Rendering/RenderPass/RenderPassExecutor.cpp) owns its coverage state. Preserve equivalent output on targets without stencil. Stencil adds per-sample memory and the fallback trades depth precision for coverage. Each outlined node draws nine more times without colour, so the cost follows the number and complexity of highlighted nodes. Highlighted nodes skip occlusion culling. Vegetation, terrain and sky are never outlined. Blended materials with cut-outs are outlined around their full geometry. Outlines land in the scene colour, so post-processing affects them, except for [heat haze](0073-localised-refraction.md). Future x-ray views share the channels and palette.
