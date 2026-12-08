// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsFluidSettings.h"

namespace Divide
{
    namespace
    {
        bool SanitizeRanged(F32& value, const F32 defaultValue, const F32 maxValue) noexcept
        {
            if (!std::isfinite(value))
            {
                value = defaultValue;
                return true;
            }
            const F32 clamped = std::clamp(value, 0.f, maxValue);
            const bool changed = clamped != value;
            value = clamped;
            return changed;
        }

        bool SanitizeFlowComponent(F32& value) noexcept
        {
            if (std::isfinite(value))
            {
                return false;
            }
            value = 0.f;
            return true;
        }
    }

    bool SanitizePhysicsFluidSettings(PhysicsFluidSettings& settings) noexcept
    {
        using namespace Config::Physics;

        bool changed = SanitizeRanged(settings._buoyancy, DEFAULT_FLUID_BUOYANCY, MAX_FLUID_BUOYANCY);
        changed = SanitizeRanged(settings._linearDrag, DEFAULT_FLUID_LINEAR_DRAG, MAX_FLUID_DRAG) || changed;
        changed = SanitizeRanged(settings._angularDrag, DEFAULT_FLUID_ANGULAR_DRAG, MAX_FLUID_DRAG) || changed;
        changed = SanitizeFlowComponent(settings._flowVelocity.x) || changed;
        changed = SanitizeFlowComponent(settings._flowVelocity.y) || changed;
        changed = SanitizeFlowComponent(settings._flowVelocity.z) || changed;
        return changed;
    }
}
