// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_CHARACTER_H_
#define DVD_PHYSICS_CHARACTER_H_

#include "PhysicsCharacterSettings.h"

namespace Divide
{
class CharacterControllerComponent;
class TransformComponent;
struct TransformValues;

/// Backend handle for one character controller, created by PhysicsAPIWrapper::createCharacter and owned by its component.
/// The backend moves the character inside its physics step and publishes the result to the component.
class PhysicsCharacter
{
public:
    explicit PhysicsCharacter(CharacterControllerComponent& parent) noexcept;
    virtual ~PhysicsCharacter() = default;

    /// Applies tuning and shape edits. Structural, so it runs at frame start only.
    virtual void syncSettings() = 0;
    /// Before every physics tick: teleports the character when something other than the controller moved its node
    virtual void syncPoseFromSceneNode() = 0;
    /// The scene restored its node's default transform. Puts the character on the node's pending pose with zero velocity
    /// and cleared ground state, without moving the node.
    virtual void resetSimulationState() = 0;

    [[nodiscard]] CharacterControllerComponent& getParent() const noexcept { return _parent; }

protected:
    /// World transform composed from pending local values, valid before TransformSystem resolves the frame
    [[nodiscard]] static TransformValues PendingWorldTransform(const TransformComponent& transform);

    /// Publishes the post-step state; the component's velocity becomes the post-collision velocity
    void publishState(const float3& velocity, CharacterGroundState groundState, const float3& groundNormal,
                      const float3& groundVelocity, F32 submergedFraction) const noexcept;
    void publishShapeChangeRejected(bool rejected) const noexcept;
    /// Last shape and size accepted for this component, or null before any character existed
    [[nodiscard]] const PhysicsCharacterSettings* acceptedShape() const noexcept;
    void publishAcceptedShape(const PhysicsCharacterSettings& settings) const noexcept;
    /// The velocity the game requested for the coming tick
    [[nodiscard]] const float3& requestedVelocity() const noexcept;

    CharacterControllerComponent& _parent;
};

FWD_DECLARE_MANAGED_CLASS(PhysicsCharacter);

} // namespace Divide

#endif //DVD_PHYSICS_CHARACTER_H_
