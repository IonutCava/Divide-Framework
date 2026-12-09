# Shaders and descriptors

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Entry points

- `Source/Platform/Video/Shaders/ShaderProgram.cpp` loads shader source and manages compilation and caches.
- `GLSLToSPIRV.cpp` compiles Vulkan shader stages.
- `ShaderDataUploader.cpp` serializes reflection and shader data.
- `GFXDevice.cpp` registers descriptor bindings.
- `assets/shaders/glsl/` contains shader declarations and shared shader code.
- The OpenGL and Vulkan shader backends consume the shared program and descriptor data.

## Shader flow and caches

`ShaderProgram` loads GLSL, preprocesses it, creates SPIR-V where needed,
builds reflection data, and passes the results to the backend. OpenGL consumes
GLSL; Vulkan consumes SPIR-V. Reflection is shared by both.

OpenGL's SPIR-V ingestion path is not supported by the current configuration;
keep OpenGL on GLSL unless that path has been validated. Check
`XML/config.xml` and the shader cache settings before changing backend inputs.

Editing a shader atom recompiles every program that includes it.
`ShaderProgram::OnAtomChange` runs on the main thread, called from
`FileWatcherManager::update()` in the kernel loop, and scans each program's
`_usedAtomIDs` under a shared `s_programLock`. Loads run on loader tasks, so a
load builds the new atom set locally and publishes it under an exclusive
`s_programLock`; the scan never sees a set that is being rebuilt. A successful
load replaces the set. A failed load adds its atoms to the existing set, so
fixing the atom that broke the load still triggers a recompile.

`UnregisterShaderProgram` clears the program's slot in `s_shaderPrograms`, so
`OnAtomChange`, `RebuildAllShaders` and `RecompileShaderProgram` skip empty
slots. Unregistering also drops the program's queued recompile and pending
retry. `s_recompileQueueLock` guards both recompile queues. Code that also
needs `s_programLock` takes that lock first, and `Idle` never holds the queue
lock while a program recompiles. `Idle` reads `s_queuedRecompileCount` first
and skips the lock when nothing is queued.

Before `Idle` recompiles a program it takes a resource cache reference to it
(`ShaderProgram::RetainRegisteredProgram`, through
`ResourceCache::RetainResource`), while `s_programLock` shows the
program is still registered. Releasing the last other handle during the
recompile therefore cannot unload it. `Idle` releases its reference after
queueing any retry; if that was the last reference, the unload drops the retry.
A program that is no longer registered is skipped.

Preprocessing must fail explicitly on missing shader sections, unresolved
includes, invalid reflection, or incompatible cache data. Do not silently drop
shader source or pass incomplete binary data to a backend.

Keep shader declarations, generated headers, reflection serialization, cache
compatibility, and both backend consumers consistent. A source change that
alters any of these contracts may require a cache-version update.

### Cache layout

Everything lives under the git-ignored `Cache/Shaders/<BuildType>/<Backend>/`,
so every checkout and worktree starts cold. `ShaderCache::BackendDirectory`
gives each render backend its own directory.

| Path below the backend directory | Contents | Written by |
|---|---|---|
| `<variant>/Text/<stage>` | Preprocessed GLSL | `ShaderProgram::SaveToCache` |
| `<variant>/SPV/<stage>.spv` | SPIR-V | `ShaderProgram::SaveToCache` |
| `<variant>/Refl/<stage>.refl` | Reflection, atom list, source fingerprint | `Reflection::SaveReflectionData` |
| `<variant>/Bin/<name hash>.glbin` | OpenGL program binary | `glShader::saveProgramBinary` |
| `pipeline_cache_<vendor>_<device>.dvd` | Vulkan pipeline cache | `VK_API::savePipelineCache` |

`<stage>` is `<source stem>.<Stage>[.<variant>][.<defines hash>][.p<preceding stages hash>]`,
built in `ShaderProgram::loadInternal`. The `.p` part is left out for the first
stage of a program, where that hash is zero. Cache paths can pass 260
characters in deep checkouts such as T3 worktrees, so the Windows executables
declare `longPathAware` in `Source/Executable/utf8.manifest`; that only takes
effect where the system enables long paths. Keep new path parts short.

`<variant>` is 16 hex digits: the fingerprint of the generated shader header
combined with `s_shaderCacheVersion` in `ShaderProgram.cpp`. Send each
generated line through `AppendToShaderHeader` so its stage and content
contribute to it. Bump `s_shaderCacheVersion` when preprocessing or
compilation change meaning, `Reflection`'s `BYTE_BUFFER_VERSION` when
reflection serialization does, and `ShaderCache::BinaryHeader::VERSION` when
the binary file layout does.
`Tools/CheckAssetPaths.mjs` reports malformed shader atom include directives
with the source path and line number.

A different GPU, a configuration change, an engine change that alters the
generated header, or a version bump starts a new `<variant>` folder; nothing
in an older folder is reused. `GFXDevice::postInitRenderingAPI`
queues `ShaderCache::PruneStaleVariantsAsync`, which runs on the low priority
task pool and, in the backend directory of the active build type, keeps the
folder in use plus the most recently used others, up to
`Config::Shaders::MAX_CACHE_VARIANTS`, and deletes the rest.
`ShaderCache::PruneVariants` stamps the folder in use with the current time
first, so recency means "last run that used it". The folder in use is never
deleted, nor is any folder used within `Config::Shaders::CACHE_VARIANT_GRACE_HOURS`,
so a second instance running another variant (another GPU, or an editor left
open) keeps its folder. Every folder in the backend directory counts as a
variant, so keep anything else there a file. Switching between a few GPUs or
branches therefore keeps every one of them
warm. The
pipeline cache files are not pruned: there is one per device and each is
capped.

### Stage cache

A stage is parsed and compiled once, then served from the cache until one of
its sources changes content.

- `ShaderProgram::OnStartup` hashes every `.glsl` file and every atom with
  `ShaderCache::HashSourceText`. Line endings do not contribute. File write
  times are never consulted, so a branch switch, a reset, or a fresh checkout
  that leaves the text unchanged keeps the cache valid.
- A stage's fingerprint is `ShaderProgram::SourceFingerprint`: the hash of its
  source file folded with the hash of every atom it includes, directly or
  transitively. Editing an atom invalidates only the stages that include it.
- The reflection file stores the fingerprint and is written last, through a
  temporary file and a rename, so it commits the entry. A hit needs a matching
  fingerprint, a compatible loose-uniform block layout, and every other file
  the backend consumes: SPIR-V for Vulkan, preprocessed GLSL for OpenGL.
  Anything else is a miss that rebuilds the whole entry. A fingerprint mismatch
  deletes the reflection file first.
- A source or atom without a hash makes its stages uncacheable
  (`LoadData::_sourceFingerprint == 0`) and logs an error; they are rebuilt on
  every run.
- Hot reload refreshes the changed file's hash in `ShaderProgram::OnAtomChange`
  or `loadSourceCode` before the affected programs are rebuilt.
  `OnAtomChange` also advances a source generation that makes every loading
  thread drop its glsw context in `ShaderProgram::loadInternal`, so no thread
  compiles, and caches, the text it parsed before the change.
- `ShaderProgram::HashShaderSources` must key every file an include can name.
  The `Every shader source and include resolves to a hashed file` test fails
  and names the include when one cannot be resolved.

### Driver binaries

Driver binaries skip the driver's own compile on later runs. Each file is a
`ShaderCache::BinaryHeader` followed by opaque driver data.
`ShaderCache::ValidateBinary` rejects a file unless the magic, version, payload
size, payload hash, driver hash, and content key all match, and
`ShaderCache::WriteBinary` writes through `writeFileReplacing`, a temporary
sibling renamed over the target, so a killed run cannot leave a partial file
behind.
`ShaderCache::WriteBinaryAsync` hashes and writes on the low priority task
pool; the render thread only copies the bytes out of the driver. A rejected or
missing binary is never an error: the backend compiles from the stage cache and
saves a new one.

- **OpenGL.** Opt-in through `runtime.useOpenGLProgramBinaries`, off by
  default. One program binary per `glShader` (one separable program per shader
  source file). The content key is `ShaderProgram::DriverInputKey`: every
  linked stage's type folded with a hash of the exact GLSL, or SPIR-V on that
  path, handed to the driver; the driver hash folds `GL_VENDOR`,
  `GL_RENDERER`, and `GL_VERSION`. `glShader::LoadShader` reads the file on the
  loading thread before it takes the module lock; `glShader::uploadToGPU`
  validates it and calls `glProgramBinary` on the render thread, falling back
  to source compilation when the driver refuses it. A program with an
  uncacheable stage, or a driver that reports no program binary formats, never
  uses binaries.

  The default is off because desktop drivers keep their own shader cache, and
  restoring a binary can bypass it. On an RX 9070 XT (WarScene, Debug, 159
  programs) the driver compiles all programs from source in about 0.7 s once
  its own cache is warm, and needs 8 to 12 s to restore them from binaries on
  every run, the same as a cold compile. Measure before enabling it for a
  driver.
- **Vulkan.** One `VkPipelineCache` per device, keyed by vendor ID, device ID,
  driver version, and `pipelineCacheUUID`. `VK_API::loadPipelineCache` only
  reads the file when `runtime.usePipelineCache` is set and discards files
  above `Config::Vulkan::MAX_PIPELINE_CACHE_FILE_BYTES`. Pipelines the cache
  could not serve mark it dirty; `VK_API::savePipelineCacheWhenSettled` saves
  it once `PipelineCacheSaveDue` holds: no pipeline has been compiled for
  `PIPELINE_CACHE_SAVE_QUIET_US`, or `PIPELINE_CACHE_SAVE_MAX_DELAY_US` has
  passed while they keep arriving. A killed or crashed run therefore keeps its
  work. Background saves are best effort, so shutdown writes the file again
  whenever the run compiled a pipeline, and leaves it untouched otherwise.

### Counters and budgets

`ShaderCache::LogStats` writes one console line at shutdown, which the smoke
harness keeps in `console.log`:

```text
[ShaderCache] backend=Vulkan enabled=true stages: hit=.. miss=.. stale=.. hitMS=.. missMS=.. binaries: hit=.. miss=.. rejected=.. saved=.. hitMS=.. missMS=.. prunedVariants=..
```

`stages` counts shader stages loaded by `ShaderProgram::loadSourceCode`;
`stale` counts entries dropped for a fingerprint mismatch. `binaries` counts
OpenGL programs restored from (`hit`) or compiled and saved as (`miss`)
program binaries when those are enabled, and Vulkan pipelines the pipeline
cache did (`hit`) or did not (`miss`) serve, as reported by
`VkPipelineCreationFeedback`. Times are summed across threads.
`prunedVariants` counts the cache folders this run deleted.

A second run of an unchanged scene on the same driver must report `miss=0` and
`stale=0` for stages and `miss=0` and `rejected=0` for binaries. Editing one
atom must report misses only for the stages that include it.

Budgets, verified with `Tools/FrameworkSmokeTest.ps1` runs of
`Projects/Games/Scenes/WarScene` (315 stages, 163 programs) in a Debug build:

- **Loading threads.** A stage cache hit costs at most 2 ms averaged over the
  scene, and a warm run spends under 1 s summed across loading threads on all
  of its stages. A miss is bounded only by glslang.
- **Render thread.** A warm Vulkan run compiles nothing: every pipeline is
  served by the pipeline cache at under 0.2 ms each on average. A warm OpenGL
  run still hands GLSL to the driver at first bind and relies on the driver's
  own cache, about 5 ms per program on average. Saving the
  pipeline cache copies it out of the driver on the render thread, at most once
  per `PIPELINE_CACHE_SAVE_QUIET_US` and only after a pipeline was compiled;
  hashing and file writes never run there.
- **Memory.** One `U64` pair per shader source and atom for the lifetime of
  `ShaderProgram`; with OpenGL program binaries enabled, one binary per
  `glShader` between `load` and the first upload. Shader modules do not keep
  their sources: `vkShader::load` hands the SPIR-V to `vkCreateShaderModule`
  and stores none of the stage data, and `glShader` holds its stages only
  until `glShader::uploadToGPU` links the program (a program that fails to
  link keeps them). For WarScene that is about 3.6 MiB of preprocessed GLSL
  and 6 MiB of SPIR-V that no longer stay resident. Reloading a shader reads
  the stage cache again.
- **Disk.** At most `Config::Shaders::MAX_CACHE_VARIANTS` variant folders
  for each build type and backend, about 13 MiB per `<variant>`
  folder for WarScene (21 MiB with OpenGL program binaries). The pipeline
  cache file is capped at `MAX_PIPELINE_CACHE_FILE_BYTES` and measured about
  3 MiB for WarScene.

## Shader and pipeline warm-up

**Status: the counters are implemented; everything else is planned.** Names
marked *(proposed)* do not exist in the source yet, and the PR column says
which change implements each clause; update this section in that PR. The
rationale and the measurements are in
[decision 0009](../decisions/0009-shader-pipeline-warmup.md).

### Today

- A program is requested on the first draw that needs it: `Material::canDraw`
  calls `prepareShader`, which advances a `ShaderProgramInfo` slot through
  `advanceShaderBuildLocked`. `ShaderComputeQueue` advances only from
  `GFXDevice::idle` and keeps at most 15 loads in flight; loads run on the
  `ASSET_LOADER` pool. Draws are skipped until the program is ready.
- `Kernel::splashRevealReady` lets the splash end as soon as the display stage
  has submitted any scene draw, so a cold run reveals the scene with part of
  its programs and most of its pipelines still missing.
- `VK_API::bindPipeline` looks up `_compiledPipelines` by `VKPipelineCacheKey`
  and compiles a miss on the render thread. The key holds
  `Pipeline::compiledPipelineHash()` (vertex format, multisample count, the program handle's
  `_index` and `_generation`, topology, alpha-to-coverage, fill mode and
  tessellation control points), the blend hash and colour-write mask when
  the device lacks dynamic blend state (`VK_API::s_hasDynamicBlendStateSupport`), and a `VKRenderingSignature`. Cull,
  depth and stencil state are dynamic and are not in the key. The key contains
  a runtime handle, so it cannot be saved as it is.
- The persisted `VkPipelineCache` already serves warm runs; see
  [Driver binaries](#driver-binaries).

### Contract

| Clause | Implemented by |
|---|---|
| **Counters.** Count shader program loads and render-thread pipeline creations (hit, miss and summed milliseconds) from the splash reveal onwards, and the time the reveal waited. They are cheap atomics, work on both backends (pipeline counts stay zero on OpenGL), and print as a `WARMUP` smoke event and in `ShaderCache::LogStats`. | PR-1, **implemented** |
| **Pure build.** Pipeline compilation becomes a function of `(const Pipeline&, const VKRenderingSignature&)` that does not read `VKStateTracker`. A program's `PER_DRAW` layout and dynamic bindings are created when the program loads. The dirty-cache signal is atomic. No behavior change: a warm run keeps every pipeline a cache hit. | PR-2 |
| **Record.** Each scene keeps a warm-up record at `Cache/Shaders/<BuildType>/<Backend>/warmup/<project>/<scene>.dvdwarm` *(proposed)*, outside every `<variant>` folder so variant pruning never deletes it. It lists every program descriptor and every non-wireframe pipeline key the scene bound, stored as descriptors and never as handles, in first-use order. It is written through `FileManagement.h` with an atomic replace on scene unload and shutdown, and merged with the previous record. An entry unseen for `Config::Shaders::WARMUP_RECORD_MAX_AGE_RUNS` *(proposed)* runs is dropped. A record with a bad header, version, size or hash is ignored, never fatal. Records stay in the local cache and are never committed. | PR-3 |
| **Program replay.** When a scene starts loading, its record's programs are requested on `ASSET_LOADER` in first-use order. The handles are held until the reveal plus a few frames, so replayed programs are not unloaded before the scene uses them. | PR-4 |
| **Reveal gate.** `Config::Startup::ShouldPresentSceneFrame` also requires that every recorded program is ready or failed, and (from PR-5) that every recorded pipeline is primed, or that `Config::Startup::WARMUP_REVEAL_TIMEOUT_MS` *(proposed, 60 s from the start of scene loading)* has passed. A scene with no usable record reveals exactly as it does today. | PR-4, PR-5 |
| **Pipeline priming.** Recorded pipelines are built with the PR-2 function on worker threads and destroyed at once, so the first real bind is a `VkPipelineCache` hit. Priming never runs on the render thread or the `RENDERER` pool: during load it uses `ASSET_LOADER` with at most (workers - 1) builds in flight, and after the reveal `LOW_PRIORITY`. On OpenGL, which has no pipeline objects, recorded programs are linked in `validatePreBind` slices inside splash frames of at most `Config::Shaders::WARMUP_GL_FRAME_BUDGET_US` *(proposed)*. | PR-5 |
| **Result.** A warm run, or a cold run with a record, reports `postRevealPrograms=0` and `postRevealPsoMiss=0`. | PR-4 (programs), PR-5 (pipelines) |

Warm-up never changes what is drawn, only when work happens. Wireframe
variants are not recorded and stay lazy. Deriving programs from materials for a
run with no record is deferred.

### Counters

Implemented by `Warmup::Counters` in
`Source/Platform/Video/Shaders/Headers/WarmupCounters.h`, reached through
`Warmup::GetCounters()`. Every event is one relaxed atomic add, so loader
threads and the render thread record without locks or allocation:

- `ShaderProgram::load` counts a program once its load succeeds. Hot-reload
  recompiles are not loads.
- `RecordPipelineCreation` in `VKWrapper.cpp` counts each pipeline built by
  `VK_API::bindPipeline`, as a hit or a miss according to
  `VkPipelineCreationFeedback`, with its elapsed time. It tags the pipeline as
  graphics, compute, or wireframe (a graphics pipeline built with the line
  polygon mode). OpenGL builds no pipeline objects, so its pipeline counts stay
  zero; its program loads are still counted.
- `Kernel::startSplashScreen` marks when the splash appeared, and
  `Kernel::onSplashScenePresented`, the frame at which the splash gives way to
  the scene, starts the "post reveal" counts and fixes `revealWaitMS`. Only the
  first reveal of a run counts. The reveal is not tied to the smoke harness, so
  normal runs count too.

`RenderSmokeTest::Complete` writes one event before `RESULT`, and
`ShaderCache::LogStats` repeats the same text in the shutdown console line:

```text
WARMUP postRevealPrograms=.. postRevealPsoHit=.. postRevealPsoMiss=.. postRevealPsoMissMS=.. revealWaitMS=.. revealed=.. postRevealPsoHitMS=.. postRevealComputePsoHit=.. postRevealComputePsoMiss=.. postRevealWireframePsoHit=.. postRevealWireframePsoMiss=.. postRevealWireframePsoMissMS=.. preRevealPrograms=.. preRevealPsoHit=.. preRevealPsoMiss=.. preRevealPsoMissMS=.. preRevealWireframePsoHit=.. preRevealWireframePsoMiss=..
```

- `postRevealPso*` totals cover graphics and compute pipelines, the kinds a
  warm-up record will cover. Compute pipelines are broken out and included.
  Wireframe pipelines are excluded from those totals and reported separately,
  because they stay lazy.
- `revealWaitMS` is the time from showing the splash to the reveal, so it
  includes the whole scene load. `revealed=0` means the run ended before the
  reveal and every post-reveal field is zero.
- `*MissMS` is the summed time the render thread spent in pipeline creations
  that the pipeline cache did not serve; `postRevealPsoHitMS` is the same for
  hits.

`Source/UnitTests/Test-Engine/WarmupCountersTests.cpp` covers the reveal split,
accumulation across threads, `reset`, and the line format.

### Ownership split with asynchronous pipeline compilation

- **Warm-up owns** which programs and pipeline keys a scene needs, when they
  are requested, the record file, the reveal gate and the counters.
- **Asynchronous pipeline compilation owns** how a key is compiled off the
  render thread, the pending, ready and failed state of each `_compiledPipelines`
  entry, skipping draws until a pipeline is ready, and pipeline lifetime.
- **They share** the PR-2 build function. Once asynchronous compilation exists,
  warm-up hands recorded keys to its pending table instead of building and
  destroying pipelines itself.

### Budgets

The budgets below apply to every hardware tier, because priming and replay run
on workers and never on the render thread. Only the priming concurrency scales:
one build in flight on a machine with four or fewer task-pool workers, and
(workers - 1) otherwise, so a slow CPU stays interactive and a many-core CPU
shortens a cold splash. The tier boundary is a proposal that PR-5 measures.

- **Frame time.** Splash frames stay at or under 16.66 ms, with at most 1 ms of
  warm-up bookkeeping on the render thread. After the reveal, a run with a
  record creates no pipelines on the render thread, so a first-use hitch of
  about 90 ms per pipeline (cold WarScene) becomes about 0.1 ms. On a run
  without a record, behavior and cost are unchanged.
- **Reveal time.** Priming may lengthen a cold splash, never past
  `WARMUP_REVEAL_TIMEOUT_MS`. A warm run must not reveal later than it does
  today.
- **Memory.** The parsed record is transient and freed at the reveal. At most
  one in-flight pipeline per priming worker exists at a time and none is kept:
  the `VkPipelineCache` is the only retained product. Program handles are held
  only until the reveal plus a few frames. A record file is expected to stay
  well under 1 MiB for WarScene (166 programs, about 400 pipeline keys) and
  must stay under a fixed file cap, like `MAX_PIPELINE_CACHE_FILE_BYTES`.
- **Verification.** The smoke harness reads the `WARMUP` counters from
  `events.log`. Cold and warm WarScene runs on Vulkan, and a warm run on
  OpenGL, are the reference; see
  [Rendering smoke diagnosis](rendering.md#framework-smoke-diagnosis).

## Descriptor ownership and layout

The descriptor-set usage order reflects update frequency:

| Usage | Vulkan set index | Typical contents |
|---|---:|---|
| `PER_FRAME` | 0 | Environment and scene-wide data |
| `PER_PASS` | 1 | Pass inputs and lighting data |
| `PER_BATCH` | 2 | Camera, transforms, materials, and indirect commands |
| `PER_DRAW` | 3 | Material textures and per-draw data |

Use descriptor usage names in shaders, not raw set indices. Vulkan uses the
usage order directly; OpenGL flattens usage and slot into binding points.
`PER_DRAW` remains last. Changing the enum order requires updating serialized
reflection data.

Descriptor layouts and pipeline layouts are shared contracts. Keep shader
declarations, generated binding maps, reflection, and backend layout creation
in sync. Push descriptors are per-program; do not overwrite shared layouts with
program-specific layouts.

## Binding and cache lifetime

Material resource bindings are published as immutable revisions. Recorded
commands retain the revision they use, while package and view overrides remain
separate. Replacing a resource publishes a new revision; existing commands may
continue using the old one until their work completes.

`ResourceBindingHandle` owns one reference to a pooled `ResourceBindingSet`.
Copies increment the record's atomic count, moves transfer the reference, and
the final release destroys its retained textures before returning its pool
slot. Independent handles may be used on different threads. Concurrent writes
to the same handle require external synchronization. Borrowed record and slot
pointers must stay within the lifetime of an owning handle.

The ownership budget is one pointer per handle and one `U32` atomic per record,
with natural record alignment. Ownership adds no heap allocation once a pool
slot is available. Copies, moves and unchanged material refresh allocate no
heap memory. Texture retention logging and resource-cache deletion queues are
outside this guarantee. Pool growth may allocate a 256 KiB block when capacity
is exhausted. The pool mutex protects slot allocation and recycling;
texture retention and destruction run outside it. All handles must be released
before static pool teardown.

`Material::refreshResourceBindings` updates the package's existing handle under
the material texture lock. An unchanged cached publication needs only a pointer
comparison and performs no reference-count updates. Replacement releases the
package's previous publication after unlocking. The cache's existing
invalidation path may still release its own references under the texture lock.
If publication fails, refresh clears the package handle and returns false.
Commands continue to retain their own revisions until destruction.

Backend compiled-binding caches are non-owning. Their keys must identify the
resource revision and descriptor slot. A cache miss may cost work; a false hit
can bind stale resources. Clear these caches before tearing down the native
device or context.

Descriptor updates merge active slots until command-buffer flush. Omitted
slots can retain an earlier binding, so callers must explicitly replace slots
that are no longer valid. Fallback resolution may borrow an unchanged set or
use reusable scratch storage; scratch data must not outlive the synchronous
binding call.

Command coalescing must compare active bindings, not unused capacity. Reject
conflicting overlapping updates without partially changing the earlier
command. Keep resource ownership, binding state, and GPU completion as separate
concerns.

## Safe changes

When changing descriptor or shader bindings, review the complete path:

- `GFXDevice::initDescriptorSets()` and shader declarations.
- Generated headers, reflection data, and cache versions.
- OpenGL binding translation and Vulkan descriptor/push-descriptor layouts.
- Pipeline compatibility, dynamic offsets, and cache invalidation.
- Resource revisions, command-buffer ownership, and frame completion.

Use `Source/UnitTests/Test-Engine/ShaderCompilerTests.cpp` for shader and
reflection regressions. CPU-side checks do not replace backend execution or
image-based validation.
