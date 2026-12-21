// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SCENE_WIND_H_
#define DVD_SCENE_WIND_H_

#include "Core/Math/Headers/MathVectors.h"

namespace Divide
{

namespace XML
{
    class Node;
}

/// Gusts that travel downwind across a scene (scene XML `<wind>`). Shaders sample them by world position
/// (windGust.cmn), so everything the wind moves meets the same gust at the same place and time.
struct WindGustSettings
{
    static constexpr F32 MIN_SIZE     = 1.f;
    static constexpr F32 MAX_SIZE     = 1000.f;
    static constexpr F32 MIN_STRETCH  = 0.25f;
    static constexpr F32 MAX_STRETCH  = 8.f;
    static constexpr F32 MAX_SPEED    = 50.f;
    static constexpr F32 MIN_SOFTNESS = 0.02f;

    /// Length of a gust along the wind, in metres
    F32 _size = 8.f;
    /// Width of a gust across the wind, as a multiple of its length
    F32 _stretch = 2.5f;
    /// Metres per second the gusts travel at a wind speed of one
    F32 _speed = 3.f;
    /// Share of the scene inside a gust at any moment, 0 to 1
    F32 _coverage = 0.5f;
    /// How gradually a gust builds up and dies away at its edges, from abrupt to 1
    F32 _softness = 0.5f;

    bool operator==( const WindGustSettings& ) const = default;
};

/// The gusts as dvd_windGust and dvd_windGustRange carry them (sceneData.cmn)
struct WindGustShaderData
{
    /// x: 1 / gust length, y: 1 / gust width, z: gust lengths travelled per second at unit wind speed
    float4 _gust = VECTOR4_ZERO;
    /// x, y: noise values at which a gust starts and reaches full strength
    float4 _range = VECTOR4_ZERO;
};

/// Out-of-range and non-finite values fall back to the nearest valid value or the default. Every correction is logged.
[[nodiscard]] WindGustSettings SanitizeWindGustSettings( const WindGustSettings& settings );
/// Reads the gust fields of `<wind>` from a scene tree. Missing fields keep their defaults.
[[nodiscard]] WindGustSettings LoadWindGustSettings( const XML::Node& sceneTree );
void SaveWindGustSettings( const XML::Node& sceneTree, const WindGustSettings& settings );

[[nodiscard]] inline WindGustShaderData PackWindGusts( const WindGustSettings& settings ) noexcept
{
    WindGustShaderData data{};
    data._gust.set( 1.f / settings._size, 1.f / (settings._size * settings._stretch), settings._speed / settings._size, 0.f );
    // The gust noise averages one half: a coverage of one half centres the gust's rise on it
    const F32 centre = 1.f - settings._coverage;
    data._range.set( centre - 0.5f * settings._softness, centre + 0.5f * settings._softness, 0.f, 0.f );
    return data;
}

/// Game time at the frame being rendered. Rendering shows the simulation interpolated between its last two ticks, so
/// shader-driven motion follows the same clock and advances every frame rather than every tick. A frozen simulation
/// has nothing to interpolate.
[[nodiscard]] constexpr U64 RenderGameTimeUS( const U64 elapsedGameTimeUS, const U64 tickDurationUS, const D64 interpolation, const bool gameTimeFrozen ) noexcept
{
    if ( gameTimeFrozen )
    {
        return elapsedGameTimeUS;
    }

    const D64 remaining = 1.0 - (interpolation < 0.0 ? 0.0 : interpolation > 1.0 ? 1.0 : interpolation);
    const U64 lag = static_cast<U64>( remaining * static_cast<D64>( tickDurationUS ) );
    return elapsedGameTimeUS > lag ? elapsedGameTimeUS - lag : 0u;
}

} // namespace Divide

#endif // DVD_SCENE_WIND_H_
