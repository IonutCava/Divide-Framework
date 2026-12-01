// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsSceneSettings.h"

#include <cerrno>
#include <cmath>
#include <cstdlib>

namespace Divide
{
    namespace
    {
        U32 ClampCount(const char* settingName, const I64 value, const U32 minValue, const U32 maxValue)
        {
            if (value < to_I64(minValue) || value > to_I64(maxValue))
            {
                const U32 clamped = value < to_I64(minValue) ? minValue : maxValue;
                Console::warnfn("PhysicsSceneSettings: {} [ {} ] is outside [ {}, {} ]; using [ {} ]", settingName, value, minValue, maxValue, clamped);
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

        U32 ReadCount(const boost::property_tree::ptree& tree, const char* path, const char* name, const U32 defaultValue, const U32 minValue, const U32 maxValue)
        {
            const auto text = tree.get_optional<std::string>(path);
            if (!text)
            {
                return defaultValue;
            }

            I64 value = 0;
            if (!ParseInteger(*text, value))
            {
                Console::warnfn("PhysicsSceneSettings: {} [ '{}' ] is not an integer; using [ {} ]", name, *text, defaultValue);
                return defaultValue;
            }
            return ClampCount(name, value, minValue, maxValue);
        }

        bool ReadGravityComponent(const boost::property_tree::ptree& tree, const char* path, F32& valueInOut)
        {
            const auto text = tree.get_optional<std::string>(path);
            if (!text)
            {
                return true;
            }
            return ParseFloat(*text, valueInOut);
        }
    }

    PhysicsSceneSettings SanitizePhysicsSceneSettings(const PhysicsSceneSettings& settings)
    {
        PhysicsSceneSettings result = settings;

        if (!std::isfinite(result._gravity.x) || !std::isfinite(result._gravity.y) || !std::isfinite(result._gravity.z))
        {
            Console::warnfn("PhysicsSceneSettings: gravity is not finite; using the default");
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

    PhysicsSceneSettings LoadPhysicsSceneSettings(const boost::property_tree::ptree& sceneTree)
    {
        PhysicsSceneSettings result{};

        float3 gravity = result._gravity;
        const bool gravityValid = ReadGravityComponent(sceneTree, "physics.gravity.<xmlattr>.x", gravity.x) &&
                                  ReadGravityComponent(sceneTree, "physics.gravity.<xmlattr>.y", gravity.y) &&
                                  ReadGravityComponent(sceneTree, "physics.gravity.<xmlattr>.z", gravity.z);
        if (gravityValid)
        {
            result._gravity = gravity;
        }
        else
        {
            Console::warnfn("PhysicsSceneSettings: gravity has a malformed component; using the default");
        }

        result._collisionStepsPerSecond = ReadCount(sceneTree, "physics.collisionStepsPerSecond", "collisionStepsPerSecond",
                                                    result._collisionStepsPerSecond,
                                                    Config::Physics::MIN_COLLISION_STEPS_PER_SECOND, Config::Physics::MAX_COLLISION_STEPS_PER_SECOND);
        result._velocitySteps = ReadCount(sceneTree, "physics.velocitySteps", "velocitySteps", result._velocitySteps,
                                          Config::Physics::MIN_VELOCITY_STEPS, Config::Physics::MAX_VELOCITY_STEPS);
        result._positionSteps = ReadCount(sceneTree, "physics.positionSteps", "positionSteps", result._positionSteps,
                                          Config::Physics::MIN_POSITION_STEPS, Config::Physics::MAX_POSITION_STEPS);

        return SanitizePhysicsSceneSettings(result);
    }

    void SavePhysicsSceneSettings(boost::property_tree::ptree& sceneTree, const PhysicsSceneSettings& settings)
    {
        const PhysicsSceneSettings sanitized = SanitizePhysicsSceneSettings(settings);
        sceneTree.put("physics.gravity.<xmlattr>.x", sanitized._gravity.x);
        sceneTree.put("physics.gravity.<xmlattr>.y", sanitized._gravity.y);
        sceneTree.put("physics.gravity.<xmlattr>.z", sanitized._gravity.z);
        sceneTree.put("physics.collisionStepsPerSecond", sanitized._collisionStepsPerSecond);
        sceneTree.put("physics.velocitySteps", sanitized._velocitySteps);
        sceneTree.put("physics.positionSteps", sanitized._positionSteps);
    }
}
