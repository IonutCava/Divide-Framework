# 0014 · Shader and pipeline warm-up

<!-- Copyright (c) 2026 DIVIDE-Studio -->

[Counters](../../Source/Platform/Video/Shaders/WarmupCounters.cpp) adopted. The reveal condition and pipeline builds off the render thread are adopted in [0034](0034-splash-reveal-gate.md). Scene replay and pipeline priming are planned.

## Context

First-use compilation can stall visible frames even with a warm driver cache. Exhaustively enumerating material combinations would request many unused programs.

## Decision

Replay observed program and primary pipeline descriptors from a versioned, local per-scene record outside shader variant pruning. Exclude derived debug wireframes. Ignore invalid records and age out stale entries. Bound background work, keep Vulkan priming off render workers, and budget OpenGL linking on its context thread.

Wait for recorded work before reveal for up to 60 seconds from startup project loading. The cap may waive warm-up alone. Retain resources until work settles, including after timeout or cancellation.

## Consequences

Longer loading buys smoother initial frames on repeat visits. A first visit or changed view can still miss. Keep decisions about which keys to request separate from compilation scheduling, and measure misses before and after reveal.
