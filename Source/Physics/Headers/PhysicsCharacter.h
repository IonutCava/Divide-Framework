// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_CHARACTER_H_
#define DVD_PHYSICS_CHARACTER_H_

#include "PhysicsCharacterState.h"

namespace Divide
{
class CharacterControllerComponent;
class TransformComponent;
struct TransformValues;

/// Backend handle for one character controller, created by PhysicsAPIWrapper::createCharacter and owned by its component.
/// The backend moves the character inside its physics step, or when the game asks for a step, and publishes the result to
/// the component.
class PhysicsCharacter
{
public:
    explicit PhysicsCharacter(CharacterControllerComponent& parent) noexcept;
    virtual ~PhysicsCharacter() = default;

    /// Applies pending settings unless the game steps the character: its settings belong to a step, not to a frame
    void onFrameStart();
    /// Applies tuning and shape edits. Runs on the game thread, outside the physics step.
    virtual void syncSettings() = 0;
    /// Before every physics tick: teleports the character when something other than the controller moved its node
    virtual void syncPoseFromSceneNode() = 0;
    /// Applies pending settings and node moves, advances only this character and writes its node
    virtual void step(U64 simulatedStepUS) = 0;
    virtual void saveState(PhysicsCharacterState& stateOut) const = 0;
    /// Returns false, changing nothing, for a non-finite position, velocity or ground normal, or an unknown ground state
    [[nodiscard]] virtual bool restoreState(const PhysicsCharacterState& state) = 0;
    /// Whether it was created with a body that ray queries and other bodies can hit
    [[nodiscard]] virtual bool hasInnerBody() const noexcept = 0;
    /// Puts the character on its node's pending pose, at rest
    virtual void resetSimulationState() = 0;

    [[nodiscard]] CharacterControllerComponent& getParent() const noexcept { return _parent; }
    [[nodiscard]] bool isSteppedOnDemand() const noexcept;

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
    void restoreRequest(const float3& velocity, const PhysicsCharacterSettings& settings) const noexcept;

    CharacterControllerComponent& _parent;
};

FWD_DECLARE_MANAGED_CLASS(PhysicsCharacter);

} // namespace Divide

#endif //DVD_PHYSICS_CHARACTER_H_
