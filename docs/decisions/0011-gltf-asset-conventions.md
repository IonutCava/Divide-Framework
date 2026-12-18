# 0011 · glTF as the asset convention reference

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted as a reference for changes. Full adoption across asset types is planned.

## Context

Importers encounter conflicting coordinate, channel and animation conventions. Internal defaults need a common reference across tools.

## Decision

Use glTF 2.0 and ratified Khronos extensions unless another ADR records a departure. Follow [world conventions](0001-world-conventions.md). Target sRGB base colour and emissive, +Y tangent normals and linear occlusion, roughness and metalness in RGB order. Source occlusion separately when needed, defaulting to full visibility. Keep additional data such as height separate.

Keep glTF material data as authored: unclamped normal scale and occlusion strength, a per-material alpha cutoff, sampler filters, 16-bit vertex colours, and a UV set and `KHR_texture_transform` per texture. Optional per-material data that most materials do not use, such as texture transforms, goes in a shared [material extension buffer](../../Source/Geometry/Material/Headers/MaterialExtensions.h) that `NodeMaterialData` references by offset, so materials without it pay nothing per node.

Until a refraction pass exists, `KHR_materials_transmission` is a recorded departure: a transmissive material draws as a tinted blend in the translucent pass, keeping its reflections and highlights. An `OPAQUE` material keeps ignoring its alpha, a `BLEND` material keeps its authored alpha, and a `MASK` material stays an opaque cutout. Refraction, volume attenuation and the transmission texture are not drawn.

For animation, use seconds and glTF translation, rotation, scale and interpolation conventions.

## Consequences

Map exceptions at import. Coordinate any channel migration with the [cooker](0010-cooked-assets.md), caches and shaders. Check the [importer](../../Source/Geometry/Importer/DVDConverter.cpp) for current format support.
