// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Physics/Headers/PhysicsAPIWrapper.h"

namespace Divide
{
    TEST_CASE( "Fixed physics steps are consumed from the accumulator", "[physics]" )
    {
        constexpr F32 step = 1.f / 60.f;
        constexpr U32 maxSteps = 4u;

        SECTION( "Less than one step runs nothing and keeps the accumulated time" )
        {
            F32 accumulator = step * 0.5f;
            CHECK( ConsumeFixedSteps( accumulator, step, maxSteps ) == 0u );
            CHECK( accumulator == Catch::Approx( step * 0.5f ) );
        }

        SECTION( "Every whole step runs and the remainder carries over" )
        {
            F32 accumulator = step * 3.5f;
            CHECK( ConsumeFixedSteps( accumulator, step, maxSteps ) == 3u );
            CHECK( accumulator == Catch::Approx( step * 0.5f ).margin( 1e-5f ) );
        }

        SECTION( "A backlog beyond the cap runs the cap and drops the rest" )
        {
            F32 accumulator = step * 100.25f;
            CHECK( ConsumeFixedSteps( accumulator, step, maxSteps ) == maxSteps );
            CHECK( accumulator >= 0.f );
            CHECK( accumulator < step );
        }

        SECTION( "A non-positive step never runs" )
        {
            F32 accumulator = 1.f;
            CHECK( ConsumeFixedSteps( accumulator, 0.f, maxSteps ) == 0u );
            CHECK( ConsumeFixedSteps( accumulator, -step, maxSteps ) == 0u );
            CHECK( accumulator == Catch::Approx( 1.f ) );
        }
    }
} //namespace Divide
