<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0009. Parallax occlusion mapping

Partly adopted. The shared core, basic mesh, terrain and decal paths and runtime quality tiers are in scope. Further extensions are planned.

## Context

- `ParallaxOcclusionUV` was added to `assets/shaders/glsl/fragmentatoms/parallax.frag` with the decal utilities, but no shader called it. The shared core of D1 replaced it.
- Materials carry `BumpMethod::PARALLAX` and `PARALLAX_OCCLUSION` and a `parallaxFactor`, and mesh import loads height textures into `TextureSlot::HEIGHTMAP`. Standard display materials opt in with the occlusion bump method and a height texture. Project the hit into screen space so each texture follows its own UV set and transform with the original gradients.
- Terrain loads every climate's `Displacement.jpg` into the extra maps array.
- Decals store height in the alpha of their normal array and project from geometric receiver positions. Each qualifying decal marches independently after its ordinary fades and before any channel samples. All channels use the same hit and original gradients. Scale is relative to the shortest projected box dimension before atlas mapping. Rays leaving the cell skip only that decal. Zero distance leaves the quality distance limit in effect. Target a maximum of 0.5 ms additional display GPU time for four overlapping relief decals at 1440p on the primary AMD tier, with no extra render targets or frame allocations. Low caps each ray at ten steps and Off skips the march. Transparent texels can still incur a march because the hit determines opacity.
- The display depth pre-pass writes normals and roughness, and the opaque main pass reads them back under an `EQUAL` depth test with forced early fragment tests (`material.glsl`, `terrainTess.glsl`). The normals target's alpha carries local shadow caster distance in `prePass.frag`.
- With #158, every colour, data and normal map is BC7.
- [ADR 0010](0010-cooked-assets.md) makes every texture cooked to a declared profile, and [ADR 0011](0011-gltf-asset-conventions.md) makes glTF the asset reference, with one texture per purpose for data glTF lacks.

## Decision

- **D1. One core.** All POM math lives in `common/parallaxMath.cmn`, `common/parallaxMarch.cmn` and `fragmentatoms/parallax.frag`. The march brackets the hit with a linear search and uses secant interpolation. Terrain narrows the bracket once more and filters height over the ray step to avoid resolving detail that the search skips. Colour and normals retain the original pixel footprint. It is written once, as a template include over a height-sampling hook, and instantiated by meshes, terrain and decals. No other shader marches height.
- **D2. Height convention.** Height is a separate single-channel texture, cooked to BC4 with the single-channel profile and read from red, linear, with 1 at the surface and 0 at the deepest point. Meshes bind it in `TextureSlot::HEIGHTMAP`; terrain keeps its per-climate height array. Normal textures carry only the normal, so they keep full BC7 precision. Decals keep their own normal-alpha layout. Relief is carved below the geometry. `parallaxFactor` is the UV shift of the deepest point at 45 degrees along the most densely mapped axis. Mesh rays follow the geometric triangle plane so height-only materials work without tangents. On coarse smooth meshes relief can change direction at triangle boundaries.
- **D3. Preserve local shadow data.** Basic mesh and terrain POM use the same bounded march in both main display passes. Repeating the march avoids a new attachment and leaves caster distance, depth, velocity, tessellation and shadows intact. Sharing a hit between passes requires separate storage and a decision on MSAA resolves. Shadow and reflection passes keep geometric UVs.
- **D4. Quality.** `rendering.parallax.quality` is Off, Low or High and sets the step range and fade distance. Self-shadowing, silhouettes and pixel depth offset are separate switches, and each applies only to materials that opt in. The setting replaces `terrain.parallaxMode` and `rendering.decals.parallaxQuality`.
- **D5. Pixel depth offset is a per-material opt-in.** It is off by default and takes effect only while POM is compiled in. Materials that use it, or silhouettes, draw in the `ALPHA_TESTED` bin with depth writes, the shader-computed normal path and their own cull mode. They leave the pre-pass, so Hi-Z, SSAO and SSR do not see them.
- **D6. Silhouettes** discard rays that leave the material's UV bounds or rise above a locally quadric surface built from per-vertex curvature (Oliveira and Policarpo 2005). Import always computes curvature on the CPU. The GPU stream, a second vertex stream, exists only while a material using the mesh opts in. Without it, silhouettes use the UV bounds only.
- **D7. Self-shadowing** applies to directional lights only. Decals may opt in per definition.
- **D8. Zero cost when absent.** A material without height compiles no POM code. Missing or broken height sources show a procedural checker height and log once; they never fail a load.
- **D9. Excluded renderers.** Grass, water, sky, particles, the infinite plane and impostors do not get POM. Tree bark may opt in like any mesh material.
- **D10. Height is cooked, not trusted.** Height textures follow [ADR 0010](0010-cooked-assets.md) and [ADR 0011](0011-gltf-asset-conventions.md): the single-channel profile fixes the layout, and channel mappings take height from separate or pre-packed sources. The march reads red without checking.
- **D11. Terrain layers blend by height** when the terrain descriptor enables it, and the POM height hook uses the same blend weights as shading.

## Consequences

- The shared runtime quality controls all three consumers. Legacy terrain mode 2 migrates to High. Mesh height uses the existing linear texture slot pending BC4 cooking. The near ring samples the existing linear red channel before BC4 profiles land. If a channel does not match its texture array indices, warn and disable the march for that terrain. Build the ray from the heightfield normal and terrain axes. Differencing whole-terrain UVs at close range destabilises the ray. Splat weights stay anchored to the terrain. Bound height work by selecting the two strongest valid channels once per ray, breaking ties by layer order and renormalising the pair. Interpolate mirrored height tiles over triangles to limit reads. This can shift relief at layer rank changes and in tile overlaps. Keep the full blend for surface shading. Height, albedo, roughness and normals use the same tiling and displaced coordinates. Fade relief with distance and submersion. Terrain authors may set `heightBlend="true"` on `alphaMaps` independently of POM. The global `terrain.heightBlend` switch can veto this at load time. Limit both relief and blend fades to the camera-centred area that stays inside the finest ring across grid snaps. On the finest ring, redistribute coverage between the two strongest materials at the final detail UV according to relative height for colour, roughness and normals. Fade back to the painted blend at distance and when a third layer competes for second place. Budget less than 0.5 ms additional GPU time at 1440p on the primary AMD target, with no extra resident textures or frame allocations.
- Materials gain at most one permutation per pass for POM. Silhouette and depth-offset variants exist only for opted-in materials.
- Depth-offset and silhouette materials lose early-Z and the pre-pass benefits. That is why both are opt-in.
- Shadow casters keep their geometric shape, so carved silhouettes and depth offset do not change shadow maps.
- Decals project from the geometric surface, so on a POM receiver they sit on top of the relief.
- Materials with height pay for one BC4 texture, 0.5 bytes per texel, and one extra texture binding. Normal maps lose no precision to height.
- Terrain samples its existing extra-maps array instead of removing it.
- Depth offset's conservative-depth direction depends on the depth convention and must follow any reverse-Z change.
- The final BC4 layout depends on the texture profiles of the cooked-assets work.
