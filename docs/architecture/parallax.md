<!-- Copyright (c) 2026 DIVIDE-Studio -->

# Parallax occlusion mapping

Status: **partly implemented**. The shared shader core (`common/parallaxMath.cmn`, `common/parallaxMarch.cmn` and `fragmentatoms/parallax.frag`) exists; no shader calls it yet. Everything else is planned. This guide is the contract that the PRs in [the parallax occlusion mapping plan](../plans/parallax-occlusion-mapping-plan.md) build against. The decisions behind it are in [ADR 0009](../decisions/0009-parallax-occlusion-mapping.md). Height cooking depends on [cooked assets](../plans/cooked-assets-plan.md) (branch `dvd/cooked-assets-plan`); those links resolve once it merges. Each section is marked implemented as its PR lands.

Parallax occlusion mapping (POM) marches the view ray through a height field in texture space and shades the surface at the point where the ray hits it. Every surface that renders height data uses the same march: meshes and procedural shapes, terrain, and decals.

## What exists today

| Item | State |
|---|---|
| Shared core (`common/parallaxMath.cmn`, `common/parallaxMarch.cmn`, `fragmentatoms/parallax.frag`) | Implemented in plan PR-1, see [Shared core](#shared-core). Unit-tested by `ParallaxMathTests.cpp` and compiled by `ShaderCompilerTests.cpp`; no shader calls it yet. It replaced `ParallaxOcclusionUV`. |
| `BumpMethod` (`MaterialEnums.h`) | `NONE`, `NORMAL`, `PARALLAX`, `PARALLAX_OCCLUSION`. Packed into `NodeMaterialData::_data.z` byte 0 (`Material::getData`). Shaders only test it against `BUMP_NONE` in `getNormalWV` (`materialData.frag`). |
| `Material::Properties::parallaxFactor` | Packed into `_emissiveAndParallax.a`, read by `dvd_ParallaxFactor`. No shader uses it. Editor slider in `PropertyWindow.cpp`. |
| `TextureSlot::HEIGHTMAP` (`PER_DRAW` 3, `texHeight`) | Mesh import loads Assimp `HEIGHT` and `DISPLACEMENT` textures here (`DVDConverter.cpp`). Terrain binds its heightfield here and Sky binds its weather texture here. No mesh shader reads it. |
| Terrain | `terrain.parallaxMode` sets the terrain material's `bumpMethod`, and `parallaxFactor` is hard-coded to 0.3 in `Terrain::load`. Each climate's `Displacement.jpg` is loaded into the "Terrain Extra Maps" array on the `METALNESS` slot, but no terrain shader samples it. |
| Decals | The normal array stores height in alpha (`DecalPlaceholders.cpp`). Definitions carry `_parallax` (`decalInput.cmn`). `rendering.decals.parallaxQuality` is read but unused. |

## Height convention

- Height is a **separate single-channel texture**, in linear [0, 1], read from its red channel. Meshes and procedural shapes bind it in `TextureSlot::HEIGHTMAP` (`texHeight`). It is cooked with the single-channel profile from [Asset pipeline: Cooking](asset-pipeline.md#texture-profiles), which is BC4. This follows [ADR 0011](../decisions/0011-gltf-asset-conventions.md) D3: one texture per purpose. The normal texture keeps the whole of its BC7 precision for the normal.
- **1 is the surface and 0 is the deepest point.** Relief is carved into the geometry, never raised above it. Silhouettes therefore need only `discard`, never extra geometry.
- Terrain keeps its per-climate height layers in the "Terrain Extra Maps" array on `TextureSlot::METALNESS`, cooked with the same single-channel profile.
- Decals keep height in the alpha of their normal array (`DecalPlaceholders.cpp`). That layout is decal-owned and unchanged by this guide. The placeholders predate the height convention: they use 0.5 as the surface and raise a rim above it. Decal PR-5 rescales them so their flat areas sit at 1.
- A material without a height texture has no height, and POM is compiled out for it. No flag is needed: the bound texture is the signal.
- Height scale is `parallaxFactor`: the UV distance the deepest point appears to shift when seen at 45 degrees. The default becomes 0.05.
- World-space relief depth, needed for depth offset, self-shadowing and curvature, is derived per pixel: `depthW = parallaxFactor * worldPerUV`. `worldPerUV` is the ratio of position derivatives to UV derivatives, the same derivatives the terrain TBN already uses.

## Shared core

Status: implemented.

Three files hold every line of POM math. No other shader may march height.

| File | Contents | Testable from C++ |
|---|---|---|
| `common/parallaxMath.cmn` | Step count from facing and distance fade, distance fade, the UV shift vector, UV reconstruction from a hit fraction, depth offset, curvature conversion, the UV bounds test | Yes, like `decalMath.cmn` |
| `common/parallaxMarch.cmn` | The march and the shadow march, written once against a height-sampling hook | Yes, with a procedural height hook |
| `fragmentatoms/parallax.frag` | Instantiates the standard march over one `sampler2DArray` layer, with a channel mask: red for mesh height, alpha for decals. Replaces `ParallaxOcclusionUV`. | Compiled by `ShaderCompilerTests.cpp` |

Both `.cmn` files follow the subset `decalMath.cmn` uses so C++ can include them: no swizzles, no `in` or `out` qualifiers, and no brace or constructor initialisation of structs. The signatures and formulas below are written in that subset. Single-component access such as `v.x` is allowed.

### Template include

GLSL has no function pointers, and one shader can need two marches (a mesh material that also receives POM decals). `parallaxMarch.cmn` is therefore a template include with no include guard. The engine's include expansion appends an atom's source each time it is included (`ShaderProgram.cpp`), so it can be instantiated more than once. Before each include the consumer defines:

| Macro | Meaning |
|---|---|
| `PARALLAX_MARCH_NAME` | Name of the generated march function |
| `PARALLAX_SHADOW_NAME` | Name of the generated shadow function |
| `PARALLAX_SAMPLE_HEIGHT(UV, DX, DY)` | Returns the height at `UV` with `textureGrad`-style gradients. It may read file-scope state the consumer sets before calling, such as a layer index or splat weights. |

The include `#undef`s all three at its end. The types and `PARALLAX_FLAG_*` values sit behind their own guard, so a second instantiation does not redefine them, and the include pulls in `parallaxMath.cmn` itself.

`parallax.frag` has an include guard and is the standard instantiation, named `ParallaxMarch` and `ParallaxShadow`. The including shader declares its `sampler2DArray` first and names it with `#define PARALLAX_HEIGHT_ARRAY <sampler>` before the include, because the hook expands where the include sits. The caller sets the file-scope `parallaxLayer` and `parallaxChannel` (a `vec4` mask, `vec4(1, 0, 0, 0)` for mesh height and `vec4(0, 0, 0, 1)` for decals) before calling. Surfaces whose hook is not one array layer, such as terrain blending several layers, include `parallaxMarch.cmn` directly with their own hook.

### Inputs and outputs

```glsl
struct ParallaxRay
{
    vec4  _uvBounds;  // min.xy, max.xy in the caller's UV space; tested when PARALLAX_FLAG_CLIP_UV is set
    vec2  _uv;        // start UV
    vec2  _dUVdx;     // caller's UV gradients, so the march may run in non-uniform control flow
    vec2  _dUVdy;
    vec2  _shift;     // UV shift at depth 1, from ParallaxShiftUV
    vec2  _curvature; // ray-space curvature along U and V, from ParallaxCurvatureToRay; 0 is flat
    int   _steps;     // from ParallaxStepCount; 0 returns the start UV
    uint  _flags;     // PARALLAX_FLAG_CLIP_UV, PARALLAX_FLAG_CURVED
};

struct ParallaxHit
{
    vec2  _uv;        // shifted UV
    float _t;         // hit fraction along the ray, 0 = no shift, 1 = deepest point
    bool  _clipped;   // the ray left the UV bounds or the curved surface before hitting
};

ParallaxHit PARALLAX_MARCH_NAME(const ParallaxRay ray);
float PARALLAX_SHADOW_NAME(const ParallaxRay ray, const ParallaxHit hit, const vec2 lightShift, const int steps);
```

`parallaxMath.cmn` provides the helpers that build a ray:

- `ParallaxShiftUV(viewTS, uvScale, heightScale)`: `vec2(-viewTS.x * uvScale.x, -viewTS.y * uvScale.y) * (heightScale / max(abs(viewTS.z), 0.05))`. `uvScale` is the per-axis UV-per-tangent-unit rate. Meshes pass `vec2(1)`. Decals pass the box's per-axis UV rates, so non-square decals march correctly. Terrain passes its base-UV scale. Atlases and UV transforms are absorbed here.
- `ParallaxStepCount(facing, fade, minSteps, maxSteps)`: from `maxSteps` at grazing angles to `minSteps` head-on, scaled by the distance fade and rounded to the nearest step, and at least 1 while the fade is above 0. 0 when the fade is 0. Callers scale the `heightScale` they pass to `ParallaxShiftUV` by the fade as well, so relief flattens smoothly.
- `ParallaxDistanceFade(viewDistance, fadeStart, fadeEnd)`: 1 before `fadeStart`, 0 after `fadeEnd`; an empty or inverted range is a hard step at `fadeEnd`. The fade scales both the step count and the height scale, so relief flattens smoothly instead of popping.
- `ParallaxReconstructUV(uv, shift, t)`: `uv + shift * t`. Used by passes that read a stored hit fraction instead of marching.
- `ParallaxDepthOffsetView(t, depthW, viewTS)`: view-space distance along the view ray from the geometric surface to the hit, `t * depthW / max(viewTS.z, 0.05)`.
- `ParallaxCurvatureToRay(curvatureW, worldPerUV, depthW)`: converts principal curvatures in 1/m into depth-per-UV² units, `curvatureW * worldPerUV² / (2 * depthW)`, per axis. `curvatureW` and `worldPerUV` are `vec2`, and the result is the ray's `_curvature`.
- `ParallaxInsideUVBounds(uv, uvBounds)`: the inclusive UV-bounds test the march applies under `PARALLAX_FLAG_CLIP_UV`.

### March

- A linear search of `ray._steps` samples, then one secant step between the last two samples. This is the former `ParallaxOcclusionUV` algorithm, so decal behaviour does not change: `ParallaxMathTests.cpp` keeps a C++ copy of it and compares hits. The ray's UV is always `ParallaxReconstructUV(_uv, _shift, t)`, so a stored `t` rebuilds the marched UV exactly.
- `PARALLAX_FLAG_CLIP_UV`: a ray that leaves `_uvBounds` before hitting returns `_clipped`. The test runs on each step's UV, so the exit is found to within one step, and `_uv` and `_t` then hold the first sample outside. Decals use it for their UV rectangle. Silhouette materials use it for their UV tile.
- `PARALLAX_FLAG_CURVED` (silhouettes, after Oliveira and Policarpo 2005, *An Efficient Representation for Surface Details*): the surface is approximated locally by the quadric `z = cu * du² + cv * dv²`. The ray's depth is measured against that curved surface, not the tangent plane. A ray that rises above the curved surface before hitting the height field returns `_clipped`. With the drop `cu * (shift.x * L)² + cv * (shift.y * L)²` at ray depth `L`, the ray is back above the surface when `L` is less than the drop, and the relief is hit where `L` reaches the carved depth plus the drop. A negative curvature (concave) never clips.
- The caller decides what `_clipped` means: silhouette materials `discard`, decals drop the decal for that fragment.

### Shadow march

`PARALLAX_SHADOW_NAME` marches from the hit towards the light through the same height field and returns a soft visibility factor in [0, 1] (Tatarchuk 2006, *Dynamic Parallax Occlusion Mapping with Approximate Soft Shadows*). `lightShift` is `ParallaxShiftUV` for the tangent-space direction to the light, and the march rises from the hit by `hit._t` in `steps` equal steps, moving the UV by `-lightShift` per unit of depth. At each step the penetration of the height field above the ray, weighted by `1 - i / (steps + 1)`, is the occlusion; visibility is `1 - clamp(max occlusion * PARALLAX_SHADOW_SHARPNESS, 0, 1)`, with the sharpness 4, so a wall deeper than a quarter of the relief shadows fully. A hit at the surface (`_t` of 0) or `steps` of 0 returns 1. With `PARALLAX_FLAG_CURVED` each sample adds the curved surface's drop at its UV offset from `_uv` to the surface depth, the same space the march compares in, so a curved surface over a flat field stays lit. It is applied to **directional lights only**: it multiplies `shadowMultiplier` in the directional loop of `getLightContribution` (`lightingCalc.frag`). Point and spot lights are excluded, because their count per cluster is unbounded.

## Per-pass behaviour

### Meshes and procedural shapes

`material.glsl` and `depthPass.glsl` serve meshes, submeshes, `Box3D`, `Sphere3D` and `Quad3D`.

| Pass | POM work |
|---|---|
| Display depth pre-pass | Full march. The normal and the roughness are both sampled at the shifted UV and written to the normals target, because the main pass reads its roughness from there (`initMaterialProperties`). The hit fraction `t` is written to the normals target's alpha, which is unused today (`GFXDevice.cpp`: "A - unused"). Materials without POM write 0. |
| Opaque main pass, display stage | No march. The UV is rebuilt with `ParallaxReconstructUV` from the stored `t`. Self-shadow runs here, because it needs the lights. |
| Alpha-tested pass | Full march. The alpha test uses the shifted UV. Silhouette and depth-offset materials draw here, under the rules in [Depth offset and silhouettes](#depth-offset-and-silhouettes). |
| OIT and sorted translucent passes | Full march |
| Main pass, planar reflection and refraction stages | Full march with the Low step range, whatever the quality setting |
| Cube reflection, including environment probes | No POM. It would be baked into the IBL. |
| `NODE_PREVIEW` | Full march with the Low step range |
| Shadow passes | No POM, no depth offset and no silhouettes. Casters keep their geometric shape. |

The march reads `texHeight` with the red mask. Every surface sample at a shifted UV (albedo, alpha, normal, roughness and OMR) uses `textureGrad` with the **unshifted** UV gradients. The shifted UV jumps at relief steps, so implicit derivatives there would drop 2x2 quads to the lowest mip and draw a blurred seam along every edge. The same applies to `textureQueryLod` in the normal-variation path of `getNormalMap`: its level comes from the unshifted gradients.

Storing `t` instead of a UV lets the main pass recompute the same `_shift` from the same varyings. A half float holds `t` to about 1/2048 near 1. Head-on that is a fraction of a texel. At grazing angles the facing clamp lets the shift reach 20 times `parallaxFactor`, so at a factor of 0.1 the error can reach a few texels at 4K. That is still sub-pixel at grazing angles, where texels are heavily minified. Because the march runs in the pre-pass, which shades once per pixel, display opaque POM costs no more under MSAA. The main pass reads `t` per sample.

SSAO and SSR read the pre-pass normals, so they see POM relief on display opaque surfaces.

### Depth offset and silhouettes

These are per-material opt-ins, each behind its own global switch. Both also require `HAS_PARALLAX`: with quality Off, an opted-in material stays an ordinary opaque material, in the pre-pass with early-Z.

- **Pixel depth offset** writes `gl_FragDepth` at the hit. POM surfaces then intersect other geometry correctly.
- **Silhouettes** discard fragments whose ray is `_clipped`, so the outline of the relief shows at grazing angles. The UV-bounds test covers boxes, tiles and quads. The curvature test covers curved meshes.
- Both need fragment depth or `discard`, so neither can use the forced early tests in `material.glsl` or the `EQUAL` main pass. A material with an active option draws in the `ALPHA_TESTED` bin: `RenderQueue::getBinForNode` routes it there even without transparency. Like alpha-tested cutouts, it is then absent from the pre-pass depth and normals, so Hi-Z, SSAO and SSR do not see it.
- Today the alpha-tested pass state and shader path assume transparency. These materials need all of the following:
  - `Material::getOrCreateRenderStateBlock` gives them `LEQUAL` with depth writes in the main pass. Otherwise they get `EQUAL` against depth the pre-pass never wrote, and draw nothing.
  - `Material::computeAndAppendShaderDefines` emits `ALPHA_TEST_PASS` for them without `HAS_TRANSPARENCY`. Then `getNormalWV` and `initMaterialProperties` compute normal and roughness in the shader instead of reading `texSceneNormals`, and `output.frag` writes velocity.
  - They keep their own cull mode. The forced `CullMode::NONE` applies only to transparency cutouts.
- Depth offset writes depth through a conservative-depth layout that matches the depth convention: `depth_greater` for the current forward depth. The depth-convention code supplies it as a define, so a later reverse-Z change flips it in one place.
- Curvature comes from a second vertex stream at `AttribLocation::GENERIC` (`inGenericData`, declared under `USE_GENERIC_ATTRIB` and `HAS_GENERIC_ATTRIBUTE` in `vertexDefault.vert`). It holds the normal curvatures along the tangent and bitangent as two half floats.
  - Mesh import always computes curvature and keeps it in the import cache on the CPU. Import cannot know which materials will opt in, because material XML and the editor apply later.
  - The GPU stream is created when any submesh material opts in, and rebuilt at frame start or end when that changes. `Mesh` shares one `VertexBuffer` across its submeshes, so the stream covers the whole buffer. `VertexBuffer` stores one interleaved `Vertex` stream today and needs a second stream for this.
  - The curved test is compiled only when the attribute is present (`HAS_GENERIC_ATTRIBUTE`). Without it, silhouettes fall back to the UV-bounds test.
  - `Sphere3D` supplies 1/r on both axes analytically. `Box3D` and `Quad3D` supply no stream and use the UV-bounds test only.
- `Box3D` and `Sphere3D` generate no tangents today; only `Quad3D` calls `computeTangents()`. POM needs tangents, so both shapes gain them.

### Terrain

`terrainTess.glsl` and `terrainSplatting.frag`.

- Each climate layer's `Displacement.jpg` stays in the "Terrain Extra Maps" array on `TextureSlot::METALNESS`, cooked as single-channel BC4. The terrain height hook samples it; nothing samples it today. Its layer order matches the albedo and normal arrays. It is bound with `useInGeometryPasses` false today (`Terrain::load`), and the pre-pass binds `METALNESS` only for packed OMR, so terrain POM binds it in the geometry passes explicitly.
- The march runs in base terrain UV space (`VAR._texCoord`). Each layer's UV is derived from the shifted base UV, so one hit fraction `t` serves every layer.
- The height hook blends the heights of the strongest splat layers: one layer at Low and two at High. Splat weights are read once at the start UV, not on every step. Each layer's relief depth is scaled by its multiplier `k` (default 1), keeping the surface at 1: `h' = 1 - k * (1 - h)`.
- With the descriptor's `heightBlend` on, layers blend by height (Mishkinis 2013) through `common/heightBlend.cmn`: `m = max(h' + w) - depth`, `b = max(h' + w - m, 0)`, divided by `max(sum(b), 1e-4)`, with `depth` in [0.01, 1]. The march hook and the shading blend the same subset, the `K` strongest splat layers at the start UV (2 at Low, 4 at High or with POM Off), with the same weights, so a higher layer pokes through a lower one in both the relief and the colour.
- Anti-tiling (`textureNoTile`) is evaluated once at the start UV. The march samples only the tap with the largest blend weight. The final albedo and normal samples use all taps at the shifted UV.
- The pre-pass marches and stores `t` (with the blended roughness at the shifted UV), and the main pass rebuilds the UV, as for meshes. Terrain keeps its forced early fragment tests and never uses depth offset or silhouettes.
- Planar reflection and refraction stages, such as water reflecting terrain, march with the Low range. Cube reflections and shadow passes do not march.
- POM fades out with the underwater blend (`GetTerrainWaterData`), so underwater terrain has no relief.
- Tessellation displaces geometry with the macro heightfield only. POM adds the layers' micro relief below that surface, so the two never count the same height twice.
- Terrain relief depth is authored in **metres** in the terrain descriptor, editable in the terrain editor. It replaces the hard-coded `parallaxFactor(0.3f)`. A base-UV scale would be wrong here: base UV spans the whole terrain, so the mesh default of 0.05 would mean tens of metres of relief. The shader converts metres to each layer's UV through that layer's tile factor.
- Terrain uses `ignoreXMLData(true)` and its own shaders, so `Terrain::load` adds `HAS_PARALLAX` to the terrain material's defines from the quality setting rather than through the mesh rule. Its `HEIGHTMAP` slot holds the macro heightfield, not POM height.

### Decals

`decals.frag`. The march is the standard instantiation over `decalNormalArray` with the alpha mask.

- `_shift` uses the box's per-axis UV rates for non-square decals.
- `PARALLAX_FLAG_CLIP_UV` uses the instance's UV sub-rectangle. A clipped ray drops the decal for that fragment.
- The definition's `_parallax` range and distance are clamped by the global quality tier.
- Decals never write depth. They have no silhouettes beyond the rectangle clip. Self-shadowing is a per-definition opt-in, off by default (plan PR-9).
- Decals are evaluated in colour passes only ([ADR 0007](../decisions/0007-clustered-decals.md) D3), so decal POM runs per sample under MSAA.
- Decals project from the geometric world position. On a POM receiver a decal lies on the top of the relief, not in its hollows.

### Trees

Trees draw through `material.glsl` and follow the mesh rule. Bark materials may opt in. Leaf materials have no height and compile no march. The distance fade bounds the cost across many instances, and bark and leaves must be separate materials for bark to opt in alone.

### Surfaces without POM

| Renderer | Reason |
|---|---|
| Grass (`grass.glsl`) | Thin cutouts drawn in large instance counts, with wind animation. The relief would not read and the cost multiplies with instances. |
| Water (`water.glsl`) | Animated normals and refraction; there is no static height field |
| Sky (`sky.glsl`) | Not a surface. Its `HEIGHTMAP` slot holds a weather texture, and its `bumpMethod` is never a parallax mode, so the mesh rule never fires for it. |
| Particles (`particles.glsl`) | Camera-facing billboards |
| `InfinitePlane` (`terrainPlane.glsl`) | Distant filler plane with no height data |
| Light and probe impostors (`lightImpostorShader.glsl`) | Debug geometry |

## Data, permutations and settings

### Material data

- `NodeMaterialData::_data.z` byte 0 keeps the `BumpMethod`. Byte 2, written as 0 today, holds the parallax flags: self-shadow, silhouette and depth offset. Byte 3 stays reserved.
- `BumpMethod::PARALLAX` becomes the cheap mode: the same march with one step, which is offset mapping with limiting. `PARALLAX_OCCLUSION` marches with the tier's step range.
- `_emissiveAndParallax.a` keeps `parallaxFactor`.
- The record size does not change.

### Shader defines

| Define | Set when | Effect |
|---|---|---|
| `HAS_PARALLAX` | The material's `bumpMethod` is `PARALLAX` or `PARALLAX_OCCLUSION`, a texture is bound in `TextureSlot::HEIGHTMAP`, and `rendering.parallax.quality` is not Off. Terrain sets it itself. | Compiles the march into the material's passes. Implies `COMPUTE_TBN`, with or without a normal texture. |
| `PARALLAX_SILHOUETTE` | `HAS_PARALLAX`, the material opts in, and `rendering.parallax.silhouettes` is on | Discards clipped rays; routes to the `ALPHA_TESTED` bin |
| `PARALLAX_DEPTH_OFFSET` | `HAS_PARALLAX`, the material opts in, and `rendering.parallax.depthOffset` is on | Writes `gl_FragDepth`; routes to the `ALPHA_TESTED` bin |
| `NO_PARALLAX` | Set by a consumer to opt out | Compiles the march out even if the material asks for it |

- Bin routing uses the same conditions as the two defines, so a material never leaves the pre-pass unless its shader actually marches.
- Step counts, fade distances, the self-shadow switch and the `debug.renderFilter` parallax filter are runtime values, not defines, so changing Low to High does not recompile. They reach shaders through the per-frame scene data `SceneShaderData` uploads, beside `dvd_GameTimeMS`.
- Changing quality to or from Off, or flipping the silhouette or depth-offset switch, recompiles the affected materials, as an MSAA change does.
- A material gets at most one extra permutation per pass for `HAS_PARALLAX`. Only opted-in materials get the silhouette and depth-offset variants.
- The defines reach the shader through `Material::computeAndAppendShaderDefines`, so they are part of the shader cache key.

### Settings

`rendering.parallax` in `Configuration.h` and `XML/config.xml` replaces `terrain.parallaxMode` and `rendering.decals.parallaxQuality`:

| Field | Values |
|---|---|
| `quality` | 0 Off, 1 Low, 2 High |
| `selfShadow` | Directional-light shadow march, for materials that opt in |
| `silhouettes` | Silhouette clipping, for materials that opt in |
| `depthOffset` | Pixel depth offset, for materials that opt in |

| Tier | Steps (head-on to grazing) | Distance fade (m) |
|---|---|---|
| Off | 0 | None |
| Low | 4 to 12 | 15 to 25 |
| High | 8 to 32 | 40 to 60 |

Shadow marches use half the view step range, with a minimum of 4. The editor exposes the four settings in a Parallax submenu beside the MSAA entries in `MenuBar.cpp`.

### Authoring

**Cooking.** Height textures are cooked like every other texture, under [Asset pipeline: Cooking](asset-pipeline.md#cooking-planned) and [ADR 0010](../decisions/0010-cooked-assets.md). The single-channel profile fixes the layout (R, linear, BC4), so the march reads `.r` without checking. A channel mapping can take height from any channel of any source, for example from the alpha of a normal map authored by another tool. 16-bit height sources cook to BC4 without an 8-bit step in between, through the 16-bit input path of cooked-assets PR-2.

**Material fields**

- Material XML: `bumpMethod`, `parallaxFactor`, and new `parallaxSelfShadow`, `parallaxSilhouette` and `parallaxDepthOffset` flags. The height texture uses the existing `HEIGHTMAP` texture entry.
- `PropertyWindow.cpp` gains a bump method combo and the three flags. The height texture uses the existing slot picker.

**Mesh import (`DVDConverter.cpp`)**

- `DISPLACEMENT` is always height and loads into `HEIGHTMAP`, as today.
- `HEIGHT` is height only when a `NORMALS` or `NORMAL_CAMERA` texture also exists. Without one it stays the normal map, as `convertHeightToBumpMap` does today: Assimp maps OBJ `map_bump` to `HEIGHT`, and `sponza.mtl` and `cylinder.mtl` use it for real normal maps.
- Height with no normal texture is valid: the march shifts the UV and the surface keeps its geometric normal.
- Import sets `PARALLAX_OCCLUSION` when it finds height. It no longer copies `AI_MATKEY_BUMPSCALING`, a normal-strength value, into `parallaxFactor`.

### Missing and broken height data

- No height texture: POM is compiled out for that material, at zero cost.
- A height texture that is referenced but cannot be loaded: the cooker's placeholder for the single-channel height role is a procedural checker height, obvious on screen. The problem is logged once ([ADR 0010](../decisions/0010-cooked-assets.md) D7). Loading continues.
- POM requested without a height texture: POM is compiled out and the problem is logged once per material.

## Inspection

- `MaterialDebugFlag` gains `PARALLAX_DEPTH`, the hit fraction as a heat map, and `PARALLAX_STEPS`, the steps taken as a heat map, in `debug.frag` and the editor's debug view list.
- Perf mode logs `[ParallaxMetrics] frame= materials= placeholders= disabled= prePassDraws= colourDraws= discardBinDraws=` in the format of the existing `[XxxMetrics]` lines.
- `debug.renderFilter` gains a parallax filter that zeroes the step count at runtime without recompiling, for A/B comparison in the editor.

## Budgets (targets)

**GPU.** Cost at 1080p with POM surfaces covering the whole screen, the worst case. Measured as an A/B against quality Off with the Release perf recipe.

| Item | High: RX 9070 XT | Low: minimum Vulkan 1.4 GPU, low settings |
|---|---|---|
| Display march, Low | 0.25 ms | 0.8 ms |
| Display march, High | 0.6 ms | Not used |
| Main-pass UV rebuild | 0.05 ms | 0.1 ms |
| Self-shadow, one directional light | 0.3 ms; 1.2 ms at 4x MSAA, because the main pass shades per sample | Off |
| Silhouettes and depth offset, 25% of the screen | 0.4 ms | Off |
| Terrain, High, two layers | 0.7 ms | Not used |
| Terrain height blending, four layers, POM Off, measured against `heightBlend` off | 0.15 ms | 0.4 ms |
| Display march at 4x MSAA | Within 10% of no MSAA | MSAA off |

Decal POM budgets stay in [Decals](decals.md#budgets).

**Memory**

| Item | Cost |
|---|---|
| Mesh height | One BC4 texture, 0.5 bytes per texel plus mips (0.67 MiB per 1024² with mips), only for materials with height |
| Terrain height | The existing extra-maps array, cooked to BC4: 0.67 MiB per 1024² layer with mips. The normal array's move from uncompressed RGBA8 to BC7 (5.33 MiB to 1.33 MiB per 1024² layer) comes from the cooked-assets work, not from POM. |
| Pre-pass and material record | 0: reuses the normals target alpha and two reserved bytes |
| Curvature on the GPU | 4 bytes per vertex of the whole mesh `VertexBuffer`, only when a submesh material opts into silhouettes |
| Curvature on the CPU | 4 bytes per vertex in the import cache for every mesh; freed after upload |

**CPU.** Nothing per frame. Curvature runs once at import, and height cooking is part of the cooked-assets budget.

**GPU bandwidth.** Each march step reads one BC4 texel block, half the bytes of a BC7 fetch.
