// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_FLUID_SETTINGS_H_
#define DVD_PHYSICS_FLUID_SETTINGS_H_

#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{

/// Backend-agnostic tuning for one water buoyancy volume, owned by the water node and edited through its editor fields
struct PhysicsFluidSettings
{
    float3 _flowVelocity = VECTOR3_ZERO;
    F32 _buoyancy = Config::Physics::DEFAULT_FLUID_BUOYANCY;
    F32 _linearDrag = Config::Physics::DEFAULT_FLUID_LINEAR_DRAG;
    F32 _angularDrag = Config::Physics::DEFAULT_FLUID_ANGULAR_DRAG;

    bool operator==(const PhysicsFluidSettings& other) const = default;
};

/// Clamps buoyancy and drag into their Config::Physics ranges, replaces non-finite values with defaults and
/// non-finite flow components with zero. Returns true when anything was corrected. Does not log.
[[nodiscard]] bool SanitizePhysicsFluidSettings(PhysicsFluidSettings& settings) noexcept;

} // namespace Divide

#endif //DVD_PHYSICS_FLUID_SETTINGS_H_
