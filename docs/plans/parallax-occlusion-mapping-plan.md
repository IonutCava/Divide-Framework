<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Parallax occlusion mapping plan

This plan adds parallax occlusion mapping (POM) to every surface that renders height data: meshes and procedural shapes, terrain, and decals. They all share one march.

- The march runs once per pixel in the display depth pre-pass. The opaque main pass rebuilds the shifted UV from a stored hit fraction.
- Quality is Off, Low or High. Self-shadowing, silhouettes (SPOM) and pixel depth offset are separate switches, and materials opt into each.
- Height lives in the alpha of the normal texture everywhere, as it already does for decals.

The contract is [Parallax occlusion mapping](../architecture/parallax.md), and the decisions are in [ADR 0009](../decisions/0009-parallax-occlusion-mapping.md). This plan holds the order of work, the checklists and the evidence.

Nine PRs, in order:

| PR | Content |
|---|---|
| PR-0 | Contract (this commit) |
| PR-1a | Utility: the shared shader core |
| PR-1b | Utility: texture profiles and channel assembly in ImageTools |
| PR-2 | Settings, material data, mesh POM and the test scene |
| PR-3 | Mesh authoring: import, XML, editor, placeholders |
| PR-4 | Terrain POM |
| Decal PR-5 | Decal POM on the shared core (lives in the decal stack) |
| PR-5 | Self-shadowing |
| PR-6 | Pixel depth offset and UV-bounds silhouettes |
| PR-7 | Curvature silhouettes for curved meshes |

Every path and symbol named here exists on `origin/dvd/decals-pr3` at `7d99e0b3e7`, except files marked "Create" and the BC7 code from #158 (`origin/dvd/image-bc7-layers`).

## Confirmed decisions (2026-12-08)

The user answered these before the plan was written:

- **Depth writes.** Pixel depth offset is a per-material opt-in, off by default.
- **Tiers.** Off, Low and High set step counts and distances only. Self-shadowing, silhouettes and depth offset are separate switches.
- **Silhouettes.** Use per-vertex curvature (Oliveira and Policarpo 2005) together with a UV-bounds clip. The user asked for SPOM as a high-end option.
- **Height storage.** Height goes in the normal-map alpha, matching the decal layout.
- **Enforcement.** The user proposed (2026-12-08) that every texture go through ImageTools processing, so the layout is enforced and written on request rather than trusted. The plan adopts it as declared texture profiles (ADR 0009 D10, PR-1b). Handling of authored DDS files is open question 5.

## Assumptions

These follow established practice and stand unless the user overrides them.

- The march is a linear search plus one secant step, as in Unreal's `ParallaxOcclusionMapping` node and Godot's deep parallax. Relief mapping's binary search and cone-step mapping need extra passes or precomputed data, and buy little at these step counts.
- Self-shadowing covers directional lights only, as in Tatarchuk 2006 and Unreal's POM shadow input.
- Shadow passes never march. Unreal and Frostbite also leave POM out of shadow depth by default.
- `parallaxFactor` keeps Unreal's "height ratio" meaning: UV units, not metres.
- Default settings in `XML/config.xml`: quality High, with all three switches on. They take effect only for materials that opt in. The defaults are the user's call (see open questions).

## How to read this

- One box is one unit of work, and every box names the evidence that checks it.
- Check a box only when its evidence exists: a file, a log line, a test run or a SHA.
- Budgets are targets to verify, not measurements. The [budget table](../architecture/parallax.md#budgets-targets) is in the guide.

## Survey: what exists today

| Area | Finding | Source |
|---|---|---|
| Core | `ParallaxOcclusionUV` exists, called by nothing | `fragmentatoms/parallax.frag`, `ShaderCompilerTests.cpp` |
| Material | `BumpMethod` packed into `_data.z` byte 0, `parallaxFactor` into `_emissiveAndParallax.a`. `_data.z` bytes 2 and 3 are written as 0. Shaders only test `BUMP_NONE`. | `Material::getData`, `nodeDataDefinition.cmn`, `getNormalWV` in `materialData.frag` |
| Material | `COMPUTE_TBN` needs a normal texture and a `bumpMethod` other than `NONE` | `Material::computeAndAppendShaderDefines` |
| Import | Assimp `DISPLACEMENT`, and `HEIGHT` when a normal map exists, load into `HEIGHTMAP` and set `PARALLAX`. `HEIGHT` without a normal map is loaded **as a normal map**. `AI_MATKEY_BUMPSCALING` is copied into `parallaxFactor`. | `DVDConverter.cpp` |
| Import cache | Import data serialises `bumpMethod` and `parallaxFactor` | `MeshImporter.cpp`, `BYTE_BUFFER_VERSION` |
| Slot reuse | `HEIGHTMAP` (`texHeight`, `PER_DRAW` 3) holds the terrain heightfield and the sky's weather texture | `Terrain::load`, `Sky.cpp` |
| Pre-pass | Normals target is RGBA16F, alpha documented as unused and written as 1 | `GFXDevice.cpp`, `prePass.frag` |
| Main pass | Forced early fragment tests except in the alpha-tested pass; `EQUAL` test | `material.glsl`, `Material::getOrCreateRenderStateBlock` |
| Alpha-tested bin | Reached only with transparency; forces `CullMode::NONE` | `RenderQueue::getBinForNode`, `Material::getOrCreateRenderStateBlock` |
| Terrain | `terrain.parallaxMode` sets an unused `bumpMethod`; `parallaxFactor` hard-coded 0.3; `Displacement.jpg` per climate loaded into the "Terrain Extra Maps" array on `METALNESS`, never sampled (`GetHelpers` is unused); normal array loaded with `_useDDSCache = false` | `Terrain::load`, `terrainUtils.cmn`, `terrainSplatting.frag` |
| Terrain | Splatting blends all layers with anti-tiling (`textureNoTile`); no triplanar mapping anywhere | `terrainSplatting.frag`, `texturing.frag` |
| Decals | Normal array alpha holds height; `_parallax` in the definition; `rendering.decals.parallaxQuality` clamped in `GFXDevice.cpp` but unused | `decalInput.cmn`, `DecalPlaceholders.cpp` |
| Lighting | Directional lights loop first in `getLightContribution` with a per-light `shadowMultiplier` | `lightingCalc.frag` |
| Vertex data | Interleaved `VertexBuffer::Vertex` has no spare field. `AttribLocation::GENERIC` and `inGenericData` exist, and vertex formats support several bindings (`VertexBindings`). | `VertexBuffer.h`, `vertexDefault.vert`, `AttributeDescriptor.h` |
| Includes | Include expansion appends an atom's source each time, so a guard-less template include can be instantiated twice | `ShaderProgram.cpp` |

## Program rules

- [ ] Follow the agent workflow in `AGENTS.md`.
  - Each PR gets a quick smoke with `Tools/FrameworkSmokeTest.ps1 -DiagnosticPresents` on `TestParallax` (from PR-2 on) before it opens.
  - Each PR gets a review by a separate agent with fresh context before it merges.
- [ ] Each PR stacks on the one before it and targets that branch. After the parent merges, retarget the child to `master`.
- [ ] Builds are warning-free, and every GPU validation message is a failure, on both backends.
- [ ] Changes to shader declarations, generated headers or descriptor slots follow [Shaders and descriptors](../architecture/shader-descriptors.md#safe-changes), including a shader cache version bump where it applies.
- [ ] Commit `XML/config.xml` and `Source/UnitTests/Test-Engine/XMLGoldenFixtures/config.xml` only in the PR that adds or removes config fields (PR-2).

## Dependencies

- The shader core evolves `parallax.frag` from decals PR-1, so PR-1a stacks on the decal stack.
- Height packing (PR-1b) needs the BC7 cache and `ImageData::appendCompressedLayer` from #158. PR-1a and PR-1b stack on `dvd/image-bc7-layers`, the top of the stack. If #158 and the decal stack merge first, they target `master` instead.
- PR-2 removes `rendering.decals.parallaxQuality`, so it needs decals PR-2, which is already in that stack.
- **Decal PR-5 changes.** It now depends on POM PR-1a (core) and PR-2 (settings) instead of only decal PR-4.
  - **Base branch.** It branches from decal PR-4. If POM PR-2 has not merged to `master` by then, merge the POM PR-2 branch into it, the same way the decal stack already merges its parents. Retarget it to `master` once both parents merge.
  - **Scope.** It uses the standard instantiation in `parallax.frag`, the per-axis `uvScale` in `ParallaxShiftUV`, and `PARALLAX_FLAG_CLIP_UV`. It reads `rendering.parallax.quality` and drops its own setting.
  - **Placeholders.** It rescales the height in `DecalPlaceholders.cpp` so flat areas sit at 1, the shared convention. Today 0.5 is the surface and the rim rises above it.
  - Its depth rules (no depth writes) and its GPU A/B stay as written in the [decals plan](clustered-decals-plan.md).
- Pixel depth offset (PR-6) picks its conservative-depth layout from a define. If the reverse-Z work lands first, PR-6 takes the define from there. If PR-6 lands first, the reverse-Z work must flip it.

## PR-0. Contract

**Depends on.** None. Docs only.

- [x] Create `docs/architecture/parallax.md`, marked planned.
- [x] Create `docs/decisions/0009-parallax-occlusion-mapping.md`, marked planned. 0009 is the next free number on `origin`.
- [x] Create this plan.
- [x] Link the guide from `docs/architecture/index.md` and the routing table in `AGENTS.md`.
- [x] Point the decals plan's PR-5 at this plan.
- [x] Review by a separate agent. Its required findings are folded in: alpha-tested pass state for opaque discard materials, the OBJ `map_bump` import rule, shifted-UV roughness and gradients, shape tangents, the curvature data path, define gating, the C++ shader subset, removal of the old atom, and per-PR doc updates.

## PR-1a. Utility: shared shader core

**Depends on.** PR-0. No consumer changes.

- [ ] Create `assets/shaders/glsl/common/parallaxMath.cmn` with `ParallaxShiftUV`, `ParallaxStepCount`, `ParallaxDistanceFade`, `ParallaxReconstructUV`, `ParallaxDepthOffsetView`, `ParallaxCurvatureToRay` and the UV-bounds test. Both `.cmn` files follow `decalMath.cmn`'s C++ subset: no swizzles, no `in` or `out` qualifiers and no struct constructors.
- [ ] Create `assets/shaders/glsl/common/parallaxMarch.cmn`, the guard-less template include. It defines `ParallaxRay`, `ParallaxHit` and the `PARALLAX_FLAG_*` values once (behind their own guard), then generates `PARALLAX_MARCH_NAME` and `PARALLAX_SHADOW_NAME` against `PARALLAX_SAMPLE_HEIGHT`, and `#undef`s all three.
- [ ] Rewrite `fragmentatoms/parallax.frag` to instantiate the standard pair over a `sampler2DArray` layer's alpha, and remove `ParallaxOcclusionUV`. No shader calls it, but three other places name it, and all three are updated in this PR:
  - the parallax case in `ShaderCompilerTests.cpp`;
  - the "Parallax occlusion mapping" and "Shader math" sections of `docs/architecture/decals.md`;
  - the PR-5 bullet of the decals plan.
- [ ] Create `Source/UnitTests/Test-Engine/ParallaxMathTests.cpp` (add it to `TEST_ENGINE_SOURCE` in `GlobSources.cmake`). It instantiates the march over procedural height fields and covers:
  - a flat field at height 1 returns the start UV with `t = 0`;
  - a step, a slope and a hemisphere bump hit within one step of the analytic intersection;
  - the hit matches a C++ reference copy of the old `ParallaxOcclusionUV` algorithm, kept in the test, so decal behaviour is unchanged;
  - `ParallaxReconstructUV` with the returned `t` equals the marched UV exactly, and stays within the contract's stated tolerance after `t` is rounded to half precision, including at the 0.05 facing clamp;
  - step count end points, fade end points and fade monotonicity;
  - per-axis `uvScale` for a 4:1 non-square case;
  - UV-bounds clipping, and curvature clipping against a sphere whose analytic silhouette is known;
  - the shadow march returns 1 for a flat field and 0 behind a wall;
  - determinism: identical results for identical input across repeated runs.
- [ ] `ShaderCompilerTests.cpp`: compile a fragment shader that instantiates two marches with different hooks, on both backends. This proves the template include works under the real include expansion.

## PR-1b. Utility: texture profiles and channel assembly

**Depends on.** PR-0 and #158.

- [ ] Add a texture profile to `ImageTools::ImportOptions` (`ImageToolsFwd.h`), with "normal + height" as the first profile beyond today's behaviour. It names one alpha source per layer, in the same order as the colour layers. The source's red channel becomes the output alpha.
- [ ] Assemble channels in `ImageData::loadFromFile` before the raw, cache and DDS paths split, so every case in the contract's [texture profile table](../architecture/parallax.md#authoring) gets the same layout:
  - background conversion's interim upload;
  - cache disabled, and `_useDDSCache = false`;
  - 16-bit and HDR sources, quantised to 8 bits;
  - authored DDS: kept as authored when no assembly is needed or the file is marked `heightInAlpha`, otherwise decoded and re-encoded;
  - generated layers.
- [ ] A missing colour source with an alpha source present generates a flat RGB (0.5, 0.5, 1) normal.
- [ ] An alpha source that fails to load, or differs in size, gets a procedural checker alpha and logs once. The load never fails.
- [ ] The DDS cache key covers the profile and every source's name and contents. Bump `Config::TextureCache::VERSION`.
- [ ] Normal-map renormalisation leaves alpha alone, and alpha is filtered linearly for each level.
- [ ] Measure BC7 normal error with and without height in alpha on the TestParallax content. Record it in the asset pipeline guide.
- [ ] Tests in `ImageToolsTests.cpp`:
  - packed alpha survives a BC7 round trip within the encoder tolerance;
  - normals stay unit length per level;
  - the processed layout is identical with the cache on, off, and during background conversion;
  - a 16-bit height source packs;
  - the cache key changes when the alpha source changes;
  - the checker placeholder appears for a missing source;
  - flat-normal generation.
- [ ] Update [Asset pipeline](../architecture/asset-pipeline.md) and mark the authoring section of `parallax.md` implemented.

## PR-2. Settings, material data, mesh POM and the test scene

**Depends on.** PR-1a and PR-1b.

**Settings**

- [ ] Add `rendering.parallax` (`quality`, `selfShadow`, `silhouettes`, `depthOffset`) to `Configuration.h` and `Configuration.cpp`. Remove `terrain.parallaxMode` and `rendering.decals.parallaxQuality`, and move the clamp in `GFXDevice.cpp` to the new field. Commit both config XML files.
- [ ] Add the tier table (steps and fade distances) to a `Config::Parallax` namespace in `Source/EngineConfig.h`.
- [ ] Upload the active tier's step range and fade distances, the self-shadow switch and the render-filter switch each frame through `SceneShaderData`, so changing Low to High never recompiles.
- [ ] Update the configuration table in `docs/architecture/decals.md` for the removed `rendering.decals.parallaxQuality`.
- [ ] Editor: a Parallax submenu beside the MSAA entries in `MenuBar.cpp`.
- [ ] Add `debug.renderFilter.parallax` and its editor menu entry.

**Material data**

- [ ] Pack the parallax flags into `NodeMaterialData::_data.z` byte 2 in `Material::getData`, with accessors in `nodeDataDefinition.cmn`. Extend the layout checks in `RendererTests.cpp`.
- [ ] Add `parallaxSelfShadow`, `parallaxSilhouette` and `parallaxDepthOffset` to `Material::Properties`, with XML save and load in `MaterialProperties.cpp`.
- [ ] Add `_heightInAlpha` to `Material::TextureInfo`, set by the XML loader and by `setTexture` callers that build their own content.
- [ ] In `Material::computeAndAppendShaderDefines`, add `HAS_PARALLAX` under the contract's rules, and make it imply `COMPUTE_TBN`. Honour `NO_PARALLAX`. Add `NO_PARALLAX` to the tree material in `Vegetation.cpp`.
- [ ] Generate tangents for `Box3D` and `Sphere3D`, as `Quad3D` does with `computeTangents()`. Without them, `COMPUTE_TBN` has no tangent input.
- [ ] Change the `parallaxFactor` default to 0.05 and the editor slider range to [0, 0.2].

**Shaders**

- [ ] `prePass.frag` and `depthPass.glsl`: under `HAS_PARALLAX` on the display stage, march, sample the normal **and the roughness** at the shifted UV, and write `t` to `_normalsOut.a`. Write 0 instead of 1 everywhere else.
- [ ] Every surface sample at a shifted UV (`getTextureColour`, `getAlpha`, `getNormalMap`, `getTextureOMR`, `getRoughness`) uses `textureGrad` with the unshifted UV gradients under `HAS_PARALLAX`. Materials without POM keep `texture()`.
- [ ] Confirm that nothing reads the normals target's alpha between the pre-pass and the opaque main pass. Readers today: `getNormalWV`, `initMaterialProperties`, `terrainSplatting.frag`, `water.glsl`, `SSAOPass.glsl` and `ScreenSpaceReflections.glsl`.
- [ ] `material.glsl`: on the display opaque pass, rebuild the UV from `t`; in every other pass in the contract's pass table, march. Use the shifted UV for albedo, alpha, normal and OMR. Planar reflection, refraction and `NODE_PREVIEW` use the Low range.
- [ ] Cube reflection and probe passes compile with POM off.
- [ ] Add the `PARALLAX_DEPTH` and `PARALLAX_STEPS` debug views to `MaterialDebugFlag` and `debug.frag`.
- [ ] Add the `[ParallaxMetrics]` perf line.

**Test scene**

- [ ] Create `Projects/Rendering Experiments/Scenes/TestParallax` and its scene class `Source/Scenes/TestParallax/` (`BEGIN_SCENE(TestParallax)`). Include its header in `Source/Scenes/ScenePool.cpp`, or the linker can drop the class (see [Scene loading](../architecture/scene-loading.md#scope-and-ownership)).
- [ ] Greybox content, generated procedurally with `ImageData::appendCompressedLayer` and visibly placeholders:
  - a floor quad and walls at 0, 45 and 80 degrees to the camera track, carrying bricks, a hemisphere-bump grid and a slope ramp;
  - a sphere and a cylinder (curved receivers, later silhouettes);
  - a box (UV-bounds silhouettes in PR-6);
  - an alpha-tested fence quad and a translucent pane with POM;
  - a control row of the same materials with POM off, side by side.
- [ ] Lighting is static: one directional light at a fixed low angle, so self-shadows read, plus two static point lights. No random colours, no weather and no day/night cycle. Record the scene's dynamic elements (none beyond the camera track) in the scene class header.
- [ ] Add a camera script that sweeps the walls from head-on to grazing and dollies through the fade distances.

**Tests**

- [ ] Coverage guard in `Source/UnitTests/Test-Engine/ParallaxTests.cpp`. Every `SceneNodeType` maps to a POM consumer (mesh, terrain) or to an explicit "no POM" entry with its reason. Adding a node type without an entry fails and names it.
- [ ] Consumer guard: for each consumer and each pass that marches, compile the program with `HAS_PARALLAX` and check that the march survives preprocessing. An atom check alone is not enough, because include expansion records atoms even inside a false `#if`. Check the preprocessed source for the instantiated march name, or the SPIR-V for it.
- [ ] Single-implementation guard: no GLSL file under `assets/shaders/glsl` other than the three core files declares a function whose name starts with `Parallax`.
- [ ] Define tests: `HAS_PARALLAX` appears only with height and a parallax `bumpMethod`; quality Off removes it; `NO_PARALLAX` wins.
- [ ] XML round trip of the new material fields.

**Smoke**

- [ ] `TestParallax` with `-FreezeSimulation` and the camera script, on Vulkan and once on OpenGL. With #152: `-MSAASamples 0` and `-MSAASamples 4`.
- [ ] Captures: no swimming under camera motion (`SmokeFrameDiff.ps1` between consecutive frames). The scene is new, so its baseline is a quality-Off run of the same build: the POM-off control row must not change between quality Off and High.
- [ ] Docs: document the normals-target alpha in [Rendering](../architecture/rendering.md), and mark the mesh, settings and material-data sections of `parallax.md` implemented.
- [ ] `LightEngine` and `WarScene` with quality Off match pre-change captures within tolerance, because nothing should change there.
- [ ] Run `-MidFrameAllocations Report` on `TestParallax`: no new per-frame allocations.
- [ ] Record measured costs against the budget table, using the Release perf recipe with `-GpuScopeTimings`.

## PR-3. Mesh authoring

**Depends on.** PR-2.

- [ ] `DVDConverter.cpp`: follow the contract's import rule.
  - `DISPLACEMENT` is always height, assembled into the normal texture's alpha through PR-1b.
  - `HEIGHT` is height only when a `NORMALS` or `NORMAL_CAMERA` texture also exists. Otherwise it stays the normal map, through the existing `convertHeightToBumpMap` path, because OBJ `map_bump` arrives as `HEIGHT`.
  - Set `PARALLAX_OCCLUSION` when height is found.
  - Stop copying `AI_MATKEY_BUMPSCALING` into `parallaxFactor`.
- [ ] Carry the height source through the import data in `MeshImporter.cpp` and bump `BYTE_BUFFER_VERSION`.
- [ ] Material XML: `heightSource` and `heightInAlpha` on the normal texture entry, in `Material::saveTextureDataToXML` and `loadTextureDataFromXML`. A material XML that names `texture.HEIGHTMAP` moves it to `heightSource` on load and logs once, but only when its `bumpMethod` is `PARALLAX` or `PARALLAX_OCCLUSION`. Sky nodes save their weather texture in that slot.
- [ ] `PropertyWindow.cpp`: bump method combo, the three flags and a height-source picker next to the normal map, each with the existing "apply to all" button.
- [ ] Missing and broken height follows the contract: checker placeholder and one log line, or POM compiled out and one log line.
- [ ] Tests:
  - in `MeshImportTests.cpp`, importing a mesh with a displacement map produces a normal texture with height and `PARALLAX_OCCLUSION`;
  - an OBJ whose `map_bump` is a normal map (as in `assets/models/cylinder.mtl`) still imports it as the normal map, without height;
  - legacy `HEIGHTMAP` XML migrates, and `ROOT_DefaultSky.xml`-style sky XML does not;
  - a missing height file loads with the placeholder and logs once.
- [ ] Mark the authoring section of `parallax.md` implemented.
- [ ] `TestParallax` gains imported meshes that use authored height and one material whose height file is missing on purpose.

## PR-4. Terrain POM

**Depends on.** PR-2.

- [ ] `Terrain::load`: pack each layer's `Displacement.jpg` into the normal array's alpha with PR-1b, enable the DDS cache for the normal array, and remove the "Terrain Extra Maps" array and the `METALNESS` binding. Check every terrain shader for `GetHelpers` and `texMetalness` first.
- [ ] Set `_heightInAlpha` on the terrain normal array in `Terrain::load`, because terrain ignores material XML.
- [ ] Remove `Terrain::ParallaxMode` and its config path. Add the relief depth in metres to `TerrainDescriptor` as data, saved with the descriptor and editable in the terrain editor. The shader converts it to each layer's UV with that layer's tile factor.
- [ ] Planar reflection and refraction stages march terrain with the Low range; cube reflections do not.
- [ ] `terrainSplatting.frag`: instantiate the terrain march with a hook that blends the strongest one (Low) or two (High) splat layers. Read splat weights and anti-tiling transforms once at the start UV, and march only the strongest anti-tiling tap.
- [ ] Pre-pass (`GetTerrainNormalWVAndRoughness`) marches and stores `t`; `BuildTerrainData` rebuilds the UV. Fade POM out with the underwater blend.
- [ ] `TestParallax` gains a terrain patch using the existing `physicsbasin` or `featuretests` descriptor, with at least two climates whose splat boundary crosses the camera track.
- [ ] Tests: `TerrainTests.cpp` checks that the normal array has one alpha layer per normal layer and that the extra-maps array is gone; the consumer guard covers both terrain fragment stages.
- [ ] Smoke `TestParallax` and `WarScene`. Mask vegetation in WarScene captures (canopy density varies between runs). Check splat boundaries, tile seams of the anti-tiling, and the shoreline fade.
- [ ] Measure terrain memory before and after, and the terrain GPU cost at Low and High.
- [ ] Update the terrain sections of [Asset pipeline](../architecture/asset-pipeline.md) (normal array layout, removed extra-maps array) and mark the terrain section of `parallax.md` implemented.

## Decal PR-5. Decal POM

Lives in the [decals plan](clustered-decals-plan.md#pr-5-parallax-occlusion-mapping). It depends on POM PR-1a and PR-2, and its scope changes as listed under [Dependencies](#dependencies). The consumer guard from PR-2 gains the decal entry here.

## PR-5. Self-shadowing

**Depends on.** PR-2 and PR-4.

- [ ] `lightingCalc.frag`: multiply each directional light's `shadowMultiplier` by the shadow march when the material's flag and `rendering.parallax.selfShadow` are on. The march's state (hit UV, `_shift`, the tangent frame and the hook) reaches the lighting code through a file-scope struct the surface shader fills, so `getLightContribution` keeps its signature.
- [ ] Meshes and terrain both use it. Decals do not.
- [ ] Tests: a flat field is unshadowed; a wall casts a shadow toward the light's far side (`ParallaxMathTests.cpp`).
- [ ] Smoke and captures in `TestParallax` with the low sun: contact shadows lie on the far side of bumps from the light, and none appear on the POM-off row.
- [ ] Measure at 0x and 4x MSAA against the budget (0.3 ms and 1.2 ms). The main pass shades per sample under MSAA, so this cost scales with samples.
- [ ] Mark the shadow-march section of `parallax.md` implemented.

## PR-6. Pixel depth offset and UV-bounds silhouettes

**Depends on.** PR-2.

- [ ] `RenderQueue::getBinForNode` routes materials with an active silhouette or depth-offset option to `RenderBinType::ALPHA_TESTED` without needing transparency. "Active" means `HAS_PARALLAX` is on too, so with quality Off these materials stay in the opaque bin.
- [ ] `Material::getOrCreateRenderStateBlock` gives these materials `LEQUAL` with depth writes in the main pass (today only `isAlphaTested()` gets that), and keeps their own cull mode. The forced `CullMode::NONE` stays for transparency cutouts only.
- [ ] `Material::computeAndAppendShaderDefines` emits `ALPHA_TEST_PASS` for them without `HAS_TRANSPARENCY`. Then `getNormalWV` and `initMaterialProperties` compute normal and roughness in the shader instead of reading `texSceneNormals`, and `output.frag` writes velocity. Make sure the alpha-test cutoff code does nothing for a material with no transparency.
- [ ] `material.glsl` drops forced early fragment tests for them, as it does for `ALPHA_TEST_PASS`.
- [ ] Depth offset writes `gl_FragDepth` from `ParallaxDepthOffsetView` with a conservative-depth layout taken from a depth-convention define.
- [ ] Silhouettes: `PARALLAX_FLAG_CLIP_UV` against the material's UV bounds, default [0, 1]. Add a material property for the bounds.
- [ ] Tests:
  - bin routing for every combination of transparency, silhouette, depth offset and quality (Off keeps the opaque bin);
  - depth state is `LEQUAL` with writes;
  - `ALPHA_TEST_PASS` is set for opaque silhouette and depth-offset materials;
  - cull mode is kept;
  - the defines appear only on opted-in materials with `HAS_PARALLAX`.
- [ ] Velocity check: a moving depth-offset box shows correct motion vectors in the velocity debug view.
- [ ] Mark the depth offset and silhouettes section of `parallax.md` implemented.
- [ ] Smoke `TestParallax`: a box with silhouettes shows a carved outline at grazing angles; a depth-offset floor intersects a placed sphere along the relief, not the flat plane. Check that SSAO and SSR changes on these materials match the alpha-tested contract.

## PR-7. Curvature silhouettes

**Depends on.** PR-6.

- [ ] Import always computes per-vertex normal curvature along the tangent and bitangent (Rusinkiewicz 2004, *Estimating Curvatures and Their Derivatives on Triangle Meshes*) and keeps it in the import cache (`BYTE_BUFFER_VERSION` bump). Import cannot know which materials will opt in, because material XML and the editor apply later.
- [ ] `VertexBuffer` gains an optional second stream. It stores one interleaved `Vertex` stream today, shared by all submeshes of a `Mesh`. The curvature stream holds two half floats at `AttribLocation::GENERIC` for the whole buffer.
- [ ] Create the stream when any submesh's material has an active silhouette option, and free it when none does. Queue the change for frame start or end, never mid-frame.
- [ ] `Sphere3D` supplies 1/r analytically. `Box3D` and `Quad3D` supply no stream and rely on UV bounds.
- [ ] The vertex shader passes curvature to the fragment shader under `PARALLAX_SILHOUETTE` with `USE_GENERIC_ATTRIB`, compiled only when `HAS_GENERIC_ATTRIBUTE` is set. The fragment converts it with `ParallaxCurvatureToRay` and sets `PARALLAX_FLAG_CURVED`. Without the attribute, silhouettes use UV bounds only.
- [ ] Skinned meshes use bind-pose curvature. This is an approximation and is documented as such.
- [ ] Tests:
  - curvature of a tessellated sphere is within 5% of 1/r;
  - a cylinder has zero curvature along its axis;
  - the stream appears when a material opts in at runtime and disappears when it opts out;
  - a silhouette material on a mesh without the stream compiles and falls back to UV bounds.
- [ ] Smoke `TestParallax`: the sphere and cylinder show carved silhouettes. Measure the cost against the silhouette budget.
- [ ] Mark the parts of `docs/architecture/parallax.md` that landed as implemented.

## Validation

**Test scene.** `TestParallax` (PR-2 onwards) is static apart from its camera script. Its known per-run variation is none, so any capture difference outside tolerance is a regression.

**Captures.** All comparisons use `-FreezeSimulation`, a camera script and `SmokeFrameDiff.ps1`:

| Comparison | Mask | Tolerance |
|---|---|---|
| Quality Off against the pre-change baseline (`LightEngine`, `WarScene`) | Sky; WarScene vegetation and dynamic lights | At most 0.1% of pixels above threshold 8 |
| `TestParallax` POM-off control row, quality Off against High, same build | Everything outside the control row | At most 0.1% of pixels above threshold 8 |
| Consecutive frames on a slow dolly, POM on | Sky | No isolated bursts: each pair's changed fraction within 2x of the POM-off row's |
| Low against High | None | Reviewed by eye; the depth illusion holds at grazing angles in both |
| Vulkan against OpenGL | Sky | At most 0.5% of pixels above threshold 8 |

The baseline comparison needs `-ReferenceDirectory` from #152. Until it merges, compare by eye and say so in the PR.

**Counters.** `[ParallaxMetrics]` counts and the `PARALLAX_STEPS` view let the smoke harness check that POM runs where expected: placeholders are 0 except the deliberate one in PR-3, and colour-pass draws are 0 on the display opaque pass.

## Out of scope

- POM in shadow maps, including shadow-pass silhouettes and depth offset.
- Height-based blending of terrain splat layers. Height is available after PR-4, so this is a natural follow-up.
- Triplanar terrain mapping. The engine has none today.
- Tessellated displacement of mesh materials.
- Shell or prism extrusion for raised relief.
- Self-shadowing from point and spot lights.

## Risks

- **BC7 alpha precision.** Normal maps with height lose a little RGB precision to alpha. Check normal quality against the RGB-only encode in PR-1b. If it is visible, BC7 has modes with separate alpha that the encoder settings can prefer.
- **Pre-pass and main pass disagreement.** Both passes must build the same ray. Any difference in varyings, TBN or settings between them shows up as a shimmer. The reconstruction test in PR-1a and the consecutive-frame captures guard it.
- **MSAA.** Under MSAA the main pass interpolates at sample positions, while `t` comes from the pixel centre. The error is sub-pixel. Self-shadow and decal POM run per sample.
- **Terrain anti-tiling.** Marching one anti-tiling tap while shading with four leaves a mismatch in the tile blend zones. If captures show it, march the blended height at High only and re-measure.
- **Opt-in discard bin.** Silhouette and depth-offset materials leave the pre-pass, so Hi-Z, SSAO and SSR do not see them, and they lose early-Z. Heavy use would cost more than the budget assumes. The editor should make the trade-off clear.
- **Shader permutations.** One extra permutation per POM material per pass, more only for opted-in materials. Switching quality to or from Off recompiles.
- **Re-encode cost.** Authored DDS files and 16-bit sources that do not match their profile are re-encoded with BC7 on first load. This is a one-time cost per source, but it lengthens the first load of a large project.
- **Legacy content.** Existing XML with `parallaxFactor` 1 and `bumpMethod` `NONE` is unaffected. Content that turns POM on keeps a factor of 1 and will look wrong until it is retuned. PR-3 logs a warning for factors above the slider range.

## Open questions

1. **Default settings.** Should `XML/config.xml` default to quality High with all three switches on? Low-end machines would then rely on the user lowering it.
2. **Decal self-shadowing.** It is left out to keep decal cost predictable under MSAA. Should it become an option later?
3. **Trees.** Bark is the one vegetation surface where POM could read up close. Keep `NO_PARALLAX` on trees, or let bark materials opt in?
4. **Terrain scale.** Terrain relief depth is one terrain-wide value in metres. Should each layer also get its own multiplier, next to its tile factors?
5. **Authored DDS files.** Should they always be decoded and re-encoded to their profile, which is strict and uniform? Or should they be kept as authored unless their slot carries height, re-encoding only when the layout must change? The plan currently does the latter, with a `heightInAlpha` flag to trust a file that already carries height.
