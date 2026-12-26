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
} // namespace Divide
