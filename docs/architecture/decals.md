# Decals

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

Status: **in progress**. Implemented so far: the shader math (`common/decalMath.cmn`, `fragmentatoms/parallax.frag`, see [Shader math](#shader-math)), the decal pool, cluster culling, heat map and test scene (see [Implemented in PR-2](#implemented-in-pr-2)), and shading with built-in placeholder textures (see [Implemented in PR-3a](#implemented-in-pr-3a)). The rest of this guide is the contract that the PRs in [the clustered decals plan](../plans/clustered-decals-plan.md) build against, and the decisions behind it are in [ADR 0007](../decisions/0007-clustered-decals.md). Each section is marked implemented as its PR lands.

Names that are still planned are marked *planned*: `DecalComponent`, decal definition assets and the spawning API. Every other path and symbol named here exists today.

## Implemented in PR-2

| Piece | Where |
|---|---|
| Record and definition layouts, view policy and setting resolution | `Source/Rendering/Decals/Headers/DecalTypes.h` (`RecordGPU`, `DefinitionGPU`, `StageReceivesDecals`, `StageHasDecalSlices`, `ResolveDecalsPerCluster`, `ResolveVisibleCap`) |
| Slots, definitions table, upload tracking and per-view culling, with no GPU resources | `Decals::DecalStore` (`DecalStore.h`). It uses fixed storage only and is tested headless in `Source/UnitTests/Test-Engine/DecalTests.cpp`. |
| Record ring, visible lists and binding | `DecalPool` (`DecalPool.h`), owned by `Scene` next to its `LightPool` and reached through `Scene::decalPool()` |
| Per-view hand-off to the cull | `ProjectManager::prepareLightData` takes the `RenderStagePass` and fills `LightDataBinding::_decals` and `_decalCount` |
| Decal cull dispatch | `Renderer::prepareLighting`, shader `lightCull.glsl` variant `Compute.Decals` |
| Shader structs | `common/decalInput.cmn` (`DecalRecord`, `DecalDefinition`, `dvd_DecalBlock`), `lightInput.cmn` (`DecalCount`, `DecalOverflowed`, `DecalSliceStart`) |
| Heat map | `MaterialDebugFlag::DECAL_HEATMAP`, `fragmentatoms/debug.frag` |

Authored decals are placed with the C++ API (`DecalStore::addDefinition`, `addAuthored`, `update`, `remove`). `DecalComponent` wraps it in PR-3b. `addAuthored` and `update` reject a placement whose size is not finite and positive on every axis; a rejected `update` keeps the previous record.

## Implemented in PR-3a

| Piece | Where |
|---|---|
| Per-fragment decal loop | `fragmentatoms/decals.frag` (`evaluateDecals`, `DecalResult`), hooked into `material.glsl` and `terrainTess.glsl` |
| Channel pairs applied to the material | `initMaterialProperties` overload in `fragmentatoms/materialData.frag` |
| Receiver mask | `Material::Properties::decalLayerMask`, packed in `Material.cpp`, read by `dvd_DecalReceiverMask` (`nodeDataDefinition.cmn`), saved as `.decalLayerMask` in material XML, edited in the property window's *Decal layers* row |
| Tree opt-out | `Vegetation.cpp` adds `NO_DECALS` to tree materials and clears their mask |
| Texture arrays and placeholder layers | `DecalPool::createPlaceholderArrays`, `Decals::GeneratePlaceholderLayer` (`DecalPlaceholders.h`) |
| Render filter | `debug.renderFilter.decals` gates `DecalPool::prepareView` in `ProjectManager::prepareLightData` |

Until definition assets land in PR-3b, the arrays hold only the procedural layers in `Decals::PlaceholderLayer`: `SPLAT` (layer 0), `BULLET_HOLE` (1) and `CHECKER` (2). They are generated at pool creation, `Config::Decals::PLACEHOLDER_LAYER_SIZE` (128) texels square, uncompressed RGBA8 with full mip chains. Definitions name these layers directly.

A definition without a colour layer leaves albedo unchanged; its other channels apply over the whole box at the decal's opacity. The angle fade always tests the receiver's own normal, not one already bent by older decals.

## Scope and ownership

| Area | Owner |
|---|---|
| Decal storage, definitions, uploads, per-view visibility, view policy, spawning | `DecalPool` and `Decals::DecalStore` (`Source/Rendering/Decals/`), owned by the scene, as `LightPool` is. Spawning is *planned*. |
| Cluster build and the decal cull dispatch | `Renderer::prepareLighting` (`Source/Rendering/Renderer.cpp`) |
| Decal cull shader | `lightCull.glsl`, variant `Compute.Decals` |
| Shader math | `common/decalMath.cmn` (implemented) |
| Per-fragment loop | `fragmentatoms/decals.frag` (implemented) |
| Authored decals | `DecalComponent` (*planned*), saved in scene XML |
| Which gameplay event spawns which decal | The game's own scene code or scripts. Engine code owns only the mechanism. |

## Model

- A decal is an oriented box. It projects along its local **-Z** ([ADR 0001](../decisions/0001-world-conventions.md)). Local X maps to texture U and local Y to V. The box size is in metres.
- Editor, XML and script inputs use yaw, pitch and roll in degrees, or a look-at target. The runtime spawn call takes a hit position, a surface normal, a roll angle and a size.
- A **definition** is the shared look: texture layers, a blend mode and a strength for each of the six channels (albedo, normal, roughness, metalness, occlusion, emissive), angle fade, fade distance, parallax settings, sort priority and the layers it projects onto. Definitions are data, loaded at scene load.
- An **instance** is one placed box: transform, tint, opacity, UV sub-rectangle, spawn time, lifetime and a definition index. An instance is either **authored** (from a `DecalComponent`, never evicted) or **transient** (spawned at runtime, lives in a fixed ring).

## GPU record

One record per instance slot, in world space, ordered largest member first. Target size 96 bytes; a layout test pins the size and offsets against the shader struct.

| Bytes | Member | Contents |
|---:|---|---|
| 48 | `_worldToDecal` | `mat3x4`: world space to decal space, where the box is the unit cube centred on the origin |
| 16 | `_uvScaleOffset` | `xy` scale and `zw` offset of the UV sub-rectangle |
| 16 | `_tintOpacity` | `rgb` linear tint, `a` opacity |
| 16 | `_packed` | `x` spawn time in game milliseconds (float bits), `y` lifetime in milliseconds (float bits, 0 = forever), `z` 4x8 bits: definition index low byte, definition index high byte, flags, projects-onto mask, `w` fade-out duration in milliseconds (float bits) |

### Definitions table

Everything shared by all instances of a definition lives in a definitions table in the same buffer, after the instance records, and is read through the definition index. Target entry size 48 bytes, with a cap of `Config::Decals::MAX_DECAL_DEFINITIONS` (256). A layout test pins it with the record.

| Bytes | Contents |
|---:|---|
| 16 | Angle fade start and end (cosines), fade distance start and end (metres) |
| 16 | Parallax scale, parallax distance, minimum and maximum march steps |
| 8 | Six 8-bit channel strengths: albedo, normal, roughness, metalness, occlusion, emissive; then 16 reserved bits |
| 4 | Six 4-bit blend modes in the same channel order, then 8 reserved bits |
| 4 | Colour, normal and surface layer indices (8 bits each, 255 = unused), then 8 bits of flags: height present, multiply albedo, and so on |

Each channel has its own strength, wherever its texels live. For example, roughness is stored in the normal array's B channel but is weighted by the roughness strength, not the normal strength. A blood definition can then set roughness strength 1 and metalness strength 0, so it makes a steel floor wet without repainting it as dielectric.

## Textures

| Array | Default size | Format | Contents |
|---|---|---|---|
| Colour | 512 x 512 | BC7, sRGB | RGB albedo, A opacity |
| Normal | 512 x 512 | BC7, linear | RG normal (tangent space), B roughness, A height |
| Surface | 512 x 512 | BC7, linear | R occlusion, G metalness, B emissive mask |

- One layer per definition in each array that the definition uses. Layers are allocated for the definitions a scene loads, not for a cap.
- With full mip chains, each layer is about 0.33 MiB, so a definition that uses all three arrays costs about 1 MiB.
- All layers of one array share size and format. The size is project data, not a compiled constant.
- A missing or unreadable texture is replaced by a visible placeholder layer and logged once. Loading never fails on decal content.
- Sampling uses `textureGrad` with analytic gradients: the fragment's world-position derivatives, transformed by `_worldToDecal` and scaled by the UV sub-rectangle.

## Descriptor slots

| Resource | Set and slot | Stages |
|---|---|---|
| Decal record and definition buffer | `PER_FRAME` 10 (registered in `GFXDevice`) | Compute, fragment |
| Colour array (`decalColourArray`) | `PER_FRAME` 11 | Fragment |
| Normal array (`decalNormalArray`) | `PER_FRAME` 12 | Fragment |
| Surface array (`decalSurfaceArray`) | `PER_FRAME` 13 | Fragment |
| Per-view visible list | `PER_DRAW` 13 (existing compute SSBO slot) | Compute, bound only for the decal cull dispatch |

## Cluster storage and culling

- `LightGrid.w` (`lightInput.cmn`, field `_decals`) holds the cluster's decal count in its low bits. `DECAL_OVERFLOW_BIT` (bit 31) is set when more decals touched the cluster than its slice holds.
- For the stages whose views can receive decals (display, reflection and refraction), the light index buffer grows from `numClusters * lightsPerCluster` to `numClusters * (lightsPerCluster + decalsPerCluster)` entries. Cluster `c`'s decal slice starts at `numClusters * lightsPerCluster + c * decalsPerCluster`. The node preview and shadow stages never receive decals, so their buffers keep their current size.
- The light cull is unchanged. It writes the whole `LightGrid` entry with `w = 0`.
- The decal cull runs after it, behind a buffer barrier, and writes only `w` and the slice. Views with no visible decals skip it, so their counts stay 0. Its push constants carry the view-to-world matrix and the visible count.
- The decal cull loads the view's visible decals into shared memory in batches of `CULL_BATCH_SIZE` (128) entries. Each entry is 80 bytes: the three view-to-decal rows (48 bytes), then the view-space AABB minimum and maximum as two `vec4`s, with the record slot stored as a float in the maximum's `w`. One batch is 10 KiB. Its shared memory stays within 16 KiB, the Vulkan minimum for `maxComputeSharedMemorySize`. It keeps no per-thread index array.
- Each thread tests its cluster against each decal in two steps (`DecalOverlapsAABB`): the decal's view-space AABB against the cluster AABB, then the cluster AABB, moved into decal space as a centre and an extent, against the unit box. The test is conservative: it never rejects a real overlap.
- The visible list is sorted lowest priority and oldest first (key: priority, then spawn sequence, then slot). The cull walks it backwards and stops at the cluster cap, so the slice holds the newest and highest-priority decals, newest first.

## Shading

### Receiving shaders

| Shader | Decals |
|---|---|
| `material.glsl` | Yes, unless `NO_DECALS` is defined |
| `terrainTess.glsl` | Yes, unless `NO_DECALS` is defined |
| Tree materials (the `material.glsl` fragment) | No: `Vegetation.cpp` adds the `NO_DECALS` define to them |
| `grass.glsl`, `water.glsl`, `particles.glsl`, `sky.glsl`, `terrainPlane.glsl` | No hook |

Decals apply in the alpha-tested, opaque main, OIT and sorted translucent passes. They do not apply in depth, pre-pass or shadow passes.

### Receiver mask

There are 8 decal layers. A definition names the layers it projects onto. A material names the layers it accepts in a reserved byte of `NodeMaterialData::_textureOperations.w` (`nodeDataDefinition.cmn`, packed in `Material.cpp`). A decal applies only when the two masks share a bit. Materials accept layer 0 by default (`Config::Decals::DEFAULT_LAYER_MASK`). Skinned materials (`skinningMode() != SkinningMode::COUNT`) default to no layers, because a world-space projection would slide across an animated mesh. Setting the mask explicitly, in code, XML or the editor, overrides the skinning default. Tree materials have no layers. Grass, water, particle and sky shaders have no decal hook, so their masks are never read.

### Channel order

`evaluateDecals` runs once per shading invocation, after `getAlbedo` and `getNormalWV` and before NdotV is computed. It walks the cluster's slice from the oldest decal to the newest and, for each decal that passes the box, mask, angle-fade and lifetime tests:

1. Blends the decal normal over the current normal. The tangent frame uses the decal's X axis projected onto the receiver's tangent plane (`X - dot(X, N) * N`, normalised), the receiver normal, and their cross product.
2. Folds every other channel into an affine pair `(scale, bias)`, so that `result = base * scale + bias`:

| Mode | Fold, for weight `a` and decal value `d` |
|---|---|
| Alpha blend | `scale *= 1 - a`, `bias = bias * (1 - a) + d * a` |
| Multiply | `k = mix(1, d, a)`, `scale *= k`, `bias *= k` |
| Add | `bias += d * a` |

Then:

- The blended normal replaces `normalWV` before NdotV, the IBL normal and the IBL gradients are derived.
- The albedo pair is applied to the albedo before `initMaterialProperties`.
- An `initMaterialProperties` overload applies the roughness, metalness, occlusion and emissive pairs after it has read the pre-pass roughness and the OMR textures, and before it computes `_diffuseColour` and `_F0`. The existing signature stays as a wrapper with identity pairs for shaders without the hook.

The weight `a` is the decal opacity, times that channel's strength from the definitions table, times the angle fade, times the distance fade, times the lifetime fade. The lifetime fade is computed from `dvd_GameTimeMS` (`sceneData.cmn`), so fading needs no uploads. It is 1 until the last `min(fadeOut, lifetime)` milliseconds of the lifetime, then falls linearly to 0. A lifetime of 0 never fades.

### MSAA

Under screen MSAA the display opaque pass reads normals per sample, so it shades per sample, and the decal loop runs per sample too. If the 4x MSAA budget fails, the fallback is to evaluate decals once per pixel at the pixel centre in that pass.

### Parallax occlusion mapping

Definitions with the height flag march the height channel in decal space with `textureGrad` (a linear search and one secant step, `ParallaxMarch` from `fragmentatoms/parallax.frag`, built on the shared core in [Parallax occlusion mapping](parallax.md#shared-core)). The step count scales with the view angle and falls to zero past the definition's parallax distance. A march that leaves the UV rectangle drops the decal for that fragment. Depth is not modified.

### Shader math

Status: implemented.

`common/decalMath.cmn` holds the math that the cull and the fragment loop share. It is written in the subset of GLSL that is also valid C++: no swizzles, no `in` or `out` qualifiers, and no struct constructors. `Source/UnitTests/Test-Engine/DecalMathTests.cpp` includes it unchanged, after a small namespace that maps the GLSL built-ins onto the engine vector types.

| Function | Purpose |
|---|---|
| `DecalTransformPoint`, `DecalTransformVector` | World space to decal space through the three `_worldToDecal` rows |
| `DecalAxis` | A box axis in world space, from one row |
| `DecalInsideBox`, `DecalBoxUV`, `DecalSubRectUV` | Box test and projection to UV, then into the sub-rectangle |
| `DecalUVGradient` | Analytic UV gradient for one world-position derivative |
| `DecalBoxBounds`, `DecalOverlapsAABB` | World AABB of the box, and the two-way box against AABB test |
| `DecalAngleFade`, `DecalRangeFade`, `DecalLifetimeFade` | The three fades. Angle fade is a hard step when its start and end are equal |
| `DecalBuildTangentFrame`, `DecalBlendNormal` | Tangent frame from the projected X axis, and normal blending |
| `DecalFold1`, `DecalFold3`, `DecalApply1`, `DecalApply3` and their identities | The affine channel fold, per blend mode (`DECAL_BLEND_ALPHA`, `DECAL_BLEND_MULTIPLY`, `DECAL_BLEND_ADD`) |

`fragmentatoms/parallax.frag` instantiates the shared parallax march (`common/parallaxMath.cmn` and `common/parallaxMarch.cmn`, described in [Parallax occlusion mapping](parallax.md#shared-core)) over one layer of the `sampler2DArray` that the including shader names with `PARALLAX_HEIGHT_ARRAY`. The caller sets `parallaxLayer` and `parallaxChannel`, the channel mask that selects the height texel component, builds a `ParallaxRay` and calls `ParallaxMarch`. Its interface has no decal types, so materials can adopt it. Height 1 is the surface.

`ShaderCompilerTests.cpp` compiles a host fragment shader that includes both files and a host compute shader that includes `decalMath.cmn`, for the Vulkan and OpenGL backends.

## Uploads

- The record buffer is a ring of `MAX_FRAMES_IN_FLIGHT + 1` copies, shared by every view, stage and player. It holds the records and then the definitions table, and is rotated and uploaded once per frame, on the first `DecalPool::prepareFrame` call of that frame, so every player pass of the frame reads the same copy.
- Each slot and definition keeps one dirty bit per ring copy (`DecalStore::MAX_RING_SLOTS` bits, fixed storage). A change sets every bit. Each upload calls `DecalStore::collectUploadRanges` for the ring copy it is about to write, which returns the merged ranges still dirty for that copy and clears nothing. `DecalPool::prepareFrame` then calls `DecalStore::acknowledgeUploadRange` for each range whose `ShaderBuffer::writeBytes` succeeded. Success is a returned `BufferLock` with a non-null `_buffer`: a failed write returns an empty lock, and a successful Vulkan staged write also has an empty `_range`, so the range length is not a success signal. A failed range stays dirty for that copy and is retried the next time the ring comes back to it, while the other copies are unaffected. Acknowledgement clears only the records and definitions the range fully covers. Backends with no backing buffer (`getBufferImpl() == nullptr`, the placeholder backends) acknowledge without writing, so they never retry. Ranges are widened to the storage-buffer offset alignment (`ShaderBuffer::AlignmentRequirement`), because partial writes must start on it. When the ranges do not fit the fixed range array, the whole buffer goes up instead.
- The per-frame view metric counts every eligible view of every player pass (`StageViews::_viewTotal`); `StageViews::_used` only indexes the visible lists and restarts for each player pass.
- Spawn, move, despawn and definition changes dirty a slot. Fading does not.
- Each view owns its visible-list buffer, as `LightPool` does for its per-view light data. Lists are created the first time a view has visible decals, then reused. `prepareView` uses the same non-null `_buffer` success check as record uploads: a failed visible-list write returns an empty `ViewBinding`, so that view skips the decal cull dispatch instead of binding a stale index list.
- The CPU cull per view is a bounding-sphere frustum test plus the definition's fade-end distance, then a sort on the 64-bit key. When more than `visibleCap` pass, the head of the sorted list (lowest priority, oldest) is dropped and counted as capped.

## View policy

| View | Decals |
|---|---|
| Display | Yes |
| Planar reflection | Yes |
| Planar refraction | Yes |
| Cube reflection or refraction, including environment probes | No |
| Node preview | No |
| Shadow | No |

The policy reads the stage and the pass variant (`Decals::StageReceivesDecals`). `ProjectManager::prepareLightData` receives the `RenderStagePass` for this.

## Spawning and lifetime

- Gameplay requests spawns from fixed-step code. Requests made by worker tasks during a step go into per-worker fixed buffers.
- At the end of each fixed step's scene update, `DecalPool` merges the requests, ordered by requester key and then by the requester's per-step sequence number, and writes them into slots.
- The requester key is supplied by the caller and must be the same on every run. Engine GUIDs do not qualify, because they come from a process-wide counter and nodes are created in parallel at load. The default key for a node is a hash of its scene-graph path. This is a write into fixed storage, not a resource load or a graph change.
- Transient decals use a fixed ring of `MAX_TRANSIENT_DECALS` slots. A full ring evicts the oldest transient decal. Authored decals are never evicted.
- Expiry is decided in the fixed step on game time. A decal spawned in an earlier step of the same frame ages in the later ones.
- A transient decal attached to a node stores its transform relative to that node, follows it and is removed with it.
- Spawning and expiry allocate nothing.

## Configuration

| Setting | Where | Meaning |
|---|---|---|
| `Config::Decals::MAX_ACTIVE_DECALS` | `EngineConfig.h` | Slots in the record buffer (4096) |
| `Config::Decals::MAX_TRANSIENT_DECALS` | `EngineConfig.h` | Slots in the transient ring |
| `Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW` | `EngineConfig.h` | Visible-list capacity (1024) |
| `Config::Decals::MAX_DECALS_PER_CLUSTER` | `EngineConfig.h` | Upper bound for the cluster slice (32) |
| `Config::Decals::CULL_BATCH_SIZE` | `EngineConfig.h` | Shared-memory batch in the decal cull (128) |
| `Config::Decals::MAX_DECAL_DEFINITIONS` | `EngineConfig.h` | Entries in the definitions table (256) |
| `rendering.decals.enabled` | `XML/config.xml` | Feature on or off. Off allocates no pool storage and compiles the shaders without the hook. |
| `rendering.decals.decalsPerCluster` | `XML/config.xml` | Cluster cap, clamped to 1..`MAX_DECALS_PER_CLUSTER`. Low tier: 16. |
| `rendering.decals.visibleCap` | `XML/config.xml` | Visible decals per view, clamped to 1..`MAX_VISIBLE_DECALS_PER_VIEW` |
| `rendering.decals.parallaxQuality` | `XML/config.xml` | Off, low or high. Low tier: off. |
| `debug.renderFilter.decals` | `XML/config.xml`, editor debug menu | Skips decal shading at runtime without freeing anything, for A/B comparison |

Every setting in this table exists. `rendering.decals.parallaxQuality` is read but has no effect until PR-5. With `debug.renderFilter.decals` off, the decal cull is skipped, so every cluster keeps a count of 0 and the loop exits early. `Config::Decals::PERF_LOG_INTERVAL_PRESENTS` sets how often the perf line is logged.

## Inspection

- The `DECAL_HEATMAP` material debug view (`debug.frag`) shows decals per cluster on a turbo scale against `MAX_DECALS_PER_CLUSTER`. Overflowed clusters are white, and clusters with no decals show the diffuse colour dimmed to a quarter. The cluster test is conservative, so clusters just past a decal's edge can count it; the per-fragment box test removes those in shading. Run it in the smoke harness with `-MaterialDebugView DECAL_HEATMAP`.
- The editor draws the selected decal's box with the OBB debug primitive (`IMPrimitiveDescriptors.h`).
- Perf mode logs `[DecalMetrics] frame= active= transient= visible= capped= spawned= evicted=` every `PERF_LOG_INTERVAL_PRESENTS` presents. `visible` and `capped` are summed over every view of the previous frame. `transient`, `spawned` and `evicted` stay 0 until spawning lands in PR-4.
- `TestDecals` (`Projects/Rendering Experiments/Scenes/TestDecals`, scene class in `Source/Scenes/TestDecals/`) is the dedicated test scene. It places decals in code, using the placeholder layers: grids on two walls at different angles and on the floor, a stack of 40 overlapping decals that overflows the cluster cap, a decal on a sphere outside the default view, and one on top of a box that moves on the fixed step. The LightEngine lights overlap them. World transforms resolve only in the scene update, so the scene places its decals on its second fixed step.

## Budgets

These are targets until measured; measured values replace them as PRs land.

| Item | Target |
|---|---|
| Records and definitions | 384 KiB of records plus 12 KiB of definitions per ring copy, about 1.55 MiB for 4 copies |
| Cluster slices | 384 KiB per decal-receiving stage buffer at 32 per cluster, 1.125 MiB for display, reflection and refraction |
| Visible lists | 4 KiB per ring copy; each view's list is a ring of `(MAX_FRAMES_IN_FLIGHT + 1) * MAX_LOCAL_PLAYER_COUNT` copies, 64 KiB per view, created the first time the view has visible decals |
| Textures | About 1 MiB per definition that uses all three arrays at 512 x 512. The PR-3a placeholder arrays take about 0.75 MiB in total (3 layers of 128 x 128 RGBA8 with mips, in 3 arrays). |
| CPU cull and sort, per view | 0.1 ms (high-end CPU), 0.3 ms (low-end CPU) for 4096 decals |
| CPU lifetime update, per fixed step | 0.05 ms (high-end CPU), 0.15 ms (low-end CPU) for 4096 decals |
| GPU, 1080p, 256 visible decals | 0.3 ms without MSAA and 0.6 ms at 4x on an RX 9070 XT; 1.0 ms without MSAA on the minimum Vulkan 1.4 GPU at low settings |
| Allocations | None per frame and none per fixed step in steady state |

## Limits

- SSAO and SSR do not see decal normals or roughness.
- Decals do not cast shadows and do not change depth.
- Skinned meshes are not decal receivers by default. An explicit mask makes them receivers, and decals then slide as the mesh animates.
- Nodes that share a material share decal acceptance.
- Game time is stored in a float, so lifetime fades lose millisecond precision after about 4.6 hours of game time. Fades stay smooth; only their timing is coarser.
