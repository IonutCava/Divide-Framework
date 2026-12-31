// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsSceneSettings.h"
#include "Utility/Headers/XMLNode.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        U32 ClampCount(const char* settingName, const I64 value, const U32 minValue, const U32 maxValue)
        {
            if (value < to_I64(minValue) || value > to_I64(maxValue))
            {
                const U32 clamped = value < to_I64(minValue) ? minValue : maxValue;
                Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSSCENESETTINGS_OUTSIDE_USING" ), settingName, value, minValue, maxValue, clamped);
                return clamped;
            }
            return to_U32(value);
        }

        bool OnlySpaceLeft(const char* end) noexcept
        {
            while (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')
            {
                ++end;
            }
            return *end == '\0';
        }

        /// Signed so a negative value clamps to the minimum instead of wrapping
        bool ParseInteger(const std::string& text, I64& valueOut)
        {
            const char* begin = text.c_str();
            char* end = nullptr;
            errno = 0;
            const long long value = std::strtoll(begin, &end, 10);
            if (end == begin || !OnlySpaceLeft(end))
            {
                return false;
            }
            // ERANGE saturates the value, which the caller then clamps
            valueOut = to_I64(value);
            return true;
        }

        bool ParseFloat(const std::string& text, F32& valueOut)
        {
            const char* begin = text.c_str();
            char* end = nullptr;
            const F32 value = std::strtof(begin, &end);
            if (end == begin || !OnlySpaceLeft(end))
            {
                return false;
            }
            valueOut = value;
            return true;
        }

        U32 ReadCount(const XML::Node& physics, const char* name, const U32 defaultValue, const U32 minValue, const U32 maxValue)
        {
            const XML::Node setting = physics.child(name);
            if (!setting)
            {
                return defaultValue;
            }

            const std::string text{ setting.text() };
            I64 value = 0;
            if (!ParseInteger(text, value))
            {
                Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSSCENESETTINGS_NOT_INTEGER_USING" ), name, text, defaultValue);
                return defaultValue;
            }
            return ClampCount(name, value, minValue, maxValue);
        }

        bool ReadGravityComponent(const XML::Node& gravity, const char* axis, F32& valueInOut)
        {
            const std::optional<std::string_view> text = gravity.attribute(axis);
            if (!text)
            {
                return true;
            }
            return ParseFloat(std::string{ *text }, valueInOut);
        }
    }

    PhysicsSceneSettings SanitizePhysicsSceneSettings(const PhysicsSceneSettings& settings)
    {
        PhysicsSceneSettings result = settings;

        if (!std::isfinite(result._gravity.x) || !std::isfinite(result._gravity.y) || !std::isfinite(result._gravity.z))
        {
            Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSSCENESETTINGS_GRAVITY_NOT_FINITE_USING_DEFAU" ));
            result._gravity = DEFAULT_GRAVITY;
        }

        result._collisionStepsPerSecond = ClampCount("collisionStepsPerSecond", to_I64(settings._collisionStepsPerSecond),
                                                     Config::Physics::MIN_COLLISION_STEPS_PER_SECOND, Config::Physics::MAX_COLLISION_STEPS_PER_SECOND);
        result._velocitySteps = ClampCount("velocitySteps", to_I64(settings._velocitySteps),
                                           Config::Physics::MIN_VELOCITY_STEPS, Config::Physics::MAX_VELOCITY_STEPS);
        result._positionSteps = ClampCount("positionSteps", to_I64(settings._positionSteps),
                                           Config::Physics::MIN_POSITION_STEPS, Config::Physics::MAX_POSITION_STEPS);
        return result;
    }

    PhysicsSceneSettings LoadPhysicsSceneSettings(const XML::Node& sceneTree)
    {
        PhysicsSceneSettings result{};

        const XML::Node physics = sceneTree.child("physics");
        const XML::Node gravityNode = physics.child("gravity");
        float3 gravity = result._gravity;
        const bool gravityValid = ReadGravityComponent(gravityNode, "x", gravity.x) &&
                                  ReadGravityComponent(gravityNode, "y", gravity.y) &&
                                  ReadGravityComponent(gravityNode, "z", gravity.z);
        if (gravityValid)
        {
            result._gravity = gravity;
        }
        else
        {
            Console::warnfn(LOCALE_STR( "WARN_PHYSICS_PHYSICSSCENESETTINGS_GRAVITY_HAS_MALFORMED_COMPONEN" ));
        }

        result._collisionStepsPerSecond = ReadCount(physics, "collisionStepsPerSecond",
                                                    result._collisionStepsPerSecond,
                                                    Config::Physics::MIN_COLLISION_STEPS_PER_SECOND, Config::Physics::MAX_COLLISION_STEPS_PER_SECOND);
        result._velocitySteps = ReadCount(physics, "velocitySteps", result._velocitySteps,
                                          Config::Physics::MIN_VELOCITY_STEPS, Config::Physics::MAX_VELOCITY_STEPS);
        result._positionSteps = ReadCount(physics, "positionSteps", result._positionSteps,
                                          Config::Physics::MIN_POSITION_STEPS, Config::Physics::MAX_POSITION_STEPS);

        return SanitizePhysicsSceneSettings(result);
    }

    void SavePhysicsSceneSettings(const XML::Node& sceneTree, const PhysicsSceneSettings& settings)
    {
        const PhysicsSceneSettings sanitized = SanitizePhysicsSceneSettings(settings);
        const XML::Node physics = sceneTree.ensureChild("physics");
        const XML::Node gravity = physics.ensureChild("gravity");
        gravity.setAttribute("x", sanitized._gravity.x);
        gravity.setAttribute("y", sanitized._gravity.y);
        gravity.setAttribute("z", sanitized._gravity.z);
        physics.ensureChild("collisionStepsPerSecond").setValue(sanitized._collisionStepsPerSecond);
        physics.ensureChild("velocitySteps").setValue(sanitized._velocitySteps);
        physics.ensureChild("positionSteps").setValue(sanitized._positionSteps);
    }
}
