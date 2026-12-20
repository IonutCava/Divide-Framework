# 0018 · Render recording and submission order

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

GPU dependencies can unnecessarily serialise CPU work. Parallel views can also corrupt each other's camera state, uniforms or draw data.

## Decision

Separate CPU recording dependencies from GPU submission order. Require a recording dependency only for a real CPU data dependency, and include it in submission order. Keep GPU barriers explicit. Use snapshots or exclusive ownership for mutable view data. Preserve deterministic submission order independently of worker completion.

## Consequences

Parallel preparation needs storage that outlives every reader, including deferred translation. Grow buffers before workers fill them. Never wait on another stage inside a recording task. See [stage scheduling](../../Source/Managers/RenderPassManager.cpp) and [arena lifetime](0003-frame-arena-lifetime.md).
