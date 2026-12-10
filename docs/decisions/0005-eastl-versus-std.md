# 0005: EASTL versus the standard library

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Context

Engine code mixes EASTL and the C++ standard library. The earlier guidance was
"prefer EASTL", which led to swaps made for consistency alone. Some of those
swaps cost something: `eastl::function` has a two-pointer inline buffer, so
it heap-allocates for captures that fit inside MSVC's `std::function`.

## Decision

Use EASTL only where it offers a real win over modern STL. Otherwise use `std`.
Do not swap a `std` type for an EASTL type for consistency alone.

EASTL wins, use it:

- Per-instance allocators: arenas, allocation tracking, and the `frame_vector`
  family in `Source/Core/Memory/Headers/FrameContainers.h`. See
  [Memory and allocation tracking](../architecture/memory.md).
- Fixed-capacity containers with inline storage (`fixed_vector`,
  `fixed_string`, `fixed_hash_map`), including the overflow-disabled variants
  that guarantee no heap use.
- Intrusive containers, `vector_map`, `vector_set` and `ring_buffer`.
- Capacity controls: `set_capacity` and `reset_lose_memory`.
- Debug-build iteration that is cheaper than MSVC's checked STL.
- `eastl::fixed_function<Size, Signature>` for callbacks that must never
  heap-allocate.
- `eastl::deque` where a deque is needed. MSVC's `std::deque` gives every
  element larger than 8 bytes its own heap block.

No win, keep `std`:

- `std::atomic`. The generated code is the same, and EASTL lacks the C++20
  `wait` and `notify` calls.
- `std::array`, `std::min` and `std::max`.
- `std::function` (`DELEGATE`) where allocation does not matter, such as a
  callback stored once at registration.
- Facilities only the standard library has: `<charconv>`, `std::filesystem`
  (reached through `Source/Platform/File/Headers/FileManagement.h`), threads,
  futures and `std::chrono`.

Callbacks:

- `DELEGATE` is `std::function`. Its inline buffer size differs between
  standard libraries, so a capture that stays inline on Windows can allocate on
  Linux or macOS. The allocation observer records those allocations there, but
  the `Gate` is accepted on Windows first, so a smoke run there does not fail
  on them.
- A callback that is built or copied on a per-frame path must not rely on that
  buffer. Use `eastl::fixed_function`, a template parameter for a callable that
  is invoked before the function returns, or the task pool's own
  `TaskDetail::TaskCallback` (`Source/Platform/Threading/Headers/Task.h`).

## Status

The policy applies to new and changed code from 2026-12-07. Existing code is
not migrated in bulk. Each migration is its own change, justified by a concrete
win: allocations removed per frame, Debug speed, or a no-allocation guarantee.

## Consequences

- A review may reject an EASTL swap that states no win, and equally a `std`
  type on a per-frame path where a fixed or arena-backed container would remove
  a heap allocation.
- Include a newly needed EASTL header in the files that use it. Add it to
  `Source/EngineIncludes_pch.h` only once it is used widely.
- Fixed-capacity containers need a capacity taken from a measured peak. State
  where the number came from, and choose deliberately between overflow enabled
  (falls back to the heap) and overflow disabled (no heap use, hard limit).
- `vector_map` and `vector_set` invalidate references on insert and erase.
  Check that no caller holds a reference across a mutation before replacing a
  node-based container.
