// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsCharacter.h"

#include "ECS/Components/Headers/CharacterControllerComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide
{
    PhysicsCharacter::PhysicsCharacter(CharacterControllerComponent& parent) noexcept
        : _parent(parent)
    {
    }

    TransformValues PhysicsCharacter::PendingWorldTransform(const TransformComponent& transform)
    {
        return Attorney::TransformComponentPhysics::pendingWorldValues(transform);
    }

    void PhysicsCharacter::publishState(const float3& velocity, const CharacterGroundState groundState, const float3& groundNormal,
                                        const float3& groundVelocity, const F32 submergedFraction) const noexcept
    {
        CharacterControllerComponent::Attorney::publishState(_parent, velocity, groundState, groundNormal, groundVelocity, submergedFraction);
    }

    void PhysicsCharacter::publishShapeChangeRejected(const bool rejected) const noexcept
    {
        CharacterControllerComponent::Attorney::publishShapeChangeRejected(_parent, rejected);
    }

    const float3& PhysicsCharacter::requestedVelocity() const noexcept
    {
        return _parent.velocity();
    }
}
