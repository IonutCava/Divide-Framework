<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0007. Clustered forward decals

Status: planned. Implementation lands in PR-1 through PR-5 of [the clustered decals plan](../plans/clustered-decals-plan.md). The full contract is in [Decals](../architecture/decals.md).

## Context

- Lighting is clustered forward. `Renderer::prepareLighting` (`Source/Rendering/Renderer.cpp`) builds a 16 x 8 x 24 cluster grid, and `lightCull.glsl` assigns lights to clusters. Surface shaders find their cluster with `GetClusterIndex` and read one `LightGrid` entry (`assets/shaders/glsl/common/lightInput.cmn`). The `w` component of that entry is unused.
- There is no G-buffer. The display pre-pass writes only normals, roughness and velocity (`prePass.frag`). The opaque main pass reads normals and roughness back from that target (`getNormalWV` and `initMaterialProperties` in `materialData.frag`).
- Games need decals that can be authored in the editor and spawned at runtime, for example blood and weapon damage. They need normal maps and parallax occlusion mapping.
- `bumpMapping.frag` defines `BUMP_PARALLAX` and `BUMP_PARALLAX_OCCLUSION`, but no shader marches parallax today.
- `GFXDevice::initDescriptorSets()` registers all 16 `PER_PASS` slots (`MAX_BINDINGS_PER_DESCRIPTOR_SET`). `PER_FRAME` slots 10 to 15 are free.
- Environment probes render as `RenderStage::REFLECTION`, the same stage as planar reflections.

## Decision

- **D1. Technique.** Use clustered forward decals: decal boxes are culled into the light cluster grid, and the forward surface shaders apply them before lighting. Do not use DBuffer decals. A DBuffer needs three extra screen-sized targets and a pass per view, needs special handling under MSAA, and cannot reach translucent receivers.
- **D2. Shape and projection.** A decal is an oriented box that projects along its local -Z, the forward axis of [ADR 0001](0001-world-conventions.md). Authoring uses yaw, pitch and roll, or a look-at target. Quaternions stay internal.
- **D3. Where decals are evaluated.** Decals are evaluated in the colour passes only. Decal normals and roughness do not reach the pre-pass target, so SSAO and SSR do not see them. Extending decals to the pre-pass is a separate, later decision that needs measurements.
- **D4. Channel order.** One decal loop per shading invocation produces a blended normal and, for every other channel, a single affine pair. The normal replaces the surface normal before view-dependent terms are derived. Albedo is applied before the material properties are built. Roughness, metalness, occlusion and emissive are applied inside material setup, after the pre-pass roughness has been read.
- **D5. Cluster storage.** Each cluster's decal count goes in `LightGrid.w`. Each cluster gets a fixed slice of decal indices after the light region of the light index buffer. A separate decal cull dispatch runs after the light cull and writes only the count and the slice. The light lists, their compaction and the light cull shader's resources do not change.
- **D6. Overflow.** When a cluster has more decals than its cap, the oldest and lowest-priority decals are dropped. Blending runs oldest first.
- **D7. Textures.** Use three texture arrays (colour, normal, surface) with one layer per decal definition. Do not use an atlas or bindless textures. Arrays are portable to both backends and need no descriptor-indexing support. All layers of an array share one size and format. Variants of a decal come from a UV sub-rectangle per instance.
- **D8. Receiver mask.** There are 8 decal layers. The receiver's mask is per material, in a reserved byte of the material record the fragment shader already reads. Skinned materials default to no layers, because decals project in world space and would slide across animated meshes.
- **D9. View policy.** Display, planar reflection and refraction views receive decals. Shadow, cube reflection (which includes environment probes) and node preview views do not. The policy is keyed on the stage and the pass variant.
- **D10. Runtime spawning.** Gameplay requests spawns from fixed-step code. The pool applies them inside the same fixed step, with no dependence on how many fixed steps run per frame. Requests are ordered by a caller-supplied requester key that is stable across runs, never by engine GUIDs, which depend on parallel load order. Expiry and fade are driven by game time. Transient decals live in a fixed ring that evicts the oldest; authored decals are never evicted.

## Consequences

- Decals add no screen-sized render targets and no geometry passes. They cost one extra compute dispatch per view that has visible decals, and a loop in the receiving surface shaders.
- The fixed slices cost index-buffer memory even for clusters without decals. At the default cap of 32 decals per cluster that is 384 KiB for each stage whose views can receive decals (display, reflection and refraction).
- SSAO and SSR ignore decal normals and roughness until a pre-pass path is decided.
- Under screen MSAA, the display opaque pass shades per sample, so decal cost scales with the sample count.
- Because the mask is per material, two nodes that share a material always share decal acceptance. Per-node control would need a byte in the transform record and one more fetch per fragment.
- Decal definitions that need a different texture size or format than their array cannot share it. Projects pick one size per array.
- Spawning from worker tasks must go through the pool's per-worker buffers so that the merge order stays deterministic.
