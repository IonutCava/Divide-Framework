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

/// The backend's own record of the contacts of a character. It names bodies of one physics world, so it is only ever used by
/// the world that wrote it.
struct PhysicsCharacterContacts
{
    std::array<Byte, Config::Physics::CHARACTER_STATE_CONTACT_BYTES> _bytes{};
    /// The physics world that wrote the bytes: a random number, so another process never shares it
    U64 _worldID = 0u;
    /// How the backend arranged the bytes
    U64 _layout = 0u;
    /// Over the used bytes
    U64 _checksum = 0u;
    U32 _byteCount = 0u;
};

/// Everything the next step of a character depends on, besides the world around it, its node's rotation and its ignored nodes.
/// A plain value: copy it freely.
struct PhysicsCharacterState
{
    /// Without them, or when they are damaged or from another physics world, a restore searches for the contacts again. The next
    /// step may then differ slightly against steep ground.
    PhysicsCharacterContacts _contacts{};
    /// World position of the feet
    float3 _position = VECTOR3_ZERO;
    /// See CharacterControllerComponent::velocity
    float3 _velocity = VECTOR3_ZERO;
    float3 _groundNormal = VECTOR3_ZERO;
    /// See CharacterControllerComponent::settings
    PhysicsCharacterSettings _settings{};
    /// See CharacterControllerComponent::appliedSettings. Its shape differs from _settings while a resize is blocked.
    PhysicsCharacterSettings _appliedSettings{};
    CharacterGroundState _groundState = CharacterGroundState::IN_AIR;

    /// Whether it carries contacts. Restoring it in the physics world that saved it then continues exactly as the character
    /// would have.
    [[nodiscard]] bool isExact() const noexcept { return _contacts._byteCount > 0u; }
    /// Drops what only this process can use. Call it before a state leaves the process, and on every state that arrives from
    /// outside: contacts from another machine must never be restored.
    void makePortable() noexcept { _contacts = {}; }
};

static_assert(std::is_trivially_copyable_v<PhysicsCharacterState>);

} // namespace Divide

#endif //DVD_PHYSICS_CHARACTER_STATE_H_
