<!-- Copyright (c) 2026 DIVIDE-Studio -->

# 0011. glTF as the asset convention reference

Status: planned. The texture conventions land with [the cooked assets plan](../plans/cooked-assets-plan.md). Other areas adopt it when they next change.

## Context

- Assimp (`Source/Geometry/Importer/DVDConverter.cpp`) imports many formats, and each has its own texture-packing, normal-map and animation habits.
- The engine's packed occlusion, metalness and roughness texture is read as R occlusion, G metalness, B roughness (`getTextureOMR` in `materialData.frag`). glTF 2.0 packs R occlusion, G roughness, B metalness. A glTF metallic-roughness texture is loaded into `TextureSlot::METALNESS` and treated as packed when it has more than two channels (`Material.cpp`), so its roughness and metalness are probably swapped today. This is unconfirmed; the plan adds a test.
- [ADR 0001](0001-world-conventions.md) already matches glTF's world conventions: metres, +Y up, right-handed.

## Decision

- **D1. glTF 2.0 is the reference.** When the engine needs an asset convention, it follows glTF 2.0 and its ratified Khronos extensions unless a recorded decision says otherwise. Deviations are recorded in `docs/decisions/`.
- **D2. Textures.**
  - The packed occlusion, roughness and metalness layout is glTF's: R occlusion, G roughness, B metalness. glTF keeps occlusion in its own `occlusionTexture` and leaves R of the metallic-roughness texture undefined, so the cooker fills R from the occlusion texture, or 1 without one.
  - Base colour is sRGB, with alpha as opacity.
  - Emissive is sRGB.
  - Normal maps are tangent-space with +Y up (the OpenGL convention), as glTF specifies. Sources with -Y up (the DirectX convention) are inverted by their channel mapping at cook time.
- **D3. Data glTF does not cover** follows glTF's style: one texture per purpose, single-channel data in its own texture. Height for parallax occlusion mapping is the first case: a separate single-channel texture.
- **D4. Animation.** Imported animation follows glTF's model when animation import next changes: translation, rotation and scale channels, `LINEAR`, `STEP` and `CUBICSPLINE` interpolation, time in seconds. Human-facing authoring keeps yaw, pitch and roll ([ADR 0001](0001-world-conventions.md)).
- **D5. Default channel mappings** for each Assimp texture role are derived from the glTF definitions ([ADR 0010](0010-cooked-assets.md) D6).

## Consequences

- The engine's packed layout swaps its G and B channels. Material shaders and the cooker change together, and existing packed textures are recooked through their mapping, so content does not need re-authoring.
- Formats that do not specify their packing, such as FBX and OBJ, use the glTF default mapping unless material XML overrides it.
- Animation and scene conventions are not changed by this record alone. Each later change cites it.
