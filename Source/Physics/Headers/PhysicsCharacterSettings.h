// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_PHYSICS_CHARACTER_SETTINGS_H_
#define DVD_PHYSICS_CHARACTER_SETTINGS_H_

namespace Divide
{

enum class CharacterShape : U8
{
    CAPSULE = 0,
    CYLINDER,
    BOX,
    COUNT
};

/// Matches Jolt's CharacterBase::EGroundState
enum class CharacterGroundState : U8
{
    ON_GROUND = 0,
    ON_STEEP_GROUND,
    NOT_SUPPORTED,
    IN_AIR,
    COUNT
};

/// Backend-agnostic character controller tuning, owned by CharacterControllerComponent and edited through its editor fields
struct PhysicsCharacterSettings
{
    F32 _radius = Config::Physics::DEFAULT_CHARACTER_RADIUS;
    F32 _height = Config::Physics::DEFAULT_CHARACTER_HEIGHT;
    F32 _maxSlopeDegrees = Config::Physics::DEFAULT_CHARACTER_MAX_SLOPE_DEGREES;
    F32 _stepHeight = Config::Physics::DEFAULT_CHARACTER_STEP_HEIGHT;
    F32 _floorStickDistance = Config::Physics::DEFAULT_CHARACTER_FLOOR_STICK_DISTANCE;
    F32 _gravityScale = Config::Physics::DEFAULT_CHARACTER_GRAVITY_SCALE;
    F32 _mass = Config::Physics::DEFAULT_CHARACTER_MASS;
    F32 _pushStrength = Config::Physics::DEFAULT_CHARACTER_PUSH_STRENGTH;
    CharacterShape _shape = CharacterShape::CAPSULE;
    bool _slideOnSteep = true;

    bool operator==(const PhysicsCharacterSettings& other) const = default;
};

/// Clamps every value into its Config::Physics range, replaces non-finite values with defaults, an unknown shape with a
/// capsule, and raises a capsule's height to twice its radius. Returns true when anything was corrected. Does not log.
[[nodiscard]] bool SanitizePhysicsCharacterSettings(PhysicsCharacterSettings& settings) noexcept;

[[nodiscard]] const char* CharacterShapeName(CharacterShape shape) noexcept;
[[nodiscard]] const char* CharacterGroundStateName(CharacterGroundState state) noexcept;

} // namespace Divide

#endif //DVD_PHYSICS_CHARACTER_SETTINGS_H_
