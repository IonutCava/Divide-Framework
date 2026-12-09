<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Parallax occlusion mapping plan

This plan adds parallax occlusion mapping (POM) to every surface that renders height data: meshes and procedural shapes, terrain, and decals. They all share one march.

- The march runs once per pixel in the display depth pre-pass. The opaque main pass rebuilds the shifted UV from a stored hit fraction.
- Quality is Off, Low or High. Self-shadowing, silhouettes (SPOM) and pixel depth offset are separate switches, and materials opt into each.
- Height is a separate single-channel BC4 texture, cooked by the [cooked assets plan](cooked-assets-plan.md). Normal maps keep their full precision.

The contract is [Parallax occlusion mapping](../architecture/parallax.md), and the decisions are in [ADR 0009](../decisions/0009-parallax-occlusion-mapping.md). This plan holds the order of work, the checklists and the evidence.

Ten PRs, in order, after the cooked-assets PR-2 they depend on:

| PR | Content |
|---|---|
| PR-0 | Contract (this commit) |
| PR-1 | Utility: the shared shader core |
| PR-2 | Settings, material data, mesh POM and the test scene |
| PR-3 | Mesh authoring: import, XML, editor, placeholders |
| PR-4 | Terrain POM |
| Decal PR-5 | Decal POM on the shared core (lives in the decal stack) |
| PR-5 | Self-shadowing |
| PR-6 | Pixel depth offset and UV-bounds silhouettes |
| PR-7 | Curvature silhouettes for curved meshes |
| PR-8 | Height-based terrain layer blending |
| PR-9 | Decal self-shadowing |

Every path and symbol named here exists on `origin/dvd/decals-pr3` at `7d99e0b3e7`, except files marked "Create" and the BC7 code from #158 (`origin/dvd/image-bc7-layers`). Links to the cooked assets plan, ADRs 0010 and 0011 and the asset pipeline's Cooking section point at branch `dvd/cooked-assets-plan` and resolve once it merges.

## Confirmed decisions (2026-12-08)

The user answered these before the plan was written:

- **Depth writes.** Pixel depth offset is a per-material opt-in, off by default.
- **Tiers.** Off, Low and High set step counts and distances only. Self-shadowing, silhouettes and depth offset are separate switches.
- **Silhouettes.** Use per-vertex curvature (Oliveira and Policarpo 2005) together with a UV-bounds clip. The user asked for SPOM as a high-end option.
- **Height storage.** The user wants good normal precision and left the height location to the plan. Height is a separate single-channel texture, cooked to BC4 (ADR 0009 D2). This follows glTF's one-texture-per-purpose style.
- **Cooked assets.** The user wants the runtime to use only cooked assets, with profiles enforcing layouts and shaders trusting them, in its own utility PR track. That track is the [cooked assets plan](cooked-assets-plan.md) ([ADR 0010](../decisions/0010-cooked-assets.md)).
- **glTF reference.** glTF is the reference for asset decisions ([ADR 0011](../decisions/0011-gltf-asset-conventions.md)).
- **Defaults.** `XML/config.xml` defaults to quality High with self-shadow, silhouettes and depth offset on. They take effect only for materials that opt in.
- **Decal self-shadowing.** Wanted as a later option (PR-9).
- **Tree bark.** Bark materials may opt into POM. Trees do not get `NO_PARALLAX`.
- **Terrain layers.** A per-layer relief multiplier is possible, and height-based blending between layer types must be considered together with POM. The plan adds both: the multiplier in PR-4 and height-based blending in PR-8.

## Assumptions

These follow established practice and stand unless the user overrides them.

- The march is a linear search plus one secant step, as in Unreal's `ParallaxOcclusionMapping` node and Godot's deep parallax. Relief mapping's binary search and cone-step mapping need extra passes or precomputed data, and buy little at these step counts.
- Self-shadowing covers directional lights only, as in Tatarchuk 2006 and Unreal's POM shadow input.
- Shadow passes never march. Unreal and Frostbite also leave POM out of shadow depth by default.
- `parallaxFactor` keeps Unreal's "height ratio" meaning: UV units, not metres.
- Height-based layer blending follows Mishkinis 2013, *Advanced Terrain Texture Splatting*, the same approach as the height blend in Unreal's landscape layers and Unity HDRP terrain.

## How to read this

- One box is one unit of work, and every box names the evidence that checks it.
- Check a box only when its evidence exists: a file, a log line, a test run or a SHA.
- Budgets are targets to verify, not measurements. The [budget table](../architecture/parallax.md#budgets-targets) is in the guide.

## Survey: what exists today

| Area | Finding | Source |
|---|---|---|
| Core | `ParallaxOcclusionUV` existed, called by nothing; PR-1 replaced it with the shared core | `fragmentatoms/parallax.frag`, `ShaderCompilerTests.cpp` |
| Material | `BumpMethod` packed into `_data.z` byte 0, `parallaxFactor` into `_emissiveAndParallax.a`. `_data.z` bytes 2 and 3 are written as 0. Shaders only test `BUMP_NONE`. | `Material::getData`, `nodeDataDefinition.cmn`, `getNormalWV` in `materialData.frag` |
| Material | `COMPUTE_TBN` needs a normal texture and a `bumpMethod` other than `NONE` | `Material::computeAndAppendShaderDefines` |
| Import | Assimp `DISPLACEMENT`, and `HEIGHT` when a normal map exists, load into `HEIGHTMAP` and set `PARALLAX`. `HEIGHT` without a normal map is loaded **as a normal map**. `AI_MATKEY_BUMPSCALING` is copied into `parallaxFactor`. | `DVDConverter.cpp` |
| Import cache | Import data serialises `bumpMethod` and `parallaxFactor` | `MeshImporter.cpp`, `Import::GEOMETRY_CACHE_VERSION_HISTORY` |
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

- The shader core evolves `parallax.frag` from decals PR-1, so PR-1 stacks on the decal stack.
- Height textures need the single-channel profile and channel mappings from cooked-assets PR-2, which stacks on #158. PR-2 here depends on it. PR-1 does not, and stacks on the decal stack. If the parents merge first, target `master` instead.
- PR-2 removes `rendering.decals.parallaxQuality`, so it needs decals PR-2, which is already in that stack.
- **Decal PR-5 changes.** It now depends on POM PR-1 (core) and PR-2 (settings) instead of only decal PR-4.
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

## PR-1. Utility: shared shader core

**Depends on.** PR-0. No consumer changes.

- [x] Create `assets/shaders/glsl/common/parallaxMath.cmn` with `ParallaxShiftUV`, `ParallaxStepCount`, `ParallaxDistanceFade`, `ParallaxReconstructUV`, `ParallaxDepthOffsetView`, `ParallaxCurvatureToRay` and the UV-bounds test. Both `.cmn` files follow `decalMath.cmn`'s C++ subset: no swizzles, no `in` or `out` qualifiers and no struct constructors. Done, plus `ParallaxInsideUVBounds`; `ParallaxMathTests.cpp` includes both files unchanged.
- [x] Create `assets/shaders/glsl/common/parallaxMarch.cmn`, the guard-less template include. It defines `ParallaxRay`, `ParallaxHit` and the `PARALLAX_FLAG_*` values once (behind their own guard), then generates `PARALLAX_MARCH_NAME` and `PARALLAX_SHADOW_NAME` against `PARALLAX_SAMPLE_HEIGHT`, and `#undef`s all three. Done: the file includes `parallaxMath.cmn` itself, and `ParallaxMathTests.cpp` and the shader compile test each include it twice.
- [x] Rewrite `fragmentatoms/parallax.frag` to instantiate the standard pair over a `sampler2DArray` layer with a channel mask (red for mesh height, alpha for decals), and remove `ParallaxOcclusionUV`. No shader calls it, but three other places name it, and all three are updated in this PR:
  - the parallax case in `ShaderCompilerTests.cpp`;
  - the "Parallax occlusion mapping" and "Shader math" sections of `docs/architecture/decals.md`;
  - the PR-5 bullet of the decals plan.
  - Done. The sampler is named by `#define PARALLAX_HEIGHT_ARRAY` before the include, because GLSL cannot pass a sampler through the generated function's fixed signature. ADR 0009's context line is updated too.
- [x] Create `Source/UnitTests/Test-Engine/ParallaxMathTests.cpp` (add it to `TEST_ENGINE_SOURCE` in `GlobSources.cmake`). It instantiates the march over procedural height fields and covers (16 test cases, `Divide-Test-Engine "[parallax]"`, all pass):
  - a flat field at height 1 returns the start UV with `t = 0`;
  - a step, a slope and a hemisphere bump hit within one step of the analytic intersection;
  - the hit matches a C++ reference copy of the old `ParallaxOcclusionUV` algorithm, kept in the test, so decal behaviour is unchanged;
  - `ParallaxReconstructUV` with the returned `t` equals the marched UV exactly, and stays within the contract's stated tolerance after `t` is rounded to half precision, including at the 0.05 facing clamp;
  - step count end points, fade end points and fade monotonicity;
  - per-axis `uvScale` for a 4:1 non-square case;
  - UV-bounds clipping, and curvature clipping against a sphere whose analytic silhouette is known;
  - the shadow march returns 1 for a flat field and 0 behind a wall;
  - determinism: identical results for identical input across repeated runs.
- [x] `ShaderCompilerTests.cpp`: compile a fragment shader that instantiates two marches with different hooks, on both backends. This proves the template include works under the real include expansion. Done: "The parallax march template include instantiates twice with different hooks for both rendering backends", and the decal host in the existing parallax case now calls the new API.

## PR-2. Settings, material data, mesh POM and the test scene

**Depends on.** PR-1 and cooked-assets PR-2.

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
- [ ] In `Material::computeAndAppendShaderDefines`, add `HAS_PARALLAX` under the contract's rules (parallax `bumpMethod` plus a bound `HEIGHTMAP` texture), and make it imply `COMPUTE_TBN` even without a normal texture. Honour `NO_PARALLAX`. Trees get no `NO_PARALLAX`: bark materials opt in through the normal rule, and leaf materials without height compile no march.
- [ ] Generate tangents for `Box3D` and `Sphere3D`, as `Quad3D` does with `computeTangents()`. Without them, `COMPUTE_TBN` has no tangent input.
- [ ] Change the `parallaxFactor` default to 0.05 and the editor slider range to [0, 0.2].

**Shaders**

- [ ] `prePass.frag` and `depthPass.glsl`: under `HAS_PARALLAX` on the display stage, march over `texHeight`, sample the normal **and the roughness** at the shifted UV, and write `t` to `_normalsOut.a`. Write 0 instead of 1 everywhere else.
- [ ] Every surface sample at a shifted UV (`getTextureColour`, `getAlpha`, `getNormalMap`, `getTextureOMR`, `getRoughness`) uses `textureGrad` with the unshifted UV gradients under `HAS_PARALLAX`. The normal-variation path in `getNormalMap` also replaces `textureQueryLod` with a level computed from the same gradients. Materials without POM keep `texture()`.
- [ ] Confirm that nothing reads the normals target's alpha between the pre-pass and the opaque main pass. Readers today: `getNormalWV`, `initMaterialProperties`, `terrainSplatting.frag`, `water.glsl`, `SSAOPass.glsl` and `ScreenSpaceReflections.glsl`.
- [ ] `material.glsl`: on the display opaque pass, rebuild the UV from `t`; in every other pass in the contract's pass table, march. Use the shifted UV for albedo, alpha, normal and OMR. Planar reflection, refraction and `NODE_PREVIEW` use the Low range.
- [ ] Cube reflection and probe passes compile with POM off.
- [ ] Add the `PARALLAX_DEPTH` and `PARALLAX_STEPS` debug views to `MaterialDebugFlag` and `debug.frag`.
- [ ] Add the `[ParallaxMetrics]` perf line.

**Test scene**

- [ ] Create `Projects/Rendering Experiments/Scenes/TestParallax` and its scene class `Source/Scenes/TestParallax/` (`BEGIN_SCENE(TestParallax)`). Include its header in `Source/Scenes/ScenePool.cpp`, or the linker can drop the class (see [Scene loading](../architecture/scene-loading.md#scope-and-ownership)).
- [ ] Greybox content, generated procedurally (normal maps and separate height maps cooked through the profiles) and visibly placeholders:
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
- [ ] Define tests: `HAS_PARALLAX` appears only with height and a parallax `bumpMethod`; quality Off removes it; `NO_PARALLAX` wins; a tree bark material with height gets it, and a leaf material without height does not.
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
  - `DISPLACEMENT` is always height, loaded into `HEIGHTMAP` with the single-channel height mapping.
  - `HEIGHT` is height only when a `NORMALS` or `NORMAL_CAMERA` texture also exists. Otherwise it stays the normal map, through the existing `convertHeightToBumpMap` path, because OBJ `map_bump` arrives as `HEIGHT`.
  - Set `PARALLAX_OCCLUSION` when height is found. Height without a normal map needs no generated normal.
  - Stop copying `AI_MATKEY_BUMPSCALING` into `parallaxFactor`.
- [ ] If the import data in `MeshImporter.cpp` changes, bump the geometry cache version (append to `Import::GEOMETRY_CACHE_VERSION_HISTORY`).
- [ ] Material XML: height uses the existing `texture.HEIGHTMAP` entry; check `Material::saveTextureDataToXML` and `loadTextureDataFromXML` round-trip it with its channel mapping.
- [ ] `PropertyWindow.cpp`: bump method combo and the three flags, each with the existing "apply to all" button.
- [ ] Missing and broken height follows the contract: checker placeholder and one log line, or POM compiled out and one log line.
- [ ] Tests:
  - in `MeshImportTests.cpp`, importing a mesh with a displacement map binds a BC4 `HEIGHTMAP` texture and sets `PARALLAX_OCCLUSION`;
  - an OBJ whose `map_bump` is a normal map (as in `assets/models/cylinder.mtl`) still imports it as the normal map, without height;
  - `ROOT_DefaultSky.xml`-style sky XML with a weather texture in `HEIGHTMAP` gets no `HAS_PARALLAX`;
  - a missing height file loads with the placeholder and logs once.
- [ ] Mark the authoring section of `parallax.md` implemented.
- [ ] `TestParallax` gains imported meshes that use authored height and one material whose height file is missing on purpose.

## PR-4. Terrain POM

**Depends on.** PR-2.

- [ ] `Terrain::load`: cook the "Terrain Extra Maps" array with the single-channel profile, keep it on `METALNESS`, bind it in the geometry passes (it uses `useInGeometryPasses` false today, and the pre-pass binds `METALNESS` only for packed OMR), and check its layer order matches the albedo and normal arrays. Add `HAS_PARALLAX` to the terrain defines from the quality setting, because terrain ignores material XML.
- [ ] Remove `Terrain::ParallaxMode` and its config path. Add the relief depth in metres to `TerrainDescriptor` as data, saved with the descriptor and editable in the terrain editor. The shader converts it to each layer's UV with that layer's tile factor.
- [ ] Add a per-layer relief multiplier `k`, default 1, saved in the descriptor beside each layer's tile factors and edited through a new field in the terrain editor. It scales the layer's relief depth, keeping the surface at 1: `h' = 1 - k * (1 - h)`. It reaches the shader through the terrain's uniform data rather than a define (the tile factors are baked into a define today), so editing it does not recompile.
- [ ] Planar reflection and refraction stages march terrain with the Low range; cube reflections do not.
- [ ] `terrainSplatting.frag`: instantiate the terrain march with a hook that blends the strongest one (Low) or two (High) splat layers. Read splat weights and anti-tiling transforms once at the start UV, and march only the strongest anti-tiling tap.
- [ ] Pre-pass (`GetTerrainNormalWVAndRoughness`) marches and stores `t`; `BuildTerrainData` rebuilds the UV. Fade POM out with the underwater blend.
- [ ] `TestParallax` gains a terrain patch using the existing `physicsbasin` or `featuretests` descriptor, with at least two climates whose splat boundary crosses the camera track.
- [ ] Tests: `TerrainTests.cpp` checks that the extra-maps array has one BC4 layer per normal layer; the consumer guard covers both terrain fragment stages.
- [ ] Smoke `TestParallax` and `WarScene`. Mask vegetation in WarScene captures (canopy density varies between runs). Check splat boundaries, tile seams of the anti-tiling, and the shoreline fade.
- [ ] Measure terrain memory before and after, and the terrain GPU cost at Low and High.
- [ ] Update the terrain sections of [Asset pipeline](../architecture/asset-pipeline.md) (extra-maps array as POM height) and mark the terrain section of `parallax.md` implemented.

## Decal PR-5. Decal POM

Lives in the [decals plan](clustered-decals-plan.md#pr-5-parallax-occlusion-mapping). It depends on POM PR-1 and PR-2, and its scope changes as listed under [Dependencies](#dependencies). The consumer guard from PR-2 gains the decal entry here.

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

- [ ] Import always computes per-vertex normal curvature along the tangent and bitangent (Rusinkiewicz 2004, *Estimating Curvatures and Their Derivatives on Triangle Meshes*) and keeps it in the import cache (geometry cache version bump). Import cannot know which materials will opt in, because material XML and the editor apply later.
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

## PR-8. Height-based terrain layer blending

**Depends on.** PR-4.

- [ ] Create `assets/shaders/glsl/common/heightBlend.cmn` in the C++ subset `decalMath.cmn` uses. It turns splat weights `w` and layer heights `h'` (after the relief multiplier) into blend weights: `m = max(h' + w) - depth`, `b = max(h' + w - m, 0)`, divided by `max(sum(b), 1e-4)`. `depth` is the transition depth, clamped to [0.01, 1].
- [ ] Both the shading and the march hook blend the same layer subset: the `K` layers with the largest splat weights at the start UV, renormalised. `K` is 2 at Low and 4 at High or with POM Off. With `heightBlend` off, the hook keeps its one or two layers and shading blends all layers, as in PR-4.
- [ ] `terrainSplatting.frag` uses those weights for albedo, normal and roughness, over the same subset, with heights sampled at the shifted UV.
- [ ] The terrain march's height hook returns the height of the blended surface, the blend weights applied to the layer heights, from the same helper. The relief and the layer borders then agree: a stone layer pokes through sand where its height is greater.
- [ ] `TerrainDescriptor` gains `heightBlend` (off by default, so existing terrains render as today) and the transition depth, saved with the descriptor and editable in the terrain editor. With POM Off, height blending still works: it costs one BC4 fetch per sampled layer.
- [ ] Tests in `ParallaxMathTests.cpp`:
  - weights sum to 1 and are never NaN, including when every `b` would be 0;
  - with equal heights and depth 1, each weight is `max(w - max(w) + 1, 0)`, normalised, and the order of the splat weights is kept;
  - the minimum depth picks the layer with the largest `h' + w`;
  - `k = 0` gives a flat layer at height 1, and `k = 1` leaves the height unchanged;
  - the march over the blended height matches an analytic step between two layers.
- [ ] `TestParallax`'s terrain patch turns `heightBlend` on. Captures across the splat boundary with POM Off and High show the same borders.
- [ ] Measure the cost at Low and High, with and without POM, and add it to the budget table.
- [ ] Document the blend in the terrain section of `parallax.md` and in [Asset pipeline](../architecture/asset-pipeline.md#terrain-material-data).

## PR-9. Decal self-shadowing

**Depends on.** PR-5 and decal PR-5.

- [ ] Decal definitions gain a self-shadow flag, off by default. Decals that set it run the shadow march for directional lights, under `rendering.parallax.selfShadow`, using the same file-scope state as PR-5.
- [ ] Decals run per sample under MSAA, so measure at 0x and 4x MSAA and add a decal self-shadow row to the [decal budgets](../architecture/decals.md#budgets).
- [ ] Tests: the flag round-trips through the definition; a flat decal height is unshadowed.
- [ ] Smoke `TestParallax` with a self-shadowing decal on the low-sun wall.
- [ ] Update the decal section of `parallax.md`.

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
- Triplanar terrain mapping. The engine has none today.
- Tessellated displacement of mesh materials.
- Shell or prism extrusion for raised relief.
- Self-shadowing from point and spot lights.

## Risks

- **Extra texture fetch.** Height is a separate texture, so each march step costs one BC4 fetch on its own binding instead of sharing the normal fetch. BC4 is half the bytes of BC7, and the step budgets account for it.
- **Pre-pass and main pass disagreement.** Both passes must build the same ray. Any difference in varyings, TBN or settings between them shows up as a shimmer. The reconstruction test in PR-1 and the consecutive-frame captures guard it.
- **MSAA.** Under MSAA the main pass interpolates at sample positions, while `t` comes from the pixel centre. The error is sub-pixel. Self-shadow and decal POM run per sample.
- **Terrain anti-tiling.** Marching one anti-tiling tap while shading with four leaves a mismatch in the tile blend zones. If captures show it, march the blended height at High only and re-measure.
- **Opt-in discard bin.** Silhouette and depth-offset materials leave the pre-pass, so Hi-Z, SSAO and SSR do not see them, and they lose early-Z. Heavy use would cost more than the budget assumes. The editor should make the trade-off clear.
- **Shader permutations.** One extra permutation per POM material per pass, more only for opted-in materials. Switching quality to or from Off recompiles.
- **Legacy content.** Existing XML with `parallaxFactor` 1 and `bumpMethod` `NONE` is unaffected. Content that turns POM on keeps a factor of 1 and will look wrong until it is retuned. PR-3 logs a warning for factors above the slider range.

## Open questions

None. The four earlier questions were answered on 2026-12-08 and are recorded under Confirmed decisions.
