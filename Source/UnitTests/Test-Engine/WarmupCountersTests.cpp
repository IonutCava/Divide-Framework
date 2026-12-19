// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Platform/Video/Shaders/Headers/WarmupCounters.h"

namespace Divide
{
    using Warmup::PipelineKind;

    TEST_CASE( "Warm-up counters before the reveal count nothing as post reveal", "[warmup][counters]" )
    {
        Warmup::Counters counters;
        counters.programLoaded();
        counters.pipelineCreated( PipelineKind::GRAPHICS, false, 5000u );

        const Warmup::Report report = counters.report();
        CHECK_FALSE( report._revealed );
        CHECK( report._preReveal._programs == 1u );
        CHECK( report._preReveal.pipelines( PipelineKind::GRAPHICS )._misses == 1u );
        CHECK( report._postReveal._programs == 0u );
        CHECK( report._postReveal.recordedKinds()._misses == 0u );
        CHECK( report._revealWaitUS == 0u );
    }

    TEST_CASE( "Warm-up counters split at the reveal and accumulate afterwards", "[warmup][counters]" )
    {
        Warmup::Counters counters;
        counters.splashShown( 1'000u );
        counters.programLoaded();
        counters.programLoaded();
        counters.pipelineCreated( PipelineKind::GRAPHICS, true, 100u );
        counters.pipelineCreated( PipelineKind::GRAPHICS, false, 90'000u );
        counters.splashRevealed( 251'000u );

        counters.programLoaded();
        counters.pipelineCreated( PipelineKind::GRAPHICS, true, 200u );
        counters.pipelineCreated( PipelineKind::GRAPHICS, true, 300u );
        counters.pipelineCreated( PipelineKind::GRAPHICS, false, 80'000u );
        counters.pipelineCreated( PipelineKind::COMPUTE, false, 7'000u );
        counters.pipelineCreated( PipelineKind::WIREFRAME, false, 60'000u );

        const Warmup::Report report = counters.report();
        CHECK( report._revealed );
        CHECK( report._revealWaitUS == 250'000u );

        CHECK( report._preReveal._programs == 2u );
        CHECK( report._preReveal.recordedKinds()._hits == 1u );
        CHECK( report._preReveal.recordedKinds()._misses == 1u );
        CHECK( report._preReveal.recordedKinds()._missUS == 90'000u );

        CHECK( report._postReveal._programs == 1u );
        const Warmup::PipelineTotals recorded = report._postReveal.recordedKinds();
        CHECK( recorded._hits == 2u );
        CHECK( recorded._hitUS == 500u );
        CHECK( recorded._misses == 2u );
        CHECK( recorded._missUS == 87'000u );

        const Warmup::PipelineTotals& compute = report._postReveal.pipelines( PipelineKind::COMPUTE );
        CHECK( compute._misses == 1u );
        CHECK( compute._missUS == 7'000u );

        // Wireframe pipelines are reported apart and never inflate the recorded-kind totals
        const Warmup::PipelineTotals& wireframe = report._postReveal.pipelines( PipelineKind::WIREFRAME );
        CHECK( wireframe._misses == 1u );
        CHECK( wireframe._missUS == 60'000u );
    }

    TEST_CASE( "Warm-up counters keep the first reveal and clear on reset", "[warmup][counters]" )
    {
        Warmup::Counters counters;
        counters.splashShown( 10u );
        counters.splashRevealed( 110u );
        counters.programLoaded();
        counters.splashRevealed( 5'000u );

        Warmup::Report report = counters.report();
        CHECK( report._revealWaitUS == 100u );
        CHECK( report._postReveal._programs == 1u );

        counters.reset();
        report = counters.report();
        CHECK_FALSE( report._revealed );
        CHECK( report._preReveal._programs == 0u );
        CHECK( report._postReveal._programs == 0u );
        CHECK( report._revealWaitUS == 0u );
    }

    TEST_CASE( "Warm-up counters never underflow the reveal wait", "[warmup][counters]" )
    {
        Warmup::Counters counters;
        counters.splashShown( 500u );
        counters.splashRevealed( 100u );
        CHECK( counters.report()._revealWaitUS == 0u );
    }

    TEST_CASE( "Warm-up pipeline classification follows the derived variant, not the fill mode", "[warmup][counters]" )
    {
        CHECK( Warmup::ClassifyPipeline( true, false ) == PipelineKind::COMPUTE );
        CHECK( Warmup::ClassifyPipeline( false, false ) == PipelineKind::GRAPHICS );
        CHECK( Warmup::ClassifyPipeline( false, true ) == PipelineKind::WIREFRAME );

        // A material with a wireframe fill mode builds an ordinary primary pipeline: its miss is a recorded-kind miss
        Warmup::Counters counters;
        counters.splashRevealed( 0u );
        counters.pipelineCreated( Warmup::ClassifyPipeline( false, false ), false, 70'000u );
        counters.pipelineCreated( Warmup::ClassifyPipeline( false, true ), false, 60'000u );

        const Warmup::Report report = counters.report();
        CHECK( report._postReveal.recordedKinds()._misses == 1u );
        CHECK( report._postReveal.recordedKinds()._missUS == 70'000u );
        CHECK( report._postReveal.pipelines( PipelineKind::WIREFRAME )._misses == 1u );
    }

    TEST_CASE( "Warm-up counters accept events from several threads", "[warmup][counters]" )
    {
        Warmup::Counters counters;
        counters.splashRevealed( 0u );

        constexpr U32 THREAD_COUNT = 4u;
        constexpr U32 EVENTS_PER_THREAD = 1000u;
        std::vector<std::thread> threads;
        for ( U32 i = 0u; i < THREAD_COUNT; ++i )
        {
            threads.emplace_back( [&counters]
            {
                for ( U32 event = 0u; event < EVENTS_PER_THREAD; ++event )
                {
                    counters.programLoaded();
                    counters.pipelineCreated( PipelineKind::GRAPHICS, event % 2u == 0u, 10u );
                }
            } );
        }
        for ( std::thread& thread : threads )
        {
            thread.join();
        }

        const Warmup::Report report = counters.report();
        CHECK( report._postReveal._programs == THREAD_COUNT * EVENTS_PER_THREAD );
        CHECK( report._postReveal.recordedKinds()._hits == THREAD_COUNT * EVENTS_PER_THREAD / 2u );
        CHECK( report._postReveal.recordedKinds()._misses == THREAD_COUNT * EVENTS_PER_THREAD / 2u );
    }

    TEST_CASE( "Warm-up report formats the smoke event line", "[warmup][counters]" )
    {
        Warmup::Counters counters;
        counters.splashShown( 0u );
        counters.pipelineCreated( PipelineKind::GRAPHICS, false, 1'000u );
        counters.splashRevealed( 2'500u );
        counters.programLoaded();
        counters.programLoaded();
        counters.pipelineCreated( PipelineKind::GRAPHICS, true, 400u );
        counters.pipelineCreated( PipelineKind::GRAPHICS, false, 92'000u );
        counters.pipelineCreated( PipelineKind::COMPUTE, false, 8'000u );
        counters.pipelineCreated( PipelineKind::WIREFRAME, true, 100u );

        std::array<char, 768> buffer{};
        const std::string_view line = Warmup::FormatReport( counters.report(), buffer );

        CHECK( line.starts_with( "WARMUP postRevealPrograms=2 postRevealPsoHit=1 postRevealPsoMiss=2 postRevealPsoMissMS=100.0 revealWaitMS=2.5 " ) );
        CHECK( line.find( " revealed=1 " ) != std::string_view::npos );
        CHECK( line.find( " postRevealComputePsoMiss=1 " ) != std::string_view::npos );
        CHECK( line.find( " postRevealWireframePsoHit=1 postRevealWireframePsoMiss=0 " ) != std::string_view::npos );
        CHECK( line.find( " preRevealPsoMiss=1 preRevealPsoMissMS=1.0 " ) != std::string_view::npos );
    }

    TEST_CASE( "Warm-up report lists every documented field in order", "[warmup][counters]" )
    {
        constexpr std::array<std::string_view, 19> DOCUMENTED_FIELDS
        {
            "postRevealPrograms", "postRevealPsoHit", "postRevealPsoMiss", "postRevealPsoMissMS", "revealWaitMS",
            "revealed", "postRevealPsoHitMS", "postRevealComputePsoHit", "postRevealComputePsoMiss",
            "postRevealWireframePsoHit", "postRevealWireframePsoMiss", "postRevealWireframePsoMissMS",
            "preRevealPrograms", "preRevealPsoHit", "preRevealPsoMiss", "preRevealPsoMissMS",
            "preRevealWireframePsoHit", "preRevealWireframePsoMiss", "postRevealMaxFrameGapMS"
        };

        Warmup::Counters counters;
        std::array<char, 768> buffer{};
        const std::string_view line = Warmup::FormatReport( counters.report(), buffer );

        CHECK( line.starts_with( "WARMUP " ) );

        size_t expectedPosition = std::string_view{ "WARMUP " }.size();
        for ( const std::string_view field : DOCUMENTED_FIELDS )
        {
            INFO( "field " << field );
            const std::string_view rest = line.substr( expectedPosition );
            REQUIRE( rest.starts_with( field ) );
            REQUIRE( rest.size() > field.size() );
            REQUIRE( rest[field.size()] == '=' );

            const size_t valueEnd = rest.find( ' ' );
            expectedPosition += valueEnd == std::string_view::npos ? rest.size() : valueEnd + 1u;
        }

        CHECK( expectedPosition >= line.size() );
        CHECK( std::count( line.begin(), line.end(), '=' ) == to_I64( DOCUMENTED_FIELDS.size() ) );
    }

    TEST_CASE( "Warm-up counters keep the longest frame gap after the reveal", "[warmup][counters]" )
    {
        Warmup::Counters counters;
        counters.splashShown( 0u );

        // Splash frames are not counted, however long
        counters.frameStarted( 1'000u );
        counters.frameStarted( 900'000u );
        counters.splashRevealed( 1'000'000u );

        // The first frame after the reveal only starts the clock
        counters.frameStarted( 1'000'000u );
        counters.frameStarted( 1'016'000u );
        counters.frameStarted( 1'266'000u );
        counters.frameStarted( 1'282'000u );
        // A clock that does not advance is ignored
        counters.frameStarted( 1'282'000u );

        const Warmup::Report report = counters.report();
        CHECK( report._postRevealMaxFrameGapUS == 250'000u );

        std::array<char, 768>  buffer{};
        const std::string_view line = Warmup::FormatReport( report, buffer );
        CHECK( line.ends_with( " postRevealMaxFrameGapMS=250.0" ) );

        // Frames after the window closes are not counted, however long
        counters.closeFrameGapWindow();
        counters.frameStarted( 5'000'000u );
        CHECK( counters.report()._postRevealMaxFrameGapUS == 250'000u );

        // A reset reopens the window for the next run
        counters.reset();
        CHECK( counters.report()._postRevealMaxFrameGapUS == 0u );
        counters.splashRevealed( 0u );
        counters.frameStarted( 10'000u );
        counters.frameStarted( 30'000u );
        CHECK( counters.report()._postRevealMaxFrameGapUS == 20'000u );
    }

    TEST_CASE( "Warm-up report formatting truncates to the buffer", "[warmup][counters]" )
    {
        Warmup::Counters counters;
        std::array<char, 16> buffer{};
        const std::string_view line = Warmup::FormatReport( counters.report(), buffer );
        CHECK( line == "WARMUP postReve" );
        CHECK( buffer.back() == '\0' );

        CHECK( Warmup::FormatReport( counters.report(), std::span<char>{} ).empty() );
    }
} // namespace Divide
