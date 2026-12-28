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

namespace Attorney
{
    class CharacterControllerTestAccess;
}

/// Moves its node by collision sweeps. The engine moves and collides; game code owns movement policy and writes velocity()
/// from the fixed simulation step. By default the physics step moves the character. A game that needs the result at once,
/// or that replays ticks, sets stepMode to ON_DEMAND and calls step itself. Everything here belongs to the game thread.
/// step, applySettings, saveState and restoreState must not run inside the physics step.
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
        /// Applied, sanitized, at the next frame start, or at the start of the next step() when stepped on demand
        void settings(const PhysicsCharacterSettings& value) noexcept { _settings = value; }
        /// The settings in effect: the shape the world last accepted, or the requested settings before the first sync.
        /// Lags settings() until they are applied, and keeps the previous shape while a resize is rejected.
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

        [[nodiscard]] CharacterStepMode stepMode() const noexcept { return _stepMode; }
        void stepMode(const CharacterStepMode value) noexcept { _stepMode = value; }

        /// Moves an ON_DEMAND character by one tick: applies settings(), follows a moved node, sweeps with velocity() and writes
        /// the result into the node and this component. Other bodies stay where the last physics step left them, but the ones
        /// it pushes receive their impulse again on every call, replays included. simulatedStepUS is already scaled, see
        /// PXDevice::simulatedTickUS. Returns false, moving nothing, without a character, for a zero step or in PHYSICS_STEP mode.
        bool step(U64 simulatedStepUS);
        /// Applies settings() now, in either mode, instead of waiting. Returns false without a character or while there is no
        /// room for the requested shape.
        bool applySettings();

        /// Returns false, leaving stateOut alone, without a character. A character touching too many surfaces at once is saved
        /// without its contacts, see PhysicsCharacterState::isExact.
        [[nodiscard]] bool saveState(PhysicsCharacterState& stateOut) const;
        /// Puts the character and its node back without checking for room. The node keeps its own rotation. Contacts it cannot
        /// trust are searched for again. Returns false, changing nothing, without a character, for a non-finite vector or for an
        /// unknown ground state. Call PhysicsCharacterState::makePortable on a state that came from another machine.
        [[nodiscard]] bool restoreState(const PhysicsCharacterState& state);

        /// Whether ray queries and other bodies can hit the character. A change takes effect at the next frame start, where it
        /// creates the character again without its ground state and contacts, so do not change it between saving and replaying.
        [[nodiscard]] bool innerBody() const noexcept { return _innerBody; }
        void innerBody(const bool value) noexcept { _innerBody = value; }

        /// Scene nodes whose colliders and characters this character passes through from the next step on
        [[nodiscard]] std::span<const I64> ignoredNodes() const noexcept { return { _ignoredNodes.data(), _ignoredNodeCount }; }
        /// Replaces the list. Returns false, changing nothing, for more than Config::Physics::MAX_CHARACTER_IGNORED_NODES.
        [[nodiscard]] bool ignoredNodes(std::span<const I64> nodeGUIDs) noexcept;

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
            friend class Divide::Attorney::CharacterControllerTestAccess;
        };

    private:
        std::array<I64, Config::Physics::MAX_CHARACTER_IGNORED_NODES> _ignoredNodes{};
        PhysicsCharacterSettings _settings{};
        /// Last shape and size the world accepted; kept while the character is destroyed with an inactive scene
        PhysicsCharacterSettings _acceptedShape{};
        float3 _velocity = VECTOR3_ZERO;
        float3 _groundNormal = VECTOR3_ZERO;
        float3 _groundVelocity = VECTOR3_ZERO;
        PhysicsCharacter_uptr _character;
        F32 _submergedFraction = 0.f;
        CharacterGroundState _groundState = CharacterGroundState::IN_AIR;
        CharacterStepMode _stepMode = CharacterStepMode::PHYSICS_STEP;
        U8 _ignoredNodeCount = 0u;
        bool _innerBody = true;
        bool _hasAcceptedShape = false;
        bool _shapeChangeRejected = false;
END_COMPONENT(CharacterController)

} // namespace Divide

#endif //DVD_CHARACTER_CONTROLLER_COMPONENT_H_
