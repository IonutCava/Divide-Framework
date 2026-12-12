# Memory and allocation tracking

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Allocation tracking

`Util::Split` reuses the destination's existing strings when possible. If the
input points into a destination string, it snapshots the input before rewriting
the destination. This also covers changes from single-line to multiline HUD text.

Light and render-bin sorts use `ParallelStableSort` with grow-only scratch
owned by `LightPool` and `RenderBin`, and the light bounding-volume update
gathers into a persistent `LightPool` array. Their first frames, or a frame
that exceeds the previous high-water mark, grow that storage; later frames do
not allocate. See [Threading](threading.md#tasks-and-callbacks).

Containers sized by the number of nodes in a frame (visible nodes, render bins,
indirect command pages, per-node slot tables) follow the same grow-only
high-water policy through `HighWaterCapacity`. They grow before the parallel
phase that fills them or at the start of the render phase, never while workers
write into them. See [Node-count sizing](rendering.md#node-count-sizing).

Smoke allocation reports include `tag_<phase>_count` and
`tag_<phase>_bytes` for the measured frames. Each tracked engine request
belongs to the innermost active phase, including on joined workers that
inherit the submitting thread's tag. The totals include allowed requests.
Requests without a recognized tag, including tag-table overflow, appear under
`unattributed`. External allocation counters and Gate budgets are separate.
The phase totals use fixed storage. Formatting runs after measurement.
Render recording has nested tags for view recording, visibility, node
preparation, draw packages, draw command building, and post-processing. The
render recording total covers work outside those scopes. Command batching has
its own tag whether called during recording or submission.

Steady-state frames must not perform unbudgeted heap allocations inside the
mid-frame window. `AllocationTracker` (`Source/Core/Memory/Headers/AllocationTracker.h`,
`Source/Core/Memory/AllocationTracker.cpp`) measures mid-frame heap activity on
the main thread and on frame-owned worker tasks without changing `Release`
builds.

### Contract

- **Compiled in** for `Debug` and `Profile` builds (`DVD_ALLOCATION_TRACKING`,
  defined as `1` when `_DEBUG` or `_PROFILE` is set, and `0` in `Release`).
  Zero tracker or observer symbols remain in `Release`.
- **Runtime switch, off by default (Debug / Profile only):**
  `Memory::RuntimeAllocationTrackingEnabled()` (`AllocationTracker.h`) is set by
  `Kernel::initialize` from `debug.enableAllocationTracking` in
  `XML/config.xml`, or on by any smoke run that requests
  `--smokeMidFrameAllocs`. While it is off, `BeginMidFrameTracking()` never
  opens an epoch, so no seam records and no `MID_FRAME_ALLOC` line is emitted.
  The editor overlay omits its allocation line, and frame arena warnings are
  suppressed.
- **Release has no switch:** `RuntimeAllocationTrackingEnabled()` is
  `constexpr false` (checked by a `static_assert` in `AllocationTracker.h` and
  a Release-only test in `AllocationTrackerTests.cpp`), there is no
  `SetRuntimeAllocationTrackingEnabled()`, and every caller is compiled out.
  `debug.enableAllocationTracking` is still read and written so `config.xml`
  stays portable between builds, but Release ignores it.
- **Two allocation classes:**
  - *Disallowed*: engine-owned allocations that must reach `0` count and `0`
    bytes in steady state.
  - *Allowed*: explicitly tagged non-steady-state or external-runtime
    allocations carrying a non-`AllowReason::NONE` reason via
    `Memory::ScopedAllowHeapAllocation`. Each allowed site must be attributed
    with a reviewed `AllowReason` entry and bounded by its own budget.
- **Frame ownership:** only work owned by the active frame counts:
  - the main thread while the mid-frame window is armed, and
  - worker tasks that joined the active frame via an explicit ticket.
  - Background asset loads, deferred main-thread completions, editor/UI work,
    and external OS/driver callbacks are excluded.
- **No recursive tracking:** tracker internals, smoke logging, and Optick
  callbacks run under `Attorney::AllocationTrackerSmoke::ScopedUntracked` or
  unarmed TLS and never feed back into allocation counts.
- **Coverage failure over budget:** a corrupted, incomplete, or unticketed
  measurement (`mid_frame_alloc_coverage`) takes precedence over budget
  enforcement (`mid_frame_alloc_budget`) and never passes a `Gate` run.

### Seams and per-platform visibility

Allocations are observed at two layers:

1. **Owned engine seams** (always active when `DVD_ALLOCATION_TRACKING` is `1`,
   including ASan/UBSan builds):
   - `eastl::dvd_allocator` (`Source/Core/TemplateLibraries/Headers/TemplateAllocator.h`,
     `Source/Utility/EASTLImport.cpp`) wraps `eastl::allocator` and records
     `AllocationOrigin::DVD_ALLOCATOR` / `EASTL_ALLOCATOR` / `EASTL_EXTENDED`.
   - `Memory::ScopedHeapSeam` (`AllocationTracker.h`) records explicit
     engine-owned `malloc`/slab/queue seams (`TASK_QUEUE`, `FRAME_ARENA_SLAB`,
     `COMMAND_MEMORY`, `ECS_POOL`, `SCRIPT_VM`) and suppresses double-counting through inner
     global `operator new`.
   - `Memory::RecordExternalRequest` records explicit external seams
     (`ExternalAllocationOrigin`: `IMGUI`, `VULKAN`, `VMA`, `FONTSTASH`,
     `JOLT`, `DETOUR`, `PUGIXML`). `PUGIXML` is recorded by the allocation
     functions `XML::InstallAllocator` installs with
     `pugi::set_memory_management_functions` (`Source/Utility/XMLNode.cpp`),
     called from `PlatformInit` and the unit test `main`. The vcpkg assimp
     port links the same pugixml, so assimp's XML importers count here too.
     Neither XML documents nor asset imports belong in the mid-frame window,
     so a non-zero count means one of them ran mid-frame.
2. **Executable-level global `operator new` observer**
   (`Source/Core/Memory/GlobalAllocationObserver.cpp`, compiled as a direct
   object source on `Divide-Framework` and `Divide-Test-Engine`, never in a
   static archive):
   - Active when `DVD_ALLOCATION_GLOBAL_OBSERVER` is `1` (disabled in
     `Release`, disabled under `DIVIDE_ASAN_REQUESTED`, and disabled when
     `DVD_ALLOCATION_OBSERVER_DISABLED` is explicitly defined). `ENABLE_MIMALLOC`
     does not disable the global observer; it routes owned seams through
     `mi_malloc`/`mi_free`, while `GlobalAllocationObserver.cpp` rejects
     conflicting global overrides (`MI_OVERRIDE` / `MIMALLOC_NEW_DELETE_H`) at
     compile time.
   - Replaces all C++23 `operator new` / `operator new[]` / `operator delete` /
     `operator delete[]` overloads (normal, `nothrow`, aligned, sized) and
     forwards directly to the platform's default heap (`_aligned_malloc` /
     `_aligned_free` / `malloc` / `free` on Windows; `posix_memalign` /
     `malloc` / `free` on POSIX), preserving cross-module `new`/`delete`
     pairing.
   - Records `AllocationOrigin::GLOBAL_NEW` when the calling thread is armed
     and not already inside an owned seam (`_seamDepth == 0`). Each overload
     records the original request once via `Memory::RecordHeapRequest` and does
     not hold a seam across the `std::new_handler` retry loop, so allocations
     made by a new-handler are recorded as their own requests.
   - **Per-platform visibility & ABI verification:**
     - *Windows (PE/COFF):* sees calls from the executable and statically
       linked libraries (including `std::function`, STL containers, `fmt`, and
       aligned `new`). Separate DLLs bind to their own CRT unless redirected.
       `Gate` acceptance targets Windows first. Verified via `dumpbin /symbols`
       and `dumpbin /imports` on `windows-msvc-debug-editor-instrumentation`:
       `GlobalAllocationObserver.cpp.obj` defines all 16 C++23 `operator new` /
       `operator new[]` / `operator delete` / `operator delete[]` external
       overloads (normal, `nothrow`, `std::align_val_t`, sized), and
       `Divide-Framework.exe` imports only `VCRUNTIME140D.dll`,
       `VCRUNTIME140_1D.dll`, and `ucrtbased.dll` with no `mimalloc`
       redirection. Verified via `dumpbin /symbols` on
       `windows-msvc-release-editor-instrumentation`: both
       `GlobalAllocationObserver.cpp.obj` and `AllocationTracker.cpp.obj` emit
       zero external symbols in `Release`.
     - *Linux (ELF) / macOS (Mach-O):* executable-level symbol interposition
       also intercepts `operator new` from shared libraries loaded into the
       process. Third-party shared-library traffic must be classified before
       enabling `Gate` on those platforms.
   - Records carry `coverage` (`Memory::ALLOCATION_COVERAGE_LABEL`, currently
     `engine_v2`), `mimalloc`, and `global_new` so runs with different observer
     surfaces are never silently compared as identical.

### Mid-frame window phases

`Kernel::onLoop()` (`Source/Core/Kernel.cpp`) arms and closes the mid-frame
window each frame around fixed updates, rendering, and the presentation segment
inside `FRAME_EVENT_ENDED` via `Attorney::AllocationTrackerKernel`:

- **Before window:** `ResourceCache::OnFrameStart()`, `FRAME_EVENT_STARTED`
  listeners, and `Kernel::onLoop()` early exits (minimized / non-present frames
  leave the window unarmed).
- **Armed window:**
  - `BeginMidFrameTracking()` opens a new monotonic epoch before the
    fixed-update loop.
  - Fixed update steps (`Kernel::mainLoopScene()`, up to four steps). Deferred
    task completions (`TaskPool::flushCallbackQueue()`) clear any inherited
    ticket context so they are never frame-owned.
  - Render recording and submission (`Kernel::presentToScreen()`).
  - `SuspendMidFrameTracking()` suspends main-thread tracking as soon as
    `Kernel::mainLoopScene()` returns, across `FRAME_EVENT_PROCESS` and non-presentation `FRAME_EVENT_ENDED` listeners
    (such as `SceneGraph::frameEnded()`, `ProjectManager::frameEnded()`, and
    `Editor::frameEnded()`).
  - `GFXDevice::frameEnded()` (`Source/Platform/Video/GFXDevice.cpp`) resumes
    tracking exclusively for its swapchain presentation work via
    `Attorney::AllocationTrackerGFX::ScopedPresentationResume` and restores the
    suspended state before returning. If a prior listener short-circuits
    `FRAME_EVENT_ENDED`, `GFXDevice` does not run and `EndMidFrameTracking()`
    invalidates the sample (`frame_end_aborted` / `missing_present_segment`).
  - `EndMidFrameTracking(frameEndOk, fixedSteps)` closes the epoch after
    `FRAME_EVENT_ENDED`, before `Kernel::idle()` and
    `ResourceCache::OnFrameEnd()`, and publishes a
    `Memory::FrameAllocationSnapshot`.

If `SuspendMidFrameTracking()` or `EndMidFrameTracking()` observes any
unretired worker ticket for the active epoch, it marks the sample invalid
(`outstanding_at_suspend` / `outstanding_at_end`) rather than blocking or
contaminating the next frame.

### Worker tickets and `enqueueJoined`

See [Threading](threading.md#allocation-tickets-and-enqueuejoined) for the full
`TaskPool` contract:

- Worker tasks only inherit the active frame's epoch and tag if they are
  *structurally joined* to the frame: either they are submitted via
  `TaskPool::enqueueJoined(...)` (the required form for children of a bottom-up
  joined graph) or their parent task currently carries an active ticket. A
  non-null parent alone does not ticket a task.
- Plain `TaskPool::enqueue(...)` of a root task, or of a child of a detached
  parent, is detached/unticketed.
- Waiting on an unticketed task from a tracked thread (`TaskPool::wait` /
  `Wait`) increments `_unticketedWaits` and fails coverage (`unticketed_join`)
  in `Gate` mode.
- Inline `REALTIME` tasks execute under the caller's lexical epoch, tag, and
  allowance reason across both body and inline completion; deferred completions
  on the main thread are never frame-owned.
- `Parallel_For` worker helpers acquire a short-lived
  `Attorney::AllocationTrackerTaskPool::ScopedParallelForHelperTicket` inside
  the active partition window and retire it before decrementing
  `state->_active`, keeping unstarted queued helpers from holding tickets past
  `Parallel_For`'s return.

### Allowance policy

`Memory::ScopedAllowHeapAllocation(AllowReason)` temporarily marks allocations
on the current thread as allowed. `Memory::AllowReason` (`AllocationTracker.h`)
starts empty except for `AllowReason::NONE`, `AllowReason::FRAME_ARENA_SHRINK`
(frame-arena slab release during reset/shrink) and the final `AllowReason::COUNT`
sentinel; every
reviewed exception added later must have a named owner and call-site rationale
and stays within `Config::AllocationTracking::MAX_ALLOW_REASONS` (`16`).

Never add a broad allowance to silence an engine hot-path allocation; fix the
owning subsystem instead. `DebugInterface` (`Source/Core/Debugging/DebugInterface.cpp`)
reports live last-frame mid-frame allocation metrics in the editor overlay while the
runtime switch is on.

### Smoke usage, schema, and budgets

Constants live in `Config::AllocationTracking` (`Source/EngineConfig.h`):

- **Warmup:** `SMOKE_WARMUP_PRESENTS = 60`. Measurement begins at present 61
  and runs through the target present count (excluding the readback capture
  frame).
- **Default steady-state Gate budgets:** `0` disallowed count, `0` disallowed
  bytes, `0` allowed count, and `0` allowed bytes (enforced in
  `MidFrameAllocReducer::finalize()` in `Source/Core/RenderSmokeTest.cpp` and
  independently recomputed by `Read-MidFrameAlloc` in
  `Tools/FrameworkSmokeTest.ps1`).
- **Overhead budget:**
  - *Release:* `0` bytes RAM, `0` instructions (`DVD_ALLOCATION_TRACKING == 0`).
  - *Debug / Profile (runtime switch off, the default):* one TLS load/branch per
    allocation, and no tracker work beyond the switch check in
    `BeginMidFrameTracking()`; fixed
    tracker tables (`TAG_TABLE_SIZE = 64`, `MAX_ALLOW_REASONS = 16`,
    `RECORD_VERSION = 1`), no per-frame heap allocations inside the tracker
    itself.
- **Engine CLI:** `--smokeMidFrameAllocs=report` or `--smokeMidFrameAllocs=gate`
  (requires `--frameworkSmokeTest`, valid only when `DVD_ALLOCATION_TRACKING`
  is `1`, and `gate` requires `DVD_ALLOCATION_GLOBAL_OBSERVER == 1`, rejecting
  ASan/Release).
- **Windows supervisor:** `Tools/FrameworkSmokeTest.ps1 -MidFrameAllocations Off|Report|Gate`
  (default `Off`; `Report` and `Gate` require `-Configuration Debug` with at
  least `SMOKE_WARMUP_PRESENTS + 1` presents; `Gate` cannot be combined with
  `-PerfMode`, `-TracePipelines`, `-EditorPaused`, `-MaterialDebugView`,
  `-SerialViewRecording`, or `-RenderDocInjectExe`).
- **Record schema:** `RenderSmokeTest` emits one `MID_FRAME_ALLOC` line in
  `events.log` strictly before `RESULT`, and matching keys in `result.txt`
  (`run_id` and `target` are shared with the base `result.txt` header):
  `version`, `run_id`, `mode`, `coverage`, `mimalloc`, `global_new`,
  `optick_capture`, `perf_mode`, `editor_paused`, `material_view`,
  `serial_view_recording`, `renderdoc_capture`, `pipeline_trace`, `warmup`,
  `target`, `measured_frames`, `measured_presents`, `fixed_steps_total`,
  `minimized_frames`, `disallowed_count_total`, `disallowed_count_max`,
  `disallowed_bytes_total`, `disallowed_bytes_max`,
  `disallowed_peak_request_max`, `allowed_count_total`, `allowed_count_max`,
  `allowed_bytes_total`, `allowed_bytes_max`, `allowed_peak_request_max`,
  `allowed_reasons`, `origin_*` (`global_new`, `eastl_extended`,
  `eastl_allocator`, `dvd_allocator`, `task_queue`, `frame_arena_slab`,
  `command_memory`, `ecs_pool`, `script_vm`), `tag_<phase>_count` and `tag_<phase>_bytes`,
  `ext_*_count` / `ext_*_bytes` (`imgui`,
  `vulkan`, `vma`, `fontstash`, `jolt`, `detour`, `pugixml`), `unticketed_waits`,
  `late_admissions`, `first_offending_epoch`, `first_offending_present`,
  `failure_reason`, `render_outcome`, `alloc_outcome`.
- **Optick capture guard:** `MidFrameAllocReducer` tracks
  `Profiler::IsCaptureActive()` and `Profiler::CaptureGeneration()` from warmup
  completion through the end of the window. Any Optick capture during the window
  sets `optick_capture=1` and fails `Gate` with `mid_frame_alloc_coverage`
  (`optick_capture_active`), without failing `Report`.
- **Supervisor classification:** `FrameworkSmokeTest.ps1` independently
  verifies the `MID_FRAME_ALLOC` record against `result.txt` and classifies
  Gate failures as `mid_frame_alloc_coverage` or `mid_frame_alloc_budget`
  without triggering GPU recovery.

## Frame arenas

Frame-lifetime scratch memory comes from bump allocators in
`Source/Core/Memory/` instead of the heap. Consumers adopt them per subsystem.
The first is the AI tick: `AITeam::getFrameEntityList`
(`Source/AI/ActionInterface/AITeam.cpp`) snapshots team members into a
`frame_vector` for `AITeam::update`, `processInput` and `processData`.
The design rationale is recorded in
[0003: Frame arena lifetime](../decisions/0003-frame-arena-lifetime.md).

### Types

- `LinearArena` (`FrameArena` alias, `LinearArena.h`): single-owner-thread bump
  allocator over a chain of 64-byte-aligned `ArenaSlab`s. `allocate`, `emplace`
  and `allocateArray` accept only trivially destructible types; typed counts are
  checked before multiplication. `mark`/`rewind` and RAII `ScopedArenaMarker`
  provide LIFO scopes. Slabs only come from `SlabSource`, which wraps the aligned
  allocation in `ScopedHeapSeam(AllocationOrigin::FRAME_ARENA_SLAB, bytes)` so growth is
  counted (and disallowed mid-frame) exactly once, with no silent fallback. Both
  arena types reject zero and non-power-of-two alignments in every build, because
  the bump arithmetic masks with `alignment - 1`.
- `ConcurrentLinearArena` (ring arena): any-thread allocation, with an admission
  gate (`closeAndDrain`/`openAdmission`), a reset serial checked before any slab
  pointer is read, and growth under a mutex. Typed `emplace`/`allocateArray` hold
  admission across both the raw allocation and the placement construction (an
  RAII guard, released if a constructor throws), so `closeAndDrain` waits for the
  constructor. Raw `allocate` releases admission on return; the caller owns the
  writes and must finish them before the slot is closed. `Memory::FrameRingArena(slot)`
  provides one per frame in flight. `GFXDevice::frameStarted` calls
  `ResetFrameRingSlot` (after the uniform arena `beginFrame`) and
  `frameEnded` calls `EndFrameRingSlot` before `flushWindow()`; no ring memory may
  be written after the slot is submitted to the GPU.
- `Memory::ThreadFrameArena()`: the calling thread's arena. The main thread resets
  at `Kernel::onLoop` via `Memory::OnFrameEnd()`. Pool workers reset lazily,
  see below.

### Lifetime rules

- Work units: `TaskPool::runTask` and each `Parallel_For` helper run inside a
  `ScopedFrameArenaWorkUnit`. A top-level unit resets its worker's arena if a
  frame epoch passed since the thread's previous unit; nested/stolen units never
  reset and pin whatever they allocated past the enclosing `ScopedArenaMarker`
  (`_pinClamps`). A nested unit also inherits the enclosing unit's epoch
  (`CurrentUnitEpoch()`) and does not advance the thread's reset bookkeeping, so
  `frame_*` containers created in the outer unit stay valid across a frame-end
  epoch change while the outer unit is live. `OnThreadIdle()` performs the same lazy reset for idle workers.
- Arena memory is valid until the owning thread's next reset: for the main thread
  until the next `OnFrameEnd`; for a worker until its next top-level unit after an
  epoch bump. Join workers before frame end if their data is consumed on main.
- Never store arena pointers or `frame_*` containers in persistent objects, statics,
  `thread_local`s or task completion callbacks. Threads that are not frame
  participants (Console, Jolt, audio) must check `ThreadFrameArenaAvailable()`.
- A thread exit destroys its arena and releases its telemetry slot, retiring its
  final growth/oversize/pin counters exactly once. Threads beyond
  `MAX_TELEMETRY_SLOTS` publish through telemetry embedded in their own thread
  state, linked into a mutex-protected overflow registry that stats and warning
  readers walk only while overflow threads exist; thread exit unlinks under the
  same mutex, so each overflow thread keeps its own reset epoch, peak and warning
  state.

### EASTL adapters and `FrameFormat`

- `EASTLFrameAllocator` is stateless (routes to `ThreadFrameArena()`, all instances
  equal, `deallocate` is a no-op). Debug/Profile builds stamp it with
  `CurrentUnitEpoch()` and flag use across epochs. `EASTLArenaAllocator<Arena>` is
  bound to one arena; moves copy the pointer because EASTL swaps allocators back
  during vector moves. Aliases: `frame_vector`, `frame_hash_map`, `frame_string`;
  `IsFrameAllocated<T>` supports `static_assert`s in persistent storage. These are plain
  EASTL containers: validate externally sourced counts before calling them.
- `Util::FrameFormat(fmt, args...)` (`FrameFormat.h`) returns a NUL-terminated
  `std::string_view` in the thread arena, reserving a bounded tail window, trimming
  it and retrying with the exact size on overflow. It never truncates and is
  reentrancy-safe for custom formatters.

### Configuration, telemetry, checks

Constants are in `Config::FrameArena` (`EngineConfig.h`): initial sizes, slab
min/max growth, shrink interval (`120` resets, `125%` headroom), soft/long-lived
warning limits. `Memory::GetFrameArenaStats()` (main thread) returns capacity,
peaks (sampled at every reset from the cursor and the arena's window peak, so
rewound allocations count), growth/oversize/pin counters, ring usage and stale thread counts;
`OnFrameEnd` logs each warning once per thread slot or overflow thread, emitting them after
releasing the overflow lock. Warnings are logged only in Debug/Profile builds while
the runtime allocation switch is on; Release compiles out the warning collection and
logging (it logged them before the switch existed). The counters behind
`GetFrameArenaStats()` are arena bookkeeping and stay in every build. Exporting these to the
smoke `MID_FRAME_ALLOC` record is deferred. Debug/Profile builds check owner
thread, LIFO markers and generations; Debug fills with `0xCD`/`0xDD`;
ASan builds poison unused arena ranges. Slab release during shrink runs inside
`ScopedAllowHeapAllocation(AllowReason::FRAME_ARENA_SHRINK)`.

## Object pools

`ObjectPool<T, N, allowResize>` (`Source/Core/Headers/ObjectPool.h`) maps
`PoolHandle`s (`Source/Core/Headers/PoolHandle.h`) to objects. The engine user
is `GPUBuffer::GPUBufferPool`. Contract:

- `PoolHandle` stays 32 bits: a 16-bit slot id (`0` is invalid), an 8-bit
  generation and an 8-bit tag. A `static_assert` guards the size.
- `find` and `findUnlocked` cost a bounds check, a generation compare and an
  array read. They read the slot id only from the caller's handle.
- A slot is free when its object pointer is `nullptr`. Free slots form an
  intrusive FIFO list: a free slot's stored `_id` holds the next free index, so
  the list needs no extra memory. Allocation pops the head and freeing appends
  to the tail, both O(1). Freeing bumps the slot's generation.
- Reuse is oldest-first. A freed slot comes back only after every other free
  slot, so a stale handle matches a new object only after about
  256 × (free slot count) allocations instead of 256. This lowers ABA risk but
  does not remove it: in a nearly full pool a busy slot's generation can still
  wrap. Callers must not keep stale handles and rely on `find` failing forever.
- Handle ids carry no ordering or compactness guarantee. Code that sorts by
  `PoolHandle` (for example `RenderBinGeometrySortKeyLess`) only groups equal
  handles.
- A full pool grows by doubling when `allowResize` is set, up to 65535 slots,
  and the new slots join the tail of the free list. A full pool without
  `allowResize`, or one at the slot limit, calls `DIVIDE_UNEXPECTED_CALL`.
- `allocate` constructs and `deallocate` destroys outside the pool lock. The
  `*Unlocked` variants expect the caller to hold the lock through
  `ScopedLocker` or `ScopedSharedLocker`.
