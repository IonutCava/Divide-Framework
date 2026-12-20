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
        F32  density = 0.02f;
        F32  anisotropy = 0.6f;
        F32  intensity = 1.f;
        U8   resolutionScale = 2u;
        U8   sampleCount = 16u;
        bool useSceneFog = false;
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
            .density = std::max(config.density, 0.f),
            .anisotropy = CLAMPED(config.anisotropy, -MAX_ANISOTROPY, MAX_ANISOTROPY),
            .intensity = std::max(config.intensity, 0.f),
            .resolutionScale = SanitiseResolutionScale(config.resolutionScale),
            .sampleCount = CLAMPED(config.sampleCount, MIN_SAMPLE_COUNT, MAX_SAMPLE_COUNT),
            .useSceneFog = config.useSceneFog,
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

    /// What the march passes through: a uniform standalone density, or the scene's height fog (x = falloff, y = scatter)
    struct Medium
    {
        float2 _sceneFog          = VECTOR2_ZERO;
        F32    _standaloneDensity = 0.f;

        bool operator==( const Medium& other ) const = default;
    };

    /// The scene's fog is the medium when the global setting or the scene asks for it. That mode never falls back to
    /// the standalone density, so with fog disabled (or no scene: pass a zero sceneFog) there is no medium.
    [[nodiscard]] inline Medium ResolveMedium( const Settings& settings,
                                               const bool      sceneFogScattersLight,
                                               const bool      fogEnabled,
                                               const float2    sceneFog ) noexcept
    {
        if ( !settings.useSceneFog && !sceneFogScattersLight )
        {
            return Medium{ ._standaloneDensity = settings.density };
        }

        return Medium{ ._sceneFog = fogEnabled ? sceneFog : VECTOR2_ZERO };
    }

    /// Atomic measurements shared by shadow recording, PostFX and smoke runs.
    struct Counters
    {
        std::atomic<U64> marchedFrames{ 0u };
        /// Frames the operator ran but had nothing to march (no shadows or no scattering light)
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
