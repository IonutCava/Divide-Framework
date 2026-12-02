# 0003: Frame arena lifetime

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

Per-frame scratch data (strings, temporary vectors, formatted text) was heap
allocated and freed every frame, which the mid-frame allocation gate forbids.
Worker threads in the task pool have no natural "end of frame" hook, and tasks
may be stolen by threads running longer, frame-spanning units.

## Decision

- Each participating thread owns a `LinearArena` (`Memory::ThreadFrameArena()`).
  The main thread resets it in `Memory::OnFrameEnd()`, which also advances a
  global frame epoch.
- Worker arenas reset **owner-lazily**: a top-level `ScopedFrameArenaWorkUnit`
  (or `OnThreadIdle()`) resets only when the epoch has passed the highest epoch
  of any unit the thread has entered. The owner thread does the reset, so no thread
  touches another thread's arena and no cross-thread synchronization is needed.
- Nested or stolen units never reset. Allocations a nested unit leaves behind
  are pinned so enclosing `ScopedArenaMarker`s cannot rewind them.
- Frame-in-flight GPU-facing data uses a separate `ConcurrentLinearArena` ring,
  one slot per frame in flight, with an admission gate closed before submission.
- Slabs are plain aligned heap blocks; growth is counted under
  `AllocationOrigin::FRAME_ARENA_SLAB` and shrink runs under
  `AllowReason::FRAME_ARENA_SHRINK`.

## Rejected alternatives

- *Main thread resets every worker arena after joining:* races with workers still
  in frame-spanning units and requires cross-thread access to owner-only state.
- *Virtual-memory reservation:* portability and tracker visibility costs outweigh
  the benefit at current budgets; slab chains with oversize slabs suffice.
- *Rolling back the last allocation on `deallocate`:* conflicts with markers, pins
  and cross-thread containers, and a stale pointer could rewind live data.

## Consequences

- Arena memory is valid until the owning thread's next reset; containers and
  pointers must not outlive that point or be stored in persistent state.
- Debug/Profile builds detect cross-epoch use of `EASTLFrameAllocator` and poison
  freed ranges; Release compiles these checks out.
- Telemetry export to the smoke record is deferred to a follow-up.
