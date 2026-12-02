# Memory and allocation tracking

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Allocation tracking

Steady-state frames must not perform unbudgeted heap allocations inside the
mid-frame window. `AllocationTracker` (`Source/Core/Memory/Headers/AllocationTracker.h`,
`Source/Core/Memory/AllocationTracker.cpp`) measures mid-frame heap activity on
the main thread and on frame-owned worker tasks without changing `Release`
builds.

### Contract

- **Compiled in** for `Debug` and `Profile` builds (`DVD_ALLOCATION_TRACKING`,
  defined as `1` when `_DEBUG` or `_PROFILE` is set, and `0` in `Release`).
  Zero tracker or observer symbols remain in `Release`.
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
     `COMMAND_MEMORY`, `ECS_POOL`) and suppresses double-counting through inner
     global `operator new`.
   - `Memory::RecordExternalRequest` records explicit external seams
     (`ExternalAllocationOrigin`: `IMGUI`, `VULKAN`, `VMA`, `FONTSTASH`,
     `JOLT`, `DETOUR`).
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
starts empty except for `AllowReason::NONE` (and `AllowReason::COUNT`); every
reviewed exception added later must have a named owner and call-site rationale
and stays within `Config::AllocationTracking::MAX_ALLOW_REASONS` (`16`).

Never add a broad allowance to silence an engine hot-path allocation; fix the
owning subsystem instead. `DebugInterface` (`Source/Core/Debugging/DebugInterface.cpp`)
reports live last-frame mid-frame allocation metrics in the editor overlay.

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
  - *Debug / Profile (unarmed):* one TLS load/branch per allocation; fixed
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
  `command_memory`, `ecs_pool`), `ext_*_count` / `ext_*_bytes` (`imgui`,
  `vulkan`, `vma`, `fontstash`, `jolt`, `detour`), `unticketed_waits`,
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
