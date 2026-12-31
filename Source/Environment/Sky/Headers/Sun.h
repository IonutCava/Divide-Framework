/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_SUN_H_
#define DVD_SUN_H_

//ref: https://gist.github.com/paulhayes/54a7aa2ee3cccad4d37bb65977eb19e2
//ref: https://github.com/jarmol/suncalcs
namespace Divide {
    struct SunInfo
    {
        SimpleTime sunriseTime = {};
        SimpleTime sunsetTime = {};
        SimpleTime noonTime = {};
        Angle::RADIANS_F altitude = 0.f;
        Angle::RADIANS_F azimuth = 0.f;
        Angle::DEGREES_F altitudeMax = 0.f;
        Angle::DEGREES_F declination = 0.f;
    };

    /// Builds the local date and time the sun is computed for: Config::DayNight::SUN_YEAR, the given day and month,
    /// hour and minute. Out-of-range fields clamp to the nearest valid value. Never depends on the wall clock.
    [[nodiscard]] std::tm MakeSunDateTime( SimpleDate date, SimpleTime time ) noexcept;

    /// Normalizes carried fields (e.g. seconds added by the day/night cycle), then wraps the result back
    /// into Config::DayNight::SUN_YEAR, so a cycle that crosses the year boundary never leaves the sun year.
    void NormalizeSunDateTime( std::tm& dateTime ) noexcept;

    /// Takes unit vectors towards the sun, or a zero `capturedSunDirection` if nothing has been captured yet
    [[nodiscard]] bool SkyLightOutdated( const float3& capturedSunDirection, const float3& sunDirection ) noexcept;

    /// The light on the ground that the sky light shows
    struct SkyLightSource
    {
        float3   _toSun = VECTOR3_ZERO; ///< Unit vector, or zero if nothing has been captured yet
        FColour3 _light = VECTOR3_ZERO; ///< The sun's or the moon's, without the fade at the horizon, which follows the sun's steps
    };
    [[nodiscard]] bool SkyLightOutdated( const SkyLightSource& captured, const SkyLightSource& current ) noexcept;

    /// The date and time of a scene's day/night cycle
    class SunClock
    {
    public:
        void set( SimpleDate date, SimpleTime time ) noexcept;
        /// Runs on by this many seconds, or back if negative. True if the sun has to move, which it does before it falls behind by more
        /// than Config::DayNight::SUN_STEP_DEGREES. One move is never longer than that, unless this call alone is.
        [[nodiscard]] bool advance( D64 seconds ) noexcept;
        /// Goes to the step of the sun nearest to this many seconds after midnight of the date, whatever the clock showed before.
        /// The seconds can be negative or run past the end of the day. True if the sun has to move.
        [[nodiscard]] bool follow( SimpleDate date, D64 secondsOfDay ) noexcept;

        /// As of the last move of the sun
        [[nodiscard]] const std::tm& dateTime() const noexcept { return _dateTime; }
        /// What is left after the whole seconds in dateTime(), 0 up to 1
        [[nodiscard]] D64 secondFraction() const noexcept { return _secondFraction; }
        /// Since midnight, as of the last move of the sun
        [[nodiscard]] D64 secondsOfDay() const noexcept;
        /// From the last move of another clock's sun to this one's, the shorter way around the year. Up to one whole day apart, only
        /// the time of day counts, so a clock that wraps at midnight has not jumped.
        [[nodiscard]] D64 secondsSince( const SunClock& other ) const noexcept;

    private:
        std::tm _dateTime{};
        D64 _secondFraction = 0.0;
        D64 _pending = 0.0; // Seconds the sun is behind the clock
    };

    struct SunPosition
    {
        /// Hours the clocks at a longitude are ahead of UTC, without summer time and national borders
        [[nodiscard]] static D64 UTCOffsetHours( Angle::DEGREES_F longitude ) noexcept;
        /// The seconds after the date and time can have fractions
        [[nodiscard]] static SunInfo CalculateSunPosition(const struct tm &dateTime, Angle::DEGREES_F latitude, Angle::DEGREES_F longitude, D64 secondsAfter = 0.0);
    };

    struct Sun
    {
        [[nodiscard]] static F32 AmbientShare(Angle::RADIANS_F altitude, const float3& travelDirection) noexcept;
        /// Share of the sun's light that reaches the ground. Zero once the sun, or a light travelling that way, is below the horizon.
        [[nodiscard]] static F32 LightVisibility(Angle::RADIANS_F altitude, const float3& travelDirection) noexcept;
        /// The same for the moon, which stands opposite the sun. At most one of the two is above zero.
        [[nodiscard]] static F32 MoonlightVisibility(Angle::RADIANS_F sunAltitude, const float3& travelDirection) noexcept;
        /// 1 at the horizon, where neither the sun nor the moon gives light. 0 at 10 degrees above, where the ambient light is full, and
        /// at 10 degrees below, where the moon is, whether or not the scene has moonlight.
        [[nodiscard]] static F32 Dusk(Angle::RADIANS_F altitude, const float3& travelDirection) noexcept;
        /// 0 while the sun stands higher than about 9 degrees, 1 once it is about 11 degrees below the horizon.
        /// The same blend turns the sky from day to night, so whatever follows it matches the sky.
        [[nodiscard]] static F32 Darkness(Angle::RADIANS_F altitude) noexcept;
        /// How far the haze near the horizon has turned from its day colour to its night colour: 0 while the sun stands higher than
        /// about 9 degrees, 1 from 2 degrees down. The sky low over the horizon goes dark as early.
        [[nodiscard]] static F32 HazeDarkness(Angle::RADIANS_F altitude) noexcept;
        /// Colour that distant haze gives the light it scatters: warm by day, warmest for a low sun, neutral for moonlight
        [[nodiscard]] static FColour3 HazeGlowTint(Angle::RADIANS_F altitude) noexcept;
        void SetLocation(Angle::DEGREES_F longitude, Angle::DEGREES_F latitude) noexcept;
        void SetDate(const struct tm &dateTime, D64 secondsAfter = 0.0) noexcept;
        SimpleTime GetTimeOfDay() const noexcept;
        SimpleLocation GetGeographicLocation() const noexcept;

        [[nodiscard]] const SunInfo& GetDetails() const;

        [[nodiscard]] float3 GetSunPosition(F32 radius = 1.f) const;
    private:
        struct tm _dateTime {};
        mutable SunInfo _cachedDetails;
        D64 _secondsAfterDateTime = 0.0;
        Angle::DEGREES_F _longitude = 0.f;
        Angle::DEGREES_F _latitude = 0.f;
        mutable bool _dirty = true;
    };

    /// Angular diameter of the sky's sun disc at Atmosphere::_sunDiskSize == 1 (0.5 degrees).
    constexpr F32 SUN_ANGULAR_DIAMETER_RAD = 0.00872663806f;

    struct Atmosphere
    {
        FColour3 _rayleighColour = { 0.07f, 0.17f, 0.45f };
        FColour3 _mieColour = { 0.63f, 0.77f, 0.92f };
        float2 _cloudLayerMinMaxHeight = { 1500.f, 4000.f };
        F32 _rayleigh = 1.5f;
        F32 _mie = 0.003f;
        F32 _mieEccentricity = 0.8f;
        F32 _turbidity = 2.f;
        F32 _sunDiskSize = 1.f;
        F32 _planetRadius = 6'371'000.f;
        F32 _cloudCoverage = 0.14f;
        F32 _cloudDensity = 0.05f;
        /// Metres per second for each unit of scene wind speed
        F32 _cloudWindSpeed = Config::Sky::DEFAULT_CLOUD_WIND_SPEED;
        /// Metres per second the cloud noise rises through the clouds. 0 keeps their shape.
        F32 _cloudShapeSpeed = Config::Sky::DEFAULT_CLOUD_SHAPE_SPEED;
        F32 _cloudShadowStrength = Config::Sky::DEFAULT_CLOUD_SHADOW_STRENGTH; ///< 0 - no shadows, 1 - no sun gets through thick clouds
    };
}  // namespace Divide

#endif //DVD_SUN_H_
