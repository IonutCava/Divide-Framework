<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0009. Parallax occlusion mapping

Status: planned. Implementation lands in the PRs of [the parallax occlusion mapping plan](../plans/parallax-occlusion-mapping-plan.md). The full contract is in [Parallax occlusion mapping](../architecture/parallax.md).

## Context

- `ParallaxOcclusionUV` (`assets/shaders/glsl/fragmentatoms/parallax.frag`) was added with the decal utilities, but no shader calls it.
- Materials carry `BumpMethod::PARALLAX` and `PARALLAX_OCCLUSION` and a `parallaxFactor`, and mesh import loads height textures into `TextureSlot::HEIGHTMAP`. No mesh shader reads either.
- Terrain loads every climate's `Displacement.jpg` into an array that no shader samples, and `terrain.parallaxMode` only sets an unused `bumpMethod`.
- Decals store height in the alpha of their normal array and plan POM in decal PR-5.
- The display depth pre-pass writes normals and roughness, and the opaque main pass reads them back under an `EQUAL` depth test with forced early fragment tests (`material.glsl`, `terrainTess.glsl`). The normals target is RGBA16F and its alpha is unused.
- With #158, every colour, data and normal map is BC7, which stores alpha at no extra cost.

## Decision

- **D1. One core.** All POM math lives in `common/parallaxMath.cmn`, `common/parallaxMarch.cmn` and `fragmentatoms/parallax.frag`. The march is a linear search plus one secant step. It is written once, as a template include over a height-sampling hook, and instantiated by meshes, terrain and decals. No other shader marches height.
- **D2. Height convention.** Height is in the alpha of the surface's normal texture, linear, with 1 at the surface and 0 at the deepest point. Relief is carved below the geometry. `parallaxFactor` is the UV shift of the deepest point at 45 degrees.
- **D3. March once per pixel on display opaque surfaces.** The display pre-pass marches and stores the hit fraction in the normals target's alpha. The opaque main pass rebuilds the shifted UV from it without marching. Passes without a pre-pass march themselves. Shadow passes and cube reflections never march.
- **D4. Quality.** `rendering.parallax.quality` is Off, Low or High and sets the step range and fade distance. Self-shadowing, silhouettes and pixel depth offset are separate switches, and each applies only to materials that opt in. The setting replaces `terrain.parallaxMode` and `rendering.decals.parallaxQuality`.
- **D5. Pixel depth offset is a per-material opt-in.** It is off by default and takes effect only while POM is compiled in. Materials that use it, or silhouettes, draw in the `ALPHA_TESTED` bin with depth writes, the shader-computed normal path and their own cull mode. They leave the pre-pass, so Hi-Z, SSAO and SSR do not see them.
- **D6. Silhouettes** discard rays that leave the material's UV bounds or rise above a locally quadric surface built from per-vertex curvature (Oliveira and Policarpo 2005). Import always computes curvature on the CPU. The GPU stream, a second vertex stream, exists only while a material using the mesh opts in. Without it, silhouettes use the UV bounds only.
- **D7. Self-shadowing** applies to directional lights only.
- **D8. Zero cost when absent.** A material without height compiles no POM code. Missing or broken height sources show a procedural checker height and log once; they never fail a load.
- **D9. Excluded renderers.** Vegetation, water, sky, particles, the infinite plane and impostors do not get POM.
- **D10. Every texture is processed.** ImageTools assembles each texture's channels from its declared profile before any upload, whether or not the texture cache is used. The cache only stores the processed result. This is how "height in normal alpha" is enforced rather than merely expected.

## Consequences

- Display opaque POM costs one march per pixel even under MSAA, and SSAO and SSR see POM normals.
- Materials gain at most one permutation per pass for POM. Silhouette and depth-offset variants exist only for opted-in materials.
- Depth-offset and silhouette materials lose early-Z and the pre-pass benefits. That is why both are opt-in.
- Shadow casters keep their geometric shape, so carved silhouettes and depth offset do not change shadow maps.
- Decals project from the geometric surface, so on a POM receiver they sit on top of the relief.
- Normal textures carry height in alpha, so the BC7 encoder spends some precision on alpha for those maps. Normal textures without height keep alpha at 1.
- Terrain loses its unused extra-maps array and its normal array becomes BC7, which saves memory.
- Depth offset's conservative-depth direction depends on the depth convention and must follow any reverse-Z change.
- Authored DDS files and 16-bit sources whose layout does not match their profile are re-encoded once on first load. Raw uploads no longer bypass channel assembly.
