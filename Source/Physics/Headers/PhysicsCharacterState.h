// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_CHARACTER_STATE_H_
#define DVD_PHYSICS_CHARACTER_STATE_H_

#include "PhysicsCharacterSettings.h"

namespace Divide
{

/// Who advances a character
enum class CharacterStepMode : U8
{
    /// The physics step moves it, and settings edits apply at frame start
    PHYSICS_STEP = 0,
    /// Only CharacterControllerComponent::step moves it, and settings edits apply at the start of that step
    ON_DEMAND,
    COUNT
};

/// Everything the next step of a character depends on, besides the world around it, its node's rotation and its ignored nodes.
/// A plain value: copy it freely.
struct PhysicsCharacterState
{
    /// World position of the feet
    float3 _position = VECTOR3_ZERO;
    /// See CharacterControllerComponent::velocity
    float3 _velocity = VECTOR3_ZERO;
    float3 _groundNormal = VECTOR3_ZERO;
    /// See CharacterControllerComponent::settings
    PhysicsCharacterSettings _settings{};
    /// See CharacterControllerComponent::appliedSettings. Its shape differs from _settings while a resize is blocked.
    PhysicsCharacterSettings _appliedSettings{};
    /// The backend's own record of the ground and contacts. It names bodies of this process's physics world, so it means
    /// nothing in another process: send the other fields instead and leave _contactByteCount at zero.
    std::array<Byte, Config::Physics::CHARACTER_STATE_CONTACT_BYTES> _contactBytes{};
    /// Zero makes a restore search for the contacts again, which may differ slightly against steep ground
    U32 _contactByteCount = 0u;
    CharacterGroundState _groundState = CharacterGroundState::IN_AIR;

    /// Restoring this state continues exactly as the saved character would have
    [[nodiscard]] bool isExact() const noexcept { return _contactByteCount > 0u; }
};

static_assert(std::is_trivially_copyable_v<PhysicsCharacterState>);

} // namespace Divide

#endif //DVD_PHYSICS_CHARACTER_STATE_H_
