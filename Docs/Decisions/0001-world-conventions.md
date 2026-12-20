# 0001 · World conventions

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Adopted.

## Context

Assets, cameras, physics, scripts and the editor need a common spatial vocabulary.

## Decision

Use metres, a right-handed world, +Y up, local −Z forward and single-precision positions. Expose yaw, pitch and roll in degrees or a look-at target to authors. Keep quaternions internal. For [camera tracks](../../Source/Rendering/Camera/CameraTrack.cpp), positive yaw turns right and positive pitch looks down.

## Consequences

Convert foreign conventions at import. Single precision limits accuracy far from the origin. Record a new decision before adopting rebasing or wider positions. See [transforms](../../Source/Core/Math/Headers/Transform.h) and [import](../../Source/Geometry/Importer/DVDConverter.cpp).
