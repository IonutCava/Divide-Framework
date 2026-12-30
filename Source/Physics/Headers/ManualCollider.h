// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_MANUAL_COLLIDER_H_
#define DVD_PHYSICS_MANUAL_COLLIDER_H_

#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{

/// An upright capsule in world space that the owner of a node supplies through RigidBodyComponent::manualColliders
struct ManualCollider
{
    float3 _centre{};
    F32    _radius             = 0.f;
    F32    _halfCylinderHeight = 0.f;

    bool operator==( const ManualCollider& other ) const = default;
};

} // namespace Divide

#endif //DVD_PHYSICS_MANUAL_COLLIDER_H_
