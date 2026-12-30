// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Time/Headers/ProfileTimer.h"

namespace Divide
{
    namespace
    {
        using TimerSlots = std::array<Time::ProfileTimer*, 64>;

        [[nodiscard]] TimerSlots FirstFreeTimers()
        {
            TimerSlots slots{};
            for ( Time::ProfileTimer*& timer : slots )
            {
                timer = &Time::ADD_TIMER( "Free Slot" );
            }
            for ( Time::ProfileTimer* timer : slots )
            {
                Time::ProfileTimer::removeTimer( *timer );
            }
            return slots;
        }

        [[nodiscard]] U8 RunFrame( LoopTimingData& timingInOut, const U64 frameTimeUS )
        {
            timingInOut.update( timingInOut.appCurrentTimeUS() + frameTimeUS, FIXED_UPDATE_RATE_US );
            while ( timingInOut.accumulator() >= FIXED_UPDATE_RATE_US && timingInOut.finishTick() )
            {
            }
            return timingInOut.updateLoops();
        }
    }

    TEST_CASE( "A destroyed kernel gives its profile timers back", "[kernel][timing]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        const TimerSlots before = FirstFreeTimers();
        {
            Application app;
            Kernel kernel{ EngineCommandLine{}, app };
            CHECK( FirstFreeTimers() != before );

            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            kernel.platformContext().terminate();
        }
        CHECK( FirstFreeTimers() == before );
    }

    TEST_CASE( "A frame at the tick limit does not bring the next tick forward", "[kernel][timing]" )
    {
        constexpr U64 LEFTOVER_US = 4u;
        constexpr U64 SHORT_FRAME_US = 1000u;

        LoopTimingData timing{};
        CHECK( RunFrame( timing, MAX_TICKS_PER_FRAME * FIXED_UPDATE_RATE_US + LEFTOVER_US ) == MAX_TICKS_PER_FRAME );
        CHECK( timing.accumulator() == LEFTOVER_US );
        CHECK( RunFrame( timing, SHORT_FRAME_US ) == 0u );
        CHECK( RunFrame( timing, FIXED_UPDATE_RATE_US - SHORT_FRAME_US ) == 1u );
    }

    TEST_CASE( "A frame past the tick limit leaves one tick for the next", "[kernel][timing]" )
    {
        LoopTimingData timing{};
        CHECK( RunFrame( timing, MAX_FRAME_TIME_US ) == MAX_TICKS_PER_FRAME );
        CHECK( timing.accumulator() == FIXED_UPDATE_RATE_US );
        CHECK( RunFrame( timing, 1u ) == 1u );
        CHECK( RunFrame( timing, 1u ) == 0u );
    }
}
