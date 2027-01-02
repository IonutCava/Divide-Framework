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

        /// The smooth clock, driven by the lengths of frames
        struct ClockRun
        {
            /// How far the smooth clock moves over a frame
            D64 frame( const U64 frameUS )
            {
                _nowUS += frameUS;
                const U64 smoothUS = _clock.advance( _nowUS );
                REQUIRE( smoothUS >= _smoothUS );
                const U64 stepUS = smoothUS - _smoothUS;
                _smoothUS = smoothUS;
                return to_D64( stepUS );
            }

            void frames( const U32 count, const U64 frameUS )
            {
                for ( U32 i = 0u; i < count; ++i )
                {
                    auto ret = frame( frameUS );
                    DIVIDE_UNUSED( ret );
                }
            }

            /// Positive while the smooth clock is ahead
            [[nodiscard]] D64 offsetUS() const noexcept
            {
                return to_D64( _smoothUS ) - to_D64( _nowUS );
            }

            SmoothFrameClock _clock{};
            U64 _nowUS    = 0u;
            U64 _smoothUS = 0u;
        };

        /// Application deltas from the smooth clock next to measured frames under the same limit
        struct LimitedRun
        {
            void frames( const U32 count, const U64 frameUS )
            {
                for ( U32 i = 0u; i < count; ++i )
                {
                    _clock.frames( 1u, frameUS );
                    _timing.update( _clock._smoothUS, FIXED_UPDATE_RATE_US );
                    _appUS      += _timing.appTimeDeltaUS();
                    _measuredUS += std::min( frameUS, MAX_FRAME_TIME_US );
                }
            }

            /// Positive while the application has had too much time
            [[nodiscard]] D64 offsetUS() const noexcept
            {
                return to_D64( _appUS ) - to_D64( _measuredUS );
            }

            ClockRun       _clock{};
            LoopTimingData _timing{};
            U64            _appUS      = 0u;
            U64            _measuredUS = 0u;
        };

        struct RateChange
        {
            U64 _oldFrameUS = 0u;
            U64 _oddFrameUS = 0u;
            U64 _newFrameUS = 0u;
        };
    } // namespace

    TEST_CASE( "Frames that start early or late still move the world evenly", "[loop_timing]" )
    {
        const U64 frameUS = GENERATE( 6'944u, 11'500u, 16'667u, 23'000u );
        CAPTURE( frameUS );
        ClockRun run{};
        U64 lateUS = 0u;
        for ( U64 i = 0u; i < 2'000u; ++i )
        {
            // Each start is up to 15 % of a frame late, in no order
            const U64 nextLateUS = i * 7'919u % ( frameUS * 15u / 100u );
            const D64 stepUS = run.frame( frameUS + nextLateUS - lateUS );
            lateUS = nextLateUS;
            if ( i > 100u )
            {
                CHECK( std::abs( stepUS - to_D64( frameUS ) ) < 0.03 * to_D64( frameUS ) );
                CHECK( std::abs( run.offsetUS() ) < 0.5 * to_D64( frameUS ) );
            }
        }
    }

    TEST_CASE( "Frames that are short and long in turn still move the world evenly", "[loop_timing]" )
    {
        const U64 frameUS = GENERATE( 6'944u, 16'667u, 23'000u );
        CAPTURE( frameUS );
        ClockRun run{};
        for ( U32 i = 0u; i < 200u; ++i )
        {
            const U64 shareUS = frameUS * 15u / 100u;
            const D64 stepUS = run.frame( i % 2u == 0u ? frameUS - shareUS : frameUS + shareUS );
            if ( i > 100u )
            {
                CHECK( std::abs( stepUS - to_D64( frameUS ) ) < 0.03 * to_D64( frameUS ) );
            }
        }
    }

    TEST_CASE( "The smooth clock follows hitches and pauses at once", "[loop_timing]" )
    {
        const U64 hitchUS = GENERATE( 80'000u, 3'000'000u );
        CAPTURE( hitchUS );
        ClockRun run{};
        run.frames( 100u, 16'667u );
        CHECK( std::abs( run.frame( hitchUS ) - to_D64( hitchUS ) ) < 200.0 );
        CHECK( std::abs( run.frame( 16'667u ) - 16'667.0 ) < 200.0 );
    }

    TEST_CASE( "Hitches at the frame time limit neither add nor lose application time", "[loop_timing]" )
    {
        const U64 oddFrameUS = GENERATE( 12'000u, 20'000u );
        const U64 hitchUS    = GENERATE( 249'000u, 300'000u );
        CAPTURE( oddFrameUS, hitchUS );
        LimitedRun run{};
        for ( U32 i = 0u; i < 50u; ++i )
        {
            run.frames( 20u, 16'000u );
            run.frames( 1u, oddFrameUS );
            run.frames( 1u, hitchUS );
            CHECK( std::abs( run.offsetUS() ) < 0.5 * 16'000.0 );
        }
    }

    TEST_CASE( "The smooth clock runs on when the real one is set back", "[loop_timing]" )
    {
        ClockRun run{};
        run.frames( 100u, 16'667u );
        run._nowUS -= 1'000'000u;
        CHECK( run.frame( 16'667u ) < 200.0 );
        CHECK( std::abs( run.frame( 16'667u ) - 16'667.0 ) < 200.0 );
    }

    TEST_CASE( "A frame that stays on the screen for another refresh keeps its length", "[loop_timing]" )
    {
        const U64 startUS = GENERATE( 16'667u, 33'333u );
        CAPTURE( startUS );
        ClockRun run{};
        run.frames( 100u, startUS );
        for ( U32 i = 0u; i < 100u; ++i )
        {
            CHECK( std::abs( run.frame( 16'667u ) - 16'667.0 ) < 200.0 );
            CHECK( std::abs( run.frame( 33'333u ) - 33'333.0 ) < 200.0 );
        }
    }

    TEST_CASE( "The smooth clock settles quickly on a new frame rate", "[loop_timing]" )
    {
        const RateChange change = GENERATE( RateChange{ 16'667u, 16'667u, 11'500u },
                                            RateChange{ 16'667u, 16'667u, 6'944u },
                                            RateChange{ 22'222u, 22'222u, 16'667u },
                                            RateChange{ 11'500u, 11'500u, 16'667u },
                                            RateChange{ 16'667u, 16'667u, 22'222u },
                                            RateChange{ 16'667u, 16'667u, 40'000u },
                                            RateChange{ 16'667u, 33'333u, 16'667u } );
        CAPTURE( change._oldFrameUS, change._oddFrameUS, change._newFrameUS );
        ClockRun run{};
        run.frames( 100u, change._oldFrameUS );
        run.frames( 1u, change._oddFrameUS );

        const D64 newFrameUS = to_D64( change._newFrameUS );
        U32 unevenSteps = 0u;
        for ( U32 i = 0u; i < 60u; ++i )
        {
            const D64 errorUS = std::abs( run.frame( change._newFrameUS ) - newFrameUS );
            CHECK( errorUS < 0.75 * newFrameUS );
            unevenSteps += errorUS > 0.1 * newFrameUS ? 1u : 0u;
        }
        CHECK( unevenSteps <= 2u );
        CHECK( std::abs( run.offsetUS() ) < 0.5 * newFrameUS );
    }

    TEST_CASE( "The smooth clock never stands still while time passes", "[loop_timing]" )
    {
        ClockRun run{};
        run.frames( 60u, 100'000u );
        // Leaves the clock ahead by more than the short frames after it last
        run.frames( 1u, 65'000u );
        CHECK( run.offsetUS() > 10'000.0 );
        for ( U32 i = 0u; i < 100u; ++i )
        {
            CHECK( run.frame( 2'000u ) > 0.0 );
        }
        CHECK( std::abs( run.offsetUS() ) < 1'000.0 );
        CHECK( run.frame( 1u ) > 0.0 );
    }

    TEST_CASE( "Evenly paced frames run as many ticks as real time has", "[loop_timing]" )
    {
        ClockRun run{};
        LoopTimingData timing{};
        timing.freezeGameTime( false );
        U64 ticks = 0u;
        // Ten minutes
        for ( U64 i = 0u; i < 36'000u; ++i )
        {
            const U64 usualUS = ( i % 2u == 0u ? 14'000u : 18'000u ) + i * 7'919u % 1'500u;
            run.frames( 1u, i % 997u == 0u ? 70'000u : usualUS );
            timing.update( run._smoothUS, FIXED_UPDATE_RATE_US );
            while ( timing.accumulator() >= FIXED_UPDATE_RATE_US )
            {
                ++ticks;
                REQUIRE( timing.finishTick() );
            }
        }
        const D64 simulatedUS = to_D64( ticks * FIXED_UPDATE_RATE_US );
        CHECK( std::abs( simulatedUS - to_D64( run._nowUS ) ) < 2.0 * to_D64( FIXED_UPDATE_RATE_US ) );
    }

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
