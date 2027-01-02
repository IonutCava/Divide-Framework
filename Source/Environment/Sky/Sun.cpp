// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/Sun.h"

#define SKY_SATURATE( X ) CLAMPED_01( X )
#include "../Assets/Shaders/glsl/common/skyTwilight.cmn"

#include <ctime>

namespace Divide {

namespace {
    /// The sun goes around the sky once a day, and never faster
    constexpr D64 SUN_STEP_SECONDS = to_D64(Config::DayNight::SUN_STEP_DEGREES) / 360.0 * 86400.0;
    constexpr D64 DAYS_PER_YEAR = 365.0; // The calendar has only Config::DayNight::SUN_YEAR

    // Sun computation coefficients
    const Angle::RADIANS_D Eccentricity_A = 0.016709;
    const Angle::RADIANS_D Eccentricity_B = 1.151E-9;
    const Angle::DEGREES_D Mean_A = 356.047;
    const Angle::DEGREES_D Mean_B = 0.9856002585;
    const Angle::DEGREES_D Longitude_A = 282.9404;
    const Angle::DEGREES_D Longitude_B = 4.70935E-5;
    const Angle::DEGREES_D SunDia = 0.53;         // Sun radius degrees
    const Angle::DEGREES_D AirRefr = 34.0 / 60.0; // Atmospheric refraction degrees
    const Angle::RADIANS_D Oblique_A  = Angle::to_RADIANS(Angle::DEGREES_D(23.4393));
    const Angle::RADIANS_D Oblique_B  = Angle::to_RADIANS(Angle::DEGREES_D(3.563E-7));
    const Angle::RADIANS_D Ecliptic_A = Angle::to_RADIANS(Angle::DEGREES_D(1.915));
    const Angle::RADIANS_D Ecliptic_B = Angle::to_RADIANS(Angle::DEGREES_D(.02));

    // Portable timegm: converts tm in UTC to time_t
    FORCE_INLINE time_t TimeGM(std::tm* tm)
    {
#if defined(IS_WINDOWS_BUILD)
        return _mkgmtime(tm);
#else //IS_WINDOWS_BUILD
        return timegm(tm);
#endif //IS_WINDOWS_BUILD
    }

    D64 FNrange(const Angle::RADIANS_D x) noexcept
    {
        const D64 b = x.value / M_PI_MUL_2;
        const D64 a = M_PI_MUL_2 * (b - to_I32(b));
        return a < 0 ? M_PI_MUL_2 + a : a;
    }

    // Calculating the hourangle
    Angle::RADIANS_D f0(const Angle::DEGREES_D lat, const D64 declin) noexcept
    {
        Angle::RADIANS_D dfo = Angle::to_RADIANS(Angle::DEGREES_D(0.5 * SunDia + AirRefr));
        if (lat < 0.0)
        {
            dfo = -dfo;	// Southern hemisphere
        }

        const Angle::RADIANS_D fo = std::clamp(std::tan(declin + dfo) * std::tan(Angle::to_RADIANS(lat)), -1.0, 1.0);// to avoid overflow //
        return std::asin(fo) + M_PI_DIV_2;
    }

    // Height of the light as a share of its height at `fullDegrees`
    F32 HeightShare( const Angle::RADIANS_F altitude, const float3& travelDirection, const F32 fullDegrees ) noexcept
    {
        // A rotated parent can put the light lower than the body in the sky, or vice versa.
        const F32 height = std::min( std::sin( altitude.value ), -travelDirection.y );
        return std::clamp( height / std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ fullDegrees } ).value ), 0.f, 1.f );
    }

    Angle::RADIANS_D FNsun(const D64 d, Angle::DEGREES_D& RA, Angle::RADIANS_D& delta, Angle::RADIANS_D& L) noexcept
    {
        //   mean longitude of the Sun
        const Angle::DEGREES_D W_DEG = Longitude_A + Longitude_B * d;
        const Angle::DEGREES_D M_DEG = Mean_A + Mean_B * d;

        const Angle::RADIANS_D W_RAD = Angle::to_RADIANS(W_DEG);
        const Angle::RADIANS_D M_RAD = Angle::to_RADIANS(M_DEG);

        //   mean anomaly of the Sun
        const D64 g = FNrange(M_RAD);

        // eccentricity
        const Angle::RADIANS_D ECC_RAD = Eccentricity_A - Eccentricity_B * d;
        const Angle::DEGREES_D ECC_DEG = Angle::to_DEGREES(ECC_RAD);

        //   Obliquity of the ecliptic
        const Angle::RADIANS_D obliq = Oblique_A - Oblique_B * d;

        const Angle::DEGREES_D E_DEG = (M_DEG.value + ECC_DEG.value * std::sin(g) * (1.0 + ECC_RAD.value * std::cos(g)));
        const Angle::RADIANS_D E_RAD = FNrange(Angle::to_RADIANS(E_DEG));

        D64 x = std::cos(E_RAD) - ECC_RAD;
        D64 y = std::sin(E_RAD) * Sqrt<D64>(1.0 - SQUARED(ECC_RAD.value));

        const D64 r = Sqrt<D64>(SQUARED(x) + SQUARED(y));
        const Angle::DEGREES_D v = Angle::to_DEGREES(Angle::RADIANS_D(std::atan2(y, x)));

        // longitude of sun
        const Angle::DEGREES_D lonsun = v + W_DEG;
        const Angle::RADIANS_D lonsun_rad = Angle::to_RADIANS(lonsun - 360.0 * (lonsun > 360.0 ? 1 : 0));

        // sun's ecliptic rectangular coordinates
        x = r * std::cos(lonsun_rad);
        y = r * std::sin(lonsun_rad);
        const D64 yequat = y * std::cos(obliq);
        const D64 zequat = y * std::sin(obliq);

        // Sun's mean longitude
        L = FNrange(W_RAD + M_RAD);
        delta = std::atan2(zequat, Sqrt<D64>(SQUARED(x) + SQUARED(yequat)));
        RA = Angle::to_DEGREES(Angle::RADIANS_D(std::atan2(yequat, x)));

        //   Ecliptic longitude of the Sun
        return FNrange(L + Ecliptic_A * std::sin(g) + Ecliptic_B * std::sin(2 * g));
    }
}

std::tm MakeSunDateTime( const SimpleDate date, const SimpleTime time ) noexcept
{
    static_assert(Config::DayNight::SUN_YEAR % 4 != 0, "SUN_YEAR must not be a leap year");
    constexpr std::array<U8, 12> daysInMonth{ 31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u };

    const U8 month = CLAMPED<U8>( date._month, 1u, 12u );

    std::tm ret{};
    ret.tm_year = Config::DayNight::SUN_YEAR - 1900;
    ret.tm_mon = month - 1;
    ret.tm_mday = CLAMPED<U8>( date._day, 1u, daysInMonth[month - 1u] );
    ret.tm_hour = std::min<U8>( time._hour, 23u );
    ret.tm_min = std::min<U8>( time._minutes, 59u );
    return ret;
}

void NormalizeSunDateTime( std::tm& dateTime ) noexcept
{
    auto ret = TimeGM( &dateTime );
    dateTime.tm_year = Config::DayNight::SUN_YEAR - 1900;
    ret = TimeGM( &dateTime );
    DIVIDE_UNUSED( ret );
}

D64 SunPosition::UTCOffsetHours( const Angle::DEGREES_F longitude ) noexcept
{
    constexpr D64 degreesPerHour = 15.0;
    return std::round( to_D64( longitude ) / degreesPerHour );
}

bool SkyLightOutdated( const float3& capturedSunDirection, const float3& sunDirection ) noexcept
{
    using namespace Config::DayNight;
    static const F32 s_lowSunMinHeight = std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ SKY_LIGHT_LOW_SUN_MIN_DEGREES } ).value );
    static const F32 s_lowSunMaxHeight = std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ SKY_LIGHT_LOW_SUN_MAX_DEGREES } ).value );
    static const F32 s_step       = 2.f * std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ SKY_LIGHT_SUN_STEP_DEGREES } ).value * 0.5f );
    static const F32 s_lowSunStep = 2.f * std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ SKY_LIGHT_LOW_SUN_STEP_DEGREES } ).value * 0.5f );

    const bool lowSun = sunDirection.y > s_lowSunMinHeight && sunDirection.y < s_lowSunMaxHeight;
    return capturedSunDirection.distanceSquared( sunDirection ) > SQUARED( lowSun ? s_lowSunStep : s_step );
}

bool SkyLightOutdated( const SkyLightSource& captured, const SkyLightSource& current ) noexcept
{
    return captured._light != current._light || SkyLightOutdated( captured._toSun, current._toSun );
}

void SunClock::set( const SimpleDate date, const SimpleTime time ) noexcept
{
    _dateTime = MakeSunDateTime( date, time );
    NormalizeSunDateTime( _dateTime );
    _secondFraction = 0.0;
    _pending = 0.0;
}

bool SunClock::advance( const D64 seconds ) noexcept
{
    _pending += seconds;
    // Moves now if the next call would come too late
    if ( seconds == 0.0 || std::abs( _pending ) + std::abs( seconds ) <= SUN_STEP_SECONDS )
    {
        return false;
    }

    // The clock can speed up while time is pending. What does not fit into this move waits for the next
    const D64 longestMove = std::max( SUN_STEP_SECONDS, std::abs( seconds ) );
    const D64 move = std::clamp( _pending, -longestMove, longestMove );
    const D64 passed = _secondFraction + move;
    const D64 wholeSeconds = std::floor( passed );
    _secondFraction = passed - wholeSeconds;
    _pending -= move;
    _dateTime.tm_sec += to_I32( wholeSeconds );
    NormalizeSunDateTime( _dateTime );
    return true;
}

bool SunClock::follow( const SimpleDate date, const D64 secondsOfDay ) noexcept
{
    using Config::DayNight::SECONDS_PER_DAY;
    constexpr D64 STEPS_PER_DAY = to_D64( to_U32( 360.f / Config::DayNight::SUN_STEP_DEGREES + 0.5f ) );

    const D64 steps        = std::round( secondsOfDay / SECONDS_PER_DAY * STEPS_PER_DAY );
    const D64 rounded      = std::fmod( steps, DAYS_PER_YEAR * STEPS_PER_DAY ) * SECONDS_PER_DAY / STEPS_PER_DAY;
    const D64 wholeSeconds = std::floor( rounded );
    const D64 fraction     = rounded - wholeSeconds;

    std::tm dateTime = MakeSunDateTime( date, SimpleTime{} );
    NormalizeSunDateTime( dateTime );
    // Within the sun year, whose neighbours can have a leap day
    constexpr D64 SECONDS_PER_YEAR = DAYS_PER_YEAR * SECONDS_PER_DAY;
    const D64 startOfDay    = dateTime.tm_yday * SECONDS_PER_DAY;
    const D64 secondsOfYear = std::fmod( SECONDS_PER_YEAR + startOfDay + wholeSeconds, SECONDS_PER_YEAR );
    dateTime                = MakeSunDateTime( SimpleDate{ 1u, 1u }, SimpleTime{} );
    dateTime.tm_sec         = to_I32( secondsOfYear );
    NormalizeSunDateTime( dateTime );

    const bool moves = TimeGM( &dateTime ) != TimeGM( &_dateTime ) || fraction != _secondFraction;
    _dateTime        = dateTime;
    _secondFraction  = fraction;
    _pending         = 0.0;
    return moves;
}

D64 SunClock::secondsOfDay() const noexcept
{
    return _dateTime.tm_hour * 3600.0 + _dateTime.tm_min * 60.0 + _dateTime.tm_sec + _secondFraction;
}

D64 SunClock::secondsSince( const SunClock& other ) const noexcept
{
    using Config::DayNight::SECONDS_PER_DAY;

    constexpr D64 ROUNDING = 1e-6;

    const D64 days         = to_D64( _dateTime.tm_yday - other._dateTime.tm_yday );
    const D64 apart        = days * SECONDS_PER_DAY + secondsOfDay() - other.secondsOfDay();
    const D64 passed       = std::remainder( apart, DAYS_PER_YEAR * SECONDS_PER_DAY );
    const bool isWithinDay = std::abs( passed ) < SECONDS_PER_DAY + ROUNDING;
    return isWithinDay ? std::remainder( passed, SECONDS_PER_DAY ) : passed;
}

SunInfo SunPosition::CalculateSunPosition(const struct tm &dateTime, const Angle::DEGREES_F latitude, const Angle::DEGREES_F longitude, const D64 secondsAfter)
{
    const Angle::DEGREES_D longit = to_D64(longitude);
    const Angle::DEGREES_D latit = to_D64(latitude);
    const Angle::RADIANS_D latit_rad = Angle::to_RADIANS(latit);

    // this is Y2K compliant method
    const I32 year = dateTime.tm_year + 1900;
    const I32 m = dateTime.tm_mon + 1;
    const I32 day = dateTime.tm_mday;
    const D64 h = dateTime.tm_hour + dateTime.tm_min / 60.0 + (dateTime.tm_sec + secondsAfter) / 3600.0;

    const D64 tzone = UTCOffsetHours(longitude);

    const auto UT = h - tzone;	// universal time

    //   Get the days to J2000
    //   Valid only between 1901 and 2099 - see Meeus chapter 7
    const D64 jd = [year, UT, m, day]() noexcept
                   {
                       const I32 luku = -7 * (year + (m + 9) / 12) / 4 + 275 * m / 9 + day;
                       // type casting necessary on PC DOS and TClite to avoid overflow
                       return to_D64(luku + year * 367) - 730530.0 + UT / 24.0;
                   }();

    Angle::RADIANS_D delta = 0.0, L = 0.0;
    Angle::DEGREES_D RA = 0.0;

    const D64 lambda = FNsun(jd, RA, delta, L);
    const D64 cos_delta = std::cos(delta);
    const Angle::DEGREES_D delta_deg = Angle::to_DEGREES(delta);

    //   Obliquity of the ecliptic
    const Angle::RADIANS_D obliq = Oblique_A - Oblique_B * jd;

    // Sidereal time at Greenwich meridian
    const Angle::DEGREES_D GMST0 = Angle::to_DEGREES(L) / 15.0 + 12.0;	// hours
    const Angle::DEGREES_D SIDTIME = GMST0 + UT + longit / 15.0;

    // Hour Angle
    D64 ha = FNrange(Angle::to_RADIANS(15.0 * SIDTIME - RA));

    const D64 x = std::cos(ha) * cos_delta;
    const D64 y = std::sin(ha) * cos_delta;
    const D64 z = std::sin(delta);
    const D64 xhor = x * std::sin(latit_rad) - z * std::cos(latit_rad);
    const D64 yhor = y;
    const D64 zhor = x * std::cos(latit_rad) + z * std::sin(latit_rad);
    const D64 azim = FNrange(std::atan2(yhor, xhor) + M_PI);
    const D64 altit = std::asin(zhor);

    const D64 alpha = std::atan2(std::cos(obliq) * std::sin(lambda), std::cos(lambda));

    //   Find the Equation of Time in minutes
    const D64 equation = 1440. - Angle::to_DEGREES(L - alpha).value * 4.;

    ha = f0(latit, delta);

    // arctic winter     //
    D64 riset = 12.0  - 12.0 * ha / M_PI + tzone - longit / 15.0 + equation / 60.0;
    D64 settm = 12.0  + 12.0 * ha / M_PI + tzone - longit / 15.0 + equation / 60.0;
    D64 noont = riset + 12.0 * ha / M_PI;
    Angle::DEGREES_D altmax = 90.0 + delta_deg - latit;
    if (altmax > 90.0)
    {
        altmax = 180.0 - altmax; //to express as degrees from the N horizon
    }

    // The times are in the place's time zone, and near the date line they can fall on the day before or after
    const auto wrapToDay = [](const D64 hours) noexcept
    {
        D64 wrapped = std::fmod(hours, 24.0);
        if (wrapped < 0.0)
        {
            wrapped += 24.0;
        }
        // A tiny negative remainder rounds up to exactly 24
        return wrapped < 24.0 ? wrapped : 0.0;
    };

    noont = wrapToDay(noont);
    riset = wrapToDay(riset);
    settm = wrapToDay(settm);

    const auto calcTime = [](const D64 dhr) noexcept
    {
        SimpleTime ret;
        ret._hour = to_U8(dhr);
        ret._minutes = to_U8((dhr - to_D64(ret._hour)) * 60);
        return ret;
    };

    return SunInfo
    {
        .sunriseTime = calcTime(riset),
        .sunsetTime  = calcTime(settm),
        .noonTime    = calcTime(noont),
        .altitude    = to_F32(altit),
        .azimuth     = to_F32(azim),
        .altitudeMax = to_F32(altmax),
        .declination = to_F32(delta_deg)
    };
}

void Sun::SetLocation(const Angle::DEGREES_F longitude, const Angle::DEGREES_F latitude) noexcept
{
    if (!COMPARE(_longitude, longitude))
    {
        _longitude = longitude;
        _dirty = true;
    }
    if (!COMPARE(_latitude, latitude))
    {
        _latitude = latitude;
        _dirty = true;
    }
}

void Sun::SetDate(const struct tm &dateTime, const D64 secondsAfter) noexcept
{
    std::tm current = _dateTime;
    std::tm next = dateTime;
    const time_t t1 = TimeGM(&current);
    const time_t t2 = TimeGM(&next);

    if (t1 == -1 || t1 != t2 || _secondsAfterDateTime != secondsAfter)
    {
        _dateTime = dateTime;
        _secondsAfterDateTime = secondsAfter;
        _dirty = true;
    }
}

F32 Sun::LightVisibility( const Angle::RADIANS_F altitude, const float3& travelDirection ) noexcept
{
    return HeightShare( altitude, travelDirection, Config::DayNight::SUN_FADE_END_DEGREES );
}

F32 Sun::MoonlightVisibility( const Angle::RADIANS_F sunAltitude, const float3& travelDirection ) noexcept
{
    return HeightShare( -sunAltitude.value, travelDirection, Config::DayNight::MOON_FADE_END_DEGREES );
}

F32 Sun::AmbientShare( const Angle::RADIANS_F altitude, const float3& travelDirection ) noexcept
{
    return SQUARED( HeightShare( altitude, travelDirection, Config::DayNight::AMBIENT_FADE_START_DEGREES ) );
}

F32 Sun::Dusk( const Angle::RADIANS_F altitude, const float3& travelDirection ) noexcept
{
    return 1.f - std::max( AmbientShare( altitude, travelDirection ), MoonlightVisibility( altitude, travelDirection ) );
}

F32 Sun::Darkness( const Angle::RADIANS_F altitude ) noexcept
{
    return SKY_NIGHT_WEIGHT( std::sin( altitude.value ) );
}

F32 Sun::HazeDarkness( const Angle::RADIANS_F altitude ) noexcept
{
    return 1.f - SKY_HAZE_LIGHT( std::sin( altitude.value ) );
}

FColour3 Sun::HazeGlowTint( const Angle::RADIANS_F altitude ) noexcept
{
    constexpr F32 HIGH_SUN_HEIGHT = 0.5f; // Sine of 30 degrees

    const F32 sunHeight = std::sin( altitude.value );
    if ( sunHeight <= 0.f )
    {
        return FColour3{ 1.f, 1.f, 1.f };
    }

    const FColour3 lowSun{ 1.25f, 0.95f, 0.55f };
    const FColour3 highSun{ 1.08f, 1.f, 0.85f };
    return Lerp( lowSun, highSun, std::min( sunHeight / HIGH_SUN_HEIGHT, 1.f ) );
}

SimpleTime Sun::GetTimeOfDay() const noexcept
{
    return SimpleTime
    {
        to_U8(_dateTime.tm_hour),
        to_U8(_dateTime.tm_min)
    };
}

SimpleLocation Sun::GetGeographicLocation() const noexcept
{
    return SimpleLocation
    {
        _latitude,
        _longitude
    };
}

const SunInfo& Sun::GetDetails() const
{
    if (_dirty)
    {
        _cachedDetails = SunPosition::CalculateSunPosition(_dateTime, _latitude, _longitude, _secondsAfterDateTime);
        _dirty = false;
    }

    return _cachedDetails;
}

[[nodiscard]] float3 Sun::GetSunPosition(const F32 radius) const
{
    const SunInfo& info = GetDetails();

    const Angle::RADIANS_F phi = M_PI_DIV_2 - info.altitude.value;
    const Angle::RADIANS_F theta = info.azimuth;
    const F32 sinPhiRadius = std::sin(phi) * radius;

    return float3
    {
        sinPhiRadius * std::sin(theta),
        std::cos(phi) * radius,
        sinPhiRadius * std::cos(theta)
    };
}

} //namespace Divide

#undef SKY_SATURATE
