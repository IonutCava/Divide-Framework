# 0005 · EASTL versus the standard library

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted for new and changed code.

## Context

Allocator control, inline capacity and Debug iteration costs matter on frame paths. A library-wide substitution can introduce heap traffic on another platform.

## Decision

Default to standard types and existing aliases. Choose EASTL for concrete gains such as per-instance allocators, fixed or intrusive storage, flat associative containers, ring buffers, capacity control or cheaper iteration. Prefer `eastl::fixed_function` or a borrowed callable when heap allocation is forbidden. Keep `std::function` where allocation is acceptable.

## Consequences

Justify migrations individually. Size fixed storage from a measured peak, choose overflow behaviour deliberately and recheck reference stability. Never rely on a particular standard library's inline callback size. See [frame containers](../../Source/Core/Memory/Headers/FrameContainers.h).
