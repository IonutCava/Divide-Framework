# Architecture decisions

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Use these records for the reasons behind a choice. For current behaviour, follow the [component map](../Architecture/index.md) to the source and tests. Planned decisions describe intent only.

- [0001 · World conventions](0001-world-conventions.md)
- [0002 · Physics step coupling](0002-physics-step-coupling.md)
- [0003 · Frame arena lifetime](0003-frame-arena-lifetime.md)
- [0004 · XML backend](0004-xml-backend.md)
- [0005 · EASTL versus the standard library](0005-eastl-versus-std.md)
- [0006 · Luau scripting runtime](0006-luau-scripting-runtime.md)
- [0007 · Clustered forward decals](0007-clustered-decals.md)
- [0008 · Stencil buffer](0008-stencil-buffer.md)
- [0009 · Parallax occlusion mapping](0009-parallax-occlusion-mapping.md)
- [0010 · Cooked assets](0010-cooked-assets.md)
- [0011 · glTF as the asset convention reference](0011-gltf-asset-conventions.md)
- [0012 · Skeletal animation pipeline](0012-skeletal-animation-pipeline.md)
- [0013 · Legacy materials and physically based shading](0013-legacy-material-conversion.md)
- [0014 · Shader and pipeline warm-up](0014-shader-pipeline-warmup.md)
- [0015 · Selection and picking](0015-selection-picking.md)
- [0016 · Rendering coordinates and colour](0016-rendering-conventions.md)
- [0017 · Input and mouse ownership](0017-input-ownership.md)
- [0018 · Render recording and submission order](0018-render-ordering.md)
- [0019 · Vegetation tree LoD](0019-vegetation-tree-lod.md)
- [0020 · Simulation reset (Play, Pause and Stop)](0020-simulation-reset.md)
- [0021 · Depth convention](0021-depth-convention.md)
- [0022 · Sampler descriptors in XML](0022-sampler-xml.md)
- [0023 · Load-time asset workers](0023-load-time-asset-workers.md)
- [0024 · Render API validation levels](0024-render-api-validation.md)
- [0026 · Cached directional shadow coverage](0026-cached-directional-shadow-coverage.md)
- [0027 · Finite local emitters](0027-finite-local-emitters.md)
- [0028 · Scene lighting inputs](0028-scene-lighting.md)
- [0029 · Scene tone mapping](0029-scene-tone-mapping.md)
- [0030 · Offline capture timing](0030-offline-capture-timing.md)
- [0031 · World AO levels](0031-world-ao-levels.md)
- [0032 · Unfiltered caster depth for directional shadows](0032-csm-caster-depth.md)
- [0033 · Material debug views in dedicated programs](0033-material-debug-programs.md)
- [0034 · Vulkan cross-queue submission](0034-vulkan-cross-queue-submission.md)
- [0035 · Vulkan uploads on the transfer queue](0035-vulkan-transfer-queue-uploads.md)
- [0036 · Splash reveal gate and pipeline builds behind the splash](0036-splash-reveal-gate.md)
- [0037 · Checkout layout and local state](0037-checkout-layout.md)
- [0039 · Colour grading in the tone map pass](0039-colour-grading-stage.md)
- [0040 · Environment-aware vegetation placement](0040-environment-aware-vegetation-placement.md)
- [0041 · Navigation tile cache compression](0041-navigation-tile-cache-compression.md)
- [0045 · Scene wind gusts and vegetation response as data](0045-scene-wind-and-vegetation-response.md)
- [0050 · Tree leaves shade with the canopy's shared normal](0050-tree-leaf-canopy-normal.md)
- [0051 · Tree leaves transmit sunlight](0051-tree-leaf-transmission.md)
- [0054 · Flat clutter cards](0054-flat-clutter-cards.md)
- [0056 · Ground in the sky light](0056-sky-light-ground.md)
- [0057 · Network trust boundary](0057-network-trust-boundary.md)
- [0059 · Render thread](0059-render-thread.md)
- [0060 · Shadows of the procedural clouds](0060-cloud-shadow-map.md)
- [0063 · One directional light for the sun and the moon](0063-sun-and-moon-share-a-light.md)
- [0065 · Depth pass for alpha-tested geometry](0065-alpha-tested-depth-pass.md)
- [0066 · Screen-space sun shadows](0066-screen-space-sun-shadows.md)
- [0074 · Sky openness map of a terrain](0074-sky-openness-map.md)
- [0075 · Ground decals from terrain data](0075-ground-decals-from-terrain-data.md)

## Recording a decision

- Record a durable choice when a future contributor might reasonably choose differently without the context. Explain the constraint, choice and trade-off. Link to the owning code when it exists.
- Mark planned work explicitly. Keep proposed APIs, task lists, measurements and implementation walkthroughs out of the record.
- Use the next increasing `NNNN-short-title.md` and link it here. Leave gaps alone. Supersede a decision with a linked record and retain the original rationale.
