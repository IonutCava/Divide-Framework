// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_LIGHTING_VOLUME_H_
#define DVD_LIGHTING_VOLUME_H_

#include "Core/Math/BoundingVolumes/Headers/OBB.h"

namespace Divide
{
    struct Configuration;
    class EditorComponent;
    struct TransformValues;

    /// The authored part of a lighting volume. Setters validate and return true if the value changed.
    class LightingVolumeSettings
    {
    public:
        using Changed = std::function<void()>;

        static void RegisterFields( EditorComponent& editorComponent, LightingVolumeSettings& settings, const Changed& onChanged );

        [[nodiscard]] const float3& size() const noexcept { return _size; }
        bool size( const float3& value ) noexcept;

        [[nodiscard]] F32 edgeFade() const noexcept { return _edgeFade; }
        bool edgeFade( F32 value ) noexcept;

        [[nodiscard]] F32 probeSpacing() const noexcept { return _probeSpacing; }
        bool probeSpacing( F32 value ) noexcept;

        [[nodiscard]] F32 minimumLight() const noexcept { return _minimumLight; }
        bool minimumLight( F32 value ) noexcept;

        [[nodiscard]] bool globalIllumination() const noexcept { return _globalIllumination; }
        bool globalIllumination( bool state ) noexcept;

        [[nodiscard]] bool reflections() const noexcept { return _reflections; }
        bool reflections( bool state ) noexcept;

        bool operator==( const LightingVolumeSettings& other ) const = default;

    private:
        float3 _size{ 10.f, 5.f, 10.f }; ///< Metres, before the node's scale
        F32 _edgeFade{ 2.f };            ///< Metres outside the box
        F32 _probeSpacing{ 1.5f };       ///< Metres
        F32 _minimumLight{ 0.f };
        bool _globalIllumination{ true };
        bool _reflections{ false };
    };

    /// The world-space box of a volume with this size on a node with this world transform
    [[nodiscard]] OBB LightingVolumeBox( const float3& size, const TransformValues& world ) noexcept;

    /// The probe grid of a box. Probes sit in the middle of their cells, in whole blocks of 4x4x4, centred on the box.
    struct LightingVolumeLayout
    {
        int3 _cells{ 0, 0, 0 };
        F32 _spacing{ 0.f }; ///< Wider than authored if the box would need too many probes

        [[nodiscard]] U32 probeCount() const noexcept { return to_U32( _cells.x * _cells.y * _cells.z ); }

        bool operator==( const LightingVolumeLayout& other ) const = default;

        [[nodiscard]] static LightingVolumeLayout Create( const float3& size, F32 spacing, F32 edgeFade ) noexcept;
    };

    enum class GIQuality : U8
    {
        OFF = 0,
        LOW,
        MEDIUM,
        HIGH,
        COUNT
    };

    /// Fixed at the first call, because shaders and buffers depend on it
    [[nodiscard]] GIQuality ActiveGIQuality( const Configuration& config );

    /// What shaders know about a volume. LightingVolume in lightInput.cmn must match.
    struct LightingVolumeRecord
    {
        float4 _centre;   ///< w = probe spacing
        float4 _axisX;    ///< w = edge fade
        float4 _axisY;    ///< w = minimum light
        float4 _axisZ;    ///< w = weight while fading in
        float4 _halfSize;
        int4 _cells;      ///< w = first element of the volume's block
        int4 _offsets;    ///< x = light to read, y = captures, z = geometry revision
    };
    static_assert( sizeof( LightingVolumeRecord ) == 112u );

    /// A volume's data in the probe buffer, in elements of four words. giVolume.glsl must match.
    namespace LightingVolumeBlock
    {
        constexpr U32 CAPTURE_ELEMENTS = 1u + 3u * Config::LightingVolumes::CAPTURE_WIDTH * Config::LightingVolumes::CAPTURE_WIDTH;
        /// Low quality looks along one ninth of a face per step. The share mask in giRelight.cmn holds 56 such steps.
        static_assert( 6u * Config::LightingVolumes::CAPTURE_WIDTH * Config::LightingVolumes::CAPTURE_WIDTH <=
                       56u * ( Config::LightingVolumes::CAPTURE_WIDTH * Config::LightingVolumes::CAPTURE_WIDTH / 9u ) );
        constexpr U32 HISTORY_ELEMENTS = 3u;
        constexpr U32 CYCLE_ELEMENTS = 6u;
        constexpr U32 SUN_RECORDS = 2u;
        /// The sun's map and eight lamp cubes, four depths per element
        constexpr U32 SHADOW_ELEMENTS = ( 512u * 512u + 8u * 6u * 128u * 128u ) / 4u;
        constexpr U32 LAMP_ELEMENTS = 12u;
        constexpr U32 PLAN_ELEMENTS = 6u;
        /// The sky's light in each capture direction, at the start of the buffer and shared by all volumes
        constexpr U32 SKY_ELEMENTS = 6u * ( 3u * 3u + Config::LightingVolumes::CAPTURE_WIDTH * Config::LightingVolumes::CAPTURE_WIDTH );

        [[nodiscard]] constexpr U32 Light( const U32 probeCount, const U32 step ) noexcept
        {
            return SUN_RECORDS + ( step & 1u ) * HISTORY_ELEMENTS * probeCount;
        }

        [[nodiscard]] constexpr U32 Captures( const U32 probeCount ) noexcept
        {
            return SUN_RECORDS + 2u * HISTORY_ELEMENTS * probeCount;
        }

        [[nodiscard]] constexpr U32 Elements( const U32 probeCount ) noexcept
        {
            return Captures( probeCount ) + ( CAPTURE_ELEMENTS + CYCLE_ELEMENTS ) * probeCount + SHADOW_ELEMENTS + LAMP_ELEMENTS + PLAN_ELEMENTS;
        }
    }

    /// The cosine lobe summed over a capture's directions, each weighted by its share of the sphere
    [[nodiscard]] F32 CaptureLobeWeight( U32 width ) noexcept;

} // namespace Divide

#endif //DVD_LIGHTING_VOLUME_H_
