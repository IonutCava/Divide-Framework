// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Environment/Sky/Headers/Sun.h"

namespace Divide
{
    TEST_CASE( "Sun date and time come only from scene data", "[sun][determinism]" )
    {
        const std::tm dateTime = MakeSunDateTime( SimpleDate{ 7u, 12u }, SimpleTime{ 14u, 30u } );
        CHECK( dateTime.tm_year == Config::DayNight::SUN_YEAR - 1900 );
        CHECK( dateTime.tm_mon == 11 );
        CHECK( dateTime.tm_mday == 7 );
        CHECK( dateTime.tm_hour == 14 );
        CHECK( dateTime.tm_min == 30 );
        CHECK( dateTime.tm_sec == 0 );
        CHECK( dateTime.tm_isdst == -1 );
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

        // The machine's time zone moves the instant by at most 14 hours, which changes the declination by less than the margin.
        const auto declination = []( const SimpleDate date, const SimpleTime time )
        {
            return SunPosition::CalculateSunPosition( MakeSunDateTime( date, time ), 51.4545f, -2.5879f ).declination;
        };

        CHECK( declination( SimpleDate{ 21u, 6u }, noon ) == Catch::Approx( 23.44f ).margin( 0.5f ) );
        CHECK( declination( SimpleDate{ 21u, 12u }, noon ) == Catch::Approx( -23.44f ).margin( 0.5f ) );
        CHECK( declination( SimpleDate{ 20u, 3u }, noon ) == Catch::Approx( 0.f ).margin( 0.5f ) );
    }

    TEST_CASE( "Sunrise, noon and sunset are clock times at every longitude and latitude", "[sun][determinism]" )
    {
        const SimpleTime noon{ 12u, 0u };

        const auto minutesOfDay = []( const SimpleTime time )
        {
            return to_I32( time._hour ) * 60 + to_I32( time._minutes );
        };

        // The times are in the machine's time zone, so a place far east or west of it has them on the day before or after.
        // The polar latitudes cover a day with no sunrise and a day with no sunset.
        for ( const SimpleDate date : { SimpleDate{ 21u, 6u }, SimpleDate{ 21u, 12u } } )
        {
            const std::tm dateTime = MakeSunDateTime( date, noon );

            for ( I32 hourAngle = -12; hourAngle <= 12; ++hourAngle )
            {
                const F32 longitude = to_F32( hourAngle ) * 15.f;
                const I32 equatorNoon = minutesOfDay( SunPosition::CalculateSunPosition( dateTime, 0.f, longitude ).noonTime );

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

#if defined(IS_MACOS_BUILD)

#include <cstdlib>
#include <ctime>

namespace
{
    class ScopedTimeZone
    {
    public:
        ScopedTimeZone()
        {
            if (const char* zone = std::getenv("TZ"))
            {
                _hadPrevious = true;
                _previous = zone;
            }
        }

        ~ScopedTimeZone()
        {
            if (_hadPrevious)
            {
                (void)::setenv("TZ", _previous.c_str(), 1);
            }
            else
            {
                (void)::unsetenv("TZ");
            }
            ::tzset();
        }

        void set(const char* zone)
        {
            REQUIRE(::setenv("TZ", zone, 1) == 0);
            ::tzset();
        }

    private:
        bool _hadPrevious = false;
        std::string _previous;
    };
}

TEST_CASE("Sun uses the local UTC offset for the requested instant", "[sun][timezone]")
{
    ScopedTimeZone timeZone;

    const auto verifyOffset = [&timeZone](const char* zone, const int month, const int day,
                                          const int hour, const int minute, const int offsetMinutes)
    {
        std::tm dateTime{};
        dateTime.tm_year = 2024 - 1900;
        dateTime.tm_mon = month - 1;
        dateTime.tm_mday = day;
        dateTime.tm_hour = hour;
        dateTime.tm_min = minute;

        timeZone.set("UTC0");
        const auto utc = Divide::SunPosition::CalculateSunPosition(dateTime, 0.f, 0.f);
        timeZone.set(zone);
        const auto local = Divide::SunPosition::CalculateSunPosition(dateTime, 0.f, 0.f);

        const auto minutes = [](const Divide::SimpleTime time)
        {
            return static_cast<int>(time._hour) * 60 + static_cast<int>(time._minutes);
        };
        const int actual = (minutes(local.noonTime) - minutes(utc.noonTime) + 1440) % 1440;
        const int expected = (offsetMinutes + 1440) % 1440;
        const int difference = std::abs(actual - expected);
        CAPTURE(zone, month, day, hour, minute, actual, expected);
        CHECK((difference <= 1 || difference >= 1439));
    };

    verifyOffset("UTC0", 1, 1, 0, 1, 0);
    verifyOffset("EST5", 1, 1, 0, 1, -300);
    verifyOffset("NPT-5:45", 1, 15, 12, 0, 345);
    verifyOffset("LINT-14", 12, 31, 23, 59, 840);

    constexpr const char* eastern = "EST5EDT,M3.2.0/2,M11.1.0/2";
    verifyOffset(eastern, 1, 15, 12, 0, -300);
    verifyOffset(eastern, 7, 15, 12, 0, -240);
    verifyOffset(eastern, 3, 10, 6, 59, -300);
    verifyOffset(eastern, 3, 10, 7, 0, -240);
    verifyOffset(eastern, 11, 3, 5, 59, -240);
    verifyOffset(eastern, 11, 3, 6, 0, -300);
}
#endif //IS_MACOS_BUILD
