# 0014: Shader and pipeline warm-up

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Status: **planned, except the counters (PR-1), which are implemented.** The
behavior contract is in
[Shader and pipeline warm-up](../architecture/shader-descriptors.md#shader-and-pipeline-warm-up);
this record holds the context and the decisions.

## Context

### PR-1 baseline (counters, implemented)

Measured with the counters of PR-1 (#202) on WarScene: Debug
editor-instrumentation build, RX 9070 XT, 120 presents
(`-DiagnosticPresents 120`), on master `06f9abe2e8` (after #158 and #170) plus
PR-1. Wireframe pipelines are still built eagerly on this master (#193 is open)
and are counted separately; the `PSO` columns below are graphics and compute
only. "Driver cache" is the AMD driver's own on-disk shader cache, which this
repository cannot clear from a run.

| Run | Programs pre / post reveal | PSO miss pre / post | MissMS pre / post | Wireframe miss pre / post | `revealWaitMS` |
|---|---|---|---|---|---|
| Vulkan warm (shader cache and driver cache warm) | 148 / **18** | 0 / 0 | 0 / 0 | 0 / 0 | 14482 |
| Vulkan cold (`Cache/Shaders/Debug/Vulkan` deleted, driver cache warm) | 91 / 75 | 56 / 52 (2 compute) | 20.0 / 17.0 | 36 / 48 | 24173 |
| Vulkan cold, driver cache also cold (earlier head, before #158 and #170, so not directly comparable) | 101 / 65 | 64 / 44 | 4011 / 11371 | 42 / 42 | 84486 |
| OpenGL warm | 148 / 18 | no pipeline counters | n/a | n/a | 17059 |

Every run loads 166 programs in total. **A warm Vulkan run still loads 18
programs after the reveal**, so the contract's `postRevealPrograms=0` target is
not met yet; PR-4 and PR-5 check against this figure. Pre-reveal pipeline hits on
a warm run are 182 graphics and compute plus 139 wireframe. The 17 to 20 ms of
miss time in the second row is the warm driver cache serving the misses; the
third row, on a cold driver cache, cost 4.0 s before the reveal and 11.4 s
after it. A cold figure on the current head with the driver cache cleared has
not been measured.

The `revealWaitMS` column was stamped after the first splash render; the counters now stamp it
at the top of `Kernel::startSplashScreen`, as the contract says, so the new stamp also includes the
time before the first present. A warm Vulkan re-run on master `349cfb2986` (after #188 and #195)
plus PR-1 gave `revealWaitMS=8700.5`, `postRevealPrograms=18`, 0 post-reveal PSO misses and 182
pre-reveal PSO hits. The lower figure comes from the master merge (most likely #195 and #188) and
run-to-run variation, not from the stamp move; no further split was measured.

### Earlier measurement (before the counters)

Measured on WarScene (Debug editor-instrumentation build, RX 9070 XT, MSAA 4,
300 presents, `--smokePipelineTrace`). **The pipeline rows come from a binary
that still built wireframe pipelines eagerly, so the cold miss counts and times
are upper bounds**, not figures for a build with lazy wireframe (#193, open).
Master builds wireframe pipelines eagerly: a warm run creates 190 of them next
to 212 graphics and 21 compute pipelines, and with #193 it creates none. The
PR-1 baseline above supersedes the pipeline rows; the stage-cache rows are not
re-measured.

| | cold (`Cache/Shaders` deleted) | warm |
|---|---|---|
| Stage cache | 62 hits, 259 misses, 95.3 s summed across loader threads | 321 hits, 0 misses, 222 ms |
| Pipeline creations (include eager wireframe) | 287: 165 misses cost 15.17 s on the render thread (about 92 ms each), 122 hits | 380, all hits, 42 ms (0.11 ms each); from the older eager-wireframe binary, master today is 212 + 21 + 190 = 423 |
| Pipelines created after `SCENE_READY` (include eager wireframe) | 158 (presents 1-30) | 99 (presents 1-5) |
| Programs ready at the reveal | 115 of 166; 51 arrive later | 163 of 166 |

Cold means `Cache/Shaders` was deleted, which also removes the
`VkPipelineCache` file; the driver's own cache was probably still warm, so the
cold pipeline cost is a lower bound.

Warm runs are already solved for pipelines: the persisted `VkPipelineCache`
serves every one. Cold runs have two problems:

- The render thread spends up to about 15 s inside `vkCreateGraphicsPipelines`
  on cache misses, inside `VK_API::bindPipeline`. That is an upper bound for the
  reason above: part of it is wireframe pipelines.
- Programs are requested lazily, on the first `Material::canDraw` of each
  stage pass. The splash reveal (`Kernel::splashRevealReady`) fires as soon as
  any scene draw, such as the sky, was submitted, so most programs and
  pipelines are still missing when the scene is shown.

Unreal (PSO precaching and bundled PSO caches), Unity (PSO tracing and
`GraphicsStateCollection`) and Godot (pipeline compilations) all converge on
the same shape: record what a scene needs, replay it during loading, and keep
the first on-screen frames free of compilation.

## Decision

1. **Record and replay.** Each scene keeps a binary warm-up record in the local
   cache: the shader program descriptors and the non-wireframe pipeline keys it
   used, stored as descriptors, never as runtime handles. Records live under
   `Cache/Warmup/<BuildType>/<Backend>/`, outside `Cache/Shaders/`, because
   `ShaderCache::PruneVariants` deletes every unknown folder in a shader backend
   directory once it has more than `Config::Shaders::MAX_CACHE_VARIANTS`.
   Reserving a folder name in the pruning code was rejected as the weaker
   option: a separate root cannot be reached by the pruning at all, and it
   survives deleting `Cache/Shaders` to force a cold run.
   Loading the scene replays the record, requesting the programs and priming
   the pipelines before the reveal.
2. **Reveal gate.** The splash is held until the recorded programs are ready or
   failed and the recorded pipelines are primed, with a **60 s cap**
   (`Config::Startup::WARMUP_REVEAL_TIMEOUT_MS`, proposed) timed from the call
   to `Attorney::ProjectManagerKernel::loadStartupProject` in
   `Kernel::initialize`, a point that exists before and after #194. The cap
   waives only the warm-up condition, never the stable-frames or scene-draw
   conditions. `Config::Startup::SPLASH_REVEAL_TIMEOUT_MS` (15 s) keeps its
   meaning as the bound of the synchronous warm-up loop. See
   [Reveal cap](../architecture/shader-descriptors.md#reveal-cap).
3. **Local records only.** Records live under `Cache/Warmup/` and are never
   committed. They hold descriptors, not driver output, but they describe what
   one machine's build and scene bound, so a committed seed would go stale and
   mismatch other builds. Committed seeds may be reconsidered later. Wiping the
   whole cache (the editor's "Clear All Cache Items") removes records too, by
   design.
4. **Binary format.** The record is a `ByteBuffer` file with a versioned
   header, in the same style as the other cache files, validated on load and
   ignored when invalid.
5. **Pipeline priming on workers.** Recorded pipelines are built on worker
   threads and destroyed at once, so the first real bind is a `VkPipelineCache`
   hit. The render thread and the `RENDERER` pool never run priming, and at
   most (workers - 1) builds run at once, never fewer than one, where workers
   is the size of the pool doing the priming. Priming bypasses the `WARMUP`
   counters, which describe render-thread creations only.
6. **Derived wireframe variants are excluded and counted apart.** On master
   `VK_API::bindPipeline` builds a wireframe pipeline next to every triangle
   pipeline as the derived `_vkPipelineWireframe` debug variant, eagerly. The
   variant is never recorded or primed. A material whose own fill mode is
   wireframe has an ordinary primary pipeline, which is recorded, primed and
   counted like any other.
   #193 (open) makes it lazy, and PR-5 depends on #193 landing first. The
   counters report wireframe pipelines in their own fields, and the
   `postRevealPso*` fields cover graphics and compute only.
7. **Enumeration is deferred.** Deriving the program set from materials for
   runs that have no record is not part of this work. A naive enumeration of
   WarScene's 1,647 material instances gives about 98.8k combinations that
   collapse to 166 programs, which makes it a separate, later decision.
8. **`VK_EXT_graphics_pipeline_library` is out of scope.** It is evaluated
   inside the asynchronous pipeline compilation work, not here.

### Ownership split with asynchronous pipeline compilation

| Owner | Responsibility |
|---|---|
| Warm-up | Which programs and pipeline keys a scene needs, when they are requested (scene load and splash), the record file, the reveal gate, and the counters |
| Asynchronous pipeline compilation (future) | How a key is compiled off the render thread, the pending, ready and failed state of each `VK_API::_compiledPipelines` entry, skipping draws until a pipeline is ready, and pipeline lifetime |
| Shared | A pure, thread-safe pipeline build function that takes a `Pipeline` and a `VKRenderingSignature` and reads no `VKStateTracker` state (PR-2) |

When asynchronous compilation lands, warm-up hands its recorded keys to the
pending table instead of building and destroying pipelines itself. The record,
the gate and the counters do not change.

### Delivery

| PR | Content | State |
|---|---|---|
| PR-0 | This record and the contract section | docs only |
| PR-1 | Counters and the cold and warm baseline | implemented |
| PR-2 | Pure pipeline build function; no behavior change | planned |
| PR-3 | Record writing and reading | planned |
| PR-4 | Program replay and the reveal gate | planned |
| PR-5 | Pipeline priming on workers; OpenGL link slices | planned |
| PR-6 | Enumerating programs from materials | deferred |

## Consequences

- The contract fixes the counter names, record location and reveal rule before
  any code depends on them. The names `.dvdwarm`, `WARMUP_RECORD_MAX_AGE_RUNS`,
  `WARMUP_GL_FRAME_BUDGET_US` and `WARMUP_REVEAL_TIMEOUT_MS` are proposals and
  do not exist in the source yet.
- Three open pull requests touch these claims: #193 (lazy wireframe, needed
  before PR-5), #194 (asynchronous scene load, which the cap's start point is
  written to survive) and #195 (DDS cooking on `LOW_PRIORITY`, which post-reveal
  priming would share). The architecture guide lists each dependency.
- Cold splash time grows, bounded by the 60 s cap, in exchange for a first
  frame that does not stall on compilation.
- A stale record compiles programs a scene no longer uses; aging entries out
  after a number of runs bounds that cost.
- Replay requests each recorded program directly through `CreateResource` from
  a non-blocking `DONT_CARE_NO_IDLE` task on `ASSET_LOADER`, which a waiting
  thread cannot steal and which does not wait on its own loads, not through `ShaderComputeQueue`,
  with its own in-flight limit (`Config::Shaders::WARMUP_MAX_PROGRAMS_IN_FLIGHT`,
  proposed, default 15) that frees a slot once a request's state is anything
  other than `RES_CREATED` or `RES_LOADING`, so cache hits and main-thread
  completions free it too and nothing is counted from a main-thread callback.
  Replay takes its own reference to every program and releases a failed
  program's at once, so later requests for the same hash stop receiving the
  failed object as a cache hit; the others are held until the reveal plus a few
  frames, and then only once they have settled, because a cap-forced reveal can
  come while a replay-only load is still running and dropping its last
  references would free a program the build still writes to. What replay does with the request's reference depends on `wasInCache`
  and the outcome, so it calls the `wasInCache` overload of `CreateResource`. The
  reveal gate waits for an "all requests issued" flag and then checks every held
  handle with `ResourceCache::Inspect`, treating a freed handle as settled, rather
  than trusting the task counter. The replay task keeps polling after it has
  issued everything, so it can release failures as they settle, and it stops on a
  cancel flag. Shutdown and abandoned starts set the flag (owned by the `Kernel`
  instance and cleared when replay is enqueued, so an editor restart starts clean),
  wait for the task and for settling (bounded, which only bounds that wait), and
  release. They release again after the first `waitForAllTasks( true )` loop of
  `Kernel::shutdown`, which finishes every running build, and before
  `ResourceCache::Stop()`. Every replayed entry has settled by then, so none is
  left to the leak report; a build that never finishes would already hang that
  wait, as it does on master. See
  [Program replay](../architecture/shader-descriptors.md#program-replay).
  Materials still step through `ShaderComputeQueue`, which only
  advances from `GFXDevice::idle`, but their descriptor hashes now find the
  replayed programs, so those steps become cache hits. PR-4 must measure the idle
  steps materials still need.
- `Material::computeAndAppendShaderDefines` reads `RenderStagePass::_index`
  (the world ambient-occlusion layer) while `Material::shaderInfo` slots are
  keyed by stage, pass and variant. Whether two layers can share a slot is not
  settled; PR-3 must settle it before records are trusted.
