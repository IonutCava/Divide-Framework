// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_CHARACTER_CONTROLLER_COMPONENT_H_
#define DVD_CHARACTER_CONTROLLER_COMPONENT_H_

#include "SGNComponent.h"
#include "Physics/Headers/PhysicsCharacter.h"

namespace Divide
{
class CharacterControllerSystem;
class SceneGraph;

/// Moves its node by collision sweeps. The engine moves and collides; game code owns movement policy and writes velocity()
/// from the fixed simulation step.
BEGIN_COMPONENT(CharacterController, ComponentType::CHARACTER_CONTROLLER)
    public:
        CharacterControllerComponent(SceneGraphNode* parentSGN, PlatformContext& context);
        ~CharacterControllerComponent() override;

        /// Velocity in m/s on world axes, relative to the ground while supported. Persists between ticks; each physics step
        /// replaces it with the post-collision velocity.
        [[nodiscard]] const float3& velocity() const noexcept { return _velocity; }
        /// Non-finite components are ignored
        void velocity(const float3& value) noexcept;

        [[nodiscard]] const PhysicsCharacterSettings& settings() const noexcept { return _settings; }
        /// Applied, sanitized, at the next frame start
        void settings(const PhysicsCharacterSettings& value) noexcept { _settings = value; }
        /// The settings in effect: the shape the world last accepted, or the requested settings before the first sync.
        /// Lags settings() until the next frame start, and keeps the previous shape while a resize is rejected.
        [[nodiscard]] const PhysicsCharacterSettings& appliedSettings() const noexcept { return _hasAcceptedShape ? _acceptedShape : _settings; }

        [[nodiscard]] CharacterGroundState groundState() const noexcept { return _groundState; }
        /// On ground or on steep ground
        [[nodiscard]] bool isSupported() const noexcept { return _groundState == CharacterGroundState::ON_GROUND || _groundState == CharacterGroundState::ON_STEEP_GROUND; }
        [[nodiscard]] bool isOnGround() const noexcept { return _groundState == CharacterGroundState::ON_GROUND; }
        [[nodiscard]] const float3& groundNormal() const noexcept { return _groundNormal; }
        [[nodiscard]] const float3& groundVelocity() const noexcept { return _groundVelocity; }
        /// Share of the character's height below the surface of the water volume containing its feet, 0 to 1
        [[nodiscard]] F32 submergedFraction() const noexcept { return _submergedFraction; }
        /// True while the last shape edit would have overlapped geometry and the previous shape was kept
        [[nodiscard]] bool shapeChangeRejected() const noexcept { return _shapeChangeRejected; }
        [[nodiscard]] bool hasCharacter() const noexcept { return _character != nullptr; }

        class Attorney
        {
            static void publishState(CharacterControllerComponent& comp, const float3& velocity, const CharacterGroundState groundState,
                                     const float3& groundNormal, const float3& groundVelocity, const F32 submergedFraction) noexcept
            {
                comp._velocity = velocity;
                comp._groundNormal = groundNormal;
                comp._groundVelocity = groundVelocity;
                comp._submergedFraction = submergedFraction;
                comp._groundState = groundState;
            }
            static void ResetPublishedState( CharacterControllerComponent& comp ) noexcept
            {
                publishState( comp,                         //comp
                              VECTOR3_ZERO,                 //velocity
                              CharacterGroundState::IN_AIR, //groundState
                              VECTOR3_ZERO,                 //groundNormal
                              VECTOR3_ZERO,                 //groundVelocity
                              0.f );                        //submergedFraction
            }
            static void publishShapeChangeRejected(CharacterControllerComponent& comp, const bool rejected) noexcept
            {
                comp._shapeChangeRejected = rejected;
            }
            [[nodiscard]] static const PhysicsCharacterSettings* acceptedShape(const CharacterControllerComponent& comp) noexcept
            {
                return comp._hasAcceptedShape ? &comp._acceptedShape : nullptr;
            }
            static void publishAcceptedShape(CharacterControllerComponent& comp, const PhysicsCharacterSettings& settings) noexcept
            {
                comp._acceptedShape = settings;
                comp._hasAcceptedShape = true;
            }
            [[nodiscard]] static PhysicsCharacter* character(const CharacterControllerComponent& comp) noexcept
            {
                return comp._character.get();
            }
            static void character(CharacterControllerComponent& comp, PhysicsCharacter* character)
            {
                comp._character.reset(character);
            }
            friend class Divide::SceneGraph;
            friend class Divide::PhysicsCharacter;
            friend class Divide::CharacterControllerSystem;
        };

    private:
        PhysicsCharacterSettings _settings{};
        /// Last shape and size the world accepted; kept while the character is destroyed with an inactive scene
        PhysicsCharacterSettings _acceptedShape{};
        bool _hasAcceptedShape = false;
        float3 _velocity = VECTOR3_ZERO;
        float3 _groundNormal = VECTOR3_ZERO;
        float3 _groundVelocity = VECTOR3_ZERO;
        PhysicsCharacter_uptr _character;
        F32 _submergedFraction = 0.f;
        CharacterGroundState _groundState = CharacterGroundState::IN_AIR;
        bool _shapeChangeRejected = false;
END_COMPONENT(CharacterController)

} // namespace Divide

#endif //DVD_CHARACTER_CONTROLLER_COMPONENT_H_
