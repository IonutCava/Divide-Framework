<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0010. Cooked assets

Status: planned. Implementation lands in the PRs of [the cooked assets plan](../plans/cooked-assets-plan.md). The contract is in [Asset pipeline](../architecture/asset-pipeline.md#cooking-planned).

## Context

- Textures load through `ImageData::loadFromFile` (`Source/Utility/ImageTools.cpp`). Several paths upload source data without processing it:
  - with `debug.cache.textureDDS` off;
  - for textures with `_useDDSCache = false`;
  - for 16-bit and HDR sources;
  - for authored `.dds` files;
  - during background conversion, while the BC7 cache file is still being written.
- Some textures bypass `loadFromFile` or the cache entirely. Sky decodes its noise volumes with `stbi_load` and uploads them through `loadFromMemory` (`Sky.cpp`). Sky's weather texture and the editor's content explorer previews (`ContentExplorerWindow.cpp`) set `_useDDSCache = false`; the Sky one carries a stub note that DDS conversion breaks weather textures.
- The texture cache name (`DDSCacheFileName`) hashes encoding settings only, not the source contents. An edited source image keeps using its old cache file.
- Geometry and animations (`MeshImporter.cpp`, sharing `debug.cache.geometry`), vegetation (`Vegetation.cpp`) and shaders (`ShaderProgram.cpp`) have cache switches under `debug.cache`. Turning one off skips the cache read. Geometry still writes its cache afterwards.
- `FileWatcherManager` (`Source/Platform/File/`) already drives shader and script hot reload.
- Channel layouts are implied, not declared. Packed occlusion, metalness and roughness are detected by channel count (`Material.cpp`, `_usePackedOMR`) and read as R occlusion, G metalness, B roughness (`getTextureOMR` in `materialData.frag`).

## Decision

- **D1. The runtime uses only cooked data.** Source images, meshes and shader sources are inputs to cooking. Nothing reaches the GPU or the scene without being processed.
- **D2. A cache switch means "recook".** With a `debug.cache` switch off, the asset is cooked again on every load, written to the cache, and the cooked result is used. Turning a switch off never means "use the source directly".
- **D3. Cache identity covers the sources.** A cache entry's key covers the cook settings and the identity of every source it was built from (path and content hash). A changed source produces a new key and a recook.
- **D4. Source changes recook in the background.** Loaded assets register their sources with `FileWatcherManager`. A change queues a background cook, and the result is swapped in at frame start or frame end, never during the scene update. Watching runs only in editor builds, and the existing shader, script and locale watchers follow the same rule.
- **D5. The cooker owns channel layout.** Each texture descriptor declares a **profile** (per descriptor, not per slot, because slots are reused with other layouts): the engine's internal layout, format and colour space for that role. The layout is versioned and only the cooker writes it. Shaders trust it and never check channels at runtime.
- **D6. Sources may be separate or pre-packed.** A profile is fed by a **channel mapping**: each output channel names a source file, a source channel and an optional inversion. Default mappings come from the Assimp texture role and the source format, following [ADR 0011](0011-gltf-asset-conventions.md). Material XML and the editor can override them. A source that already matches the profile passes through without re-encoding.
- **D7. Bad sources are visible, not fatal.** A missing or unreadable source, or a mapping that does not fit, cooks to an obvious placeholder and logs once.
- **D8. Offline cooking.** A headless cook mode builds a project's cooked entries ahead of time. Shipping builds load only cooked entries, find them through the cache index without reading sources, ignore the `debug.cache` switches (D2 applies to non-shipping builds) and never cook; a missing entry is missing content under D7.

## Consequences

- First loads of a project take longer, because everything is cooked. Background cooking with a processed interim result keeps loading non-blocking.
- Authored DDS files that do not match their profile, and 16-bit sources, are re-encoded once.
- The background interim upload is processed but not yet compressed, until the compressed cache file is ready.
- Cache formats gain versioned keys, so changing a profile invalidates its cache entries automatically.
- Hot reload extends from shaders and scripts to textures and meshes.
