// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Kernel.h"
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
}
