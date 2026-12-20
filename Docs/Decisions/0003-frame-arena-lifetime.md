# 0003 · Frame arena lifetime

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Per-frame heap traffic is expensive. A worker can steal nested work or span frames, so a reset from the main thread can invalidate live data.

## Decision

Only the owner may reset [thread scratch](../../Source/Core/Memory/Headers/FrameArena.h), at a safe outer boundary. Nested work must preserve enclosing allocations and vice versa. Give GPU-facing data separate storage per frame in flight.

## Consequences

Do not retain scratch pointers or containers across resets. Budget for overlapping lifetimes. Portable slabs keep growth visible to the allocation tracker at the cost of retained capacity.
