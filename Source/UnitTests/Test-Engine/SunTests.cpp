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

    TEST_CASE( "Default sun date is the northern summer solstice", "[sun][determinism]" )
    {
        const SimpleDate defaultDate{ Config::DayNight::DEFAULT_SUN_DAY, Config::DayNight::DEFAULT_SUN_MONTH };
        const SimpleTime noon{ 12u, 0u };

        // Declination depends only on the date, not on the machine's time zone.
        const auto declination = []( const SimpleDate date, const SimpleTime time )
        {
            return SunPosition::CalculateSunPosition( MakeSunDateTime( date, time ), 51.4545f, -2.5879f ).declination;
        };

        CHECK( declination( defaultDate, noon ) == Catch::Approx( 23.44f ).margin( 0.5f ) );
        CHECK( declination( SimpleDate{ 21u, 12u }, noon ) == Catch::Approx( -23.44f ).margin( 0.5f ) );
        CHECK( declination( SimpleDate{ 20u, 3u }, noon ) == Catch::Approx( 0.f ).margin( 0.5f ) );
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
