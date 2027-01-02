/*
   Copyright (c) 2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_VOLUMETRIC_SCATTERING_H_
#define DVD_VOLUMETRIC_SCATTERING_H_

#include "Core/Headers/Configuration.h"

namespace Divide::VolumetricScattering
{
    constexpr U8  MIN_SAMPLE_COUNT = 4u;
    constexpr U8  MAX_SAMPLE_COUNT = 64u;
    constexpr F32 MAX_ANISOTROPY = 0.95f;
    constexpr F32 MIN_MAX_DISTANCE = 1.f;

    struct Settings
    {
        F32  maxDistance = 60.f;
        F32  anisotropy = 0.6f;
        F32  intensity = 1.f;
        U8   resolutionScale = 2u;
        U8   sampleCount = 16u;
        bool temporal = true;
    };

    /// Supported scales are 1 (full), 2 (half) and 4 (quarter) resolution.
    [[nodiscard]] constexpr U8 SanitiseResolutionScale(const U8 scale) noexcept
    {
        return scale <= 1u ? 1u : scale <= 2u ? 2u : 4u;
    }

    [[nodiscard]] inline Settings Sanitise(const Configuration::Rendering::PostFX::VolumetricScattering& config) noexcept
    {
        return Settings
        {
            .maxDistance = std::max(config.maxDistance, MIN_MAX_DISTANCE),
            .anisotropy = CLAMPED(config.anisotropy, -MAX_ANISOTROPY, MAX_ANISOTROPY),
            .intensity = std::max(config.intensity, 0.f),
            .resolutionScale = SanitiseResolutionScale(config.resolutionScale),
            .sampleCount = CLAMPED(config.sampleCount, MIN_SAMPLE_COUNT, MAX_SAMPLE_COUNT),
            .temporal = config.temporal
        };
    }

    [[nodiscard]] inline vec2<U16> ScatterResolution(const vec2<U16>& fullResolution, const U8 resolutionScale) noexcept
    {
        const U16 scale = SanitiseResolutionScale(resolutionScale);
        return { std::max<U16>(1u, to_U16((fullResolution.width + scale - 1u) / scale)),
                 std::max<U16>(1u, to_U16((fullResolution.height + scale - 1u) / scale)) };
    }

    /// xyz = radiance scattered towards the camera before the phase function; w = 1 when the light contributes.
    /// A zero entry tells the shader to skip that shadow slot.
    [[nodiscard]] inline float4 LightScattering(const bool scatters, const FColour3& colour, const F32 lightIntensity, const F32 volumetricIntensity) noexcept
    {
        const F32 scale = lightIntensity * volumetricIntensity;
        if (!scatters || scale <= 0.f || colour.maxComponent() <= 0.f)
        {
            return VECTOR4_ZERO;
        }

        return { colour * scale, 1.f };
    }

    /// The march runs only through a scene fog that ApplyFog also draws: both the falloff (x) and the scatter (y) must
    /// be positive. Without one there is no medium and nothing to scatter.
    [[nodiscard]] inline bool FogIsMedium( const float2 sceneFog ) noexcept
    {
        return sceneFog.x > 0.f && sceneFog.y > 0.f;
    }

    /// Sunlight scattered by the scene fog past the end of the march. The fog shader adds it.
    struct DistantGlow
    {
        FColour3 radiance{ 0.f, 0.f, 0.f }; ///< Before the phase function
        F32      startDistance = 0.f;       ///< Where the march ends, or 0 without a march
        F32      anisotropy    = 0.f;
    };

    /// marchedScale is the light's volumetric intensity, or nothing if the march skips the light.
    /// A strength of 1 goes on as bright as the march was.
    [[nodiscard]] inline DistantGlow ComputeDistantGlow( const Settings& settings, const FColour3& lightRadiance, const std::optional<F32> marchedScale, const F32 strength ) noexcept
    {
        const F32 scale = marchedScale.has_value() ? *marchedScale * settings.intensity : 1.f;
        return DistantGlow
        {
            .radiance      = lightRadiance * std::max( scale * strength, 0.f ),
            .startDistance = marchedScale.has_value() ? settings.maxDistance : 0.f,
            .anisotropy    = settings.anisotropy
        };
    }

    /// Atomic measurements shared by shadow recording, PostFX and smoke runs.
    struct Counters
    {
        std::atomic<U64> marchedFrames{ 0u };
        /// Frames the operator ran but had nothing to march (no shadows, no scattering light or no scene fog)
        std::atomic<U64> skippedFrames{ 0u };
        /// Temporal history discarded: first frame, resize, player switch, missed frames or settings change
        std::atomic<U64> historyResets{ 0u };
        std::atomic<U32> marchWidth{ 0u };
        std::atomic<U32> marchHeight{ 0u };
        /// Directional and spot contributors in the latest shadow upload, even with PostFX disabled.
        /// PostFX records before that upload, so it gates on LightPool::HasVolumetricScatterCandidate instead.
        std::atomic<U32> lightCount{ 0u };
    };

    [[nodiscard]] inline Counters& GetCounters() noexcept
    {
        static Counters s_counters;
        return s_counters;
    }

} // namespace Divide::VolumetricScattering

#endif //DVD_VOLUMETRIC_SCATTERING_H_
