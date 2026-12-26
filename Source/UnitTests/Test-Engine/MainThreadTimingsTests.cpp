// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Time/Headers/MainThreadTimings.h"
#include "Platform/Video/Headers/GPUClock.h"

namespace Divide
{
    using Time::MainThreadPhase;
    using Time::MainThreadTimings;

    namespace
    {
        constexpr U64 MS = 1'000'000u;

        [[nodiscard]] F32 PhaseMS( const MainThreadTimings::Report& report, const MainThreadPhase phase )
        {
            return report._phases[to_base( phase )]._medianMS;
        }
    }

    TEST_CASE( "Main thread phases count nested time once and add up to the frame", "[time][main_thread_timings]" )
    {
        MainThreadTimings timings;
        CHECK( timings.report()._frameCount == 0u );

        // Before the first frame starts there is nothing to report
        timings.beginFrame( 100u * MS );
        CHECK( timings.report()._frameCount == 0u );

        const MainThreadPhase outer = timings.enterPhase( MainThreadPhase::SIMULATION, 101u * MS );
        CHECK( outer == MainThreadPhase::OTHER );
        const MainThreadPhase simulation = timings.enterPhase( MainThreadPhase::RECORDING, 104u * MS );
        CHECK( simulation == MainThreadPhase::SIMULATION );
        timings.enterPhase( simulation, 110u * MS );
        timings.enterPhase( outer, 112u * MS );
        timings.beginFrame( 113u * MS );

        const MainThreadTimings::Report report = timings.report();
        REQUIRE( report._frameCount == 1u );
        CHECK( PhaseMS( report, MainThreadPhase::OTHER ) == Catch::Approx( 2.f ) );
        CHECK( PhaseMS( report, MainThreadPhase::SIMULATION ) == Catch::Approx( 5.f ) );
        CHECK( PhaseMS( report, MainThreadPhase::RECORDING ) == Catch::Approx( 6.f ) );
        CHECK( PhaseMS( report, MainThreadPhase::PRESENT ) == 0.f );
        CHECK( report._frame._medianMS == Catch::Approx( 13.f ) );
    }

    TEST_CASE( "Main thread timing summaries cover only the last frames", "[time][main_thread_timings]" )
    {
        constexpr U32 historyFrames = Config::Profile::MAIN_THREAD_HISTORY_FRAMES;
        MainThreadTimings timings;
        U64 nowNS = MS;
        timings.beginFrame( nowNS );

        const auto addFrames = [&timings, &nowNS]( const U32 count, const U64 frameNS )
        {
            for ( U32 i = 0u; i < count; ++i )
            {
                nowNS += frameNS;
                timings.beginFrame( nowNS );
            }
        };

        addFrames( historyFrames, 50u * MS );
        CHECK( timings.report()._frame._medianMS == Catch::Approx( 50.f ) );

        // More than 1% of the frames are slow, so they decide the 99th percentile but not the median
        constexpr U32 slowFrames = historyFrames / 50u;
        addFrames( historyFrames - slowFrames, 10u * MS );
        addFrames( slowFrames, 40u * MS );

        const MainThreadTimings::Report report = timings.report();
        CHECK( report._frameCount == historyFrames );
        CHECK( report._frame._medianMS == Catch::Approx( 10.f ) );
        CHECK( report._frame._p99MS == Catch::Approx( 40.f ) );
    }

    TEST_CASE( "Input age runs from the read a frame used to the GPU finishing that frame", "[time][main_thread_timings]" )
    {
        MainThreadTimings timings;

        SECTION( "a later read belongs to the next frame" )
        {
            timings.inputRead( 10u * MS );
            timings.inputUsed();
            timings.inputRead( 20u * MS );
            timings.frameDrawn( 5u );
            timings.inputUsed();
            timings.frameDrawn( 6u );

            timings.gpuFinished( 5u, 45u * MS );
            MainThreadTimings::Report report = timings.report();
            REQUIRE( report._inputAgeCount == 1u );
            CHECK( report._inputAge._medianMS == Catch::Approx( 35.f ) );

            // The same frame can be resolved more than once
            timings.gpuFinished( 5u, 45u * MS );
            CHECK( timings.report()._inputAgeCount == 1u );

            timings.gpuFinished( 6u, 60u * MS );
            report = timings.report();
            REQUIRE( report._inputAgeCount == 2u );
            CHECK( report._inputAge._p99MS == Catch::Approx( 40.f ) );
        }

        SECTION( "a frame without a simulation tick still shows the input of the last tick" )
        {
            timings.inputRead( 10u * MS );
            timings.inputUsed();
            timings.frameDrawn( 5u );
            timings.inputRead( 20u * MS );
            timings.frameDrawn( 6u );

            timings.gpuFinished( 6u, 60u * MS );
            const MainThreadTimings::Report report = timings.report();
            REQUIRE( report._inputAgeCount == 1u );
            CHECK( report._inputAge._medianMS == Catch::Approx( 50.f ) );
        }

        SECTION( "frames without input, no longer tracked or with an impossible finish time are ignored" )
        {
            timings.frameDrawn( 1u );
            timings.gpuFinished( 1u, 50u * MS );
            timings.gpuFinished( 2u, 50u * MS );

            timings.inputRead( 10u * MS );
            timings.inputUsed();
            timings.frameDrawn( 3u );
            timings.frameDrawn( 3u + Config::Profile::INPUT_AGE_TRACKED_FRAMES );
            timings.gpuFinished( 3u, 50u * MS );

            timings.frameDrawn( 4u );
            timings.gpuFinished( 4u, 9u * MS );
            CHECK( timings.report()._inputAgeCount == 0u );
        }
    }

    TEST_CASE( "GPU timestamps map to the CPU clock on both sides of the reading", "[time][gpu_clock]" )
    {
        constexpr GPUClock::Reading reading{ ._gpuTicks = 1'000u, ._cpuNS = 500'000u };
        STATIC_REQUIRE( GPUClock::ToCPUTimeNS( reading, 1'000u, 64u, 10.f ) == 500'000u );
        STATIC_REQUIRE( GPUClock::ToCPUTimeNS( reading, 1'100u, 64u, 10.f ) == 501'000u );
        STATIC_REQUIRE( GPUClock::ToCPUTimeNS( reading, 900u, 64u, 10.f ) == 499'000u );

        // A 36-bit counter wraps between the timestamp and the reading, in either order
        constexpr U64 top = ( 1ull << 36u ) - 1ull;
        STATIC_REQUIRE( GPUClock::ToCPUTimeNS( { ._gpuTicks = 9u, ._cpuNS = 500'000u }, top - 10u, 36u, 10.f ) == 499'800u );
        STATIC_REQUIRE( GPUClock::ToCPUTimeNS( { ._gpuTicks = top - 10u, ._cpuNS = 500'000u }, 9u, 36u, 10.f ) == 500'200u );
    }

    TEST_CASE( "The GPU clock is read again only after the refresh interval", "[time][gpu_clock]" )
    {
        GPUClock clock;
        U32 reads = 0u;
        const auto readTicks = [&reads]( U64& ticksOut ) noexcept
        {
            ++reads;
            ticksOut = 1'000u;
            return true;
        };

        // Without usable timestamps the clock is never read
        clock.setup( 0u, 1.f );
        clock.refresh( 0u, readTicks );
        CHECK( reads == 0u );
        CHECK( clock.toCPUTimeNS( 1'000u ) == 0u );

        // A failed reading leaves the clock unknown, and the next frame tries again
        clock.setup( 64u, 1.f );
        clock.refresh( 9u, []( U64& ) noexcept { return false; } );
        CHECK( clock.toCPUTimeNS( 1'000u ) == 0u );

        clock.refresh( 10u, readTicks );
        const U32 readsPerRefresh = reads;
        CHECK( readsPerRefresh > 0u );
        CHECK( clock.toCPUTimeNS( 1'000u ) > 0u );

        clock.refresh( 10u + GPUClock::REFRESH_INTERVAL_FRAMES - 1u, readTicks );
        CHECK( reads == readsPerRefresh );
        clock.refresh( 10u + GPUClock::REFRESH_INTERVAL_FRAMES, readTicks );
        CHECK( reads == readsPerRefresh * 2u );
    }
}
