// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/RenderSmokeTest.h"

namespace Divide
{
    namespace
    {
        constexpr U64 FRAME_US = 6'944u;

        struct Run
        {
            U64 _ticks       = 0u;
            U64 _simulatedUS = 0u;
        };

        /// Frames as the main loop runs them
        [[nodiscard]] Run RunFrames( LoopTimingData& timing, const U64 firstFrame, const U64 frames )
        {
            Run run{};
            for ( U64 frame = firstFrame; frame < firstFrame + frames; ++frame )
            {
                timing.update( ( frame + 1u ) * FRAME_US, FIXED_UPDATE_RATE_US );
                CHECK( timing.appTimeDeltaUS() == FRAME_US );
                while ( timing.accumulator() >= FIXED_UPDATE_RATE_US )
                {
                    timing.accumulator( timing.accumulator() - FIXED_UPDATE_RATE_US );
                    run._simulatedUS += timing.gameTimeDeltaUS();
                    ++run._ticks;
                }
            }
            return run;
        }
    } // namespace

    TEST_CASE( "The normal tick rate loses no microsecond", "[loop_timing]" )
    {
        LoopTimingData timing{};
        timing.freezeGameTime( false );
        // Also after another rate
        timing.tickRate( 1.01f );
        timing.tickRate( 1.f );
        for ( U64 now = 0u, i = 0u; i < 1'000u; ++i )
        {
            const U64 frameUS = 1u + i * 7'919u % 40'000u;
            now += frameUS;
            const U64 before = timing.accumulator();
            timing.update( now, FIXED_UPDATE_RATE_US );
            CHECK( timing.accumulator() - before == frameUS );
        }
    }

    TEST_CASE( "The tick rate changes how often ticks come, not what they simulate", "[loop_timing]" )
    {
        constexpr U64 FRAMES = 14'400u;
        const F32 rate = GENERATE( 0.99f, 1.f, 1.01f );
        CAPTURE( rate );
        LoopTimingData timing{};
        timing.freezeGameTime( false );
        timing.tickRate( rate );

        const Run run = RunFrames( timing, 0u, FRAMES );
        const D64 expected = to_D64( FRAMES * FRAME_US ) / to_D64( FIXED_UPDATE_RATE_US ) * rate;
        CHECK( std::abs( to_D64( run._ticks ) - expected ) <= 1.5 );
        CHECK( run._simulatedUS == run._ticks * FIXED_UPDATE_RATE_US );
        CHECK( timing.appCurrentTimeUS() == FRAMES * FRAME_US );
    }

    TEST_CASE( "A small change of the tick rate adds up over short frames", "[loop_timing]" )
    {
        constexpr U64 SHORT_FRAME_US = 4'000u;
        constexpr U64 FRAMES         = 150'000u; // Ten minutes
        const F32 rate = GENERATE( 0.9999f, 1.0001f );
        CAPTURE( rate );
        LoopTimingData timing{};
        timing.freezeGameTime( false );
        timing.tickRate( rate );
        for ( U64 frame = 1u; frame <= FRAMES; ++frame )
        {
            timing.update( frame * SHORT_FRAME_US, FIXED_UPDATE_RATE_US );
        }
        const D64 expected = to_D64( FRAMES * SHORT_FRAME_US ) * rate;
        CHECK( std::abs( to_D64( timing.accumulator() ) - expected ) <= 2.0 );
    }

    TEST_CASE( "The tick rate stays close to normal", "[loop_timing]" )
    {
        LoopTimingData timing{};
        CHECK( timing.tickRate() == 1.f );
        timing.tickRate( 1.01f );
        CHECK( timing.tickRate() == 1.01f );
        timing.tickRate( 100.f );
        CHECK( timing.tickRate() == 1.f + MAX_TICK_RATE_CHANGE );
        timing.tickRate( -1.f );
        CHECK( timing.tickRate() == 1.f - MAX_TICK_RATE_CHANGE );
        timing.tickRate( std::numeric_limits<F32>::quiet_NaN() );
        CHECK( timing.tickRate() == 1.f );
        timing.tickRate( std::numeric_limits<F32>::infinity() );
        CHECK( timing.tickRate() == 1.f );
    }

    TEST_CASE( "Fixed-step captures ignore the tick rate", "[loop_timing][render_smoke]" )
    {
        LoopTimingData normal{};
        LoopTimingData fast{};
        fast.tickRate( 1.05f );
        for ( LoopTimingData* const timing : { &normal, &fast } )
        {
            timing->freezeGameTime( false );
        }
        for ( U32 present = 0u; present < 300u; ++present )
        {
            const U64 now = ( present + 1u ) * 50'000ull;
            RenderSmokeTest::UpdateCaptureTiming( normal, now, present );
            RenderSmokeTest::UpdateCaptureTiming( fast, now, present );
            REQUIRE( fast.accumulator() == normal.accumulator() );
            REQUIRE( fast.gameCurrentTimeUS() == normal.gameCurrentTimeUS() );
        }
    }
} // namespace Divide
