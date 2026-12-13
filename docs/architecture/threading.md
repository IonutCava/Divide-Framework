# Threading and synchronization

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Entry points and ownership

- `Source/Core/PlatformContext.cpp` owns the engine task pools.
- `Source/Rendering/RenderPass/RenderPassExecutor.cpp` prepares render data.
- `Source/Platform/Video/GFXDevice.cpp` queues and submits command buffers.
- Resource implementations own their CPU/GPU synchronization.
- `Source/Utility/ImageTools.cpp` performs background image-cache work.

`PlatformContext` owns the `HIGH_PRIORITY`, `LOW_PRIORITY`, `RENDERER`, and
`ASSET_LOADER` pools. Use these pools for asynchronous engine work rather than
creating ad-hoc threads. The pools and all data captured by their tasks must
outlive the work.

## Tasks and callbacks

Task waits may execute eligible work while waiting. Do not hold a lock across a
wait if the work or a completion callback may need that lock. `Parallel_For`
pulls fixed-size partitions atomically across the caller and available pool
workers, so it completes even when the pool is saturated. Each pool reserves
128 cache-line-sized state slots (8 KiB) using
`Config::MAX_PARALLEL_FOR_STATES`. The caller and each queued helper hold a
`TaskPool::ParallelForStateRef`. The queue stores helper references directly,
so creating loop state and constructing helper entries have a zero heap
allocation budget. Queue storage can still grow under load.
An existing `DELEGATE` is borrowed until `Parallel_For` returns. Other
callables are stored by value on the caller's stack. Active partitions share
the callback, so mutable state accessed concurrently needs synchronization.

`ParallelStableSort` (`Source/Core/Headers/ParallelSort.h`) sorts on the frame
path without allocating. Each `Parallel_For` partition sorts one run with
`eastl::merge_sort_buffer`, then pairwise merge passes alternate between the
data and a caller-owned scratch buffer of at least the same length. The sort is
stable, so its result matches a serial stable sort for any worker count and on
either side of the threshold. Ranges below the descriptor's
`_parallelThreshold`, or too short for two runs of
`Config::PARALLEL_SORT_MIN_PARTITION_SIZE`, sort on the caller. Callers keep
grow-only scratch: `LightPool` one `Light*` per sorted light per render stage
(`Config::Lighting::PARALLEL_SORT_THRESHOLD`), and `RenderBin` one
`RenderBinItem` per item at the bin's high-water mark
(`Config::RENDER_BIN_PARALLEL_SORT_THRESHOLD`). Both use the `RENDERER` pool
and may run inside its tasks; the caller always runs partitions itself, so a
nested call cannot deadlock. Do not use `std::execution` policies on frame
paths: MSVC's parallel algorithms allocate a work queue on every call.

`LightPool::preRenderAllPasses` copies light pointers into a persistent array
under `_lightLock`, releases the lock, and then updates bounding volumes, in
`Parallel_For` partitions of `Config::Lighting::BOUNDS_UPDATE_PARTITION_SIZE`
once the scene has `Config::Lighting::PARALLEL_BOUNDS_UPDATE_THRESHOLD` lights.
`SceneGraph::frameEnded()` applies the node deletions that destroy lights
([Scene loading](scene-loading.md#frame-phases)), so the pointers stay valid
through the render passes without the lock, as they already do for the light
sort.

A helper that starts after the loop returns skips the callback and releases its
reference. Requeueing transfers the reference to the new entry. When all slots
are held, acquiring a slot makes at most one pass through the array, and the
caller processes its partitions inline. Later calls can enlist workers as slots
become available. While waiting for
active helper partitions to finish, every caller helps eligible pool work so
nested pool waits never starve, and the main thread also services main-thread
completion callbacks. Queue background work that must never be stolen by a
task wait (such as navmesh generation and region rebuilds) with
`TaskPriority::DONT_CARE_NO_IDLE`.

Long background work gets its own lane. DDS cache conversions
(`ImageTools::DDSCache::ConversionPool()`) run on the `LOW_PRIORITY` pool, which
has 2 to 4 workers depending on the hardware (`ThreadPoolSizing::LowPriorityWorkers`;
the extra workers come out of the `HIGH_PRIORITY` share, and the memory bound
is in [Asset pipeline](asset-pipeline.md#block-compression-and-the-dds-cache)), at
`TaskPriority::DONT_CARE_NO_IDLE`, never on `HIGH_PRIORITY`: that pool runs the
scene-graph update `Parallel_For` loops, and a frame-thread wait on it would
otherwise pick up a whole texture encode, or wait for the backlog to drain after
a scene switch. Work that must not queue behind conversions on `LOW_PRIORITY`
(deferred scene saves and shader cache driver-binary writes) uses `TaskPriority::HIGH`, which workers and waits take
before the normal queue. Shutdown calls `ImageTools::DDSCache::CancelWrites()`
before it drains the pools, so queued conversions finish at once and each
conversion worker stops within one in-flight step. See
[Asset pipeline](asset-pipeline.md#block-compression-and-the-dds-cache).

The extra conversion workers cost the frame nothing measurable. On the 32-thread
development machine (13 `HIGH_PRIORITY` workers against 15 without the extra
conversion workers) a warm-cache Release WarScene A/B with `-PerfMode`, five
alternating runs each, gave a median 64-frame-block frame time of 14.56 ms against
14.58 ms and a median summed `cpuStageMS` of 4.42 ms against 4.36 ms (per-run range
3.94 to 4.93 ms against 3.92 to 6.41 ms). The reference camera is GPU-bound at
about 14.5 ms, so the stage CPU time is the sensitive number.

Loads get more `ASSET_LOADER` workers than the frame does. Outside a load the
pool runs `ThreadPoolSizing::Counts::_asset` workers (4 to 8). During startup and
every scene load or switch it runs `_assetLoad`: half the hardware threads,
capped at `ThreadPoolSizing::MAX_LOAD_ASSET_WORKERS` (16), and never fewer than
`_asset`. The pool creates `_assetLoad` threads once
(`Kernel::TotalThreadCount`, which also sizes the OpenGL shared-context pool).
`TaskPool::activeWorkerLimit` parks workers whose index is at or above the
limit; a parked worker waits on the limit atomic between tasks, so it costs no
CPU, and `Parallel_For` enqueues helpers only for active workers.
`PlatformContext::beginAssetLoad` and `endAssetLoad` nest on the main thread.
`Kernel` opens a load once the pools start and closes it at the end of
`Kernel::warmup`, after the splash hands off. `Project::switchSceneInternal`
opens one when the scene load begins, and `Project::completeSceneLoad` closes it
on success and on failure. A worker that is already waiting on the queue when
the limit drops may still take one task before it parks.

The boost applies only to non-Debug builds with `runtime.assetLoaderThreads`
left at 0; an explicit count is used for loads too. Measured on the 32-thread
development machine (cold geometry cache, warm DDS cache, three alternating runs
on an otherwise idle machine), 16 workers against 8 took a Release TestGLTF load
from 3.41 s to 2.86 s and WarScene from 1.25 s to 1.22 s. Debug got slower:
TestGLTF went from 23.1 s to 68.4 s, and from 10.1 s to 13.7 s even with
iterator debugging off, because the Debug CRT heap serialises the extra workers.
Parked threads keep their lazily allocated 8 MiB task arenas, and peak private
memory during a load rose by 250 to 400 MB with 16 workers.

A thread that holds an exclusive resource calls
`TaskPool::PushParallelForHelperBlock()` and
`TaskPool::PopParallelForHelperBlock()` around it. While the block is held,
its waits still run queued tasks but leave `Parallel_For` helpers in the queue.
This stops a wait from picking up an unrelated partition, such as another scene
root child, that asks for the same resource and spins on its own lock. Skipped
helpers cost parallelism only, because a `Parallel_For` caller runs every
partition no helper claims. `ResourceLoadLock` holds the block for as long as it
owns a resource hash, because that lock is not reentrant. The block does not
cover ordinary queued tasks, so a stolen asynchronous `Build` could still ask for
a hash its thread owns further down the stack. `ResourceLoadLock` tracks the
hashes each thread owns and treats that case as a fatal unexpected call
instead of spinning forever.

A long-lived orchestrating task, such as the scene loader (`Project::runSceneLoad`),
uses `TaskPriority::DONT_CARE_NO_IDLE` so a wait elsewhere cannot run it nested. While it waits
on its own children it calls `TaskPool::threadWaiting()` rather than spinning, because it occupies
one pool thread. It relies on the main thread flushing completion callbacks at a steady rate;
see [Scene loading](scene-loading.md#asynchronous-scene-loading).

Asynchronous completion callbacks run on the main thread. A `REALTIME` task and
its callback run on the calling thread, so they must not synchronously depend
on the main thread while holding a lock it may need. Callback dispatch releases
its lock between callbacks, allowing callbacks to enqueue or wait for further
work.

`TaskPool::enqueueInternal` stores the task pointer, priority, and optional
completion directly in a queue entry. Creating and moving the entry has a zero
heap allocation budget. The same entry is moved when a waiting thread returns
it to the queue. Growing a queue can still allocate.

`Task::Body` owns up to 64 inline bytes within the existing 128-byte task slot.
`TaskPool::Completion` owns up to 32 inline bytes and follows the task through
requeues before moving to the main-thread completion queue. Both have a zero
heap allocation budget for callables that fit, including their alignment and
nonthrowing move requirements. Larger or incompatible callables use owning
heap storage. Captured values can allocate independently when constructed.
The body releases its captures before the task slot is reusable. A queued
completion owns its captures independently of the task slot.

Use `TaskGroup` for optional batches of child tasks. It joins queued children
when waited or destroyed; captured data and the task pool must remain alive
until then. Empty groups should not create work.

Task bodies and `Parallel_For` helpers run inside a frame-arena work unit, so
`ThreadFrameArena()` is usable inside them. Completion callbacks run on the main
thread later and must not capture worker arena memory. See
[Frame arenas](memory.md#frame-arenas).

### Allocation tickets and `enqueueJoined`

In instrumented builds (`DVD_ALLOCATION_TRACKING`), mid-frame allocation
tracking attributes worker allocations to the active frame through per-task
tickets stored on `Task` (`Source/Platform/Threading/Headers/Task.h`):

- **Structural ticket rule:** a task receives an active frame ticket only when
  it is submitted via `TaskPool::enqueueJoined(...)` (and `EnqueueJoined(...)`),
  or when its parent task currently carries an active ticket. A non-null parent
  alone is not enough: children of a detached parent enqueued with plain
  `TaskPool::enqueue(...)` stay unticketed, and so does any plain root, so
  background work (such as asset loads) is never attributed to a frame.
  Bottom-up task graphs (children enqueued before their joined parent) must
  enqueue each child with `enqueueJoined(...)`: `TaskGroup::enqueue`,
  `RenderPassManager::startRenderTasks` stage tasks, and the particle generator
  partition tasks do so.
- **Unticketed-wait audit:** waiting on an unticketed task (`TaskPool::wait` or
  `Wait`) from a thread currently inside an armed mid-frame epoch increments
  `unticketedWaits` and triggers a `mid_frame_alloc_coverage` (`unticketed_join`)
  failure in smoke `Gate` mode. Make frame-waited roots joined via
  `enqueueJoined(...)` rather than relaxing the audit.
- **Ticket lifetime:** `TaskPool::runTask()` wraps queued task execution in
  `ScopedTaskExecution`, acquiring/restoring the thread's allocation context
  and retiring the ticket *before* signalling task completion or waking waiters.
  `Parallel_For` helpers acquire a `ScopedParallelForHelperTicket` only while
  executing inside the entered `(_active & closed) == 0` window and retire it
  before decrementing `state->_active`, so unstarted helpers left queued on a
  saturated pool never hold tickets past `Parallel_For`'s return.
- **`REALTIME` vs deferred callbacks:** inline `REALTIME` tasks and their
  inline completion callbacks inherit the caller's lexical allocation epoch,
  tag, and allowance reason. Deferred completion callbacks flushed on the main
  thread (`TaskPool::flushCallbackQueue()`) are never frame-owned and run under
  `ScopedUntracked` with no inherited ticket context.

See [Memory and allocation tracking](memory.md#allocation-tracking) for the
full tracking contract.

## Render-stage ordering

Render-stage tasks record into their own command buffers. The main thread
submits those buffers after recording dependencies finish, in GPU submission
order. A stage's CPU recording dependency must be a subset of its submission
dependencies. Keep CPU data dependencies distinct from GPU ordering when
changing the schedule.

Render preparation partitions work and assigns disjoint writes to workers.
Claims or dirty-range locks establish ownership, not publication. Join workers
before uploading or reading their output. Do not let concurrent views mutate
the same camera, package, buffer range, or uniform snapshot.

See [Rendering](rendering.md#stage-dependencies) for the stage contract and
[GPU resources](gpu-resources.md) for frame-slot completion.

## Locks and contention

Cross-thread handoff should use lock-free queues, atomics, or per-worker output
merged after a join. Locks are acceptable on creation, destruction, and
first-use paths, but not on per-node, per-draw, or per-frame paths.

Current state of the hot paths:

- `TaskPool` queues are `moodycamel` concurrent queues. `_taskFinishedMutex`
  and `_taskFinishedCV` only park waiting threads.
- `RenderBin` appends through an atomic index into storage that was sized before
  the parallel fill ([Node-count sizing](rendering.md#node-count-sizing)), and
  `RenderQueue` takes no locks. `VisibleNodeList::append` is lock-free too and
  only takes its spill lock when a culling bound was exceeded.
- `RenderPassExecutor` material lookups use a read-only fast path and take
  `_freeListLock` only on a cache miss. The transform and indirection free
  lists take it only when a `RenderingComponent` is created or destroyed.
- `RenderingComponent` guards its packages and draw commands with per-node
  shared locks. Concurrent stage tasks that visit the same node share the
  reader count but do not block each other.
- `CommandBufferPool` takes an exclusive lock per allocation and release, a few
  times per render stage per frame.

Startup shader programs load on the `ASSET_LOADER` pool through
`ResourceCache::LoadResource` with `waitForReady( false )`, never inline on the
main thread and never on `HIGH_PRIORITY`. Their creators share one counter and
wait for it once, so independent compiles overlap. See
[Startup programs](shader-descriptors.md#startup-programs) for the contract and
the locks involved.

Known contention risks:

- The transform and indirection free lists are scanned linearly under the
  exclusive lock. Their `_gpuData` storage no longer reallocates while render
  workers write into it: slot creation only extends the free list, and
  `RenderPassExecutor::PrepareGPUBuffers` grows `_gpuData` at the start of the
  render phase ([Node-count sizing](rendering.md#node-count-sizing)).
- `CommandBufferPool` could replace its exclusive lock with a lock-free free list.

## Shared state and lifetime

Protect shared mutable state with the owning subsystem's synchronization.
Prefer immutable snapshots when workers need stable data. A raw pointer or
handle does not keep its resource alive unless its type and ownership contract
say so.

Separate CPU task completion from GPU completion. Recorded commands execute
later, during window flush. Keep upload data and resources alive until every
GPU consumer has completed. Do not infer completion from a lock, an elapsed
frame count, or successful command recording.

Frame-arena memory may be handed across threads only for work joined before
frame end (main thread arena) or before the owning worker's next top-level unit;
never publish it past that point. See [Frame arenas](memory.md#frame-arenas).

Scene-graph events and removals are deferred so callbacks can publish new work
without mutating the graph during traversal. Resolve queued removals against
live nodes before destruction. Bounds and transforms must be updated before
concurrent readers use their published snapshots.

AI entities in a team run `processInput`, `processData` and `update` in
parallel (`AITeam`, through `Parallel_For`). Messages between entities go
through `AIEntity::sendMessage`, which only queues the message in the
receiver's `AIMessageInbox` (`Source/AI/Headers/AIMessageInbox.h`). The
receiver handles it at the start of its own next `processInput`, on its own
task. So a message sent during a tick reaches its receiver one AI tick later.

- A queued message stores its sender's GUID, not a pointer. The receiver looks
  the sender up with `AIEntity::FindLiveEntity`, a registry of every
  constructed entity, when it handles the message. A sender that has left its
  team, as a unit does in `WarSceneAIProcessor::DIE` right after it sends
  `HAVE_DIED`, is still found and keeps its team pointer. A destroyed sender
  is skipped, so deleting a unit's node, for example with the editor's delete
  action, cannot leave a dangling sender. Entities are destroyed outside
  `AIManager::update`, through the scene graph's deferred node deletion.
- A destroyed entity removes itself from its team, so deleting a unit's node
  also leaves the team's member map. A destroyed team clears the team pointer
  of every live entity that still points at it, including entities that left
  the team earlier, through `AIEntity::ReleaseTeam`.
- An entity removed from its team stops running `processInput`, so messages
  queued to it after that are never handled. They are freed with the entity.

After the three parallel phases, `AIManager::update` runs
`AIProcessor::postUpdate` for every team member, one entity at a time, on the
thread that called `AIManager::update`. Each phase runs every member once.
During the parallel phases an entity may change only its own processor, its
own unit and node, and its own agent in the team's crowd, and send messages.
It may read other entities, their units and state shared between entities, but
not change them. The per-agent `DivideDtCrowd::setMoveTarget` that
`AIEntity::updateDestination` uses writes only that agent's crowd slot; the
crowd-wide target is set only by the overload without an agent ID, which
nothing calls today, so an agent that joins a crowd starts without a target
until its processor sets one. Joining a crowd adds an agent to the team's
shared crowd, so an entity without one calls `AIEntity::resetCrowd` in its
`postUpdate`.
Damage to another unit, deaths, team membership, shared counters and
scene-graph changes such as reparenting a node are recorded on the processor
and applied in `postUpdate`. `postUpdate` may remove its own entity from the
team with `AITeam::removeTeamMember`. It must not call
`AIManager::registerEntity` or `unregisterEntity`, which lock the manager's
update mutex that `AIManager::update` holds.

`WarSceneAIProcessor` follows this contract:

- `WarScene` registers `WarSceneAIProcessor::BeginTick` as the manager's scene
  callback. It runs before the parallel phases and publishes each team's alive
  count, taken from its member count, and each flag's world position for the
  tick. It also reports a wiped out team to the score callback. During the
  parallel phases the static `_globalWorkingMemory` is read only.
- Attacks, deaths, flag capture, scoring, flag return and flag retriever counts
  are applied in `postUpdate`, in team and member order. Once a flag was
  captured, scored, returned or dropped in a pass, later captures and returns
  of that flag in the same pass are dropped. A flag the other team carries is
  never returned.
- `WarScene::onNodeDestroyInternal`, the scene's hook for a node that is being
  destroyed, calls `WarSceneAIProcessor::OnUnitDestroyed` for a unit node. It
  drops the flag the unit carries at its position and removes the unit from
  every other unit's sensors, target and unit map, and from the flag carriers.
  Deleting a flag node is not handled.

For mapped buffers, uploads, resource retirement, or backend queue changes,
also read [GPU resources](gpu-resources.md).

## Console output

`Console` serializes stream writes, queue draining, and callback dispatch. In
normal deferred mode, INFO entries remain queued until an explicit or periodic
flush. WARNING and ERROR entries request a flush on print; `PRINT_IMMEDIATE`
retains immediate behavior for INFO.

The console lock preserves producer order while entries are enqueued. Output
from a callback waits until the current dispatch completes. Callbacks may
unbind themselves; an unbind from another thread waits for an in-flight
callback. Do not wait in a callback for work that needs the console lock or
call `Console::Start` from a callback. Shutdown drains accepted output.

The editor output window queues complete entries and drains them on the UI
thread. Its bounded queue retains the newest entries when full.

## Vulkan queues

`vkResources.h` defines graphics, compute, and transfer queue types. Several
upload paths still use the graphics immediate-command context, so queue names
do not prove asynchronous execution. An asynchronous queue change must define
resource ownership, barriers, completion, and render-stage ordering together.
