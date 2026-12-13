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
builds reflection data, and passes the results to the backend. Vulkan consumes
SPIR-V. OpenGL consumes GLSL unless [SPIR-V input](#opengl-spir-v-input) is
requested. Reflection is shared by both.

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
  the backend consumes: SPIR-V for Vulkan, preprocessed GLSL for OpenGL, plus
  SPIR-V when [SPIR-V input](#opengl-spir-v-input) is requested.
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

### OpenGL SPIR-V input

`debug.renderer.useSPIRVForOpenGL` in `XML/config.xml` asks the OpenGL backend
to hand stages to the driver as SPIR-V (`glShaderBinary` and
`glSpecializeShader`) instead of GLSL text. `--enableSPIRVForOpenGL` and
`--disableSPIRVForOpenGL` override the loaded setting through
`ResolveSPIRVForOpenGL`; disable wins when both are given. The override
replaces the value in the loaded configuration, so a run that saves its
configuration writes it back to `XML/config.xml`. Smoke runs never save.

A request is not a guarantee. `GL_API::initRenderingAPI` calls
`glShader::ProbeSPIRVSupport` when SPIR-V is requested. The probe runs an
embedded SPIR-V compute program that copies one texel from a `sampler2D` and
one from a `sampler2DArray`, and records a `GLSPIRVSupport` level. It runs
once, so the request has to be in place before the backend starts; without it
the level stays `NONE`.

| Level | Probe result | Programs that use SPIR-V |
|---|---|---|
| `NONE` | Not requested, format not advertised, link failed, or the `sampler2D` texel was wrong | None |
| `SAMPLER_2D_ONLY` | Only the `sampler2D` texel was right | Those whose stages sample nothing but single-sampled `TEXTURE_2D` |
| `FULL` | Both texels were right | All |

`glShader::UsesSPIRVInput` applies the level to one `glShader`, which is one
separable program. All of its stages share the answer, because GL cannot link
SPIR-V and GLSL shaders together; a stage without SPIR-V, or on a
`SAMPLER_2D_ONLY` driver a stage for which `Reflection::SamplesNon2DTexture`
is true, moves the whole program to GLSL. Programs of both kinds are combined
freely in one program pipeline. `glShader::LoadShader` passes the same answer
to `ShaderProgram::DriverInputKey`, so a cached program binary always matches
the input it was built from.

Known driver defects:

- AMD Radeon, driver `26.11.2.261114` (`SAMPLER_2D_ONLY`): a SPIR-V sampler of
  any other dimensionality (`sampler2DArray`, `sampler3D`, `samplerCube`,
  `samplerCubeArray`, `sampler2DMS`, 1D and their shadow forms) reads the
  `GL_TEXTURE_2D` target of its texture unit, in every stage, with no GL error
  or debug message. Storage images and `sampler2D`, including arrays of them,
  are unaffected.
- The same driver crashes in `glGetProgramResourceiv` when asked for
  `GL_UNIFORM` properties of a SPIR-V program, and reports no names for its
  resources. Do not introspect SPIR-V programs; use the shared reflection data.

`Tools/FrameworkSmokeTest.ps1 -Backend OpenGL -OpenGLShaderInput GLSL|SPIRV`
forces either input for one run, so the two can be captured back to back. A
smoke run that probes writes `GL_SPIRV_SUPPORT level=<level>` to `events.log`,
and the runner rejects a `SPIRV` run whose level is not `SAMPLER_2D_ONLY` or
`FULL`.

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
  linked stage's type folded with a hash of the exact GLSL, or SPIR-V when
  `glShader::UsesSPIRVInput` selects it, handed to the driver; the driver hash
  folds `GL_VENDOR`, `GL_RENDERER`, and `GL_VERSION`. `glShader::LoadShader`
  reads the file on the loading thread before it takes the module lock;
  `glShader::uploadToGPU` validates it and calls `glProgramBinary` on the
  render thread, falling back to source compilation when the driver refuses
  it. A program with an uncacheable stage, or a driver that reports no program
  binary formats, never uses binaries.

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

  `VK_API::bindPipeline` compiles the primary pipeline only. The debug wireframe
  variant of a triangle-topology graphics pipeline (`SupportsWireframeVariant`)
  is built by `VK_API::ensureWireframePipeline` the first time a draw with
  `CmdRenderOptions::RENDER_WIREFRAME` runs against that pipeline, from the
  bound logical `Pipeline` and the rendering signature it was bound with, so
  `CompiledPipeline` keeps no builder state. It is stored in
  `CompiledPipeline::_vkPipelineWireframe`, counts towards the same cache
  hit/miss and save-due accounting, and is destroyed with the pipeline when a
  shader reloads. While a reload of the pipeline's program is still pending
  (`VK_API::s_reloadedShaders`), the wireframe draw is skipped rather than
  built from the new stages against the old layout. A failed build is logged
  once and not retried. On OpenGL, the debug wireframe option switches the
  primitive topology and has no pipeline to build.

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
  served by the pipeline cache at under 0.2 ms each on average. A cold run
  compiles one pipeline for each distinct draw state and never a wireframe
  variant unless wireframe drawing is enabled. A warm OpenGL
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

### Startup programs

`GFXDevice::postInitRenderingAPI` creates the engine's built-in programs: Hi-Z
construction and culling, instance count patching, the framebuffer previews, the
box and Gaussian blurs, `display` and `display_depth`, the six `ImShaders`
immediate-mode programs, the three `Renderer` light-clustering compute programs,
and the `PostFX` and `PreRenderBatch` operator programs.

- **Where they run.** Every startup program is created with
  `waitForReady( false )`, so `ResourceCache::LoadResource` queues its build on
  the `ASSET_LOADER` pool at `TaskPriority::HIGH`. None runs inline on the main
  thread (`REALTIME`) and none uses the `HIGH_PRIORITY` pool, which stays free
  for frame-path work. The number of programs compiling at once is bounded by
  the `ASSET_LOADER` worker count (`ThreadPoolSizing`: 4 to 8 workers, and up
  to 16 while startup runs in a non-Debug build; see
  [Threading](threading.md#tasks-and-callbacks)).
- **Where they are waited for.** `GFXDevice`, `ImShaders` and `Renderer` share
  the `loadTasks` counter that `CreateResource` increments and the main-thread
  completion callback decrements. `postInitRenderingAPI` waits on it once, after
  everything is queued, and fails startup with `ERROR_STARTUP_SHADER_LOAD_FAILED`
  if `fbPreviewLinearDepth` did not load. `PreRenderBatch` and `PostFX` keep their
  own counters and wait once each. A constructor that only creates programs and
  pipelines must not wait: `GFXDevice::newPipeline` stores the program handle in
  the descriptor and never reads the program, so the wait that
  `SSAOPreRenderOperator` used to make only delayed queuing the operators that
  followed it. `postLoad` runs on the
  main thread while the wait pumps callbacks, so no startup program becomes
  `RES_LOADED` off the main thread.
- **Locks.** `ShaderProgram::s_atomLock` is held while one program expands its
  includes; `g_cacheLock` is held for the length of one cache file write. Neither
  is held across a wait. `vkShader::LoadShader` looks the module up under a shared
  `s_shaderNameLock`, scans the SPIR-V and calls `vkCreateShaderModule` with no
  lock held, and takes the lock exclusively only to publish the module. Two
  threads that miss on the same module each create one and the loser is
  destroyed. `glShader::LoadShader` still holds the exclusive lock while it
  copies the stage data into a new `glShader`, which makes no driver call: OpenGL
  compiles and links at first bind on the render thread (`glShader::uploadToGPU`).
- **Budget.** `postInitRenderingAPI` logs one line, `Startup shaders: queued in
  .. ms, waited .. ms, total .. ms`, covering the first startup program to the
  end of the wait. In a Debug build on the development machine with a warm
  cache the phase takes under 100 ms on both backends. On a cold `Cache/Shaders`
  it takes about 1.5 s: roughly 0.5 s is glslang building its built-in symbol
  tables on first use, and the remaining compiles stop scaling because glslang in
  a Debug build only runs 1.5 times faster on 8 threads (measured by compiling
  the same 64 fragment shaders serially and from 8 threads). Memory: no new
  allocation; the programs and their loading tasks already existed.
- **Backends.** Vulkan and OpenGL load every startup program on `ASSET_LOADER`
  threads. Neither backend touches a GL context or the Vulkan queues while
  loading: `ShaderProgram::load` produces GLSL, SPIR-V and reflection only.

## Shader and pipeline warm-up

**Status: the counters are implemented (PR-1); everything else is planned.**
Names marked *(proposed)* do not exist in the source, and the PR column says which change implements each
clause; update this section in that PR. The rationale and the measurements are
in [decision 0014](../decisions/0014-shader-pipeline-warmup.md).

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
  `Pipeline::compiledPipelineHash()` (vertex format, multisample count, the
  program handle's `_index` and `_generation`, topology, alpha-to-coverage, fill
  mode and tessellation control points), the blend hash and colour-write mask
  when the device lacks dynamic blend state
  (`VK_API::s_hasDynamicBlendStateSupport`), and a `VKRenderingSignature`. Cull,
  depth and stencil state are dynamic and are not in the key. The key contains
  a runtime handle, so it cannot be saved as it is.
- `VK_API::ensureWireframePipeline` builds the derived debug variant,
  `_vkPipelineWireframe`, on the first wireframe draw for a triangle pipeline.
  The warm-up counters classify it separately. A material whose own fill mode is
  wireframe (scene XML, or the Property window) is a different case: its
  primary pipeline is built with `VK_POLYGON_MODE_LINE` through
  `vkFillModeTable` and is an ordinary pipeline.
- The persisted `VkPipelineCache` already serves warm runs; see
  [Driver binaries](#driver-binaries).

### Dependencies

| Pull request | Claim that depends on it | Needed before |
|---|---|---|
| #193, build Vulkan wireframe pipelines on first use | A run without debug wireframe draws creates no derived variants. | PR-5 depends on lazy wireframe creation. |
| #194, load the startup scene off the main thread behind the splash | The scene load no longer blocks `Kernel::initialize`; the reveal-cap clock below is defined so it means the same on both sides. | Nothing; the contract is written for both. |
| #195, run background DDS cooking on the low-priority pool | Post-reveal pipeline priming and DDS cooking would share `LOW_PRIORITY`. | PR-5 measures its worker budget with both running. |

### Contract

| Clause | Implemented by |
|---|---|
| **Counters.** Count shader program loads and render-thread pipeline creations (hit, miss and summed milliseconds) from the splash reveal onwards, and the time the reveal waited. They are cheap atomics, work on both backends (pipeline counts stay zero on OpenGL), and print as a `WARMUP` smoke event and in `ShaderCache::LogStats`. | PR-1, **implemented** |
| **Pure build.** Pipeline compilation becomes a function of `(const Pipeline&, const VKRenderingSignature&)` that does not read `VKStateTracker`. A program's `PER_DRAW` layout and dynamic bindings are created when the program loads. The dirty-cache signal is atomic. No behavior change: a warm run keeps every pipeline a cache hit. | PR-2 |
| **Record.** Each scene keeps a warm-up record at `Cache/Warmup/<BuildType>/<Backend>/<project>/<scene>.dvdwarm` *(proposed)*, outside `Cache/Shaders/`; see [Where records live](#where-records-live). It lists every program descriptor and every non-wireframe pipeline key the scene bound, in first-use order, with the fields in [Record contents](#record-contents), stored as descriptors and never as handles. It is written through `FileManagement.h` with an atomic replace on scene unload and shutdown, and merged with the previous record. An entry unseen for `Config::Shaders::WARMUP_RECORD_MAX_AGE_RUNS` *(proposed)* runs is dropped. A record with a bad header, version, size or hash is ignored, never fatal. Records stay in the local cache and are never committed. | PR-3 |
| **Program replay.** A non-blocking, unstealable task on `ASSET_LOADER`, enqueued just before the startup scene load is requested, requests each recorded program in first-use order through `CreateResource` on `ResourceCache`, the path `ShaderComputeQueue` uses for materials but not through the queue itself, so it works during master's synchronous load and #194's asynchronous one. At most `Config::Shaders::WARMUP_MAX_PROGRAMS_IN_FLIGHT` *(proposed, default 15, the queue's `MAX_SHADER_LOADS_IN_FLIGHT`)* replayed loads are in flight, counted separately from the queue's. When a material later steps through `ShaderComputeQueue`, its descriptor hash finds the program replay already loaded, so those steps become cache hits; the queue's cap and `ShaderProgramInfo` bookkeeping do not change. Replay holds the handles until the reveal plus a few frames and until each program has settled. The details are in [Program replay](#program-replay). | PR-4 |
| **Reveal gate.** `Config::Startup::ShouldPresentSceneFrame` also requires that every recorded program is ready or failed, and (from PR-5) that every recorded pipeline is primed, or that `Config::Startup::WARMUP_REVEAL_TIMEOUT_MS` *(proposed, 60 s)* has passed; see [Reveal cap](#reveal-cap). A scene with no usable record reveals exactly as it does today. | PR-4, PR-5 |
| **Pipeline priming.** Recorded pipelines are built with the PR-2 function on worker threads and destroyed at once, so the first real bind is a `VkPipelineCache` hit. On Vulkan priming never runs on the render thread or the `RENDERER` pool: during load it uses `ASSET_LOADER` with at most (workers - 1) builds in flight, never fewer than one, where workers is the size of that pool, and after the reveal `LOW_PRIORITY` with the same rule applied to its own size. OpenGL has no pipeline objects, so it links recorded programs on the GL thread, in `validatePreBind` slices inside splash frames; see [Budgets](#budgets). Priming builds bypass the `WARMUP` counters, which describe render-thread creations only: the builder carries a flag that worker priming clears. They still reach the `ShaderCache` binaries counts. Derived wireframe variants are not primed: they must be lazy first (#193, see above). | PR-5, after #193 |
| **Result.** A warm run, or a cold run with a record, reports `postRevealPrograms=0` and `postRevealPsoMiss=0`. `postRevealPsoMiss` counts graphics and compute pipelines only, and derived wireframe variants are counted separately. Runs without debug wireframe draws create no derived variants. | PR-4 (programs), PR-5 (pipelines) |

Warm-up never changes what is drawn, only when work happens. The derived
wireframe debug variants are not recorded; a pipeline whose own fill mode is
wireframe is recorded like any other. Deriving programs from materials for a run with no
record is deferred.

### Where records live

Records are stored under `Cache/Warmup/<BuildType>/<Backend>/`, never inside
`Cache/Shaders/<BuildType>/<Backend>/`. `ShaderCache::PruneVariants` treats
every folder in a backend directory as a cache variant and deletes the least
recently used ones beyond `Config::Shaders::MAX_CACHE_VARIANTS` once
`Config::Shaders::CACHE_VARIANT_GRACE_HOURS` has passed, so a `warmup` folder
there would be deleted as soon as a fifth variant appeared.

The alternative, reserving the name `warmup` in `ShaderCache::SelectStaleVariants`,
was rejected: it keeps the record one rename away from deletion, makes the
pruning rule a list of exceptions that every future non-variant folder has to
join, and ties the record's life to the shader cache. A separate root cannot be
reached by the pruning code at all, and it also keeps records when
`Cache/Shaders` is deleted to force a cold run, which is exactly the "cold run
with a record" case the contract measures. A record is keyed by scene, not by
variant; entries that no longer match a program are harmless and age out.

The editor's "Clear All Cache Items" option (`MenuBar.cpp`, on both the exit
and the restart dialog) ends in `deleteAllFiles( Paths::g_cacheLocation, nullptr, "keep" )`
in `Application.cpp`, which removes `Cache/Warmup` with everything else. That is
intended: a full wipe means a fully cold run. A cold run *with* a record
deletes only `Cache/Shaders`.

PR-3 must add a test that fails if pruning can ever delete a record: it builds a
cache tree with the real record path function, fills the backend directory with
more variants than `MAX_CACHE_VARIANTS`, runs `ShaderCache::PruneVariants` with
no grace period, and checks that every record survives. A second check asserts
that the record directory is not inside `Paths::Shaders::g_cacheLocation`, the
root that `ShaderCache::PruneVariants` scans.

### Record contents

Each program entry stores the full `ShaderProgramDescriptor`. Each pipeline
entry stores, in the order the scene first bound them:

- a reference to its program entry;
- topology;
- fill mode;
- tessellation control points;
- alpha-to-coverage;
- the pipeline's multisample count (`PipelineDescriptor::_multiSampleCount`,
  which `GetVulkanPipelineHash` hashes; it is distinct from the
  `VKRenderingSignature` sample count);
- colour write mask;
- the **full blend states, always**, even on a device with dynamic blend state.
  Records are keyed by `<BuildType>/<Backend>`, not by device, and GPU selection
  (#163) lets one machine switch devices, so the record cannot assume which
  state is dynamic;
- the vertex format (`AttributeMap`);
- the `VKRenderingSignature` (colour formats and count, view mask,
  depth/stencil formats, sample count);
- the frame of first use.

Replay rebuilds the `VKPipelineCacheKey` on the current device, so the stored
blend fields and colour write mask are ignored where blend state is dynamic and
used where it is not.

PR-3 adds a coverage guard: a test that fails and names every field of
`PipelineDescriptor`, of the non-dynamic part of `RenderStateBlock`, or of
`VKRenderingSignature` that the record does not serialize, so a new field cannot
be added without a decision about it.

### Program replay

Replay must never deadlock the main thread and never stall the scene load, so
it is built around three rules: it does not wait on its own loads, no other
thread can run it inline, and it never reads a program it does not hold a
reference to.

- **Unstealable.** A thread blocked in a `TaskPool` wait runs queued tasks
  itself (`threadWaiting`), except `TaskPriority::DONT_CARE_NO_IDLE` ones. On
  master the main thread's `Scene::load` wait could otherwise pick the replay up
  and, if the replay then waited for an in-flight slot that only the main
  thread's callback flush frees, deadlock. Under #194 a loader thread's wait in
  `Scene.cpp` could pick it up and stall the load for the whole replay. The
  replay task and every re-enqueue of it use `TaskPriority::DONT_CARE_NO_IDLE`
  on `ASSET_LOADER`, as #194's own load task does.
- **Does not wait on its loads.** Each run issues requests until the in-flight
  limit is reached, then returns. When work remains it re-enqueues itself, also
  `DONT_CARE_NO_IDLE`, after sleeping `Config::Shaders::WARMUP_REPLAY_POLL_INTERVAL_US`
  *(proposed, 500)*. A self re-enqueue needs no main-thread participation, which
  completion-driven re-enqueue would. The sleeping run holds one loader thread,
  so PR-4 must measure its cost and may move the poll to a lower-priority pool.
  After the last request is issued ("all issued", below), the task keeps
  re-enqueueing itself the same way, at the same interval, until every entry has
  settled or the cancel flag is set, and releases each failure as it sees it. A
  failure that settles after the final batch but before the reveal would otherwise
  be seen by nobody, and `ShaderComputeQueue` would keep receiving the failed
  object as a cache hit. The task then exits.
  The one place a run can block is inside `CreateResource`: `ResourceLoadLock`
  spins, calling `ASSET_LOADER.threadWaiting()`, while another thread is loading
  the same hash, for example an engine program built with `waitForReady( true )`.
  That delays replay but cannot deadlock it: replay holds no lock while it spins,
  and its own task is running, not queued, so nothing can steal it into the spin.
- **In-flight accounting is loader-side and state-based.** `ResourceCache::LoadResource`
  decrements a task counter from the pool's completion callback, which
  `TaskPool::flushCallbackQueue` runs on the main thread; the same callback runs
  `postLoad` and sets `RES_LOADED`. Master's synchronous load blocks the main
  thread, so counting from those callbacks would stall replay. Replay instead
  frees a request's in-flight slot as soon as its resource's state is anything
  other than `RES_CREATED` or `RES_LOADING`. That covers every case:
  `RES_THREAD_LOADED` and `RES_THREAD_LOAD_FAILED`, set on the loader thread by
  `ResourceCache::Build`; `RES_LOADED` and `RES_LOAD_FAILED`, set by the main
  thread's callback between two polls; and the cache hit, which
  `LoadResource` returns unchanged and often already `RES_LOADED` (an engine
  program loaded before the scene), and which would otherwise never free a slot
  and stall every cold run at the 60 s cap. The in-flight count is an atomic that
  replay alone updates, from loader threads, never from a main-thread callback.
- **Request reference and own reference.** Replay calls the overload
  `CreateResource( descriptor, wasInCache, taskCounter )`, because the ownership
  rule below depends on `wasInCache`. Each call returns a reference that the
  request owns, and right after it returns replay takes a second reference of its
  own with `GetResourceRef`. Replay's own reference is separate and replay always
  releases it. What happens to the request reference depends on the case:
  - **Cache miss, load succeeds.** No callback releases the request reference.
    Replay releases it at the reveal plus a few frames, once the program has
    settled (see below).
  - **Cache miss, load fails.** The main-thread completion callback releases it
    (`deallocate` in `ResourceCache::LoadResource`'s callback). Replay must never
    release it: releasing it twice frees the program before the queued callback
    reads it. Replay releases only its own reference, at once.
  - **Cache hit, in any state.** No callback ever releases the request reference,
    even if another requester's build later fails. Replay always releases it
    itself: at the reveal plus a few frames for a program that loaded, and at
    once, together with its own reference, for a program that failed, so that
    `ShaderComputeQueue` stops receiving the failed object as a cache hit.
  - **`Get( handle )` is null after `GetResourceRef`.** The program is already
    gone and `GetResourceRef` took nothing, so replay releases nothing; it counts
    the program as failed.

  `GetResourceRef` is generation-checked, and it returns the handle unchanged
  even when the program is gone, so replay reads a program's state only after the
  null check above. The window before its reference exists is harmless for that
  reason.
- **Release timing.** The replay task owns failure releases: it releases a failed
  program as soon as it sees it, so that later requests for the same hash stop
  receiving the failed object. The main thread owns success releases. Every other program is
  released at the reveal plus a few frames, but only once it has settled: at that
  point any handle that `ResourceCache::Inspect` does not yet show as `RES_LOADED`,
  failed, or `RES_UNKNOWN` stays held. The 60 s cap can reveal while a replay-only
  cache miss is still `RES_LOADING` or `RES_THREAD_LOADED`; dropping both
  references then would let the next drain free the program while
  `ResourceCache::Build` still calls `setState` on it and the completion callback
  still reads it. The main thread polls the entries still unsettled at that point every frame with
  the same check the gate used, rescanning only those, applies the ownership cases
  above to each as it settles, and stops polling when the last one has.
- **Releases never write to the published list.** `DestroyResource( Handle<T>& )`
  writes `INVALID_HANDLE` through the reference it is given, which would race
  with the gate's `Inspect` reads of the frozen list. Every release goes through
  a local copy of the handle. Replay keeps a separate per-entry atomic released
  flag; whichever thread sets it first (the replay task on a loader thread for a
  failure, the main thread afterwards) performs the release, so an entry is never
  released twice. Releases use the default deferred `DestroyResource`
  (`immediate = false`), which queues the handle and drains it in
  `ResourceCache::OnFrameStart` on the main thread (called from
  `Kernel::onLoop`). During master's synchronous load no frame starts, so a
  failed program stays in the cache until the load returns; under #194 the loading
  frames drain it.
- **Load call.** Replay builds a `ResourceDescriptor<ShaderProgram>` with
  `waitForReady( false )`, like `ShaderComputeQueue::processLocked`. The default
  `waitForReady( true )` queues the load at `TaskPriority::REALTIME`, which
  builds inline under `ResourceLoadLock` on the calling thread, serialising replay
  and turning the in-flight limit into a no-op. The task counter is not the
  throttle, and it does not mean the programs are ready: a cache hit decrements
  it at once while another requester may still be building that program.
- **All-issued flag.** The task counter is 0 before the first replay run and
  again between runs after a batch of cache hits, so a gate on `taskCounter == 0`
  would reveal with no warm-up. Replay therefore keeps an atomic "all requests
  issued" flag. It stores the flag with release semantics after the last request
  is issued, and the gate reads it with acquire semantics. The same store
  publishes the held-handle list to the main thread: the list is fixed before the
  flag is set and is not modified afterwards, so the gate may read it without a
  lock. A record with no programs sets the flag at once. Only with the flag set
  does a zero counter mean "none in flight".
- **The gate reads state without a reference.** The main thread never waits on
  replay. Once the flag is set, the reveal gate checks every held handle with
  `ResourceCache::Inspect`, which reads the state under the pool's shared lock and
  returns `RES_UNKNOWN` for a handle that has been freed. It never goes through
  `Get`, because replay may release a failed program from a loader thread at any
  time. A handle that `Inspect` reports as `RES_LOADED`, or in a failed state, or
  as `RES_UNKNOWN` (freed or released) is settled; any other state keeps the gate
  closed. A freed handle counts as settled and failed, so a failed program cannot
  hold the gate until the 60 s cap. The check rescans only handles that are not
  yet settled, so its cost shrinks as programs settle and it stays inside the 1 ms
  per-frame bookkeeping budget.

### Abandon and shutdown

A failed start, or under #194 the window closing during the splash, can end the
run before the reveal and before every replayed program has settled. On
master's shutdown path `Kernel::shutdown` runs `waitForAllTasks( true )` on every
pool, tears down the editor, scripts and scene, and then calls
`ResourceCache::Stop()`, which only clears `s_enabled` and drains each pool's
deletion queue once. After that `Kernel::shutdown` waits on every pool again,
joins each pool with `shutdown()`, and only then calls
`ResourceCache::PrintLeakedResources()`. Left alone, replay mid-flight would
leave every held reference reported as a leaked `ShaderProgram`, and a pending
`DONT_CARE_NO_IDLE` re-enqueue would run after `Stop()` and hit
`DIVIDE_ASSERT( s_enabled )` in `ResourceCache::LoadResource`. A release after
`Stop()` is not lost, because `ResourceCache::Destroy` deallocates immediately
when `s_enabled` is false, but that immediate deallocate would then run on
whichever thread made the release, a loader thread included, reading the plain
non-atomic `bool s_enabled` and racing the main thread's teardown and leak scan.
Every release therefore has to happen on the main thread before `Stop()`. Replay
has a cancel flag and a "running" flag, both atomics owned by the `Kernel`
instance and both cleared when replay is enqueued, so that an editor restart
(`RequestRestart`, which runs `Application::start` again in the same process)
cannot begin with the cancel flag already set. The shutdown sequence is:

- **Cancel flag.** Replay checks it before every request and before every
  re-enqueue. Once it is set, replay issues nothing more and does not re-enqueue.
- **Sequence.** It runs in `Kernel::shutdown`, at the top, before its first
  `waitForAllTasks( true )` loop, because a task that keeps re-enqueueing itself
  would keep that wait from finishing, and long before `ResourceCache::Stop()`,
  while every pool is still running:
  1. Set the cancel flag.
  2. Wait until the replay task is not running (the "running" flag is clear).
  3. Wait until every held handle has settled, up to
     `Config::Shaders::WARMUP_SHUTDOWN_SETTLE_TIMEOUT_MS` *(proposed, 5000)*,
     calling `PlatformContextIdleCall()` each iteration, as the loading frames do,
     so main-thread completions flush and `RES_THREAD_LOADED` entries can reach
     `RES_LOADED` or a failed state.
  4. Release every settled entry whose released flag is still clear, following
     the ownership cases above. An entry that is still loading is left alone: a
     cache miss that fails after its request reference was released would have
     its completion callback deallocate the handle a second time.
  5. The first `waitForAllTasks( true )` loop of `Kernel::shutdown` then runs as
     it does today, finishing every running build and flushing its completion.
  6. After that loop and before `ResourceCache::Stop()`, run the release step
     again for every entry whose released flag is still clear. Every build has
     finished and its completion has flushed by then, so every replayed entry has
     settled and step 6 releases all of them.
  7. `ResourceCache::Stop()`'s single drain then processes the deferred releases.
- **Timeout.** The 5 s bound only limits step 3. It does not bound shutdown,
  because step 5 waits for every running build anyway. If step 3 times out,
  shutdown logs once and goes on, and step 6 releases the entries that settled in
  the meantime, so a slow but finite build does not show up as a leaked
  `ShaderProgram`. A build that never finishes cannot reach step 6: step 5's
  `waitForAllTasks( true )` has no time limit, so it would hang shutdown there,
  which is master's existing behaviour. Without step 6 a program that was safe to
  free would be reported by `ResourceCache::PrintLeakedResources()` and would
  still be in the pool when `_platformContext.terminate()` destroys the device.
- **Call sites.** The failed-start path needs no code of its own:
  `Application::start` returns the error from `Kernel::initialize`, the caller
  still runs `Application::stop`, and that calls `Kernel::shutdown`. A path that
  abandons the startup scene earlier sets the cancel flag where it gives up;
  under #194 that is the `cancelRequested` branch of
  `Kernel::loadStartupSceneBehindSplash`. The replay entry points named here and
  in the sequence are *(proposed)*; `Kernel::shutdown`, `ResourceCache::Stop`,
  `ResourceCache::PrintLeakedResources` and `PlatformContextIdleCall` exist.
- **Scene scope.** Replay covers only the startup scene, so a scene unload or
  switch before every program has settled cannot happen today. A later change that
  extends replay to scene switches must apply the same sequence at unload.

### Reveal cap

`Config::Startup::SPLASH_REVEAL_TIMEOUT_MS` (15 s) keeps its meaning and value.
It bounds only the synchronous `Kernel::warmupSplashUntilSceneReady` loop, timed
from the start of `Kernel::warmup`. When it expires the kernel sets
`_splashRevealTimedOut` and returns with the splash still showing; the main loop
keeps evaluating the reveal every frame, and `RenderSmokeTest::MarkSceneReady`
then fires from `Kernel::onSplashScenePresented`.

`Config::Startup::WARMUP_REVEAL_TIMEOUT_MS` *(proposed, 60 s)* is a separate
clock:

- **Start.** It starts at the call to
  `Attorney::ProjectManagerKernel::loadStartupProject` in `Kernel::initialize`,
  on the main thread, just before the call. The point exists on master, where
  the call returns after the whole scene has loaded, and after #194, where the
  call only requests the load and `Kernel::loadStartupSceneBehindSplash` then
  presents loading frames until it finishes. Either way the clock covers the
  load and the warm-up, and the replay is issued before the call.
- **What it waives.** Only the warm-up condition of `ShouldPresentSceneFrame`.
  It never waives `Config::Startup::SPLASH_REVEAL_STABLE_FRAMES` or the
  scene-draw condition, so a timed-out reveal never shows a blank frame.
- **Where it is checked.** The gate is evaluated by `Kernel::presentToScreen`
  on every frame, inside the 15 s loop and after it. The cap may end that loop:
  on master `loadStartupProject` blocks until the scene has loaded, so a cold
  load that takes more than 45 s leaves less than 15 s of the cap when the loop
  starts, and the cap can expire inside it. With #194 the load runs behind the
  splash before `warmup` and the loop starts later still, so the cap is more
  often reached on main-loop frames after the loop has returned.
- **Not the same clock as `revealWaitMS`.** `revealWaitMS` is timed from
  `Kernel::startSplashScreen`, which is earlier than the cap's start, and is a
  measurement, not a limit.

### Counters

Implemented by `Warmup::Counters` in
`Source/Platform/Video/Shaders/Headers/WarmupCounters.h`, reached through
`Warmup::GetCounters()`. It keeps relaxed atomics, so loader threads and the
render thread record without locks or allocation. The hooks are
`ShaderProgram::load`, `RecordPipelineCreation` in `VKWrapper.cpp`,
`Kernel::startSplashScreen` and `Kernel::onSplashScenePresented`.
`RenderSmokeTest::Complete` writes one event before `RESULT`, and
`ShaderCache::LogStats` repeats the same text in the shutdown console line.
`RecordPipelineCreation` feeds the counters only for builders whose
`PipelineBuilder::_countWarmup` is set, which the render-thread path in
`VK_API::bindPipeline` does and PR-5's worker priming will clear, so priming
never inflates the post-reveal counts. `Warmup::ClassifyPipeline` decides the
kind from "compute" and "derived wireframe variant" alone.
`Source/UnitTests/Test-Engine/WarmupCountersTests.cpp` covers the reveal split,
accumulation across threads, `reset`, the classification and the line format.
"Post reveal" counts everything after `Kernel::onSplashScenePresented`, the
frame at which the splash gives way to the scene; only the first reveal of a
run counts, and the counters run in every run, not only in smoke runs. A pipeline is
"wireframe" only when it is the derived `_vkPipelineWireframe` debug variant,
identified by the builder path that creates it and never by its polygon mode,
and "compute" when it is a compute pipeline; every other pipeline is
"graphics". A material with a wireframe fill mode therefore counts as graphics.

| Field | Meaning |
|---|---|
| `postRevealPrograms` | Successful `ShaderProgram::load` calls after the reveal; hot-reload recompiles are not loads |
| `postRevealPsoHit`, `postRevealPsoMiss` | Pipelines built by `VK_API::bindPipeline` after the reveal that the pipeline cache did or did not serve, per `VkPipelineCreationFeedback`. **Graphics and compute only**, never wireframe |
| `postRevealPsoMissMS` | Summed time of those misses, graphics and compute only |
| `revealWaitMS` | Time from `Kernel::startSplashScreen` to the reveal, so it includes the whole scene load |
| `revealed` | 1 once the reveal happened; with 0 every `postReveal` field is zero |
| `postRevealPsoHitMS` | Summed time of the hits counted in `postRevealPsoHit` |
| `postRevealComputePsoHit`, `postRevealComputePsoMiss` | The compute share of `postRevealPsoHit` and `postRevealPsoMiss` |
| `postRevealWireframePsoHit`, `postRevealWireframePsoMiss`, `postRevealWireframePsoMissMS` | Wireframe pipelines after the reveal, **not included** in the `postRevealPso*` fields above |
| `preRevealPrograms` | Program loads before the reveal |
| `preRevealPsoHit`, `preRevealPsoMiss`, `preRevealPsoMissMS` | The same as the `postRevealPso*` fields (graphics and compute only) before the reveal |
| `preRevealWireframePsoHit`, `preRevealWireframePsoMiss` | Wireframe pipelines before the reveal |

The line lists the fields in this order, starting with `postRevealPrograms`,
`postRevealPsoHit`, `postRevealPsoMiss`, `postRevealPsoMissMS` and
`revealWaitMS`:

```text
WARMUP postRevealPrograms=.. postRevealPsoHit=.. postRevealPsoMiss=.. postRevealPsoMissMS=.. revealWaitMS=.. revealed=.. postRevealPsoHitMS=.. postRevealComputePsoHit=.. postRevealComputePsoMiss=.. postRevealWireframePsoHit=.. postRevealWireframePsoMiss=.. postRevealWireframePsoMissMS=.. preRevealPrograms=.. preRevealPsoHit=.. preRevealPsoMiss=.. preRevealPsoMissMS=.. preRevealWireframePsoHit=.. preRevealWireframePsoMiss=..
```

OpenGL builds no pipeline objects, so every pipeline field stays zero there;
program loads are still counted.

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

The budgets below apply to every hardware tier. On Vulkan, priming and replay
run on workers and never on the render thread; OpenGL, which has no pipeline
objects, links on the GL thread under its own splash-frame budget. Only the
Vulkan priming concurrency scales:
(workers - 1) builds in flight, never fewer than one, where workers is the size
of the pool doing the priming (`ASSET_LOADER` during load, `LOW_PRIORITY` after
the reveal). A slow CPU therefore stays interactive and a many-core CPU shortens
a cold splash. PR-5 measures the right margin on both pools.

- **Frame time.** Splash frames stay at or under 16.66 ms on every tier and
  both backends. Warm-up bookkeeping on the render thread is at most 1 ms per
  splash frame. OpenGL program linking is a separate allowance:
  `Config::Shaders::WARMUP_GL_FRAME_BUDGET_US` *(proposed, 4000)* is the most
  linking time per splash frame, and at least one program links per frame so the
  work always progresses, so a single slow link can exceed the allowance and PR-5
  must verify the frame still stays within 16.66 ms. After the reveal, a run with a
  record creates no graphics or compute pipelines on the render thread, so a
  first-use hitch of about 90 ms per pipeline (the cold WarScene average, which
  also contains wireframe pipelines) becomes about 0.1 ms. On a run without a
  record, behavior and cost are unchanged.
- **Reveal time.** Priming may lengthen a cold splash, never past
  `WARMUP_REVEAL_TIMEOUT_MS`. On a warm run the median `revealWaitMS` of three
  runs must be within max(5 %, 100 ms) of the same median on master. About 3 of
  the 166 WarScene programs used to arrive after the reveal on a warm run; they
  now hold it, which is the cost this tolerance allows for.
- **Memory.** The parsed record is transient and freed at the reveal. At most
  one in-flight pipeline per priming worker exists at a time and none is kept:
  the `VkPipelineCache` is the only retained product. Program handles are held
  only until the reveal plus a few frames. A record file is expected to stay
  well under 1 MiB for WarScene (166 programs, a few hundred pipeline keys) and
  must stay under a fixed file cap, like `MAX_PIPELINE_CACHE_FILE_BYTES`.
- **Verification.** The smoke harness reads the `WARMUP` counters from
  `events.log`. Three WarScene reference runs on Vulkan, plus a warm run on
  OpenGL, define the budgets; see
  [Rendering smoke diagnosis](rendering.md#framework-smoke-diagnosis):
  - **Warm:** nothing deleted.
  - **Cold with a record:** delete only `Cache/Shaders`, so `Cache/Warmup` keeps
    the record.
  - **Cold without a record:** delete `Cache/Shaders` and `Cache/Warmup`. This
    must reveal exactly as a build without warm-up does today.

  PR-4 validates all three runs, and PR-5 repeats them for pipelines.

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
