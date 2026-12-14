# 0008 · Stencil buffer

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for screen rendering and order-independent transparency (OIT). Highlight channels are reserved for future use.

## Context

OIT compositing across untouched samples wastes work. Outlines and games also need masks without competing over the same stencil bits.

## Decision

Share depth-stencil between screen and OIT targets. Prefer floating-point depth and retain stencil on fallback hardware. Keep other views depth-only. Respect the [game, highlight and OIT masks](../../Source/EngineConfig.h) on every read and write. Clear all stencil bits to zero independently of depth convention and previous write masks.

## Consequences

The [OIT pass](../../Source/Rendering/RenderPass/RenderPassExecutor.cpp) owns its coverage state. Preserve equivalent output on targets without stencil. Stencil adds per-sample memory and the fallback trades depth precision for coverage. Future outlines and x-ray views share a palette, with selection taking precedence.
