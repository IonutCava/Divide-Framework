// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Sky/Headers/Sun.h"

#include <cstdlib>
#include <ctime>

namespace Divide
{
    namespace
    {
        class ScopedTimeZone
        {
        public:
            explicit ScopedTimeZone( const char* zone )
            {
                const char* previous = std::getenv( "TZ" );
                _previous = previous != nullptr ? previous : "";
                Set( zone );
            }

            ~ScopedTimeZone()
            {
                Set( _previous.c_str() );
            }

            ScopedTimeZone( const ScopedTimeZone& ) = delete;
            ScopedTimeZone& operator=( const ScopedTimeZone& ) = delete;

        private:
            static void Set( const char* zone )
            {
#if defined(IS_WINDOWS_BUILD)
                const auto ret = _putenv_s( "TZ", zone );
                _tzset();
#else //IS_WINDOWS_BUILD
                const auto ret = zone[0] == '\0' ? unsetenv( "TZ" ) : setenv( "TZ", zone, 1 );
                tzset();
#endif //IS_WINDOWS_BUILD
                DIVIDE_UNUSED( ret );
            }

            std::string _previous;
        };

        constexpr const char* g_zoneWithSummerTime = "EST5EDT";

        [[nodiscard]] SunClock ClockAt( const SimpleDate date, const D64 secondsOfDay )
        {
            SunClock clock{};
            const auto ret = clock.follow( date, secondsOfDay );
            DIVIDE_UNUSED( ret );
            return clock;
        }
    }

    TEST_CASE( "Sun date and time come only from scene data", "[sun][determinism]" )
    {
        const std::tm dateTime = MakeSunDateTime( SimpleDate{ 7u, 12u }, SimpleTime{ 14u, 30u } );
        CHECK( dateTime.tm_year == Config::DayNight::SUN_YEAR - 1900 );
        CHECK( dateTime.tm_mon == 11 );
        CHECK( dateTime.tm_mday == 7 );
        CHECK( dateTime.tm_hour == 14 );
        CHECK( dateTime.tm_min == 30 );
        CHECK( dateTime.tm_sec == 0 );
    }

    TEST_CASE( "Sun date and time clamp out-of-range scene data", "[sun][determinism]" )
    {
        const std::tm low = MakeSunDateTime( SimpleDate{ 0u, 0u }, SimpleTime{ 0u, 0u } );
        CHECK( low.tm_mon == 0 );
        CHECK( low.tm_mday == 1 );

        const std::tm high = MakeSunDateTime( SimpleDate{ 99u, 13u }, SimpleTime{ 24u, 60u } );
        CHECK( high.tm_mon == 11 );
        CHECK( high.tm_mday == 31 );
        CHECK( high.tm_hour == 23 );
        CHECK( high.tm_min == 59 );

        CHECK( MakeSunDateTime( SimpleDate{ 29u, 2u }, SimpleTime{} ).tm_mday == 28 );
        CHECK( MakeSunDateTime( SimpleDate{ 31u, 4u }, SimpleTime{} ).tm_mday == 30 );
    }

    TEST_CASE( "Sun date normalization stays in the sun year across the year boundary", "[sun][determinism]" )
    {
        std::tm forward = MakeSunDateTime( SimpleDate{ 31u, 12u }, SimpleTime{ 23u, 59u } );
        forward.tm_sec += 61;
        NormalizeSunDateTime( forward );
        CHECK( forward.tm_year == Config::DayNight::SUN_YEAR - 1900 );
        CHECK( forward.tm_mon == 0 );
        CHECK( forward.tm_mday == 1 );
        CHECK( forward.tm_hour == 0 );
        CHECK( forward.tm_min == 0 );
        CHECK( forward.tm_sec == 1 );

        std::tm backward = MakeSunDateTime( SimpleDate{ 1u, 1u }, SimpleTime{ 0u, 0u } );
        backward.tm_sec -= 1;
        NormalizeSunDateTime( backward );
        CHECK( backward.tm_year == Config::DayNight::SUN_YEAR - 1900 );
        CHECK( backward.tm_mon == 11 );
        CHECK( backward.tm_mday == 31 );
        CHECK( backward.tm_hour == 23 );
        CHECK( backward.tm_min == 59 );
        CHECK( backward.tm_sec == 59 );
    }

    TEST_CASE( "The sky light follows the sun in small steps, and in smaller ones while the sun is low", "[sun][sky]" )
    {
        using namespace Config::DayNight;
        const auto direction = []( const F32 altitude )
        {
            const F32 radians = Angle::to_RADIANS( Angle::DEGREES_F{ altitude } ).value;
            return float3{ std::cos( radians ), std::sin( radians ), 0.f };
        };
        const auto capturesBetween = [&direction]( const F32 from, const F32 to )
        {
            U32 count = 0u;
            float3 captured = direction( from );
            for ( U32 i = 1u; i <= 1000u; ++i )
            {
                const float3 sun = direction( from + ( to - from ) * to_F32( i ) / 1000.f );
                if ( SkyLightOutdated( captured, sun ) )
                {
                    captured = sun;
                    ++count;
                }
            }
            return count;
        };

        CHECK( SkyLightOutdated( VECTOR3_ZERO, direction( 45.f ) ) );
        for ( const F32 altitude : { -80.f, -5.f, 0.f, 5.f, 45.f, 89.f } )
        {
            CAPTURE( altitude );
            const bool lowSun = altitude > SKY_LIGHT_LOW_SUN_MIN_DEGREES && altitude < SKY_LIGHT_LOW_SUN_MAX_DEGREES;
            const F32 step = lowSun ? SKY_LIGHT_LOW_SUN_STEP_DEGREES : SKY_LIGHT_SUN_STEP_DEGREES;
            CHECK_FALSE( SkyLightOutdated( direction( altitude ), direction( altitude ) ) );
            for ( const F32 side : { -1.f, 1.f } )
            {
                CHECK_FALSE( SkyLightOutdated( direction( altitude + side * step * 0.9f ), direction( altitude ) ) );
                CHECK( SkyLightOutdated( direction( altitude + side * step * 1.1f ), direction( altitude ) ) );
            }
        }

        CHECK( capturesBetween( 9.f, -11.f ) >= 30u );
        CHECK( capturesBetween( -11.f, 9.f ) >= 30u );
        CHECK( capturesBetween( 60.f, 40.f ) <= 7u );
        CHECK( capturesBetween( -40.f, -60.f ) <= 7u );
    }

    TEST_CASE( "The sky light follows edits of the light at once", "[sun][sky]" )
    {
        const float3 noon = WORLD_Y_AXIS;
        const FColour3 white{ 1.f, 1.f, 1.f };
        const SkyLightSource captured{ ._toSun = noon, ._light = white * 0.3f };

        CHECK( SkyLightOutdated( SkyLightSource{}, captured ) );
        CHECK_FALSE( SkyLightOutdated( captured, captured ) );
        CHECK( SkyLightOutdated( captured, SkyLightSource{ ._toSun = noon, ._light = white * 0.31f } ) );
        CHECK( SkyLightOutdated( captured, SkyLightSource{ ._toSun = noon, ._light = FColour3{ 0.3f, 0.3f, 0.2f } } ) );
        CHECK( SkyLightOutdated( captured, SkyLightSource{ ._toSun = noon, ._light = white * 0.f } ) );
        CHECK( SkyLightOutdated( captured, SkyLightSource{ ._toSun = -noon, ._light = captured._light } ) );
    }

    TEST_CASE( "Sun declination matches the solstices and the March equinox", "[sun][determinism]" )
    {
        const SimpleTime noon{ 12u, 0u };

        const auto declination = []( const SimpleDate date, const SimpleTime time )
        {
            return SunPosition::CalculateSunPosition( MakeSunDateTime( date, time ), 51.4545f, -2.5879f ).declination;
        };

        CHECK( declination( SimpleDate{ 21u, 6u }, noon ) == Catch::Approx( 23.44f ).margin( 0.5f ) );
        CHECK( declination( SimpleDate{ 21u, 12u }, noon ) == Catch::Approx( -23.44f ).margin( 0.5f ) );
        CHECK( declination( SimpleDate{ 20u, 3u }, noon ) == Catch::Approx( 0.f ).margin( 0.5f ) );
    }

    TEST_CASE( "The haze turns dark before the sun sets", "[sun][sky]" )
    {
        const auto darkness = []( const F32 degrees )
        {
            return Sun::HazeDarkness( Angle::to_RADIANS( Angle::DEGREES_F{ degrees } ) );
        };
        CHECK( darkness( 90.f ) == 0.f );
        CHECK( darkness( 9.f ) == 0.f );
        CHECK( darkness( 5.f ) > 0.8f );
        CHECK( darkness( 5.f ) < 1.f );
        CHECK( darkness( 2.f ) == 1.f );
        CHECK( darkness( -90.f ) == 1.f );
        for ( I32 degrees = 90; degrees > -90; --degrees )
        {
            CHECK( darkness( to_F32( degrees - 1 ) ) >= darkness( to_F32( degrees ) ) );
        }
    }

    TEST_CASE( "The glow in the haze is warmest for a low sun and neutral for the moon", "[sun][sky][fog]" )
    {
        const auto redOverBlue = []( const F32 degrees )
        {
            const FColour3 tint = Sun::HazeGlowTint( Angle::to_RADIANS( Angle::DEGREES_F{ degrees } ) );
            return tint.r / tint.b;
        };
        CHECK( redOverBlue( 60.f ) > 1.f );
        CHECK( redOverBlue( 5.f ) > redOverBlue( 60.f ) );
        CHECK( redOverBlue( -5.f ) == 1.f );
    }

    TEST_CASE( "The longitude alone decides the time zone", "[sun][determinism][timezone]" )
    {
        CHECK( SunPosition::UTCOffsetHours( -2.5879f ) == 0.0 );
        CHECK( SunPosition::UTCOffsetHours( 8.1203f ) == 1.0 );
        CHECK( SunPosition::UTCOffsetHours( -74.f ) == -5.0 );
        CHECK( SunPosition::UTCOffsetHours( 180.f ) == 12.0 );

        const auto at = []( const U8 hour, const Angle::DEGREES_F longitude )
        {
            const std::tm dateTime = MakeSunDateTime( SimpleDate{ 21u, 6u }, SimpleTime{ hour, 0u } );
            return SunPosition::CalculateSunPosition( dateTime, 51.4545f, longitude );
        };
        const SunInfo here = at( 15u, 0.f );
        const SunInfo sameClockFurtherEast = at( 15u, 45.f );
        CHECK( sameClockFurtherEast.altitude.value == Catch::Approx( here.altitude.value ).margin( 1e-3f ) );
        CHECK( sameClockFurtherEast.azimuth.value == Catch::Approx( here.azimuth.value ).margin( 1e-3f ) );
    }

    TEST_CASE( "The time zone of the computer does not move the sun", "[sun][determinism][timezone]" )
    {
        const auto afternoonSun = []()
        {
            std::tm dateTime = MakeSunDateTime( SimpleDate{ 21u, 6u }, SimpleTime{ 15u, 0u } );
            NormalizeSunDateTime( dateTime );
            Sun sun;
            sun.SetLocation( -2.5879f, 51.4545f );
            sun.SetDate( dateTime );
            return sun.GetDetails();
        };

        const SunInfo here = afternoonSun();
        const ScopedTimeZone zone{ g_zoneWithSummerTime };
        const SunInfo elsewhere = afternoonSun();
        CHECK( elsewhere.altitude.value == here.altitude.value );
        CHECK( elsewhere.azimuth.value == here.azimuth.value );
        CHECK( elsewhere.noonTime._hour == here.noonTime._hour );
    }

    TEST_CASE( "A scene's clock never skips or repeats an hour", "[sun][determinism][timezone]" )
    {
        const ScopedTimeZone zone{ g_zoneWithSummerTime };
        constexpr I32 hoursPerYear = 365 * 24;

        std::tm clock = MakeSunDateTime( SimpleDate{ 1u, 1u }, SimpleTime{ 0u, 30u } );
        I32 wrongHours = 0;
        for ( I32 hour = 0; hour < hoursPerYear; ++hour )
        {
            NormalizeSunDateTime( clock );
            wrongHours += ( clock.tm_hour != hour % 24 || clock.tm_yday != hour / 24 ) ? 1 : 0;
            clock.tm_sec += 3600;
        }
        CHECK( wrongHours == 0 );
    }

    TEST_CASE( "Darkness follows the height of the sun", "[sun][sky]" )
    {
        const auto darkness = []( const F32 degrees )
        {
            return Sun::Darkness( Angle::to_RADIANS( Angle::DEGREES_F{ degrees } ) );
        };
        CHECK( darkness( 90.f ) == 0.f );
        CHECK( darkness( 9.f ) == 0.f );
        CHECK( darkness( 0.f ) == Catch::Approx( 0.4425f ) );
        CHECK( darkness( -12.f ) == 1.f );
        CHECK( darkness( -90.f ) == 1.f );
        for ( I32 degrees = 90; degrees > -90; --degrees )
        {
            CHECK( darkness( to_F32( degrees - 1 ) ) >= darkness( to_F32( degrees ) ) );
        }
    }

    TEST_CASE( "Dusk lasts while neither the sun nor the moon gives its full ambient light", "[sun][sky]" )
    {
        // The light travels away from the sun by day and from the moon, opposite the sun, by night
        const auto duskAt = []( const F32 degrees )
        {
            const Angle::RADIANS_F altitude = Angle::to_RADIANS( Angle::DEGREES_F{ degrees } );
            const F32 height = std::abs( std::sin( altitude.value ) );
            return Sun::Dusk( altitude, float3{ std::sqrt( 1.f - height * height ), -height, 0.f } );
        };

        CHECK( duskAt( 0.f ) == Catch::Approx( 1.f ) );
        for ( const F32 degrees : { 10.f, 45.f, -10.f, -45.f } )
        {
            CHECK( duskAt( degrees ) == Catch::Approx( 0.f ).margin( 0.0001f ) );
        }

        for ( I32 degrees = 1; degrees < 10; ++degrees )
        {
            CAPTURE( degrees );
            CHECK( duskAt( to_F32( degrees ) ) < duskAt( to_F32( degrees - 1 ) ) );
            CHECK( duskAt( to_F32( -degrees ) ) < duskAt( to_F32( 1 - degrees ) ) );
        }
    }

    TEST_CASE( "Sunrise, noon and sunset are clock times at every longitude and latitude", "[sun][determinism]" )
    {
        const SimpleTime noon{ 12u, 0u };

        const auto minutesOfDay = []( const SimpleTime time )
        {
            return to_I32( time._hour ) * 60 + to_I32( time._minutes );
        };

        // The polar latitudes cover a day with no sunrise and a day with no sunset.
        for ( const SimpleDate date : { SimpleDate{ 21u, 6u }, SimpleDate{ 21u, 12u } } )
        {
            const std::tm dateTime = MakeSunDateTime( date, noon );

            for ( I32 hourAngle = -12; hourAngle <= 12; ++hourAngle )
            {
                const F32 longitude = to_F32( hourAngle ) * 15.f;
                const I32 equatorNoon = minutesOfDay( SunPosition::CalculateSunPosition( dateTime, 0.f, longitude ).noonTime );
                CHECK( equatorNoon == Catch::Approx( 720 ).margin( 5 ) );

                for ( const F32 latitude : { -80.f, 0.f, 51.4545f, 80.f } )
                {
                    const SunInfo info = SunPosition::CalculateSunPosition( dateTime, latitude, longitude );

                    CAPTURE( to_U32( date._month ), latitude, longitude );
                    for ( const SimpleTime time : { info.sunriseTime, info.noonTime, info.sunsetTime } )
                    {
                        CHECK( to_U32( time._hour ) < 24u );
                        CHECK( to_U32( time._minutes ) < 60u );
                    }

                    // Solar noon depends on the longitude and the date, never on the latitude
                    const I32 noonDrift = std::abs( minutesOfDay( info.noonTime ) - equatorNoon );
                    CHECK( ( noonDrift <= 1 || noonDrift >= 1439 ) );
                }
            }
        }
    }

    namespace
    {
        constexpr D64 TICK_SECONDS = 1.0 / 60.0;

        [[nodiscard]] float3 SunDirection( Sun& sun, const SunClock& clock )
        {
            std::tm dateTime = clock.dateTime();
            sun.SetDate( dateTime, clock.secondFraction() );
            return sun.GetSunPosition();
        }

        [[nodiscard]] F32 DegreesBetween( const float3& a, const float3& b )
        {
            return Angle::to_DEGREES( Angle::RADIANS_F{ 2.f * std::asin( std::min( ( a - b ).length() * 0.5f, 1.f ) ) } ).value;
        }

        [[nodiscard]] D64 SecondsOfDay( const SunClock& clock )
        {
            const std::tm& time = clock.dateTime();
            return time.tm_hour * 3600.0 + time.tm_min * 60.0 + time.tm_sec + clock.secondFraction();
        }
    } // namespace

    TEST_CASE( "The day/night cycle moves the sun in steps too small to see", "[sun]" )
    {
        const F32 speed    = GENERATE( 1.f, 24.f, 72.f, -1.f, -72.f );
        const F32 latitude = GENERATE( 0.f, 51.4545f );
        CAPTURE( speed, latitude );

        // An equinox, when the sun crosses the sky fastest, and six hours before a midnight
        SunClock clock;
        clock.set( SimpleDate{ 20u, 3u }, SimpleTime{ 18u, 0u } );
        Sun sun;
        sun.SetLocation( 0.f, latitude );

        const D64 step  = to_D64( speed ) * TICK_SECONDS;
        const U32 ticks = to_U32( 86400.0 / std::abs( step ) );
        float3 shown    = SunDirection( sun, clock );
        F32 largest     = 0.f;
        U32 moves       = 0u;
        for ( U32 tick = 0u; tick < ticks; ++tick )
        {
            if ( clock.advance( step ) )
            {
                const float3 next = SunDirection( sun, clock );
                largest           = std::max( largest, DegreesBetween( shown, next ) );
                shown             = next;
                ++moves;
            }
        }
        // The equation of time makes the sun a little faster than the clock on some days
        CHECK( largest <= Config::DayNight::SUN_STEP_DEGREES * 1.01f );
        // A move can come up to one tick early. No more often than that, so slow cycles leave the shadows alone most of the time.
        const F32 shortest = Config::DayNight::SUN_STEP_DEGREES - to_F32( std::abs( step ) / 240.0 );
        CHECK( largest > shortest * 0.99f );
        CHECK( moves <= to_U32( 360.f / shortest * 1.01f ) );
        // No time gets lost
        const D64 behind = std::abs( std::remainder( SecondsOfDay( clock ) - 18.0 * 3600.0, 86400.0 ) );
        CHECK( behind <= Config::DayNight::SUN_STEP_DEGREES * 240.0 * 1.01 );
        CHECK( clock.dateTime().tm_mday == ( speed > 0.f ? 21 : 19 ) );
    }

    TEST_CASE( "A change of the day/night speed does not make the sun jump", "[sun]" )
    {
        constexpr D64 TICK = 1.0 / 30.0;
        constexpr U32 TICKS_BEFORE = 141u; // Almost a whole step pending at real-time speed
        constexpr U32 TICKS_AFTER  = 60u;

        const auto [before, after] = GENERATE( std::pair{ 1.0, 72.0 }, std::pair{ 72.0, 1.0 }, std::pair{ -1.0, -72.0 }, std::pair{ 1.0, -72.0 } );
        CAPTURE( before, after );

        SunClock clock;
        clock.set( SimpleDate{ 20u, 3u }, SimpleTime{ 18u, 0u } );
        Sun sun;
        sun.SetLocation( 0.f, 0.f );

        float3 shown = SunDirection( sun, clock );
        F32 largest  = 0.f;
        for ( U32 tick = 0u; tick < TICKS_BEFORE + TICKS_AFTER; ++tick )
        {
            if ( clock.advance( ( tick < TICKS_BEFORE ? before : after ) * TICK ) )
            {
                const float3 next = SunDirection( sun, clock );
                largest           = std::max( largest, DegreesBetween( shown, next ) );
                shown             = next;
            }
        }
        CHECK( largest > 0.f );
        CHECK( largest <= Config::DayNight::SUN_STEP_DEGREES * 1.01f );

        const D64 expected = 18.0 * 3600.0 + ( before * TICKS_BEFORE + after * TICKS_AFTER ) * TICK;
        CHECK( std::abs( SecondsOfDay( clock ) - expected ) <= Config::DayNight::SUN_STEP_DEGREES * 240.0 * 1.01 );
    }

    TEST_CASE( "The sun moves on every tick of a very fast cycle and never without one", "[sun]" )
    {
        SunClock clock;
        clock.set( SimpleDate{ 21u, 6u }, SimpleTime{ 12u, 0u } );
        for ( U32 tick = 0u; tick < 600u; ++tick )
        {
            REQUIRE_FALSE( clock.advance( 0.0 ) );
        }
        CHECK( SecondsOfDay( clock ) == 43200.0 );

        for ( U32 tick = 0u; tick < 60u; ++tick )
        {
            REQUIRE( clock.advance( 500.0 * TICK_SECONDS ) );
        }
        CHECK( SecondsOfDay( clock ) == Catch::Approx( 43700.0 ) );

        // Paused in between two moves
        REQUIRE_FALSE( clock.advance( TICK_SECONDS ) );
        CHECK_FALSE( clock.advance( 0.0 ) );
    }

    TEST_CASE( "A sun set to an exact time moves in the steps of the cycle and depends on that time only", "[sun]" )
    {
        constexpr SimpleDate DATE{ 21u, 6u };
        constexpr D64 HALF_STEP_SECONDS = Config::DayNight::SUN_STEP_DEGREES * 240.0 * 0.5;

        SECTION( "Setting it on every tick rarely moves the sun" )
        {
            const D64 speed = GENERATE( 1.0, 72.0, -72.0 );
            CAPTURE( speed );
            constexpr U32 TICKS = 36'000u;
            constexpr D64 START = 18.0 * 3600.0;

            SunClock clock;
            CHECK( clock.follow( DATE, START ) );
            U32 moves    = 0u;
            D64 farthest = 0.0;
            for ( U32 tick = 1u; tick <= TICKS; ++tick )
            {
                const D64 seconds = START + tick * speed * TICK_SECONDS;
                moves += clock.follow( DATE, seconds ) ? 1u : 0u;
                farthest = std::max( farthest, std::abs( std::remainder( clock.secondsOfDay() - seconds, 86400.0 ) ) );
            }
            CHECK( farthest <= HALF_STEP_SECONDS * 1.001 );
            CHECK( moves > 0u );
            CHECK( moves <= to_U32( TICKS * std::abs( speed ) * TICK_SECONDS / ( 2.0 * HALF_STEP_SECONDS ) ) + 1u );

            // A clock with another past that jumps to the same time
            const D64 seconds = START + TICKS * speed * TICK_SECONDS;
            SunClock other;
            other.set( SimpleDate{ 3u, 11u }, SimpleTime{ 7u, 11u } );
            DIVIDE_UNUSED( other.advance( 1234.5 ) );
            CHECK( other.follow( DATE, seconds ) );
            CHECK( other.dateTime().tm_mday == clock.dateTime().tm_mday );
            CHECK( other.secondsOfDay() == clock.secondsOfDay() );
            CHECK_FALSE( other.follow( DATE, seconds ) );
        }
        SECTION( "The time can lie on another day" )
        {
            SunClock clock;
            CHECK( clock.follow( SimpleDate{ 31u, 12u }, 25.0 * 3600.0 ) );
            CHECK( clock.dateTime().tm_year == Config::DayNight::SUN_YEAR - 1900 );
            CHECK( clock.dateTime().tm_mon == 0 );
            CHECK( clock.dateTime().tm_mday == 1 );
            CHECK( clock.secondsOfDay() == 3600.0 );

            // The same time of the next day is another place of the sun
            CHECK( clock.follow( SimpleDate{ 31u, 12u }, 49.0 * 3600.0 ) );
            CHECK( clock.dateTime().tm_mday == 2 );

            CHECK( clock.follow( DATE, -3600.0 ) );
            CHECK( clock.dateTime().tm_mday == 20 );
            CHECK( clock.secondsOfDay() == 23.0 * 3600.0 );

            // The year has no leap day in either direction
            CHECK( clock.follow( SimpleDate{ 1u, 1u }, -364.0 * 86400.0 ) );
            CHECK( clock.dateTime().tm_mon == 0 );
            CHECK( clock.dateTime().tm_mday == 2 );

            // A clock that ran for a very long time
            CHECK( clock.follow( DATE, 86400.0 * 365.0 * 1000.0 + 3600.0 ) );
            CHECK( clock.dateTime().tm_mday == 21 );
            CHECK( clock.secondsOfDay() == 3600.0 );
        }
        SECTION( "The day/night cycle goes on from it" )
        {
            SunClock clock;
            clock.set( DATE, SimpleTime{ 9u, 0u } );
            DIVIDE_UNUSED( clock.advance( 1.0 ) );
            CHECK( clock.follow( DATE, 12.0 * 3600.0 ) );
            CHECK( clock.advance( 500.0 ) );
            CHECK( clock.secondsOfDay() == Catch::Approx( 12.0 * 3600.0 + 500.0 ).epsilon( 1e-9 ) );
        }
    }

    TEST_CASE( "The time between two suns counts their dates but not a wrap at midnight", "[sun]" )
    {
        constexpr SimpleDate DATE{ 21u, 6u };
        constexpr D64 HOUR = 3600.0;
        constexpr D64 DAY  = 24.0 * HOUR;
        const SunClock noon = ClockAt( DATE, 12.0 * HOUR );

        CHECK( noon.secondsSince( noon ) == 0.0 );
        CHECK( ClockAt( DATE, 13.0 * HOUR ).secondsSince( noon ) == HOUR );
        CHECK( noon.secondsSince( ClockAt( DATE, 13.0 * HOUR ) ) == -HOUR );

        // The same hour in another season
        CHECK( ClockAt( DATE, 12.0 * HOUR + 90.0 * DAY ).secondsSince( noon ) == 90.0 * DAY );
        CHECK( ClockAt( SimpleDate{ 19u, 9u }, 12.0 * HOUR ).secondsSince( noon ) == 90.0 * DAY );
        CHECK( noon.secondsSince( ClockAt( DATE, 12.0 * HOUR + 90.0 * DAY ) ) == -90.0 * DAY );
        CHECK( ClockAt( DATE, 12.0 * HOUR + 2.0 * DAY ).secondsSince( noon ) == 2.0 * DAY );
        CHECK( ClockAt( DATE, 13.0 * HOUR + DAY ).secondsSince( noon ) == DAY + HOUR );
        CHECK( noon.secondsSince( ClockAt( DATE, 13.0 * HOUR + DAY ) ) == -DAY - HOUR );

        // From a time between two steps to just over a day later
        for ( const D64 start : { 4.5, 4.7995 } )
        {
            SunClock advanced = ClockAt( DATE, 0.0 );
            REQUIRE( advanced.advance( start ) );
            const D64 passed = ClockAt( DATE, DAY + 4.8 ).secondsSince( advanced );
            CHECK_THAT( passed, Catch::Matchers::WithinAbs( DAY + 4.8 - start, 1e-6 ) );
        }

        // Over midnight, on the same date, on the next one and over the end of the year
        const SunClock late = ClockAt( DATE, 23.0 * HOUR );
        CHECK( ClockAt( DATE, HOUR ).secondsSince( late ) == 2.0 * HOUR );
        CHECK( ClockAt( DATE, 25.0 * HOUR ).secondsSince( late ) == 2.0 * HOUR );
        CHECK( ClockAt( DATE, HOUR ).secondsSince( ClockAt( DATE, 25.0 * HOUR ) ) == 0.0 );
        const SunClock newYearsEve = ClockAt( SimpleDate{ 31u, 12u }, 23.0 * HOUR );
        CHECK( ClockAt( SimpleDate{ 1u, 1u }, HOUR ).secondsSince( newYearsEve ) == 2.0 * HOUR );
    }

    TEST_CASE( "The sun follows seconds and their fractions", "[sun]" )
    {
        std::tm dateTime = MakeSunDateTime( SimpleDate{ 20u, 3u }, SimpleTime{ 9u, 0u } );
        Sun sun;
        sun.SetDate( dateTime );
        const float3 hour = sun.GetSunPosition();

        dateTime.tm_sec = 5;
        sun.SetDate( dateTime );
        const float3 fiveSeconds = sun.GetSunPosition();
        CHECK( DegreesBetween( hour, fiveSeconds ) == Catch::Approx( 5.0 / 240.0 ).epsilon( 0.02 ) );

        sun.SetDate( dateTime, 5.0 );
        CHECK( DegreesBetween( hour, sun.GetSunPosition() ) == Catch::Approx( 10.0 / 240.0 ).epsilon( 0.02 ) );
        sun.SetDate( dateTime, 0.5 );
        CHECK( DegreesBetween( fiveSeconds, sun.GetSunPosition() ) == Catch::Approx( 0.5 / 240.0 ).epsilon( 0.05 ) );
    }
} // namespace Divide
