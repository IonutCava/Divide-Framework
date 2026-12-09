<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Cooked assets plan

The runtime stops using source assets directly. Every texture, mesh and shader is cooked first, and cache switches mean "recook" rather than "bypass". Textures gain declared profiles and channel mappings, with glTF 2.0 as the reference convention. Source changes recook in the background.

The contract is [Asset pipeline: Cooking](../architecture/asset-pipeline.md#cooking-planned). The decisions are [ADR 0010](../decisions/0010-cooked-assets.md) and [ADR 0011](../decisions/0011-gltf-asset-conventions.md).

This is a utility track, per `AGENTS.md`. The [parallax occlusion mapping plan](parallax-occlusion-mapping-plan.md) builds on PR-2's texture profiles. That plan lives on branch `dvd/pom-plan`.

| PR | Content |
|---|---|
| PR-0 | Contract (this commit) |
| PR-1 | Cache identity and "cache off means recook" |
| PR-2 | Texture profiles, channel mappings and glTF packing |
| PR-3 | Background recooks on source change, editor builds only |
| PR-4 | Offline cooking for shipped builds |

Every path and symbol named here exists on `origin/dvd/image-bc7-layers` (#158) at `cbd18cd70c`, except files marked "Create".

## Confirmed decisions (2026-12-08)

- The runtime never works directly from source assets.
- Source changes, seen by file watchers, trigger background recooks.
- A cache switch that is off means: always rebuild and use the result, still writing the cache. This applies to shaders and geometry too, not just textures.
- glTF is the reference for asset decisions from now on: texture packing, animation and so on.
- This work is its own utility PR track, separate from the POM plan.
- File watching runs only in editor builds (`Config::Build::IS_EDITOR_BUILD`). That includes the existing shader, script and locale watchers, which today run in every non-shipping build.
- Offline cooking was always planned and is supported (PR-4).

## Assumptions

- The cooker owns channel layout, and sources may be separate or pre-packed. This is the user-delegated recommendation: an AAA-style cook step plus Unreal-style composite textures.
- An authored `.dds` that already matches its profile is copied through. Anything else is recooked.
- The interim texture during a first-load cook is processed but uncompressed. It is cooked data, not the source.

## How to read this

- One box is one unit of work, and every box names the evidence that checks it.
- Check a box only when its evidence exists: a file, a log line, a test run or a SHA.

## Program rules

- [ ] Follow the agent workflow in `AGENTS.md`. Each PR gets a quick smoke with `Tools/FrameworkSmokeTest.ps1 -DiagnosticPresents` on `WarScene` and `TestPBR` before it opens, and a review by a separate agent with fresh context.
- [ ] Each PR stacks on the one before it. After the parent merges, retarget the child to `master`.
- [x] Builds are warning-free on every platform. Evidence: the Debug MSVC build of `Divide-Test-Engine` and `Divide-Framework` shows only the existing `STUBBED`/`ToDo` notices.
- [x] Every cache format change bumps its version: `Config::TextureCache::VERSION`, `BYTE_BUFFER_VERSION` in `MeshImporter.cpp`, the vegetation cache versions in `Vegetation.cpp`, and the shader cache version described in [Shaders and descriptors](../architecture/shader-descriptors.md#safe-changes). Evidence for PR-1: `Config::TextureCache::VERSION` 3 to 4 and `PROFILE_VERSION` 1, `BYTE_BUFFER_VERSION` 7, `ANIMATION_CACHE_VERSION` 1, vegetation 5 and 7, `Config::SourceIndex::VERSION` 1. The shader cache is unchanged.

## PR-0. Contract

- [x] Create `docs/decisions/0010-cooked-assets.md` and `docs/decisions/0011-gltf-asset-conventions.md`, marked planned. 0009 is taken by the POM decision on `dvd/pom-plan`.
- [x] Add the "Cooking (planned)" section to `docs/architecture/asset-pipeline.md`.
- [x] Create this plan.
- [x] Review by a separate agent. Its findings are folded in: an uncompressed data profile for heightfields, glTF occlusion from `occlusionTexture`, profiles per descriptor rather than per slot, the Sky and content-explorer bypasses, the full Assimp role table, a 16-bit input path, the animation-cache miss, and the cache index.

## PR-1. Cache identity and "cache off means recook"

**Depends on.** PR-0 and #158.

- [x] `DDSCacheFileName` hashes the source contents and the profile version alongside the encoding settings. Hash with the engine's existing hashing helpers; read the file once and reuse the bytes for decoding.
 Evidence: `DDSCacheFileName` takes the `SourceIndex::ContentHash` value and `Config::TextureCache::PROFILE_VERSION`; the source bytes are read once and shared by the hash, the cook task and the first-load decode (`ImageData::loadFromFile`). The hash is `SourceIndex::HashBytes`, not `_ID_VIEW`, which recurses per byte at run time.
- [x] The geometry and animation caches (`MeshImporter.cpp`) and the vegetation cache (`Vegetation.cpp`) store a source hash in their headers and recook when it differs. An animation cache miss forces a geometry re-import too: today `MeshImporter.cpp` calls `DIVIDE_UNEXPECTED_CALL` when animations are rejected but the geometry came from the cache.
 Evidence: `BYTE_BUFFER_VERSION` is now 7 and `ANIMATION_CACHE_VERSION` 1, both with the hash; the vegetation versions are 5 (grass) and 7 (trees). An animated model loads from its cache only when the animation cache matches, so a miss re-imports the geometry and the `DIVIDE_UNEXPECTED_CALL` is gone. Files hashed: every file Assimp opened (`RecordingIOSystem`), listed in the geometry header; an unreadable file is a miss.
- [x] Each `debug.cache` switch keeps its name but changes meaning: off skips the cache read, then cooks, writes and uses the result.
 Evidence: textures (`ImageData::loadFromFile`, test "With the cache switched off every load cooks again"); geometry (already cooked, wrote and used the in-memory result; unchanged); shaders (`ShaderProgram::SaveToCache` has no switch check; unchanged, verified by reading); vegetation (the write is no longer gated on the switch).
  - Textures today upload the source when `UseTextureDDSCache()` is false; they cook instead.
  - Geometry already writes after a forced cook; check it uses the written result.
  - Shaders: confirm `ShaderProgram::SaveToCache` still writes when `s_useShaderCache` is false, and make it write if not.
  - Vegetation: write after a forced cook.
- [x] Textures with `_useDDSCache = false` (the terrain normal and heightfield arrays in `Terrain::load`) cook like every other texture. Find out first why they opt out, and record the reason in the PR.
 Reason: `git log -S` shows the opt-outs arrive in the squashed import commit `02990076fe`, so no history explains them. The heightfield opt-out is explained by its 16-bit source, which BC7 cannot hold; the normal array opt-out predates the BC7 normal-map handling and nothing in the current code needs it. The field is removed; both textures cook, the heightfield as `ImageOutputFormat::UNCOMPRESSED`.
- [x] 16-bit and HDR sources cook to their profile's format instead of skipping the cache. The terrain heightfield (`assets/terrain/main/heightfield.png`, 16-bit, loaded as `FLOAT_16` red without mips in `Terrain.cpp`) uses the uncompressed data profile and keeps its precision.
 Evidence: `.dvdtex` uncompressed cook (`UncompressedCacheFileName`); the test "Texture cache entries follow the source contents and the cache switch" compares the cooked 2048x2048 heightfield byte for byte with its direct decode. The profile type arrives in PR-2; `ImageOutputFormat::UNCOMPRESSED` is the hook.
- [x] Route the remaining bypasses through the cook: Sky's noise volumes (`stbi_load` plus `loadFromMemory` in `Sky.cpp`), Sky's weather texture and the content explorer previews (`_useDDSCache = false` in `Sky.cpp` and `ContentExplorerWindow.cpp`). Reproduce the weather-texture breakage the stub note in `Sky.cpp` describes first, and give the weather texture the uncompressed data profile if BC7 is the cause.
 Findings: BC7 of the generated `weather.bmp` has a mean error of 0.3 and a maximum of 6 of 255 per channel, so precision is not the cause; the old breakage could not be reproduced and its history is squashed. Weather and curl noise use the uncompressed profile anyway, which keeps the GPU-generated mips they had. Noise volumes load through the cook with `_applyImageOrigin = false`, because flipping a strip of volume slices scrambles the volume. `ContentExplorerWindow` and `DecalPool` lose the field and cook.
- [x] Update the `debug.cache` comments in `XML/config.xml` only if their wording changes. No fields are added or removed.
 `XML/config.xml` has no comments on these switches, so it is unchanged.
- [x] Tests:
 Evidence: `ImageToolsTests.cpp` "Texture cache entries follow the source contents and the cache switch"; `MeshImportTests.cpp` "Model source hashes follow every recorded file" and "A geometry cache is rejected when its sources changed or its animation cache is missing" (the cache-hit path needs a GPU device and is covered by the smoke runs).
  - in `ImageToolsTests.cpp`, a changed source produces a new cache name, and an unchanged one reuses the entry;
  - with the cache switch off, a texture loads cooked data and the cache file is written;
  - in `MeshImportTests.cpp`, a changed mesh source invalidates the geometry cache.
- [x] Mark the rules section of the guide implemented.
 Implemented, with the PR-2 exceptions noted in the guide.

## PR-2. Texture profiles, channel mappings and glTF packing

**Depends on.** PR-1.

- [ ] Add the profile and channel-mapping types to `ImageTools::ImportOptions` (`ImageToolsFwd.h`), with one profile per row of the contract's table and a version per profile. The profile has no default, so every texture creation site names one and the compiler finds any that do not.
- [ ] Add a 16-bit single-channel input path to the cook, so 16-bit height reaches the BC4 encoder without an 8-bit step. Today the cook decodes with `STBI_rgb_alpha` and `CompressMipChain` accepts RGBA8 only.
- [ ] Assemble channels in `ImageData::loadFromFile` before the code splits into the cache, interim-upload and DDS paths. Every path then sees the profile layout.
- [ ] Support inversion in mappings, and decode a source file once when several channels read from it.
- [ ] Copy through a source, including an authored `.dds`, when it already matches the profile. Recook it otherwise.
- [ ] `DVDConverter.cpp` sets a profile and default mapping for each Assimp role, following the contract's table. It starts reading `aiTextureType_LIGHTMAP` for glTF sources, the glTF `occlusionTexture`, and feeds it into R of the packed profile.
- [ ] Material XML and `PropertyWindow.cpp` expose the mapping per texture slot, for custom packs.
- [ ] Switch the packed layout to glTF order, in `getTextureOMR` (`materialData.frag`) and in the packed profile in the same commit. Replace the channel-count guess for `_usePackedOMR` in `Material.cpp` with the declared profile.
- [ ] Missing sources and mappings that do not fit cook to a placeholder and log once.
- [ ] Tests:
  - a glTF metallic-roughness texture lands roughness in G and metalness in B, and R comes from the `occlusionTexture` or is 1 without one, whatever the metallic-roughness file holds in R. Write this test first, against today's code, to confirm or rule out the suspected swap, and record the result in the PR;
  - a DirectX-convention normal map with an inverted G mapping matches the +Y up reference;
  - a gloss map with an inverted mapping matches the equivalent roughness;
  - a matching authored DDS is copied through byte for byte;
  - three separate occlusion, roughness and metalness files cook into the packed profile.
- [ ] Coverage guard: every Assimp texture role that `DVDConverter.cpp` reads, including `LIGHTMAP`, has a default profile and mapping. Adding a role without one fails and names it. Engine creation sites are covered by the profile having no default.
- [ ] Tests: an OBJ whose `map_bump` is a normal map (`assets/models/cylinder.mtl`) still cooks it with the normal profile; terrain's splat map and Sky's weather texture keep all their channels.
- [ ] Smoke `TestPBR` and `WarScene` and compare captures with a pre-change run. glTF assets whose roughness and metalness were swapped are expected to change; record which assets changed and why.
- [ ] Mark the profile and mapping sections of the guide implemented.

## PR-3. Background recooks on source change

**Depends on.** PR-2.

- [ ] Register the source directories of loaded textures and meshes with `FileWatcherManager`, as `ShaderProgram.cpp` and `Script.cpp` do for their sources.
- [ ] A change event queues a cook on the task pool through a lock-free queue. The finished resource is swapped in at frame start or frame end, never in the scene update.
- [ ] Add `Config::Build::ENABLE_FILE_WATCHERS` to `Source/EngineConfig.h`, equal to `IS_EDITOR_BUILD`. Gate every watcher on it: the new asset watchers, the shader watcher (`ShaderProgram::OnStartup`), every script watcher site in `Script.cpp` (the constructor's directory enqueue, the `WatchPendingDirectories` path in `Script::idle`, `Script::OnStartup` and `Script::OnShutdown`), the locale watcher (`Config::ENABLE_LOCALE_FILE_WATCHER`) and `FileWatcherManager::update` in `Kernel.cpp`. These sites check `IS_SHIPPING_BUILD` today, so non-editor development builds lose hot reload. No config field is added.
- [ ] Guard the script hot-reload test in `ScriptingTests.cpp` on `ENABLE_FILE_WATCHERS`, because the non-editor test preset (`test-windows-msvc-debug`) no longer watches.
- [ ] Update [Scripting](../architecture/scripting.md) and the shader hot-reload note in [Rendering](../architecture/rendering.md) to say hot reload runs in editor builds only.
- [ ] Repeated changes to one source while a cook is running collapse into one follow-up cook.
- [ ] Inspection: log a `[CookMetrics] queued= cooked= swapped= failed=` line in perf mode, and list pending cooks in the editor's output window.
- [ ] Tests: inject a change event without a real file watcher, step frames, and check the swap happens at a frame boundary and only once for a burst of events. Run `-MidFrameAllocations Report` to check that an idle watcher adds no allocations per frame.
- [ ] Mark the recook section of the guide implemented.

## PR-4. Offline cooking

**Depends on.** PR-2. PR-3 is not required.

- [ ] A headless cook mode, started from the command line through `StartupLaunch`, walks a project's scenes and cooks every texture, mesh, animation, vegetation and shader entry they reference into the cache, without opening a window. Entries that need a GPU device to cook are cooked with the device created but nothing presented.
- [ ] Cache entries and the PR-1 cache index use project-relative paths, so a cooked cache can be copied into a build.
- [ ] Shipping builds find entries through the cache index (project-relative source path to cache key) and never read or hash a source. Staleness is the cook mode's job, not the shipping build's.
- [ ] Shipping builds ignore the `debug.cache` switches.
- [ ] Shipping builds load cooked entries only and never cook. A missing entry is missing content: an obvious placeholder and one log line ([ADR 0010](../decisions/0010-cooked-assets.md) D7).
- [ ] The cook mode prints a summary (entries cooked, reused, failed) and exits non-zero when any entry fails, so a build script can stop on it.
- [ ] Tests: cooking a small fixture project twice reuses every entry the second time; a shipping-mode load of the fixture reads no source file.
- [ ] Document the cook mode in [Asset pipeline](../architecture/asset-pipeline.md) and `README.md`.

## Out of scope

- Moving normal maps to two-channel BC5. It needs the normal-variation term in `getNormalMap` reworked, because it relies on vector length. That is a separate measured change.
- Changing animation import. [ADR 0011](../decisions/0011-gltf-asset-conventions.md) D4 applies when animation import next changes.

## Risks

- **First-load time.** Cooking everything, including 16-bit sources and mismatched DDS files, lengthens the first load of a large project. Background cooking with a processed interim keeps it non-blocking. Measure on WarScene with an empty cache.
- **Content changes from the glTF swap.** If the suspected swap is real, glTF assets have rendered with roughness and metalness exchanged. Fixing it changes how they look. That is a correction, but tuned materials may need review.
- **Hash cost.** Hashing every source on load costs I/O. PR-1 keeps a small cache index file that maps each source path to its size, modification time and content hash. When size and time still match, the stored hash is used without reading the source. Otherwise the source is hashed from the bytes already read for decoding.

## Open questions

None. Both earlier questions were answered on 2026-12-08: watching is editor-only, and offline cooking is PR-4.
