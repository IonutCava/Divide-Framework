# 0013 · Legacy materials and physically based shading

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Scenes mixing Blinn–Phong and physically based materials could not share consistent exposure, highlights and reflections.

## Decision

Convert legacy lit materials to dielectric metallic-roughness at import and when reading older saves. Approximate highlight strength and width together. Keep native specular-glossiness on the same lighting model. Preserve authored roughness for engine materials and keep stylised shading separate.

## Consequences

One lighting model removes a shader family. Conversion loses specular tint and per-texel variation. Old saves lack the original format, so fresh imports can differ. Invalidate incompatible geometry caches. Compare [legacy conversion](../../Source/Geometry/Material/Headers/LegacyMaterialConversion.h) against [TestLegacyMaterials](../../Projects/Rendering%20Experiments/Scenes/TestLegacyMaterials/).
