<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Clustered decals plan

This plan adds projected box decals. A decal changes the albedo, normal, roughness, metalness, occlusion and emissive of any surface inside its box. The surface is then lit, shadowed, fogged and anti-aliased like any other.

- Decals are culled into the existing Forward+ cluster grid.
- They are applied in the forward colour passes, before lighting.
- Level authors place permanent decals in the editor.
- Gameplay spawns short-lived decals at runtime, such as blood and bullet holes.

Six PRs run in order:

| PR | Content |
|---|---|
| PR-0 | Contract |
| PR-1 | Shader and math utilities |
| PR-2 | Decal pool, cluster culling and the test scene |
| PR-3 | Shading and authored decals |
| PR-4 | Runtime spawning |
| PR-5 | Parallax occlusion mapping |
| PR-6 | Optional, decided by measurement |

None of this exists in source yet. Every file marked "Create" is new. Every other path and symbol named here exists on `master` at `03b3e09a21`.

## Confirmed decisions (2026-12-07)

- Decals are evaluated in the colour passes only. PR-6 stays optional.
- Decal textures use texture arrays.
- The caps in the budget table are starting values. Decal counts are expected to stay modest.
- The receiver mask is per material. A per-node mask is added later only if a game needs it.
- The plan was reviewed by a separate agent. Its required changes are folded in below.

## How to read this

- One box is one unit of work, and every box names the evidence that checks it.
- Check a box only when its evidence exists: a file, a log line, a test run or a SHA.
- Budgets in this plan are targets to verify, not measurements.

## Why clustered, and what the industry does

| Technique | Used by | Fit here |
|---|---|---|
| Clustered forward decals. Decal boxes share the light cluster grid, and the surface shader loops over them. | id Tech 6 and 7 (Doom 2016, Doom Eternal), Call of Duty: Infinite Warfare, Wicked Engine, Unity HDRP for transparent receivers | **Chosen.** The grid, its compute culling and the per-fragment lookup already exist in `Source/Rendering/Renderer.cpp`, `lightCull.glsl` and `lightInput.cmn`. No extra geometry passes or screen targets are needed, and it works with MSAA and with translucent receivers. |
| DBuffer. Decal boxes are rasterised into extra targets after the depth pre-pass, and surface shaders sample them. | Unreal Engine, Frostbite, Unity HDRP for opaque receivers | Rejected. It needs three more screen-sized targets, and VRAM is the guarded resource. It needs a pass per view and special handling under MSAA. It cannot reach OIT or sorted translucent receivers. |
| Deferred screen-space decals. Boxes are blended into a G-buffer. | Older deferred engines | Not applicable. Lighting is forward and there is no G-buffer. |
| Mesh decals. Authored geometry floats just above the surface. | Star Citizen, and most engines as a complement | Out of scope. An ordinary alpha-blended material already does this. |

## Design

### Decal model

**Shape and orientation**

- A decal is an oriented box. It projects along its local **-Z**, the forward axis `Camera::LookAt` uses ([ADR 0001](../decisions/0001-world-conventions.md)).
- Local X and Y map to texture U and V. Box size is in metres.
- Authoring follows the human-facing rotation rule in ADR 0001: yaw, pitch and roll, or a look-at target.
- The runtime spawn call takes a hit position, a surface normal, a roll angle and a size.

**Definitions and instances**

- A **decal definition** is the shared look: texture layers, per-channel blend strengths, angle fade, fade distance, parallax settings, sort priority and receiver mask.
- A **decal instance** is one placed box: transform, tint, opacity, UV sub-rectangle, lifetime and a definition index.

**Channels and blending.** These follow the DBuffer conventions artists know from Unreal and HDRP.

| Channel | Blend |
|---|---|
| Albedo | Alpha blend, or multiply for stains |
| Normal | Builds a decal tangent frame from the decal's X axis projected onto the receiver's tangent plane, then blends over the receiver. This stays correct on curved receivers. |
| Roughness, metalness, occlusion | Lerp by opacity times that channel's own strength |
| Emissive | Additive |

**Angle fade.** A decal fades by the angle between the receiver's geometric normal and the decal's forward axis, with a start and an end angle per definition. This removes the stretched smear on faces that are side-on to the projection.

**Receiver mask**

- There are 8 decal layers. A definition names the layers it projects onto, and a receiver material names the layers it accepts.
- The receiver's byte uses a reserved byte of `NodeMaterialData::_textureOperations.w` (`nodeDataDefinition.cmn`, packed in `Material.cpp`). The fragment shader already loads this value, so the test costs no extra fetch.
- Default: materials accept layer 0. Skinned materials (`skinningMode() != SkinningMode::COUNT`) and vegetation, water, particle and sky materials accept no layers. Projection is in world space, so a decal on an animated mesh would slide across it.

**Order.** Decals that overlap are blended oldest first. The order is priority first, then the spawn sequence number, so newer blood lands on top of older blood.

### Where decals are evaluated

`RenderPassExecutor::doCustomPass` runs these steps in order:

1. The pre-pass.
2. Hi-Z.
3. `Renderer::prepareLighting`.
4. The alpha-tested pass.
5. The opaque main pass.
6. The translucent passes.

On the display stage, the pre-pass writes normals and roughness (`prePass.frag`), and the opaque main pass reads them back (`getNormalWV` and `initMaterialProperties` in `materialData.frag`). SSAO and SSR read the same target.

**PR-3: colour passes only.** Each colour pass runs the decal loop once per shading invocation, then applies each channel at the point where that channel is consumed:

| Pass | Where the receiver normal comes from |
|---|---|
| Opaque main pass | The pre-pass target |
| Alpha-tested pass | Computed by the pass |
| OIT and sorted translucent passes | Computed by the pass |

What this costs and avoids:

- `prepareLighting` stays where it is.
- POM marches only in colour passes.
- The opaque main pass shades only visible surfaces, because of its `EQUAL` depth test. The alpha-tested pass is not in the pre-pass and is not `EQUAL` tested, so it can evaluate decals on overdraw.
- Under screen MSAA, the display opaque pass reads normals per sample (`sampleTexSceneNormals` uses `gl_SampleID`, `materialData.frag:62`). That makes it shade per sample, so the decal loop and POM also run per sample. The budgets below state the MSAA level.
- SSAO and SSR do not see decal normals or decal roughness. A glossy blood pool gets its sharp highlight from lights and IBL, but SSR traces it with the roughness of the floor beneath.

**Channel order inside a surface shader.** Tracing `material.glsl` shows why one insertion point is not enough:

- `initMaterialProperties` reads roughness from the pre-pass target on the display opaque pass.
- It also folds albedo and metalness into `_diffuseColour` and `_F0`.
- Afterwards `material.glsl` derives NdotV, the IBL normal and the IBL gradients from the normal and roughness.

The contract is:

1. `evaluateDecals` runs once, after `getAlbedo` and `getNormalWV` and before NdotV. It needs the receiver normal for angle fade and for the projected tangent frame.
2. It returns the blended normal, which replaces `normalWV` before NdotV and IBL.
3. It also returns one affine pair per scalar or colour channel: `result = base * scale + bias`. A run of alpha blends, multiplies and adds collapses to one affine pair, so the loop never needs the base values.
4. The albedo pair is applied before `initMaterialProperties`.
5. `initMaterialProperties` takes the roughness, metalness, occlusion and emissive pairs. It applies them after it has read the pre-pass roughness and the OMR textures, and before it computes `_diffuseColour` and `_F0`.

**PR-6 (optional): decal normal and roughness in the display pre-pass.** This would make SSAO and SSR decal-aware.

- It needs `prepareLighting` to run before `prePass`. That move is legal, because `lightBuildClusteredAABBs` reads only the projection, viewport and depth planes, and `lightCull` reads only light data.
- It doubles the projection work and runs it on pre-pass overdraw.
- Decide it after PR-5, from a capture comparison and a GPU timing A/B.

### Cluster integration

**Decal count.** `LightGrid` is a `uvec4` whose `w` is unused (`lightInput.cmn`). It becomes the cluster's decal count, so a fragment reads one grid entry for both lights and decals.

**Decal list storage.** Each cluster gets a fixed slice of `MAX_DECALS_PER_CLUSTER` entries in the same index buffer, placed after the light region:

- The slice for a cluster starts at `numClusters * lightsPerCluster + clusterIndex * decalsPerCluster`.
- The light region and its atomic compaction do not change.
- Decal culling needs no atomic counter and no per-thread index array, and a decal list can never overwrite a light list.
- `Renderer::Renderer` grows the buffer from `numClusters * numLightsPerCluster` to `numClusters * (numLightsPerCluster + decalsPerCluster)` entries for the display, reflection and refraction stages. The node preview stage never receives decals and keeps its current size.

**Decal cull dispatch.** Decals are culled by a separate variant, `--Compute.Decals` in `lightCull.glsl`. It runs after the light cull, with a buffer barrier in between.

- The light cull keeps writing the whole `uvec4` with `w = 0`, so a stage that skips the decal dispatch reads zero decals.
- The decal dispatch writes only `.w` and its own slice.
- It is skipped when the view has no visible decals.

The light and decal cull shaders stay separate because one shader holding both workloads would not fit the resource limits:

- `lightCull.glsl` already keeps a 100-entry `visibleLightIndices` array per thread across 512 threads.
- It also keeps a 512-entry `sharedLights` array in shared memory.
- Decal entries are larger than light entries, at 80 bytes each.

**Shared memory in the decal dispatch**

- Each batch loads 128 decals, using the first 128 threads of the 512-thread group. An entry holds the view-to-decal affine transform (12 floats) and the decal's view-space AABB (6 floats), padded to 80 bytes: 128 x 80 bytes = 10 KiB.
- The budget for the decal shader is 16 KiB of shared memory, the Vulkan minimum for `maxComputeSharedMemorySize`.
- A layout test in PR-2 pins the entry size.

**Cull test and list order**

- The test is two-way. First the decal box's view-space AABB is tested against the cluster AABB. Then the cluster AABB's corners, in decal space, are tested against the unit box. A bounding sphere is too loose for the thin boxes decals use.
- The per-view visible list is sorted oldest first, by priority and then spawn sequence.
- The decal dispatch walks that list backwards and stops at the per-cluster cap. When a cluster overflows, the oldest and lowest-priority decals are the ones dropped, so new hits always appear.
- The stored list is therefore newest first, and the fragment loop walks it backwards to blend oldest first.

**Shader limits.** Cluster limits reach shaders through `AppendToShaderHeader` in `ShaderProgram.cpp`, next to `MAX_LIGHTS_PER_CLUSTER`, so they are part of the shader cache fingerprint.

### Decal data, uploads and per-view visibility

**Pool storage.** `DecalPool` is a scene-owned system modelled on `LightPool` (`Source/Rendering/Lighting/Headers/LightPool.h`). It uses structure-of-arrays storage in fixed-capacity containers with stable slot indices.

**Record buffer**

- Decal GPU records are stored in **world space**, in one scene-wide record buffer shared by every view, stage and player.
- Lights are transformed to view space for each view. Decals are not, because fragments already carry `VAR._vertexW`.
- The buffer is a ring of `MAX_FRAMES_IN_FLIGHT + 1` copies (4), because writes go to the current copy only.

**Dirty uploads.** These must reach every copy of the ring:

- Each slot remembers the frame in which it last changed.
- Each frame uploads the merged slot ranges that changed within the last `MAX_FRAMES_IN_FLIGHT + 1` frames, so every copy catches up before it is read.
- Static decals stop costing upload bandwidth after 4 frames.
- Transient fade-out does not dirty a record. The record stores the spawn time and the lifetime, and the shader computes the fade from `dvd_GameTimeMS` (`sceneData.cmn`).

**Per-view visibility**

- For each view, the CPU frustum-culls and distance-fades the bounding spheres, sorts the survivors and uploads a compact list of slot indices, at most `MAX_VISIBLE_DECALS_PER_VIEW`.
- Each view owns its list buffer, as `LightPool::ViewLightData` does for lights, so concurrent and independent views never share one.
- The decal cull builds view-space boxes from the world-space records and the pass camera.

**GPU record.** The target size is 96 bytes, with members ordered largest first:

- A `mat3x4` world-to-decal transform.
- A UV scale and offset.
- Tint and opacity.
- Spawn time and lifetime.
- The definition index, flags and the projects-onto mask.

Shared per-definition data (texture layers, six channel strengths, blend modes, angle fade and parallax) lives in a definitions table after the records. The [Decals guide](../architecture/decals.md#gpu-record) is the authoritative layout for both, and a layout test guards it.

**Descriptor slots.** The per-set limit is the engine constant `MAX_BINDINGS_PER_DESCRIPTOR_SET` (16). `PER_PASS` slots 0 to 15 are all registered in `GFXDevice::initDescriptorSets()`.

| Resource | Set and slot | Visibility |
|---|---|---|
| Decal record buffer | `PER_FRAME` 10 | Compute and fragment |
| Colour array | `PER_FRAME` 11 | Fragment |
| Normal array | `PER_FRAME` 12 | Fragment |
| Surface array | `PER_FRAME` 13 | Fragment |
| Per-view visible list | `PER_DRAW` 13, the existing compute SSBO slot | Compute, bound only for the decal dispatch |

- `PER_FRAME` slots 10 to 15 are unregistered today.
- `PER_FRAME` slot 3 stays the registered unused sampler.
- The fragment shader never reads the visible list, because the cluster slices hold slot indices.

**Stage policy.** The policy belongs to `DecalPool`, not to `Renderer`. It is keyed on the stage and the pass variant, not on the stage alone, because environment probes also render as `RenderStage::REFLECTION` (`EnvironmentProbeComponent.cpp`, `SceneEnvironmentProbePool.cpp`).

| View | Decals |
|---|---|
| Display | Yes |
| Planar reflection | Yes |
| Refraction | Yes |
| Shadow | No |
| Cube reflection, which includes environment probes | No. Otherwise transient blood would be baked into a probe and stay in the IBL after the decal expires. |
| `NODE_PREVIEW` | No |

PR-2 passes the pass variant into `ProjectManager::prepareLightData`, which today receives only the stage.

### Textures

Any fragment can meet any decal, so every decal texture must be bound at once. There are three `sampler2DArray` bindings, with one layer per decal definition:

| Array | Contents |
|---|---|
| Colour (sRGB) | RGB albedo, A opacity |
| Normal (linear) | RG normal, B roughness, A height |
| Surface (linear, optional per definition) | R occlusion, G metalness, B emissive mask |

**Why arrays**

- They are the portable choice. Material textures are already `sampler2DArray`, and the terrain already builds arrays from file lists (`Source/Environment/Terrain/Terrain.cpp`).
- A runtime atlas needs mip padding and fixes for bleeding.
- Bindless needs descriptor-indexing support that the engine does not have. Only `runtimeDescriptorArray` is enabled, in `vkDevice.cpp`, and bindless has no portable OpenGL path.

**Constraint.** All layers of one array share a resolution and format. A UV sub-rectangle per instance lets one layer hold a sheet of variants, for example 4x4 blood splats. That is how random variation is authored.

**Mip selection** uses analytic gradients:

- Take the fragment's `dFdx` and `dFdy` of world position.
- Transform them by the decal's world-to-decal matrix.
- Pass them to `textureGrad`.

Screen-space derivatives of the decal UV are wrong at box edges and inside the loop, and they cause the 2x2-pixel seams clustered decals are known for.

**Missing or broken content** shows a placeholder layer and logs once. It never fails the load.

### Receiving shaders

| Shader | Decals |
|---|---|
| `material.glsl` | Hook placed as described above, guarded by `!defined(NO_DECALS)` |
| `terrainTess.glsl` | Hook placed as described above, guarded by `!defined(NO_DECALS)` |
| Trees | Use the `material.glsl` fragment (`Vegetation.cpp`); `tree.glsl` has only a vertex stage. `Vegetation.cpp` adds `NO_DECALS` to the tree material's shader defines. |
| `grass.glsl`, `water.glsl`, `particles.glsl`, `sky.glsl` | Do not include the hook, so they need no define |
| `terrainPlane.glsl` (`InfinitePlane`) | Not a decal receiver |

### Parallax occlusion mapping

`bumpMapping.frag` defines `BUMP_PARALLAX` and `BUMP_PARALLAX_OCCLUSION`, and `Material` carries `parallaxFactor`, but no shader marches parallax today. PR-1 adds the march as a reusable atom so materials can adopt it later. PR-5 uses it for decals.

- The view ray is taken into decal space and marched through the height channel with `textureGrad`: a linear search plus one secant refinement.
- The step count scales with view angle and falls to zero past a per-definition distance. Only definitions with the height flag pay for it.
- A march that leaves the decal's UV rectangle drops the decal for that fragment. This gives bullet holes a clean silhouette.
- Depth is not modified, so parallax decals do not intersect other geometry. This is the usual limit for decal POM. Self-shadowing is a later per-definition opt-in ([POM plan PR-9](parallax-occlusion-mapping-plan.md#pr-9-decal-self-shadowing)).

### Runtime spawning

**Spawning and determinism**

- Gameplay requests spawns from fixed-step code.
- `DecalPool` applies them inside the fixed step that issued them, after that step's scene update. A decal spawned in step 1 of a frame with three steps therefore ages in steps 2 and 3, so lifetime does not depend on frame rate.
- This is a slot write into fixed-capacity storage. It is neither a resource load nor a scene-graph change, so the frame-phase rule in [Scene loading](../architecture/scene-loading.md#frame-phases) does not move it to frame start.
- Requests made by worker tasks inside a step go into per-worker fixed buffers. These are merged in the order of a requester key and the requester's per-step sequence number, so insertion and eviction order are the same on every run. Spawns never depend on a multi-producer queue's arrival order.
- The requester key must be stable across runs. Engine GUIDs are not: they come from one process-wide counter, and scene nodes are created in parallel at load. The caller supplies the key. The default for a node is a hash of its scene-graph path, which comes from the scene XML.

**Lifetime and eviction**

- Transient decals live in a fixed ring inside `DecalPool`. When it is full, the oldest transient decal is evicted.
- Authored decals are never evicted.
- Expiry is decided on game time in the fixed step. The shader fade uses the same game time, so a recorded input replay produces the same decals.

**Attachment.** A transient decal can be attached to a scene node. It stores its transform relative to that node, follows it, and is removed when the node is destroyed.

**Policy boundary.** Engine code owns the mechanism only. Which hit spawns which definition is game policy. It lives in the game's scene code (`Source/Scenes/<Game>/`) or its scripts.

### Inspection

- A debug view mode beside the existing light-cluster views in `debug.frag` shows decals per cluster as a heat map and marks clusters at the cap.
- In the editor, selected decals draw their box with the existing OBB debug primitive (`IMPrimitiveDescriptors.h`).
- Perf mode logs `[DecalMetrics] frame= active= transient= visible= capped= spawned= evicted=` in the format of the existing `[XxxMetrics]` lines.
- There are two switches, with separate meanings:
  - `rendering.decals.enabled` turns the feature on or off. Off means no pool storage is allocated, no dispatch runs and the shaders compile without the hook.
  - `debug.renderFilter.decals`, which already exists in `Configuration.h` and the editor menu (`MenuBar.cpp`), skips decal shading at runtime without freeing anything. It is meant for A/B comparison in the editor.

## Budgets (targets)

**Memory**

| Item | Target |
|---|---|
| Decal records and definitions | 96 bytes x `MAX_ACTIVE_DECALS` (4096) = 384 KiB, plus 48 bytes x `MAX_DECAL_DEFINITIONS` (256) = 12 KiB, per ring copy; about 1.55 MiB for 4 copies |
| Cluster index growth | 3072 clusters x `MAX_DECALS_PER_CLUSTER` (32) x 4 bytes = 384 KiB per stage buffer, for the display, reflection and refraction stages (1.125 MiB) |
| Per-view visible list | `MAX_VISIBLE_DECALS_PER_VIEW` (1024) x 4 bytes = 4 KiB per view |
| Textures | Three arrays. Layers are allocated for the definitions a scene uses, not for the cap. PR-0 states the size and format of each array and the resulting MiB per layer. |

**CPU.** The budgets below are for each view and multiply with the number of decal-receiving views: players, planar reflections and refractions. Spawning and expiry allocate nothing.

| Tier | Cull and sort 4096 decals, per view | Lifetime update of 4096 decals, per fixed step |
|---|---|---|
| High-end CPU | 0.1 ms or less | 0.05 ms or less |
| Low-end CPU | 0.3 ms or less | 0.15 ms or less |

**GPU.** Cost added across the decal cull and decal shading, at 1080p with 256 visible decals:

| Tier | No MSAA | 4x MSAA |
|---|---|---|
| High: RX 9070 XT | 0.3 ms or less | 0.6 ms or less |
| Low: minimum Vulkan 1.4 GPU, low settings | 1.0 ms or less | Not supported with decals; low settings turn MSAA off |

**Scaling settings.** These are added under `rendering` in `Configuration.h`:

- Decals on or off.
- The per-cluster cap.
- The visible cap.
- POM quality: off, low or high.

Low tier uses a per-cluster cap of 16 and POM off. Memory caps do not scale up with hardware.

## Program rules

- [ ] Follow the agent workflow in `AGENTS.md`.
  - Each PR gets a quick smoke with `Tools/FrameworkSmokeTest.ps1 -DiagnosticPresents` on its affected scene before it opens.
  - Each PR gets a review by a separate agent with fresh context before it merges.
- [ ] Each PR stacks on the one before it and targets that branch. After the parent merges, retarget the child to `master`.
- [ ] Builds are warning-free, and every GPU validation message is a failure, on both backends.
- [ ] Any change to shader declarations, generated headers or descriptor slots follows the checklist in [Shaders and descriptors](../architecture/shader-descriptors.md#safe-changes), including a shader cache version bump where it applies.
- [ ] Commit `XML/config.xml` and the golden fixture `Source/UnitTests/Test-Engine/XMLGoldenFixtures/config.xml` only in the PR that adds config fields.

## PR-0. Contract

**Depends on.** None. Docs only.

- [x] Create `docs/decisions/0007-clustered-decals.md`, marked planned. 0005 is taken on an open branch and 0006 exists. It records:
  - clustered forward over DBuffer;
  - the -Z projection axis;
  - texture arrays over an atlas or bindless;
  - colour-pass-only evaluation, with PR-6 as the open follow-up;
  - per-cluster fixed decal slices in the light index buffer;
  - per-material receiver masks;
  - deterministic spawning in the fixed step.
- [x] Create `docs/architecture/decals.md`, marked planned. It holds:
  - the GPU record layout;
  - the three texture packings, with size and format;
  - the channel order and affine blend contract;
  - the receiver-mask byte;
  - the descriptor slots;
  - the cull dispatch and its shared-memory budget;
  - the stage and variant policy;
  - the ring upload rule;
  - the spawn, lifetime and eviction rules;
  - the receiving shaders;
  - the budgets above.
- [x] Link the new guide from `docs/architecture/index.md` and the routing table in `AGENTS.md`.
- [x] Review by a separate agent.

## PR-1. Utilities

**Depends on.** PR-0.

- [x] Create `assets/shaders/glsl/common/decalMath.cmn`. It contains:
  - box projection;
  - the two-way oriented-box against AABB test;
  - angle fade;
  - analytic UV gradients;
  - the tangent frame from a projected axis;
  - affine channel composition.

  Write it so C++ tests can include it, as `common/vegetationWind.cmn` is.
- [x] Create `assets/shaders/glsl/fragmentatoms/parallax.frag`: the parallax occlusion march. GLSL has no function pointers, so it takes a height array, a layer and a channel mask instead of a height-sampling function, plus gradients and a step range. Its interface has no decal types.
- [x] Add any missing helpers to `Source/Core/Math/BoundingVolumes/Headers/OBB.h` for the CPU-side tests. None were needed: the tests run `decalMath.cmn` itself.
- [x] Create `Source/UnitTests/Test-Engine/DecalMathTests.cpp`. It covers:
  - the oriented-box test against hand-built cases: a thin box grazing a cluster, a box containing a cluster, and boxes separated on one axis only;
  - projection round trips;
  - angle fade end points;
  - gradient scale under a non-uniform box size;
  - affine composition matching the sequential blend for alpha, multiply and add stacks.
- [x] Include files are not programs, so `ShaderCompilerTests.cpp` compiles a small host compute shader and a host fragment shader that include both new files.

## PR-2. Decal pool, cluster culling and the test scene

**Depends on.** PR-1. Decals are culled and visualised with the heat map but are not shaded yet.

**Engine**

- [x] Add `Config::Decals` to `Source/EngineConfig.h`, with `MAX_ACTIVE_DECALS`, `MAX_TRANSIENT_DECALS`, `MAX_VISIBLE_DECALS_PER_VIEW`, `MAX_DECALS_PER_CLUSTER`, `MAX_DECAL_DEFINITIONS` and `CULL_BATCH_SIZE`.
- [x] Add the `rendering` decal settings to `Configuration.h` and `Configuration.cpp`, and commit the two config XML files.
- [x] Create `Source/Rendering/Decals/Headers/DecalPool.h` and `DecalPool.cpp`. They provide:
  - slot allocation;
  - the definitions table;
  - the ring upload rule;
  - per-view cull, sort and list buffers;
  - the stage and variant policy.

  The scene owns the pool as it owns its `LightPool`. A C++ API places authored decals; the `DecalComponent` that wraps it comes in PR-3.
- [x] Pass the pass variant through `ProjectManager::prepareLightData`.
- [x] Add the `--Compute.Decals` variant to `lightCull.glsl` and the decal slice and count accessors to `lightInput.cmn`. Register the new descriptor slots in `GFXDevice::initDescriptorSets()`.
- [x] Extend `Renderer::Renderer` and `Renderer::prepareLighting` to:
  - grow the index buffer;
  - dispatch the decal cull after the light cull, behind a buffer barrier;
  - skip the dispatch when the view's list is empty.
- [x] Add the decal heat-map mode to `debug.frag` and to the editor's debug view list.
- [x] Add the `[DecalMetrics]` perf line.

**Test scene**

- [x] Create the test scene `Projects/Rendering Experiments/Scenes/TestDecals` and its scene class `Source/Scenes/TestDecals/` (`BEGIN_SCENE(TestDecals)`, as `LightEngine` does). Include its header in `Source/Scenes/ScenePool.cpp`, or the linker can drop the class and the scene loads as a plain `Scene` (see [Scene loading](../architecture/scene-loading.md#scope-and-ownership)). The scene class:
  - places greybox geometry;
  - places authored decals through the `DecalPool` API;
  - places point and spot lights that overlap the decals, so an index slice that overwrites a light list shows up as wrong lighting;
  - drives a moving box.

  Use greybox geometry only: a floor quad, walls at several angles, a sphere and a cylinder for curved receivers, a moving box, a translucent pane, a vegetation patch, and a skinned mesh that walks through a floor decal. Placeholder decal layers are generated procedurally and are visibly placeholders.

  Landed in PR-2: the floor quad, two walls at different angles, the spheres, the moving box and the LightEngine lights, reusing that scene's greybox nodes. Decals are not shaded yet, so the heat map is the only output. The cylinder, translucent pane, vegetation patch, skinned mesh and placeholder texture layers move to PR-3, where receivers and textures first change what is drawn. The smoke tooling items are in their own PR, #152, and stay unchecked until it merges.

**Smoke tooling**

- [ ] (pending #152) Extend `Tools/SmokeFrameDiff.ps1` with a `-ReferenceDirectory <dir>` mode that compares same-named frames across two runs. Today it compares only consecutive frames in one directory.
- [ ] (pending #152) Extend `Tools/FrameworkSmokeTest.ps1` with `-MSAASamples <n>`, forwarded as `--smokeMSAASamples=<n>`. It overrides `rendering.MSAASamples` in memory, the same way music is overridden, and records it in the `START` event.
- [ ] (pending #152) Update [Rendering smoke diagnosis](../architecture/rendering.md#framework-smoke-diagnosis) for both changes.

**Tests**

- [x] Unit tests in `Source/UnitTests/Test-Engine/DecalTests.cpp`:
  - record layout and shared-entry size match the shader structs;
  - slot reuse;
  - ring dirty tracking reaches every copy;
  - sort order is stable;
  - frustum and distance culling;
  - the stage and variant policy, including cube reflection and `NODE_PREVIEW`;
  - visible-cap overflow keeps the newest and highest-priority decals.

  `ShaderCompilerTests.cpp` also compiles `lightCull.glsl` `Compute` and `Compute.Decals` for both backends.
- [x] `LightingTests.cpp` still passes unchanged.

**Smoke**

- [ ] (needs #152) `LightEngine` with `-FreezeSimulation` and a camera track. Compare the captures against a pre-change run with `SmokeFrameDiff.ps1 -ReferenceDirectory`. With no decals in that scene, lighting must match within the stated tolerance.
- [x] `TestDecals` with the heat-map view. Check the counts against where the decals were placed, and check that clusters past the cap are marked.

## PR-3. Shading and authored decals

**Depends on.** PR-2.

**Split (decided 2026-12-07).** PR-3 lands in two PRs so decals are visible sooner:

- **PR-3a, shading.** Everything under *Shaders and materials* below, plus the three texture arrays at `PER_FRAME` 11 to 13 filled with built-in procedural placeholder layers (`Decals::PlaceholderLayer`), so TestDecals shows shaded greybox decals placed from code. The coverage-guard test lands here too.
- **PR-3b, authoring.** Everything under *Assets and components*: definition XML assets and their loader replace the placeholder layers, `DecalComponent`, the editor and the TestDecals move to scene XML, with the XML round-trip test.

The smoke checks below run in both PRs; PR-3a skips the items that need authored content.

Landed in PR-3a: the shader and material items, the coverage guard, placeholder layers and their generation test, the material mask defaults test, and the `debug.renderFilter.decals` gate. It also fixes `ImageTools::ImageData::loadFromMemory`, which copied the first layer's texels into every layer of a texture array created from one buffer. TestDecals and LightEngine were smoked with `-DiagnosticPresents 120`; the camera-track, MSAA and OpenGL runs wait for #152 and PR-3b content.

**Shaders and materials**

- [x] Create `assets/shaders/glsl/fragmentatoms/decals.frag`, which provides `evaluateDecals` and its result struct.
- [x] Hook it into `material.glsl` and `terrainTess.glsl` using the channel order in the contract. Add an `initMaterialProperties` overload that takes the channel pairs. The current signature stays as a wrapper with identity pairs, so `grass.glsl` and `water.glsl` are unchanged.
- [x] Add `NO_DECALS` to the tree material defines in `Vegetation.cpp`.
- [x] Add the receiver-mask byte to the `NodeMaterialData` packing in `Material.cpp` and `nodeDataDefinition.cmn`, with a material property and its XML field.

**Assets and components**

- [ ] Decal definition assets: an XML descriptor per definition, and a loader that builds the three arrays. It runs at scene load, never in the per-frame update.
- [ ] Create `Source/ECS/Components/Headers/DecalComponent.h` and its source. It provides:
  - a new `ComponentType`;
  - editor fields;
  - `saveToXML` and `loadFromXML`;
  - registration with `DecalPool`;
  - transform updates through `ECS::CustomEvent::Type::TransformUpdated`.
- [ ] Editor: property fields, a box gizmo for the selection and a definition picker. See [Editor windows](../architecture/editor.md).
- [ ] `TestDecals` moves its authored decals from code to `DecalComponent` nodes in the scene XML. It adds overlapping decals with different priorities, a POM-free bullet-hole sheet and blood stains.

**Tests**

- [x] A coverage guard that fails, and names the missing item, when the channel and blend enums disagree with the shader defines.
- [ ] An XML round trip of every `DecalComponent` and definition field.

**Smoke**

- [ ] Run `TestDecals` with `-FreezeSimulation` and a camera track:
  - on Vulkan with `-MSAASamples 0` and with `-MSAASamples 4`;
  - once on OpenGL.
- [ ] Inspect the captures:
  - no seams at box edges;
  - no stretch on side-on walls;
  - the overlap stack is in the right order;
  - nothing appears on trees, on the skinned mesh or on other masked receivers;
  - decal roughness and metalness change the specular response under the scene's lights.
- [ ] Record the measured GPU and CPU cost against the budget table in `docs/architecture/decals.md`, using the Release perf recipe.
- [ ] Mark the parts of `docs/architecture/decals.md` that landed as implemented.

## PR-4. Runtime spawning

**Depends on.** PR-3.

- [ ] Add to `DecalPool`: the transient ring, the per-step request buffers and their deterministic merge, application inside the fixed step, lifetime and expiry, and node attachment.
- [ ] Add a `spawnDecal` scene script call in `SceneScriptBindings`. Register it in both `registerWith()` and `CallNames()` so the existing coverage guard in `ScriptingTests.cpp` passes. Update [Scripting](../architecture/scripting.md).
- [ ] The `TestDecals` scene class runs a Luau script on fixed steps. It spawns decals from a seeded sequence: bullet holes across a wall, and blood on the floor and on the moving box.
- [ ] A smoke self-check through `RenderSmokeTest::BeginSceneCheck()`. After a known number of fixed steps:
  - the pool's active, transient and evicted counts match the script's sequence;
  - a decal attached to a destroyed node is gone.
- [ ] Unit tests:
  - eviction order;
  - authored decals survive a full ring;
  - lifetime is the same whether the same steps run one per frame or several per frame;
  - merge order is the same regardless of worker completion order;
  - merge order is the same when the requesters' GUIDs are swapped, because the order depends only on the requester keys;
  - attached decals follow their node and are removed with it.
- [ ] Run `-MidFrameAllocations Report` on `TestDecals`. Spawning and expiry must add no heap allocations per fixed step.
- [ ] Add one gameplay hookup in WarScene's game code, `Source/Scenes/WarScene/`, and not in shared engine code.

## PR-5. Parallax occlusion mapping

**Depends on.** PR-4, and PR-1 and PR-2 of the [parallax occlusion mapping plan](parallax-occlusion-mapping-plan.md#dependencies), which change this PR's core, settings and UV clip.

- [ ] Use `parallax.frag` in `decals.frag` for definitions with the height flag: set `parallaxLayer` and `parallaxChannel` (alpha), build a `ParallaxRay` and call `ParallaxMarch`. Apply the POM quality setting and the distance cut-off. The decal tangent frame is orthonormal, so pass the box's UV-per-metre rates (the row lengths) as the per-axis `uvScale` of `ParallaxShiftUV` for non-square decals, and the instance's UV sub-rectangle as `_uvBounds` with `PARALLAX_FLAG_CLIP_UV`.
- [ ] Add a bullet-hole definition with height to `TestDecals`, and view it at grazing angles with the camera track.
- [ ] Check the captures:
  - the depth illusion holds at grazing angles;
  - the silhouette clips at the rectangle edge;
  - nothing swims under camera motion, checked with `Tools/SmokeFrameDiff.ps1` between consecutive frames.
- [ ] Run a GPU timing A/B with POM off, low and high, at 0x and 4x MSAA, and record it in the guide.

## PR-6. Optional: decal normals in the display pre-pass

**Depends on.** PR-5 and a decision.

- [ ] Gather evidence first:
  - paired captures of `TestDecals` with SSAO and SSR on, showing what the colour-pass-only path loses;
  - the measured cost of evaluating normal and roughness in the pre-pass.
- [ ] If accepted:
  - move `Renderer::prepareLighting` ahead of `prePass` in `RenderPassExecutor::doCustomPass`;
  - evaluate the normal array in `prePass.frag` and in the pre-pass of `terrainTess.glsl`;
  - restrict the main pass to the remaining channels;
  - update the ADR.

## Out of scope

- Mesh decals.
- Decals on skinned meshes. These need projection in bind pose.
- Decal shadows and pixel depth offset.
- Wetness or damage accumulation maps.
- A virtual-texture decal atlas.
- A finer or bitmask-based cluster structure. The grid is 16 x 8 x 24, so one cluster covers a large screen tile, and most decals in a cluster's list miss any given fragment. Rejecting a decal costs one `mat3x4` multiply and a compare. If the PR-3 measurements show the loop dominating, a z-bin and tile bitmask scheme (Drobot 2017) is the next step, in a separate plan.

## Risks

- **Index buffer size.** The fixed decal slices cost memory even for clusters with no decals: 384 KiB per stage buffer at the default cap. Lowering `MAX_DECALS_PER_CLUSTER` is the lever if VRAM gets tight.
- **Receiver-mask byte.** It rides on the material record, so two nodes that share a material share the mask. Per-node control would use an unused byte of `NodeTransformData::_data.w`, at the cost of one more fetch in the fragment shader.
- **Shader permutations.** `decals.frag` adds no material permutation. Receiving shaders always compile it, unless the feature is off or `NO_DECALS` is defined, and it is gated at runtime by the cluster's decal count.
- **MSAA.** Per-sample shading makes decal and POM cost scale with the sample count. The 4x budget is checked in PR-3 and PR-5. If it fails, the fallback is to evaluate decals once per pixel at the pixel centre in the opaque pass, accepting aliasing at decal edges.
