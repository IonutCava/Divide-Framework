<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0009. Parallax occlusion mapping

Status: planned. Implementation lands in the PRs of [the parallax occlusion mapping plan](../plans/parallax-occlusion-mapping-plan.md). The full contract is in [Parallax occlusion mapping](../architecture/parallax.md).

## Context

- `ParallaxOcclusionUV` was added to `assets/shaders/glsl/fragmentatoms/parallax.frag` with the decal utilities, but no shader called it. The shared core of D1 replaced it.
- Materials carry `BumpMethod::PARALLAX` and `PARALLAX_OCCLUSION` and a `parallaxFactor`, and mesh import loads height textures into `TextureSlot::HEIGHTMAP`. No mesh shader reads either.
- Terrain loads every climate's `Displacement.jpg` into an array that no shader samples, and `terrain.parallaxMode` only sets an unused `bumpMethod`.
- Decals store height in the alpha of their normal array and plan POM in decal PR-5.
- The display depth pre-pass writes normals and roughness, and the opaque main pass reads them back under an `EQUAL` depth test with forced early fragment tests (`material.glsl`, `terrainTess.glsl`). The normals target is RGBA16F and its alpha is unused.
- With #158, every colour, data and normal map is BC7.
- [ADR 0010](0010-cooked-assets.md) makes every texture cooked to a declared profile, and [ADR 0011](0011-gltf-asset-conventions.md) makes glTF the asset reference, with one texture per purpose for data glTF lacks.

## Decision

- **D1. One core.** All POM math lives in `common/parallaxMath.cmn`, `common/parallaxMarch.cmn` and `fragmentatoms/parallax.frag`. The march is a linear search plus one secant step. It is written once, as a template include over a height-sampling hook, and instantiated by meshes, terrain and decals. No other shader marches height.
- **D2. Height convention.** Height is a separate single-channel texture, cooked to BC4 with the single-channel profile and read from red, linear, with 1 at the surface and 0 at the deepest point. Meshes bind it in `TextureSlot::HEIGHTMAP`; terrain keeps its per-climate height array. Normal textures carry only the normal, so they keep full BC7 precision. Decals keep their own normal-alpha layout. Relief is carved below the geometry. `parallaxFactor` is the UV shift of the deepest point at 45 degrees.
- **D3. March once per pixel on display opaque surfaces.** The display pre-pass marches and stores the hit fraction in the normals target's alpha. The opaque main pass rebuilds the shifted UV from it without marching. Passes without a pre-pass march themselves. Shadow passes and cube reflections never march.
- **D4. Quality.** `rendering.parallax.quality` is Off, Low or High and sets the step range and fade distance. Self-shadowing, silhouettes and pixel depth offset are separate switches, and each applies only to materials that opt in. The setting replaces `terrain.parallaxMode` and `rendering.decals.parallaxQuality`.
- **D5. Pixel depth offset is a per-material opt-in.** It is off by default and takes effect only while POM is compiled in. Materials that use it, or silhouettes, draw in the `ALPHA_TESTED` bin with depth writes, the shader-computed normal path and their own cull mode. They leave the pre-pass, so Hi-Z, SSAO and SSR do not see them.
- **D6. Silhouettes** discard rays that leave the material's UV bounds or rise above a locally quadric surface built from per-vertex curvature (Oliveira and Policarpo 2005). Import always computes curvature on the CPU. The GPU stream, a second vertex stream, exists only while a material using the mesh opts in. Without it, silhouettes use the UV bounds only.
- **D7. Self-shadowing** applies to directional lights only. Decals may opt in per definition.
- **D8. Zero cost when absent.** A material without height compiles no POM code. Missing or broken height sources show a procedural checker height and log once; they never fail a load.
- **D9. Excluded renderers.** Grass, water, sky, particles, the infinite plane and impostors do not get POM. Tree bark may opt in like any mesh material.
- **D10. Height is cooked, not trusted.** Height textures follow [ADR 0010](0010-cooked-assets.md) and [ADR 0011](0011-gltf-asset-conventions.md): the single-channel profile fixes the layout, and channel mappings take height from separate or pre-packed sources. The march reads red without checking.
- **D11. Terrain layers blend by height** when the terrain descriptor enables it, and the POM height hook uses the same blend weights as shading.

## Consequences

- Display opaque POM costs one march per pixel even under MSAA, and SSAO and SSR see POM normals.
- Materials gain at most one permutation per pass for POM. Silhouette and depth-offset variants exist only for opted-in materials.
- Depth-offset and silhouette materials lose early-Z and the pre-pass benefits. That is why both are opt-in.
- Shadow casters keep their geometric shape, so carved silhouettes and depth offset do not change shadow maps.
- Decals project from the geometric surface, so on a POM receiver they sit on top of the relief.
- Materials with height pay for one BC4 texture, 0.5 bytes per texel, and one extra texture binding. Normal maps lose no precision to height.
- Terrain samples its existing extra-maps array instead of removing it.
- Depth offset's conservative-depth direction depends on the depth convention and must follow any reverse-Z change.
- POM depends on the texture profiles of the cooked-assets work.
