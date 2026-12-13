# 0013: Legacy materials convert to physically based shading

Status: implemented.

## Context

The engine shaded imported OBJ, Collada, 3DS and FBX materials with a
Blinn-Phong path (`ShadingMode::BLINN_PHONG`) next to the glTF
metallic-roughness path (`ShadingMode::PBR_MR`). The two disagreed about light:

- The Blinn-Phong diffuse term had no `1 / π`, so a lit surface was about π
  times brighter than the same colour under `PBR_MR`.
- The highlight was not normalised, and its exponent was the authored exponent
  remapped from 0–1000 to 0–255.
- A specular map replaced the specular colour with black and then multiplied
  into it, which removed every highlight.
- Roughness for reflections came from a different formula
  (`SpecularToRoughness`) than the highlight, and the probe reflection was
  added on top of diffuse with no Fresnel term.
- Material occlusion darkened direct light.
- `ShadingMode::PBR_SG` stored the specular and glossiness factors in the
  specular colour, and its shader branch ignored glossiness.

Scenes mixed both kinds of content (WarScene's Sponza next to physically based
trees and terrain), so no exposure or light intensity suited both.

## Decision

1. **One lighting model.** `ShadingMode` keeps `FLAT`, `TOON`, `PBR_MR` and
   `PBR_SG`. `BLINN_PHONG`, `Material::Properties::shininess` and
   `Material::MAX_SHININESS` are removed. `FLAT` and `TOON` are stylised
   modes. Every lit, realistic material uses the GGX and Burley terms in
   `assets/shaders/glsl/fragmentatoms/pbr.frag`.
2. **Import conversion.** `DVDConverter` (`LoadSubMeshMaterial`) converts
   every Assimp shading model that is not physically based, unlit or toon
   (Phong, Blinn, Gouraud, Cook-Torrance, Oren-Nayar, Minnaert, Fresnel, or no
   shading model at all) to `PBR_MR`:
   - base colour is the diffuse colour and its texture;
   - metallic is 0;
   - roughness is `LegacyMaterial::BlinnPhongExponentToRoughness` of the
     peak-matched exponent: `(2 / (n + 2))^¼`, the GGX width
     `alpha = √(2 / (n + 2))` that matches a Blinn-Phong lobe of exponent `n`,
     written as perceptual roughness (`alpha = roughness²`). Assimp stores the
     exponent in `AI_MATKEY_SHININESS`. Its ASE loader multiplies
     `*MATERIAL_SHINE` by 15, so the importer divides that back out
     (`LegacyMaterial::AseShininessToExponent`). A file value above 1 is the
     exponent itself, which is what AC3D-exported ASE files such as
     `assets/models/Rifle2.ase` store. 3ds Max writes a glossiness `g` in
     [0, 1] instead, and its Blinn shader uses the exponent `2^(10 g)`, so a
     file value in (0, 1] converts that way; reading it as the exponent would
     make every Max-exported ASE nearly fully rough. Zero stays zero. The
     repository has no Max-exported ASE content to validate the mapping
     against. Its 3DS loader yields the glossiness
     percentage (0–100), which is used as the exponent unchanged; the
     repository has no 3DS content to validate that against;
   - the specular intensity `k` (the brightest channel of the specular colour
     times `AI_MATKEY_SHININESS_STRENGTH`, clamped to [0, 1] because a
     brighter-than-white highlight cannot raise `F0`) cannot dim a converted highlight,
     because `F0` is fixed at 0.04. It widens it instead
     (`LegacyMaterial::EffectiveExponent`): the normalised Blinn-Phong peak is
     `k (n + 8) / (8π)`, so the converted exponent is
     `max(k (n + 8) - 8, 0)`, the white lobe with the same peak. White
     specular keeps its exponent; black specular, which meant no highlight,
     and dim highlights (`k = 0.2, n = 20`, for example) get roughness 1.
     Without this, dim-highlight content turns glossy, and image based
     lighting, which Blinn-Phong never applied, washes it out;
   - a specular map (`map_Ks`) scaled the Blinn-Phong highlight per texel.
     Conversion cannot keep that variation, so it multiplies the intensity by
     the map's mean stored RGB (`ImageTools::AverageColour`; the import
     result is cached with the geometry, and saved node XML decodes each
     distinct map once per run) and never binds the map. Foliage
     whose map is nearly black (WarScene's `tree_mango_*.fbx` leaves average
     0.036) converts to roughness 1, as its highlight was nearly invisible. A
     map stb_image cannot decode (DDS) is ignored and logged: once per imported
     material (`MATERIAL_LEGACY_SPECULAR_MAP_UNREADABLE`), and once per
     distinct map per run on XML load
     (`MATERIAL_LEGACY_SAVED_SPECULAR_MAP_UNREADABLE`);
   - the specular colour, shininess maps and the ambient colour are not kept.
3. **Saved scenes.** Node XML saved before this decision stores
   `<shadingMode>BLINN_PHONG</shadingMode>` and the old 0–255 shininess in
   `<specular a="…"/>`. `Material::Properties::loadFromXML` loads such a
   material as `PBR_MR` with metallic 0 and roughness from
   `LegacyMaterial::SavedShininessToExponent` and the same peak matching,
   including the saved specular map's mean. The old importer saved a black
   specular colour whenever a specular map was present, so a black colour with
   a map counts as white. A black colour without a map had no highlight, so a
   node that saved a `<roughness>` keeps its saved roughness and metallic:
   engine-owned nodes (water, sky) saved tuned values this way, and imported
   meshes saved roughness 1, which the conversion would produce anyway. Without
   a saved roughness, no highlight converts to roughness 1. The old importer also scaled the exponent per format
   before saving (×10 for FBX, ASE and 3DS; 0–511 remapped to 0–1000 for
   Collada; a fixed 1 for other formats except OBJ), and node XML does not
   record the format, so saved non-OBJ materials can convert glossier than a
   fresh import of the same model. Re-import such content if that matters.
   Saving writes `PBR_MR` and no shininess. Imported content in the
   repository's scene XML is not rewritten: the loader is the migration, and
   other projects need it too. Engine-owned materials (sky, water, infinite
   plane) never used Blinn-Phong shading, and the water shader reads the saved
   roughness for screen-space reflections, so their repository node XML was
   resaved as `PBR_MR` with the saved roughness kept.
4. **Native specular-glossiness.** `PBR_SG` follows
   `KHR_materials_pbrSpecularGlossiness`:
   - `F0` is the specular colour times the specular texture's RGB (sRGB);
   - roughness is `1 - glossiness × texture alpha`;
   - the diffuse colour is `albedo × (1 - max(F0))`, and metallic is 0.

   It shares the direct and image based lighting of `PBR_MR`, so a
   specular-glossiness material with `F0 = 0.04` and glossiness `1 - r` shades
   like a metallic-roughness material with metallic 0 and roughness `r`. The
   importer reads `AI_MATKEY_COLOR_SPECULAR` and
   `AI_MATKEY_GLOSSINESS_FACTOR`. Specular-glossiness depth passes bind the
   specular texture, because glossiness decides roughness there.
5. **Engine materials.** Water, grass (`Vegetation`), the sky and the infinite
   ground plane use `PBR_MR`.
6. **Caches.** The geometry cache version (`BYTE_BUFFER_VERSION` in
   `Source/Geometry/Importer/MeshImporter.cpp`) is bumped, because the
   serialised import material changes and the shading mode enum values shift.

## Consequences

- Converted content is darker under direct light than before, by about π
  where the old path had no highlight. That is the physically based result,
  and scene light intensities are tuned for it.
- Coloured specular and the per-texel variation of specular maps are lost. Content that
  needs them is re-authored as `PBR_MR` or `PBR_SG`.
- `TestLegacyMaterials` (`Projects/Rendering Experiments/Scenes/TestLegacyMaterials`)
  validates the conversion: generated OBJ and Collada spheres sit next to
  `PBR_MR` reference spheres with the formula's roughness, and
  specular-glossiness spheres next to their metallic-roughness equivalents. See
  [TestLegacyMaterials test scene](../architecture/rendering.md#testlegacymaterials-test-scene).
- Frame time and memory: unchanged. The change removes a shader variant family
  and adds one `max` and one subtraction to specular-glossiness shading.
