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

    const PhysicsCharacterSettings* PhysicsCharacter::acceptedShape() const noexcept
    {
        return CharacterControllerComponent::Attorney::acceptedShape(_parent);
    }

    void PhysicsCharacter::publishAcceptedShape(const PhysicsCharacterSettings& settings) const noexcept
    {
        CharacterControllerComponent::Attorney::publishAcceptedShape(_parent, settings);
    }

    const float3& PhysicsCharacter::requestedVelocity() const noexcept
    {
        return _parent.velocity();
    }

    void PhysicsCharacter::restoreRequest(const float3& velocity, const PhysicsCharacterSettings& settings) const noexcept
    {
        _parent.velocity(velocity);
        _parent.settings(settings);
    }

    bool PhysicsCharacter::isSteppedOnDemand() const noexcept
    {
        return _parent.stepMode() == CharacterStepMode::ON_DEMAND;
    }

    void PhysicsCharacter::onFrameStart()
    {
        if (!isSteppedOnDemand())
        {
            syncSettings();
        }
    }
}
