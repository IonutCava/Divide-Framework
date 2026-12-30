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

/// A scene's wind speed until it sets one
constexpr F32 DEFAULT_WIND_SPEED = 1.f;

/// Gusts that travel downwind across a scene (scene XML `<wind>`). Shaders sample them by world position
/// (windGust.cmn), so everything the wind moves meets the same gust at the same place and time.
/// The length of the scene's wind direction is the wind's strength: it scales how far vegetation bends, and a zero
/// direction is still air. The scene's wind speed is a rate: it sets how fast gusts cross the scene and how fast
/// water and clouds drift, and does not change how far vegetation bends. At zero the gusts stand where they are while
/// vegetation still sways in them.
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

/// The scene's wind speed is a rate and cannot run backwards: negative values become zero and non-finite ones the
/// default. Shaders read the speed through this, so a value set by a script or the editor is corrected too.
[[nodiscard]] inline F32 ValidWindSpeed( const F32 windSpeed ) noexcept
{
    return std::isfinite( windSpeed ) ? std::max( windSpeed, 0.f ) : DEFAULT_WIND_SPEED;
}
/// ValidWindSpeed for a value read from a scene file. A correction is logged.
[[nodiscard]] F32 SanitizeWindSpeed( F32 windSpeed );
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
    const U64 lag = to_U64( remaining * to_D64( tickDurationUS ) );
    return elapsedGameTimeUS > lag ? elapsedGameTimeUS - lag : 0u;
}

/// The clock shaders read (dvd_RenderTimeSeconds) starts again from zero after this long, so a 32-bit float keeps
/// sub-millisecond steps however long a scene runs. Must match RENDER_CLOCK_PERIOD (renderClock.cmn). Shader motion
/// runs at whole cycles per period and the gust field fades across the restart, so nothing jumps there.
constexpr U64 RENDER_CLOCK_PERIOD_US = 1024ull * 1'000'000ull;

/// Render time as shaders read it: seconds into the current clock period
[[nodiscard]] constexpr F32 RenderClockSeconds( const U64 renderTimeUS ) noexcept
{
    return to_F32( to_D64( renderTimeUS % RENDER_CLOCK_PERIOD_US ) / 1'000'000.0 );
}

} // namespace Divide

#endif // DVD_SCENE_WIND_H_
