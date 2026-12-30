/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once

#include "LightingFrame.h"
#include "Core/Math/Headers/MathVectors.h"
#include "Platform/Video/Headers/RenderAPIEnums.h"

namespace Divide
{
    class ShaderBuffer;

    struct LightDataBinding
    {
        ShaderBuffer* _lights = nullptr;
        ShaderBuffer* _scene = nullptr;
        /// This view's visible decal slots for the decal cull; null when the view receives no decals
        ShaderBuffer* _decals = nullptr;
        U32 _decalCount = 0u;
    };

    template<typename Count, typename Capacity>
    [[nodiscard]] constexpr bool TryReserveLightUploadSlot(Count& count, const Capacity capacity) noexcept
    {
        if (count >= capacity)
        {
            return false;
        }
        ++count;
        return true;
    }

    template<typename Count>
    [[nodiscard]] constexpr bool ShouldUploadLightData(const Count count) noexcept
    {
        return count > 0;
    }

    template<typename Lights>
    [[nodiscard]] FColour3 SceneAmbientColour( const Lights& uploadedLights, const LightingFrame& frame ) noexcept
    {
        // Directional lights precede all local lights, whose order depends on the eye.
        if ( uploadedLights.empty() || uploadedLights.front()->getLightType() != LightType::DIRECTIONAL )
        {
            return FColour3{ 0.f };
        }
        const auto* light = uploadedLights.front();
        return 0.05f * frame.ambientScale( light->getGUID() ) * light->getDiffuseColour();
    }

    /// The directional light that is marched and that owns the screen-space shadow mask: the first that lights the scene and
    /// casts shadows, or nullptr
    template<typename Lights, typename ContributionOf>
    [[nodiscard]] auto FindScreenSpaceShadowLight(const Lights& directionalLights, const bool directionalLightsEnabled, ContributionOf&& contributionOf)
        -> typename Lights::value_type
    {
        if (!directionalLightsEnabled)
        {
            return nullptr;
        }
        for (const auto light : directionalLights)
        {
            if (light->enabled() && light->castsShadows() && light->range() > 0.f)
            {
                const auto output = contributionOf(*light);
                if (output._visible && output._intensity > EPSILON_F32)
                {
                    return light;
                }
            }
        }
        return nullptr;
    }

    template<typename Properties, typename Lights>
    [[nodiscard]] bool PatchLightShadowIndices(Properties& properties, const Lights& lights) noexcept
    {
        DIVIDE_ASSERT(properties.size() == lights.size());
        bool anyShadowCaster = false;
        for (size_t i = 0u; i < properties.size(); ++i)
        {
            const auto* light = lights[i];
            const auto shadowIndex = light->castsShadows() ? light->shadowPropertyIndex() : -1;
            properties[i]._options.y = shadowIndex;
            anyShadowCaster = anyShadowCaster || shadowIndex != -1;
        }
        return anyShadowCaster;
    }
}
