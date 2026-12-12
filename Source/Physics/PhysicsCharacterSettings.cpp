// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsCharacterSettings.h"

namespace Divide
{
    namespace
    {
        constexpr const char* g_characterShapeNames[] =
        {
            "Capsule",
            "Cylinder",
            "Box"
        };
        static_assert(std::size(g_characterShapeNames) == to_base(CharacterShape::COUNT), "Every CharacterShape needs a name");

        constexpr const char* g_characterGroundStateNames[] =
        {
            "On ground",
            "On steep ground",
            "Not supported",
            "In air"
        };
        static_assert(std::size(g_characterGroundStateNames) == to_base(CharacterGroundState::COUNT), "Every CharacterGroundState needs a name");

        bool SanitizeRanged(F32& value, const F32 defaultValue, const F32 minValue, const F32 maxValue) noexcept
        {
            if (!std::isfinite(value))
            {
                value = defaultValue;
                return true;
            }
            const F32 clamped = std::clamp(value, minValue, maxValue);
            const bool changed = clamped != value;
            value = clamped;
            return changed;
        }
    }

    bool SanitizePhysicsCharacterSettings(PhysicsCharacterSettings& settings) noexcept
    {
        using namespace Config::Physics;

        bool changed = false;
        if (to_base(settings._shape) >= to_base(CharacterShape::COUNT))
        {
            settings._shape = CharacterShape::CAPSULE;
            changed = true;
        }

        changed = SanitizeRanged(settings._radius, DEFAULT_CHARACTER_RADIUS, MIN_CHARACTER_RADIUS, MAX_CHARACTER_RADIUS) || changed;
        changed = SanitizeRanged(settings._height, DEFAULT_CHARACTER_HEIGHT, MIN_CHARACTER_HEIGHT, MAX_CHARACTER_HEIGHT) || changed;
        if (settings._shape == CharacterShape::CAPSULE && settings._height < 2.f * settings._radius)
        {
            settings._height = 2.f * settings._radius;
            changed = true;
        }
        changed = SanitizeRanged(settings._maxSlopeDegrees, DEFAULT_CHARACTER_MAX_SLOPE_DEGREES, 0.f, MAX_CHARACTER_MAX_SLOPE_DEGREES) || changed;
        changed = SanitizeRanged(settings._stepHeight, DEFAULT_CHARACTER_STEP_HEIGHT, 0.f, MAX_CHARACTER_STEP_HEIGHT) || changed;
        changed = SanitizeRanged(settings._floorStickDistance, DEFAULT_CHARACTER_FLOOR_STICK_DISTANCE, 0.f, MAX_CHARACTER_FLOOR_STICK_DISTANCE) || changed;
        changed = SanitizeRanged(settings._gravityScale, DEFAULT_CHARACTER_GRAVITY_SCALE, 0.f, MAX_CHARACTER_GRAVITY_SCALE) || changed;
        changed = SanitizeRanged(settings._mass, DEFAULT_CHARACTER_MASS, MIN_CHARACTER_MASS, MAX_CHARACTER_MASS) || changed;
        changed = SanitizeRanged(settings._pushStrength, DEFAULT_CHARACTER_PUSH_STRENGTH, 0.f, MAX_CHARACTER_PUSH_STRENGTH) || changed;
        return changed;
    }

    const char* CharacterShapeName(const CharacterShape shape) noexcept
    {
        return to_base(shape) < to_base(CharacterShape::COUNT) ? g_characterShapeNames[to_base(shape)] : "Invalid";
    }

    const char* CharacterGroundStateName(const CharacterGroundState state) noexcept
    {
        return to_base(state) < to_base(CharacterGroundState::COUNT) ? g_characterGroundStateNames[to_base(state)] : "Invalid";
    }
}
