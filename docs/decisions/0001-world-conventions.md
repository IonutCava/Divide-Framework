# 0001: World conventions

Status: implemented.

## Context

Gameplay, physics, AI, assets, and the editor must agree on units and axes.

## Decision

- **Units:** one world unit is one metre. `DEFAULT_GRAVITY` in
  `Source/Core/Math/Headers/MathVectors.h` is `{ 0, -9.81, 0 }`.
- **Up axis:** +Y (`WORLD_Y_AXIS`). Gravity points along -Y.
- **Handedness:** right-handed, following the OpenGL convention.
  `Camera::LookAt` in `Source/Rendering/Camera/Camera.cpp` builds the view
  basis with `zAxis = eye - target`, so the camera looks down its local -Z.
- **Human-facing rotations:** script, editor, and XML interfaces take yaw,
  pitch, and roll in degrees or a look-at target. Quaternions stay internal.
- **Positions:** `Transform` in `Source/Core/Math/Headers/Transform.h` stores
  positions as `float3` (`F32`).

## Consequences

- Assets authored in other units, axes, or handedness are converted on import.
  `Source/Geometry/Importer/DVDConverter.cpp` applies `aiProcess_GlobalScale`
  and builds an axis-correction basis from the source file's `UpAxis`,
  `FrontAxis`, `CoordAxis`, and `UnitScaleFactor` metadata. Local caches written by the importer, such as the `DVDGeom` geometry cache in
  `Source/Geometry/Importer/MeshImporter.cpp`, store data in framework
  conventions so loading needs no further conversion.
- 32-bit positions lose precision far from the origin. A large-world system,
  such as origin rebasing or double-precision world positions, is considered
  only when a game needs it, and is recorded as a new decision that supersedes
  or extends this one.
