// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Shaders/Headers/WarmupRevealGate.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"

namespace Divide
{
    namespace
    {
        constexpr U32 SETTLE_FRAMES = 3u;
        constexpr U64 CAP_US        = 1'000'000u;

        /// A frame that drew the scene, some time before the cap
        [[nodiscard]] bool QuietFrame( Warmup::RevealGate& gateInOut, const bool workPending = false )
        {
            return gateInOut.endFrame( true, workPending, 10u, SETTLE_FRAMES, CAP_US );
        }
    }

    TEST_CASE( "Startup game time stays frozen through failed presents and respects pause after handoff", "[warmup][reveal]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto directory = getTemporaryDirectory().fileSystemPath() / ( "divide-splash-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ directory / "Editor" } ) == FileError::NONE );
        const ResourcePath previousXML = Paths::g_xmlDataLocation;
        Paths::g_xmlDataLocation = ResourcePath{ directory.string() };
        SCOPE_EXIT
        {
            Paths::g_xmlDataLocation = previousXML;
            DIVIDE_UNUSED( removeDirectory( ResourcePath{ directory } ) );
        };

        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            kernel.platformContext().terminate();
        };

        for ( U32 attempt = 0u; attempt < 2u; ++attempt )
        {
            kernel.timingData().freezeGameTime( false );
            Attorney::KernelTestAccess::AdvanceSplashClock( kernel, false );
            CHECK( kernel.timingData().gameCurrentTimeUS() == 0u );
            CHECK( kernel.timingData().gameTimeDeltaUS() == 0u );
        }
        app.mainLoopPaused( true );
        Attorney::KernelTestAccess::AdvanceSplashClock( kernel, true );
        CHECK( kernel.timingData().gameCurrentTimeUS() == 0u );
        app.mainLoopPaused( false );
        Attorney::KernelTestAccess::AdvanceSplashClock( kernel, true );
        CHECK( kernel.timingData().gameCurrentTimeUS() == FIXED_UPDATE_RATE_US );

        kernel.togglePause();
        Attorney::KernelTestAccess::ApplyPause( kernel );
        CHECK( kernel.timingData().freezeGameTime() );
        kernel.togglePause();
        Attorney::KernelTestAccess::ApplyPause( kernel );
        CHECK_FALSE( kernel.timingData().freezeGameTime() );
    }

    TEST_CASE( "A reveal gate that was never armed holds nothing back", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        CHECK_FALSE( gate.armed() );
        CHECK( gate.settled() );
        CHECK( gate.endFrame( false, true, 0u, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.contentRevision() == 0u );
    }

    TEST_CASE( "An armed reveal gate settles after consecutive quiet scene frames", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        gate.arm( 0u );
        CHECK( gate.armed() );
        CHECK_FALSE( gate.settled() );

        CHECK_FALSE( QuietFrame( gate ) );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( gate.armed() );
        CHECK( QuietFrame( gate ) );

        CHECK_FALSE( gate.armed() );
        CHECK( gate.settled() );
        CHECK_FALSE( gate.waived() );
        // Nothing was ever incomplete, so cached content has nothing to draw again
        CHECK( gate.contentRevision() == 0u );
        CHECK( QuietFrame( gate ) );
    }

    TEST_CASE( "Frames without the scene do not count towards the reveal", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        gate.arm( 0u );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK_FALSE( gate.endFrame( false, false, 10u, SETTLE_FRAMES, CAP_US ) );

        // The count starts again
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( QuietFrame( gate ) );
    }

    TEST_CASE( "Every kind of pending work restarts the reveal count", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        gate.arm( 0u );

        SECTION( "A skipped draw or a node waiting for its shader" )
        {
            CHECK_FALSE( QuietFrame( gate ) );
            CHECK_FALSE( QuietFrame( gate ) );
            gate.noteUnsettled();
            CHECK_FALSE( QuietFrame( gate ) );
        }

        SECTION( "Queued shader work" )
        {
            CHECK_FALSE( QuietFrame( gate ) );
            CHECK_FALSE( QuietFrame( gate ) );
            CHECK_FALSE( QuietFrame( gate, true ) );
        }

        SECTION( "A pipeline build in flight" )
        {
            CHECK_FALSE( QuietFrame( gate ) );
            CHECK_FALSE( QuietFrame( gate ) );
            gate.buildStarted();
            CHECK( gate.pendingBuilds() == 1u );
            CHECK_FALSE( QuietFrame( gate ) );
            CHECK_FALSE( QuietFrame( gate ) );
            gate.buildFinished();
            CHECK( gate.pendingBuilds() == 0u );
        }

        // One event only spoils the frame it happened in
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( QuietFrame( gate ) );
    }

    TEST_CASE( "The content revision advances once incomplete frames are over", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        gate.arm( 0u );

        gate.noteUnsettled();
        CHECK_FALSE( QuietFrame( gate ) );
        gate.noteUnsettled();
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( gate.contentRevision() == 0u );

        // The first quiet frame asks cached content to draw again and leaves the remaining frames for it to do so
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( gate.contentRevision() == 1u );
        CHECK( gate.armed() );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( gate.contentRevision() == 1u );

        // More incomplete frames advance it again, once
        gate.noteUnsettled();
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( gate.contentRevision() == 1u );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( QuietFrame( gate ) );
        CHECK( gate.contentRevision() == 2u );
    }

    TEST_CASE( "The cap ends the wait with work still pending", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        gate.arm( 500u );
        gate.buildStarted();

        CHECK_FALSE( gate.endFrame( true, true, 500u + CAP_US - 1u, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.armed() );

        CHECK_FALSE( gate.endFrame( true, true, 500u + CAP_US, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.endFrame( true, true, 501u + CAP_US, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.waived() );
        CHECK_FALSE( gate.armed() );
        // Content captured while draws were skipped is drawn again, now that nothing is skipped
        CHECK( gate.contentRevision() == 1u );

        // Later events no longer hold anything back
        gate.noteUnsettled();
        CHECK( QuietFrame( gate ) );
        CHECK( gate.contentRevision() == 1u );
        gate.buildFinished();
    }

    TEST_CASE( "A clock that runs behind the arm time never trips the cap", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        gate.arm( 5'000'000u );
        CHECK_FALSE( gate.endFrame( true, true, 0u, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.armed() );
        CHECK_FALSE( gate.waived() );
    }

    TEST_CASE( "Releasing the reveal gate stops it holding anything", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        gate.arm( 0u );
        gate.noteUnsettled();
        CHECK_FALSE( QuietFrame( gate ) );

        gate.release();
        CHECK_FALSE( gate.armed() );
        CHECK( gate.settled() );
        CHECK_FALSE( gate.waived() );
        CHECK( gate.contentRevision() == 1u );

        // Releasing a gate that already let go changes nothing
        gate.release();
        CHECK( gate.contentRevision() == 1u );
    }

    TEST_CASE( "Arming the reveal gate again starts a new wait and keeps the content revision", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        gate.arm( 0u );
        gate.noteUnsettled();
        CHECK_FALSE( gate.endFrame( true, false, CAP_US, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.waived() );
        CHECK( gate.contentRevision() == 1u );

        // An event left over from the previous wait does not spoil the new one
        gate.noteUnsettled();
        gate.arm( 2u * CAP_US );
        CHECK( gate.armed() );
        CHECK_FALSE( gate.waived() );
        CHECK( gate.contentRevision() == 1u );

        CHECK_FALSE( gate.endFrame( true, false, 2u * CAP_US, SETTLE_FRAMES, CAP_US ) );
        CHECK_FALSE( gate.endFrame( true, false, 2u * CAP_US, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.endFrame( true, false, 2u * CAP_US, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.contentRevision() == 1u );
    }

    TEST_CASE( "Reopening a settled reveal gate keeps the original cap", "[warmup][reveal]" )
    {
        Warmup::RevealGate gate;
        constexpr U64      START_US = 5u;
        gate.arm( START_US );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK_FALSE( QuietFrame( gate ) );
        CHECK( QuietFrame( gate ) );
        CHECK_FALSE( gate.armed() );

        gate.reopen();
        CHECK( gate.armed() );
        CHECK_FALSE( gate.waived() );
        CHECK_FALSE( gate.endFrame( true, false, START_US + CAP_US - 1u, SETTLE_FRAMES, CAP_US ) );
        CHECK_FALSE( gate.endFrame( true, false, START_US + CAP_US, SETTLE_FRAMES, CAP_US ) );
        CHECK( gate.waived() );
        CHECK_FALSE( gate.armed() );
        CHECK( gate.endFrame( true, false, START_US + CAP_US + 1u, SETTLE_FRAMES, CAP_US ) );
    }
} // namespace Divide
