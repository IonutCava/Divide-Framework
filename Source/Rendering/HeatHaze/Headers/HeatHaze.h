/*
   Copyright (c) 2026 DIVIDE-Studio
   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_HEAT_HAZE_H_
#define DVD_HEAT_HAZE_H_

namespace Divide
{
    struct CameraSnapshot;
}

/// Volumes of shimmering air. HeatHazeSystem gathers them from the scene's nodes and HeatHazePreRenderOperator bends the
/// picture behind them.
namespace Divide::HeatHaze
{
    enum class Shape : U8
    {
        BOX = 0u,
        SPHERE,
        COUNT
    };

    namespace Names
    {
        constexpr const char* shape[] = { "Box", "Sphere", "None" };
    }
    static_assert( std::size( Names::shape ) == to_base( Shape::COUNT ) + 1u, "Heat haze shape names out of sync!" );

    /// One placed volume. The shimmer rises along the orientation's Y axis.
    struct Volume
    {
        quatf  _orientation;
        float3 _centre{ 0.f, 0.f, 0.f };
        float3 _halfExtents{ 0.5f, 0.5f, 0.5f }; ///< metres
        F32    _strength{ 0.f };                 ///< largest sideways shift of the background in metres, as seen at the volume
        F32    _speed{ 0.f };                    ///< metres per second
        F32    _rippleSize{ 1.f };               ///< metres
        F32    _edgeSoftness{ 1.f };             ///< faded part of the way from the surface to the centre
        Shape  _shape{ Shape::BOX };
    };

    /// A volume as heatHaze.glsl reads it. Positions are relative to the camera.
    struct VolumeGPU
    {
        std::array<float4, 3> _cameraToVolume{}; ///< xyz = box axis divided by the half extent, w = translation
        float4 _halfExtentsAndShape{};
        float4 _params{};                        ///< x = strength, y = speed, z = 1 / ripple size, w = edge softness
    };
    constexpr size_t VOLUME_VEC4_COUNT = sizeof( VolumeGPU ) / sizeof( float4 );
    static_assert( VOLUME_VEC4_COUNT == 5u && sizeof( VolumeGPU ) % sizeof( float4 ) == 0u );

    using VisibleVolumes = std::array<VolumeGPU, Config::HeatHaze::MAX_VISIBLE_VOLUMES>;

    /// Fills volumesOut with the nearest volumes that visibly bend something in this view and returns their count.
    /// A volume fades out before its shift gets too small to see.
    [[nodiscard]] size_t CollectVisible( std::span<const Volume> volumes,
                                         const CameraSnapshot& camera,
                                         U16 viewportHeight,
                                         VisibleVolumes& volumesOut );

    /// Smoke run measurements
    struct Counters
    {
        std::atomic<U64> drawnFrames{ 0u };
        std::atomic<U64> skippedFrames{ 0u }; ///< the effect was on but no volume was in view
        std::atomic<U32> peakVolumes{ 0u };
    };

    [[nodiscard]] Counters& GetCounters() noexcept;

} // namespace Divide::HeatHaze

#endif //DVD_HEAT_HAZE_H_
