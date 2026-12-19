// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_SCENE_SETTINGS_H_
#define DVD_PHYSICS_SCENE_SETTINGS_H_

#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{
namespace XML
{
    class Node;
}


/// Backend-agnostic simulation settings owned by a scene (scene XML `<physics>`) and applied to the shared
/// physics world whenever that scene becomes active. Capacities, the Kernel tick and simulation speed stay global.
struct PhysicsSceneSettings
{
    float3 _gravity = DEFAULT_GRAVITY;
    U32 _collisionStepsPerSecond = Config::Physics::DEFAULT_COLLISION_STEPS_PER_SECOND;
    U32 _velocitySteps = Config::Physics::DEFAULT_VELOCITY_STEPS;
    U32 _positionSteps = Config::Physics::DEFAULT_POSITION_STEPS;

    bool operator==(const PhysicsSceneSettings& other) const = default;
};

/// Non-finite gravity resets to DEFAULT_GRAVITY; out-of-range counts are clamped. Every correction is logged.
[[nodiscard]] PhysicsSceneSettings SanitizePhysicsSceneSettings(const PhysicsSceneSettings& settings);

/// Reads `<physics>` from a scene tree. Missing fields keep defaults; malformed or out-of-range fields are logged and corrected.
[[nodiscard]] PhysicsSceneSettings LoadPhysicsSceneSettings(const XML::Node& sceneTree);
void SavePhysicsSceneSettings(const XML::Node& sceneTree, const PhysicsSceneSettings& settings);

} // namespace Divide

#endif //DVD_PHYSICS_SCENE_SETTINGS_H_
