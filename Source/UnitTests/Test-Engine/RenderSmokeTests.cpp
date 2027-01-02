// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Platform/Video/Headers/TextureData.h"
#include "Core/Headers/SmokeOutput.h"
#include "Core/Headers/SmokeRuntimeDialogs.h"
#include "Core/Headers/VulkanRecoveryPolicy.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkValidationAdvisory.h"

#if defined(IS_WINDOWS_BUILD)
#include <share.h>
#endif

namespace Divide
{
    TEST_CASE( "Parallax captures separate overlapping rays, zero-step hits and saturation", "[render_smoke][parallax]" )
    {
        ImageReadbackData data{};
        data._width = 7u;
        data._height = 1u;
        data._numComponents = 4u;
        data._data = {
            Byte{12}, Byte{199}, Byte{197}, Byte{173}, // Mesh and decal, five and seven steps.
            Byte{4}, Byte{4}, Byte{3}, Byte{173},      // Two-layer terrain.
            Byte{0}, Byte{128}, Byte{1}, Byte{173},    // Mesh hit at the first sample.
            Byte{255}, Byte{255}, Byte{188}, Byte{173},
            Byte{13}, Byte{199}, Byte{197}, Byte{173}, // Damaged payload.
            Byte{31}, Byte{31}, Byte{31}, Byte{255}, // Ordinary grey that passes the RGB check.
            Byte{0}, Byte{0}, Byte{0}, Byte{255}
        };
        for ( const bool bgr : { false, true } )
        {
            data._sourceIsBGR = bgr;
            if ( bgr )
            {
                for ( size_t i = 0u; i < data._data.size(); i += 4u )
                {
                    std::swap( data._data[i], data._data[i + 2u] );
                }
            }
            const auto m = RenderSmokeTest::MeasureParallax( data, false );
            CHECK( m._meshPixels == 2u );
            CHECK( m._decalRays == 1u );
            CHECK( m._terrainPixels == 1u );
            CHECK( m._terrainLayerPixels == 2u );
            CHECK( m._steps == 16u );
            CHECK( m._maxSteps == 7u );
            CHECK( m._overflowPixels == 1u );
        }
        data._data.pop_back();
        CHECK( RenderSmokeTest::MeasureParallax( data, false )._steps == 0u );
    }

    TEST_CASE( "Parallax source capture counts unique visible slots including zero", "[render_smoke][parallax]" )
    {
        ImageReadbackData data{};
        data._width = 7u;
        data._height = 1u;
        data._numComponents = 4u;
        data._data = {
            Byte{0}, Byte{0}, Byte{145}, Byte{173},
            Byte{0}, Byte{1}, Byte{169}, Byte{173},
            Byte{1}, Byte{2}, Byte{59}, Byte{173},
            Byte{2}, Byte{0}, Byte{218}, Byte{173},
            Byte{0}, Byte{0}, Byte{60}, Byte{173},
            Byte{0}, Byte{0}, Byte{60}, Byte{173},
            Byte{1}, Byte{0}, Byte{60}, Byte{173} // Damaged decal index with the original check bits.
        };
        const auto m = RenderSmokeTest::MeasureParallax( data, true );
        CHECK( m._materials == 2u );
        CHECK( m._layers == 2u );
        CHECK( m._decals == 1u );
    }

    TEST_CASE( "Smoke runs can diagnose paused editor startup without changing ordinary startup", "[render_smoke][runtime]" )
    {
        CHECK_FALSE( RenderSmokeTest::InitialSimulationPaused( true, true, false ) );
        CHECK_FALSE( RenderSmokeTest::InitialSimulationPaused( true, false, false ) );
        CHECK( RenderSmokeTest::InitialSimulationPaused( true, true, true ) );
        CHECK( RenderSmokeTest::InitialSimulationPaused( true, false, true ) );
        CHECK( RenderSmokeTest::InitialSimulationPaused( false, true, false ) );
        CHECK_FALSE( RenderSmokeTest::InitialSimulationPaused( false, false, false ) );
        CHECK( RenderSmokeTest::InitialSimulationPaused( false, true, true ) );
        CHECK_FALSE( RenderSmokeTest::InitialSimulationPaused( false, false, true ) );
    }

#if defined(IS_WINDOWS_BUILD) && defined(_MSC_VER)
    TEST_CASE( "Smoke mode redirects MSVC abort reports without changing assertion reports", "[render_smoke][runtime]" )
    {
        const int previousErrorMode = _set_error_mode( _REPORT_ERRMODE );
        const unsigned int previousAbortBehavior = _set_abort_behavior( 0, 0 );
#if defined(_DEBUG)
        const int previousReportMode = _CrtSetReportMode( _CRT_ERROR, _CRTDBG_REPORT_MODE );
        const _HFILE previousReportFile = _CrtSetReportFile( _CRT_ERROR, _CRTDBG_REPORT_FILE );
        const int previousAssertMode = _CrtSetReportMode( _CRT_ASSERT, _CRTDBG_REPORT_MODE );
#endif
        SCOPE_EXIT
        {
            _set_error_mode( previousErrorMode );
            _set_abort_behavior( previousAbortBehavior, _WRITE_ABORT_MSG | _CALL_REPORTFAULT );
#if defined(_DEBUG)
            _CrtSetReportFile( _CRT_ERROR, previousReportFile );
            _CrtSetReportMode( _CRT_ERROR, previousReportMode );
#endif
        };

        REQUIRE( RenderSmokeTest::ConfigureNonInteractiveCRT() );
        CHECK( _set_error_mode( _REPORT_ERRMODE ) == _OUT_TO_STDERR );
        CHECK( ( _set_abort_behavior( 0, 0 ) & _CALL_REPORTFAULT ) == 0u );
        CHECK( ( _set_abort_behavior( 0, 0 ) & _WRITE_ABORT_MSG ) == ( previousAbortBehavior & _WRITE_ABORT_MSG ) );
#if defined(_DEBUG)
        CHECK( _CrtSetReportMode( _CRT_ERROR, _CRTDBG_REPORT_MODE ) == ( _CRTDBG_MODE_FILE | _CRTDBG_MODE_DEBUG ) );
        CHECK( _CrtSetReportFile( _CRT_ERROR, _CRTDBG_REPORT_FILE ) == GetStdHandle( STD_ERROR_HANDLE ) );
        CHECK( _CrtSetReportMode( _CRT_ASSERT, _CRTDBG_REPORT_MODE ) == previousAssertMode );
#endif
    }
#endif

    TEST_CASE( "Smoke diagnostics remain readable while they are being written", "[render_smoke][output]" )
    {
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path path = getTemporaryDirectory().fileSystemPath() /
                                           ( "divide-smoke-output-" + std::to_string( suffix ) + ".log" );
        std::FILE* writer = RenderSmokeTest::OpenSharedOutput( path );
        REQUIRE( writer != nullptr );
        SCOPE_EXIT
        {
            std::fclose( writer );
            const FileError removeError = deleteFile( ResourcePath{ path } );
            DIVIDE_UNUSED( removeError );
        };

        REQUIRE( std::fputs( "GPU uuid=example\n", writer ) >= 0 );
        REQUIRE( std::fflush( writer ) == 0 );
#if defined(IS_WINDOWS_BUILD)
        std::FILE* reader = _wfsopen( path.c_str(), L"rb", _SH_DENYNO );
#else
        std::FILE* reader = std::fopen( path.c_str(), "rb" );
#endif
        REQUIRE( reader != nullptr );
        SCOPE_EXIT
        {
            std::fclose( reader );
        };
        std::array<char, 64> line{};
        REQUIRE( std::fgets( line.data(), to_I32( line.size() ), reader ) != nullptr );
        CHECK( std::string_view{ line.data() } == "GPU uuid=example\n" );
    }

    TEST_CASE( "Pipeline traces preserve program and shader inputs before creation", "[render_smoke][pipeline_trace]" )
    {
        using namespace RenderSmokeTest;

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path path = getTemporaryDirectory().fileSystemPath() /
                                           ( "divide-pipeline-trace-" + std::to_string( suffix ) + ".log" );
        std::FILE* writer = OpenSharedOutput( path );
        REQUIRE( writer != nullptr );
        SCOPE_EXIT
        {
            std::fclose( writer );
            const FileError removeError = deleteFile( ResourcePath{ path } );
            DIVIDE_UNUSED( removeError );
        };

        const std::array stages{
            PipelineTraceStage{ ._name = "terrain.vert", ._module = 0x1520000000152u, ._stage = 1u, ._generation = 2u },
            PipelineTraceStage{ ._name = "terrain.frag", ._module = 0x3ed00000003edu, ._stage = 16u, ._generation = 3u }
        };
        CHECK_FALSE( WritePipelineTrace( nullptr, "terrain", 42, true, false, stages ) );
        CHECK_FALSE( WritePipelineTrace( writer, nullptr, 42, true, false, stages ) );
        CHECK_FALSE( WritePipelineTrace( writer, "", 42, true, false, stages ) );
        CHECK_FALSE( WritePipelineTrace( writer, "terrain", 42, true, false, {} ) );
        CHECK_FALSE( WritePipelineTrace( writer, "terrain", 42, false, true, stages ) );
        const std::array invalidStages{ PipelineTraceStage{} };
        CHECK_FALSE( WritePipelineTrace( writer, "terrain", 42, true, false, invalidStages ) );
        CHECK( std::ftell( writer ) == 0L );

        REQUIRE( WritePipelineTrace( writer, "terrain", 42, true, false, stages ) );
        REQUIRE( WritePipelineTrace( writer, "terrain", 42, true, true, stages ) );
        REQUIRE( WritePipelineTrace( writer, "compute", -1, false, false, std::span{ stages }.first<1>() ) );

#if defined(IS_WINDOWS_BUILD)
        std::FILE* reader = _wfsopen( path.c_str(), L"rb", _SH_DENYNO );
#else
        std::FILE* reader = std::fopen( path.c_str(), "rb" );
#endif
        REQUIRE( reader != nullptr );
        SCOPE_EXIT
        {
            std::fclose( reader );
        };

        const std::array expected{
            std::string_view{ "PIPELINE_CREATE kind=graphics program=terrain guid=42 stages=2\n" },
            std::string_view{ "PIPELINE_STAGE mask=0x1 generation=2 module=0x1520000000152 name=terrain.vert\n" },
            std::string_view{ "PIPELINE_STAGE mask=0x10 generation=3 module=0x3ed00000003ed name=terrain.frag\n" },
            std::string_view{ "PIPELINE_CREATE kind=wireframe program=terrain guid=42 stages=2\n" },
            std::string_view{ "PIPELINE_STAGE mask=0x1 generation=2 module=0x1520000000152 name=terrain.vert\n" },
            std::string_view{ "PIPELINE_STAGE mask=0x10 generation=3 module=0x3ed00000003ed name=terrain.frag\n" },
            std::string_view{ "PIPELINE_CREATE kind=compute program=compute guid=-1 stages=1\n" },
            std::string_view{ "PIPELINE_STAGE mask=0x1 generation=2 module=0x1520000000152 name=terrain.vert\n" }
        };
        std::array<char, 256> line{};
        for ( const std::string_view expectedLine : expected )
        {
            REQUIRE( std::fgets( line.data(), to_I32( line.size() ), reader ) != nullptr );
            CHECK( std::string_view{ line.data() } == expectedLine );
        }
        CHECK( std::fgets( line.data(), to_I32( line.size() ), reader ) == nullptr );
    }

    TEST_CASE( "Pipeline tracing is opt-in and Vulkan-only", "[render_smoke][pipeline_trace]" )
    {
        using namespace RenderSmokeTest;

        Options options;
        std::string error;
        const std::array valid{ std::string_view{ "--vulkanSmokeTest" },
                                std::string_view{ "--smokeOutput=C:\\smoke" },
                                std::string_view{ "--smokeRun=attempt" },
                                std::string_view{ "--smokePipelineTrace" } };
        REQUIRE( ParseOptions( valid, options, error ) == ParseResult::ENABLED );
        CHECK( options._pipelineTrace );

        const std::array normal{ std::string_view{ "--vulkanSmokeTest" },
                                 std::string_view{ "--smokeOutput=C:\\smoke" },
                                 std::string_view{ "--smokeRun=attempt" } };
        REQUIRE( ParseOptions( normal, options, error ) == ParseResult::ENABLED );
        CHECK_FALSE( options._pipelineTrace );

        const std::array noMode{ std::string_view{ "--smokePipelineTrace" } };
        CHECK( ParseOptions( noMode, options, error ) == ParseResult::ERROR );
        const std::array duplicate{ std::string_view{ "--vulkanSmokeTest" },
                                    std::string_view{ "--smokePipelineTrace" },
                                    std::string_view{ "--smokePipelineTrace" } };
        CHECK( ParseOptions( duplicate, options, error ) == ParseResult::ERROR );
        const std::array openGL{ std::string_view{ "--openGLSmokeTest" },
                                 std::string_view{ "--smokeOutput=C:\\smoke" },
                                 std::string_view{ "--smokeRun=attempt" },
                                 std::string_view{ "--smokeExpectedGPU=00000000030000000000000000000000" },
                                 std::string_view{ "--smokePipelineTrace" } };
        CHECK( ParseOptions( openGL, options, error ) == ParseResult::ERROR );
    }

    TEST_CASE( "A smoke run can request a simulation reset at a present", "[render_smoke][options][simulation_reset]" )
    {
        using namespace RenderSmokeTest;

        Options          options;
        std::string      error;
        const std::array valid{ std::string_view{ "--vulkanSmokeTest" },
                                std::string_view{ "--smokeOutput=C:\\smoke" },
                                std::string_view{ "--smokeRun=attempt" },
                                std::string_view{ "--smokeResetSimulationAt=60" } };
        REQUIRE( ParseOptions( valid, options, error ) == ParseResult::ENABLED );
        CHECK( options._resetSimulationAtPresent == 60u );

        const std::array normal{ std::string_view{ "--vulkanSmokeTest" },
                                 std::string_view{ "--smokeOutput=C:\\smoke" },
                                 std::string_view{ "--smokeRun=attempt" } };
        REQUIRE( ParseOptions( normal, options, error ) == ParseResult::ENABLED );
        CHECK( options._resetSimulationAtPresent == 0u );

        const std::array duplicate{ std::string_view{ "--vulkanSmokeTest" },
                                    std::string_view{ "--smokeOutput=C:\\smoke" },
                                    std::string_view{ "--smokeRun=attempt" },
                                    std::string_view{ "--smokeResetSimulationAt=60" },
                                    std::string_view{ "--smokeResetSimulationAt=90" } };
        CHECK( ParseOptions( duplicate, options, error ) == ParseResult::ERROR );

        const std::array invalid{ std::string_view{ "--vulkanSmokeTest" },
                                  std::string_view{ "--smokeOutput=C:\\smoke" },
                                  std::string_view{ "--smokeRun=attempt" },
                                  std::string_view{ "--smokeResetSimulationAt=soon" } };
        CHECK( ParseOptions( invalid, options, error ) == ParseResult::ERROR );

        const std::array zero{ std::string_view{ "--vulkanSmokeTest" },
                               std::string_view{ "--smokeOutput=C:\\smoke" },
                               std::string_view{ "--smokeRun=attempt" },
                               std::string_view{ "--smokeResetSimulationAt=0" } };
        CHECK( ParseOptions( zero, options, error ) == ParseResult::ERROR );

        const std::array lastPresent{ std::string_view{ "--vulkanSmokeTest" },
                                      std::string_view{ "--smokeOutput=C:\\smoke" },
                                      std::string_view{ "--smokeRun=attempt" },
                                      std::string_view{ "--smokeFrames=61" },
                                      std::string_view{ "--smokeResetSimulationAt=60" } };
        CHECK( ParseOptions( lastPresent, options, error ) == ParseResult::ENABLED );

        const std::array atTarget{ std::string_view{ "--vulkanSmokeTest" },
                                   std::string_view{ "--smokeOutput=C:\\smoke" },
                                   std::string_view{ "--smokeRun=attempt" },
                                   std::string_view{ "--smokeFrames=61" },
                                   std::string_view{ "--smokeResetSimulationAt=61" } };
        CHECK( ParseOptions( atTarget, options, error ) == ParseResult::ERROR );

        const std::array pausedEditor{ std::string_view{ "--vulkanSmokeTest" },
                                       std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=attempt" },
                                       std::string_view{ "--smokeEditorPaused" },
                                       std::string_view{ "--smokeResetSimulationAt=30" } };
        CHECK( ParseOptions( pausedEditor, options, error ) == ParseResult::ERROR );

        const std::array cameraScript{ std::string_view{ "--vulkanSmokeTest" },
                                       std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=attempt" },
                                       std::string_view{ "--smokeCameraScript=orbit" },
                                       std::string_view{ "--smokeResetSimulationAt=30" } };
        CHECK( ParseOptions( cameraScript, options, error ) == ParseResult::ERROR );

        const std::array fixedCapture{ std::string_view{ "--vulkanSmokeTest" },
                                       std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=attempt" },
                                       std::string_view{ "--smokeFrames=90" },
                                       std::string_view{ "--smokeCaptureEvery=1" },
                                       std::string_view{ "--smokeFixedCaptureStep" },
                                       std::string_view{ "--smokeResetSimulationAt=60" } };
        CHECK( ParseOptions( fixedCapture, options, error ) == ParseResult::ERROR );
    }

    TEST_CASE( "Render smoke options select a named project and scene", "[render_smoke][options]" )
    {
        using namespace RenderSmokeTest;

        Options options;
        std::string error;
        const std::array valid{ std::string_view{ "--vulkanSmokeTest" },
                                std::string_view{ "--smokeOutput=C:\\smoke" },
                                std::string_view{ "--smokeRun=attempt-01" },
                                std::string_view{ "--smokeProject=Rendering Experiments" },
                                std::string_view{ "--smokeScene=WarScene" } };
        REQUIRE( ParseOptions( valid, options, error ) == ParseResult::ENABLED );
        CHECK( options._project == "Rendering Experiments" );
        CHECK( options._scene == "WarScene" );

        const std::array projectOnly{ std::string_view{ "--vulkanSmokeTest" },
                                      std::string_view{ "--smokeOutput=C:\\smoke" },
                                      std::string_view{ "--smokeRun=attempt-01" },
                                      std::string_view{ "--smokeProject=Games" } };
        REQUIRE( ParseOptions( projectOnly, options, error ) == ParseResult::ENABLED );
        CHECK( options._project == "Games" );
        CHECK( options._scene.empty() );

        const std::array sceneOnly{ std::string_view{ "--vulkanSmokeTest" },
                                    std::string_view{ "--smokeOutput=C:\\smoke" },
                                    std::string_view{ "--smokeRun=attempt-01" },
                                    std::string_view{ "--smokeScene=WarScene" } };
        CHECK( ParseOptions( sceneOnly, options, error ) == ParseResult::ERROR );

        const std::array traversal{ std::string_view{ "--vulkanSmokeTest" },
                                    std::string_view{ "--smokeOutput=C:\\smoke" },
                                    std::string_view{ "--smokeRun=attempt-01" },
                                    std::string_view{ "--smokeProject=..\\Games" } };
        CHECK( ParseOptions( traversal, options, error ) == ParseResult::ERROR );

        const std::array duplicate{ std::string_view{ "--vulkanSmokeTest" },
                                    std::string_view{ "--smokeOutput=C:\\smoke" },
                                    std::string_view{ "--smokeRun=attempt-01" },
                                    std::string_view{ "--smokeProject=Games" },
                                    std::string_view{ "--smokeProject=Default" } };
        CHECK( ParseOptions( duplicate, options, error ) == ParseResult::ERROR );

        CHECK( IsValidContentName( "WarScene" ) );
        CHECK( IsValidContentName( "Rendering Experiments" ) );
        CHECK_FALSE( IsValidContentName( "" ) );
        CHECK_FALSE( IsValidContentName( " Games" ) );
        CHECK_FALSE( IsValidContentName( "Games/WarScene" ) );
        CHECK_FALSE( IsValidContentName( ".." ) );
    }

    TEST_CASE( "Framework smoke options require an isolated output and valid inputs", "[render_smoke][options]" )
    {
        using namespace RenderSmokeTest;

        Options options;
        std::string error;
        const std::array normal{ std::string_view{ "--disableEditor" } };
        CHECK( ParseOptions( normal, options, error ) == ParseResult::DISABLED );
        CHECK( ParseOptions( normal, options, error, { ._disableEditor = true } ) == ParseResult::DISABLED );

        const std::array valid{ std::string_view{ "--vulkanSmokeTest" },
                                std::string_view{ "--smokeOutput=C:\\smoke" },
                                std::string_view{ "--smokeRun=attempt-01" },
                                std::string_view{ "--smokeFrames=300" },
                                std::string_view{ "--smokeDebugger" },
                                std::string_view{ "--smokeWindowCapture" },
                                std::string_view{ "--smokeSupervisorGate" } };
        REQUIRE( ParseOptions( valid, options, error ) == ParseResult::ENABLED );
        CHECK( options._outputDirectory == "C:\\smoke" );
        CHECK( options._runID == "attempt-01" );
        CHECK( options._targetPresents == 300u );
        CHECK( options._backend == Backend::VULKAN );
        CHECK( options._expectedGPU.empty() );
        CHECK( options._debugger );
        CHECK( options._windowCapture );
        CHECK( options._supervisorGate );
        CHECK_FALSE( options._renderDocCapture );
        CHECK_FALSE( options._pausedEditor );

        const std::array pausedEditor{ std::string_view{ "--vulkanSmokeTest" },
                                       std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=attempt-01" },
                                       std::string_view{ "--smokeEditorPaused" } };
        REQUIRE( ParseOptions( pausedEditor, options, error ) == ParseResult::ENABLED );
        CHECK( options._pausedEditor );
        const std::array pausedWithoutMode{ std::string_view{ "--smokeEditorPaused" } };
        CHECK( ParseOptions( pausedWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array duplicatePaused{ std::string_view{ "--vulkanSmokeTest" },
                                          std::string_view{ "--smokeEditorPaused" },
                                          std::string_view{ "--smokeEditorPaused" } };
        CHECK( ParseOptions( duplicatePaused, options, error ) == ParseResult::ERROR );

        const std::array perfMode{ std::string_view{ "--vulkanSmokeTest" },
                                   std::string_view{ "--smokeOutput=C:\\smoke" },
                                   std::string_view{ "--smokeRun=attempt-01" },
                                   std::string_view{ "--smokePerfMode" } };
        REQUIRE( ParseOptions( perfMode, options, error ) == ParseResult::ENABLED );
        CHECK( options._perfMode );
        CHECK_FALSE( options._serialViewRecording );
        CHECK_FALSE( options._disableBindingCache );
        for ( const std::string_view backend : { "--vulkanSmokeTest", "--openGLSmokeTest" } )
        {
            const std::array cacheDisabled{ backend,
                                           std::string_view{ "--smokeOutput=C:\\smoke" },
                                           std::string_view{ "--smokeRun=attempt-01" },
                                           std::string_view{ "--smokePerfMode" },
                                           std::string_view{ "--smokeDisableBindingCache" } };
            const std::array glCacheDisabled{ cacheDisabled[0], cacheDisabled[1], cacheDisabled[2],
                                             cacheDisabled[3], cacheDisabled[4],
                                             std::string_view{ "--smokeExpectedGPU=00000000030000000000000000000000" } };
            const std::span<const std::string_view> arguments = backend == "--openGLSmokeTest"
                                                                  ? std::span<const std::string_view>{ glCacheDisabled }
                                                                  : std::span<const std::string_view>{ cacheDisabled };
            REQUIRE( ParseOptions( arguments, options, error ) == ParseResult::ENABLED );
            CHECK( options._disableBindingCache );
        }
        REQUIRE( ParseOptions( perfMode, options, error ) == ParseResult::ENABLED );
        CHECK_FALSE( options._disableBindingCache );
        const std::array cacheWithoutPerf{ std::string_view{ "--vulkanSmokeTest" },
                                          std::string_view{ "--smokeOutput=C:\\smoke" },
                                          std::string_view{ "--smokeRun=attempt-01" },
                                          std::string_view{ "--smokeDisableBindingCache" } };
        CHECK( ParseOptions( cacheWithoutPerf, options, error ) == ParseResult::ERROR );
        const std::array cacheWithoutMode{ std::string_view{ "--smokeDisableBindingCache" } };
        CHECK( ParseOptions( cacheWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array duplicateCache{ std::string_view{ "--vulkanSmokeTest" },
                                        std::string_view{ "--smokePerfMode" },
                                        std::string_view{ "--smokeDisableBindingCache" },
                                        std::string_view{ "--smokeDisableBindingCache" } };
        CHECK( ParseOptions( duplicateCache, options, error ) == ParseResult::ERROR );
        const auto parseLogicalCores = [&options, &error]( const std::string_view cores, const std::string_view extra )
        {
            const std::array arguments{ std::string_view{ "--vulkanSmokeTest" },
                                        std::string_view{ "--smokeOutput=C:\\smoke" },
                                        std::string_view{ "--smokeRun=attempt-01" },
                                        cores,
                                        extra };
            return ParseOptions( arguments, options, error );
        };
        REQUIRE( parseLogicalCores( "--smokeLogicalCores=8", "--smokePerfMode" ) == ParseResult::ENABLED );
        CHECK( options._logicalCores == 8u );
        REQUIRE( ParseOptions( perfMode, options, error ) == ParseResult::ENABLED );
        CHECK( options._logicalCores == 0u );
        for ( const std::string_view invalid : { "--smokeLogicalCores=", "--smokeLogicalCores=0", "--smokeLogicalCores=65", "--smokeLogicalCores=8x" } )
        {
            CAPTURE( invalid );
            CHECK( parseLogicalCores( invalid, "--smokePerfMode" ) == ParseResult::ERROR );
        }
        CHECK( parseLogicalCores( "--smokeLogicalCores=8", "--smokeWindowCapture" ) == ParseResult::ERROR );
        CHECK( parseLogicalCores( "--smokeLogicalCores=8", "--smokeLogicalCores=8" ) == ParseResult::ERROR );
        const std::array serialViews{ std::string_view{ "--vulkanSmokeTest" },
                                      std::string_view{ "--smokeOutput=C:\\smoke" },
                                      std::string_view{ "--smokeRun=attempt-01" },
                                      std::string_view{ "--smokeSerialViewRecording" } };
        REQUIRE( ParseOptions( serialViews, options, error ) == ParseResult::ENABLED );
        CHECK( options._serialViewRecording );
        const std::array serialWithoutMode{ std::string_view{ "--smokeSerialViewRecording" } };
        CHECK( ParseOptions( serialWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array duplicateSerial{ std::string_view{ "--vulkanSmokeTest" },
                                          std::string_view{ "--smokeSerialViewRecording" },
                                          std::string_view{ "--smokeSerialViewRecording" } };
        CHECK( ParseOptions( duplicateSerial, options, error ) == ParseResult::ERROR );
        CHECK_FALSE( options._music );
        const std::array music{ std::string_view{ "--vulkanSmokeTest" },
                                std::string_view{ "--smokeOutput=C:\\smoke" },
                                std::string_view{ "--smokeRun=attempt-01" },
                                std::string_view{ "--smokeMusic" } };
        REQUIRE( ParseOptions( music, options, error ) == ParseResult::ENABLED );
        CHECK( options._music );
        REQUIRE( ParseOptions( serialViews, options, error ) == ParseResult::ENABLED );
        CHECK_FALSE( options._music );
        const std::array musicWithoutMode{ std::string_view{ "--smokeMusic" } };
        CHECK( ParseOptions( musicWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array duplicateMusic{ std::string_view{ "--vulkanSmokeTest" },
                                         std::string_view{ "--smokeMusic" },
                                         std::string_view{ "--smokeMusic" } };
        CHECK( ParseOptions( duplicateMusic, options, error ) == ParseResult::ERROR );
        REQUIRE( ParseOptions( serialViews, options, error ) == ParseResult::ENABLED );
        CHECK( options._msaaSamples == RenderSmokeTest::MSAA_SAMPLES_FROM_CONFIG );
        for ( const std::string_view samples : { std::string_view{ "--smokeMSAASamples=0" }, std::string_view{ "--smokeMSAASamples=2" },
                                                 std::string_view{ "--smokeMSAASamples=4" }, std::string_view{ "--smokeMSAASamples=8" },
                                                 std::string_view{ "--smokeMSAASamples=16" } } )
        {
            CAPTURE( samples );
            const std::array msaa{ std::string_view{ "--vulkanSmokeTest" },
                                   std::string_view{ "--smokeOutput=C:\\smoke" },
                                   std::string_view{ "--smokeRun=attempt-01" },
                                   samples };
            REQUIRE( ParseOptions( msaa, options, error ) == ParseResult::ENABLED );
            CHECK( to_U32( options._msaaSamples ) == std::stoul( std::string{ samples.substr( samples.find( '=' ) + 1u ) } ) );
        }
        for ( const std::string_view samples : { std::string_view{ "--smokeMSAASamples=1" }, std::string_view{ "--smokeMSAASamples=3" },
                                                 std::string_view{ "--smokeMSAASamples=32" }, std::string_view{ "--smokeMSAASamples=" },
                                                 std::string_view{ "--smokeMSAASamples=x" } } )
        {
            CAPTURE( samples );
            const std::array badMsaa{ std::string_view{ "--vulkanSmokeTest" }, samples };
            CHECK( ParseOptions( badMsaa, options, error ) == ParseResult::ERROR );
        }
        const std::array msaaWithoutMode{ std::string_view{ "--smokeMSAASamples=4" } };
        CHECK( ParseOptions( msaaWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array duplicateMsaa{ std::string_view{ "--vulkanSmokeTest" },
                                        std::string_view{ "--smokeMSAASamples=4" },
                                        std::string_view{ "--smokeMSAASamples=4" } };
        CHECK( ParseOptions( duplicateMsaa, options, error ) == ParseResult::ERROR );
        REQUIRE( ParseOptions( serialViews, options, error ) == ParseResult::ENABLED );
        CHECK( options._parallaxQuality == RenderSmokeTest::PARALLAX_QUALITY_FROM_CONFIG );
        for ( const std::string_view quality : { std::string_view{ "0" }, std::string_view{ "1" }, std::string_view{ "2" } } )
        {
            CAPTURE( quality );
            const std::string argument = "--smokeParallaxQuality=" + std::string{ quality };
            const std::array parallax{ std::string_view{ "--vulkanSmokeTest" },
                                       std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=attempt-01" },
                                       std::string_view{ argument } };
            REQUIRE( ParseOptions( parallax, options, error ) == ParseResult::ENABLED );
            CHECK( to_U32( options._parallaxQuality ) == std::stoul( std::string{ quality } ) );
            const std::array duplicateParallax{ std::string_view{ "--vulkanSmokeTest" },
                                                std::string_view{ "--smokeOutput=C:\\smoke" },
                                                std::string_view{ "--smokeRun=attempt-01" },
                                                std::string_view{ argument },
                                                std::string_view{ argument } };
            CHECK( ParseOptions( duplicateParallax, options, error ) == ParseResult::ERROR );
        }
        for ( const std::string_view quality : { std::string_view{ "--smokeParallaxQuality=3" }, std::string_view{ "--smokeParallaxQuality=" },
                                                 std::string_view{ "--smokeParallaxQuality=x" } } )
        {
            CAPTURE( quality );
            const std::array badParallax{ std::string_view{ "--vulkanSmokeTest" },
                                          std::string_view{ "--smokeOutput=C:\\smoke" },
                                          std::string_view{ "--smokeRun=attempt-01" },
                                          quality };
            CHECK( ParseOptions( badParallax, options, error ) == ParseResult::ERROR );
        }
        const std::array perfWithoutMode{ std::string_view{ "--smokePerfMode" } };
        CHECK( ParseOptions( perfWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array duplicatePerf{ std::string_view{ "--vulkanSmokeTest" },
                                        std::string_view{ "--smokeOutput=C:\\smoke" },
                                        std::string_view{ "--smokeRun=attempt-01" },
                                        std::string_view{ "--smokePerfMode" },
                                        std::string_view{ "--smokePerfMode" } };
        CHECK( ParseOptions( duplicatePerf, options, error ) == ParseResult::ERROR );
        const std::array perfWithDebugger{ std::string_view{ "--vulkanSmokeTest" },
                                           std::string_view{ "--smokeOutput=C:\\smoke" },
                                           std::string_view{ "--smokeRun=attempt-01" },
                                           std::string_view{ "--smokeDebugger" },
                                           std::string_view{ "--smokePerfMode" } };
        CHECK( ParseOptions( perfWithDebugger, options, error ) == ParseResult::ERROR );
        const std::array perfWithTrace{ std::string_view{ "--vulkanSmokeTest" },
                                        std::string_view{ "--smokeOutput=C:\\smoke" },
                                        std::string_view{ "--smokeRun=attempt-01" },
                                        std::string_view{ "--smokePipelineTrace" },
                                        std::string_view{ "--smokePerfMode" } };
        CHECK( ParseOptions( perfWithTrace, options, error ) == ParseResult::ERROR );
        const std::array perfScopes{ std::string_view{ "--vulkanSmokeTest" },
                                     std::string_view{ "--smokeOutput=C:\\smoke" },
                                     std::string_view{ "--smokeRun=attempt-01" },
                                     std::string_view{ "--smokePerfMode" },
                                     std::string_view{ "--smokeGpuScopeTimings" } };
        REQUIRE( ParseOptions( perfScopes, options, error ) == ParseResult::ENABLED );
        CHECK( options._gpuScopeTimings );
        const std::array scopesWithoutPerf{ std::string_view{ "--vulkanSmokeTest" },
                                            std::string_view{ "--smokeOutput=C:\\smoke" },
                                            std::string_view{ "--smokeRun=attempt-01" },
                                            std::string_view{ "--smokeGpuScopeTimings" } };
        CHECK( ParseOptions( scopesWithoutPerf, options, error ) == ParseResult::ERROR );

        const std::array renderDoc{ std::string_view{ "--vulkanSmokeTest" },
                                    std::string_view{ "--smokeOutput=C:\\smoke" },
                                    std::string_view{ "--smokeRun=attempt-01" },
                                    std::string_view{ "--smokeSupervisorGate" },
                                    std::string_view{ "--smokeRenderDocCapture" } };
        REQUIRE( ParseOptions( renderDoc, options, error ) == ParseResult::ENABLED );
        CHECK( options._renderDocCapture );

        const std::array renderDocWithoutMode{ std::string_view{ "--smokeRenderDocCapture" } };
        CHECK( ParseOptions( renderDocWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array renderDocWithoutGate{ std::string_view{ "--vulkanSmokeTest" },
                                               std::string_view{ "--smokeRenderDocCapture" } };
        CHECK( ParseOptions( renderDocWithoutGate, options, error ) == ParseResult::ERROR );
        const std::array duplicateRenderDoc{ std::string_view{ "--vulkanSmokeTest" },
                                            std::string_view{ "--smokeRenderDocCapture" },
                                            std::string_view{ "--smokeRenderDocCapture" } };
        CHECK( ParseOptions( duplicateRenderDoc, options, error ) == ParseResult::ERROR );
        const std::array glRenderDoc{ std::string_view{ "--openGLSmokeTest" },
                                     std::string_view{ "--smokeOutput=C:\\smoke" },
                                     std::string_view{ "--smokeRun=attempt-01" },
                                     std::string_view{ "--smokeExpectedGPU=00000000030000000000000000000000" },
                                     std::string_view{ "--smokeSupervisorGate" },
                                     std::string_view{ "--smokeRenderDocCapture" } };
        CHECK( ParseOptions( glRenderDoc, options, error ) == ParseResult::ERROR );

        const std::array missingMode{ std::string_view{ "--smokeFrames=5" } };
        CHECK( ParseOptions( missingMode, options, error ) == ParseResult::ERROR );
        const std::array windowWithoutMode{ std::string_view{ "--smokeWindowCapture" } };
        CHECK( ParseOptions( windowWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array duplicateWindow{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeWindowCapture" },
                                          std::string_view{ "--smokeWindowCapture" } };
        CHECK( ParseOptions( duplicateWindow, options, error ) == ParseResult::ERROR );
        const std::array gateWithoutMode{ std::string_view{ "--smokeSupervisorGate" } };
        CHECK( ParseOptions( gateWithoutMode, options, error ) == ParseResult::ERROR );
        const std::array duplicateGate{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeSupervisorGate" },
                                        std::string_view{ "--smokeSupervisorGate" } };
        CHECK( ParseOptions( duplicateGate, options, error ) == ParseResult::ERROR );
        const std::array zeroFrames{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeFrames=0" } };
        CHECK( ParseOptions( zeroFrames, options, error ) == ParseResult::ERROR );
        const std::array tooManyFrames{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeFrames=1000001" } };
        CHECK( ParseOptions( tooManyFrames, options, error ) == ParseResult::ERROR );
        const std::array badID{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeOutput=C:\\smoke" }, std::string_view{ "--smokeRun=../bad" } };
        CHECK( ParseOptions( badID, options, error ) == ParseResult::ERROR );
        const std::array disabledValidation{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeOutput=C:\\smoke" },
                                              std::string_view{ "--smokeRun=attempt" }, std::string_view{ "--disableRenderAPIDebugging" } };
        CHECK( ParseOptions( disabledValidation, options, error, { ._disableRenderAPIDebugging = true } ) == ParseResult::ERROR );
        const std::array mixedCaseDisabledValidation{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeOutput=C:\\smoke" },
                                                       std::string_view{ "--smokeRun=attempt" }, std::string_view{ "--DISABLERENDERAPIDEBUGGING" } };
        CHECK( ParseOptions( mixedCaseDisabledValidation, options, error, { ._disableRenderAPIDebugging = true } ) == ParseResult::ERROR );
        const std::array mixedCaseDisabledEditor{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeOutput=C:\\smoke" },
                                                 std::string_view{ "--smokeRun=attempt" }, std::string_view{ "--DISABLEEDITOR" } };
        CHECK( ParseOptions( mixedCaseDisabledEditor, options, error, { ._disableEditor = true } ) == ParseResult::ERROR );

        const std::array glValid{ std::string_view{ "--openGLSmokeTest" }, std::string_view{ "--smokeOutput=C:\\smoke" },
                                  std::string_view{ "--smokeRun=attempt" },
                                  std::string_view{ "--smokeExpectedGPU=00000000030000000000000000000000" } };
        REQUIRE( ParseOptions( glValid, options, error ) == ParseResult::ENABLED );
        CHECK( options._backend == Backend::OPENGL );
        CHECK( options._expectedGPU == "00000000030000000000000000000000" );
        const std::array glWithoutGPU{ std::string_view{ "--openGLSmokeTest" }, std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=attempt" } };
        CHECK( ParseOptions( glWithoutGPU, options, error ) == ParseResult::ERROR );
        const std::array invalidGPU{ std::string_view{ "--openGLSmokeTest" }, std::string_view{ "--smokeExpectedGPU=invalid" } };
        CHECK( ParseOptions( invalidGPU, options, error ) == ParseResult::ERROR );
        const std::array conflictingBackends{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--openGLSmokeTest" } };
        CHECK( ParseOptions( conflictingBackends, options, error ) == ParseResult::ERROR );
        const std::array vulkanWithGPU{ std::string_view{ "--vulkanSmokeTest" }, std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=attempt" },
                                       std::string_view{ "--smokeExpectedGPU=00000000030000000000000000000000" } };
        CHECK( ParseOptions( vulkanWithGPU, options, error ) == ParseResult::ERROR );
    }

    TEST_CASE( "Framework smoke mode selects one supported backend", "[render_smoke][options]" )
    {
        using namespace RenderSmokeTest;

        Options options;
        std::string error;
        const std::array vulkan{ std::string_view{ "--frameworkSmokeTest=Vulkan" },
                                 std::string_view{ "--smokeOutput=C:\\smoke" },
                                 std::string_view{ "--smokeRun=attempt" } };
        REQUIRE( ParseOptions( vulkan, options, error ) == ParseResult::ENABLED );
        CHECK( options._backend == Backend::VULKAN );

        const std::array gl{ std::string_view{ "--frameworkSmokeTest=OpenGL" },
                            std::string_view{ "--smokeOutput=C:\\smoke" },
                            std::string_view{ "--smokeRun=attempt" },
                            std::string_view{ "--smokeExpectedGPU=00000000030000000000000000000000" } };
        REQUIRE( ParseOptions( gl, options, error ) == ParseResult::ENABLED );
        CHECK( options._backend == Backend::OPENGL );

        const std::array glWithoutGPU{ std::string_view{ "--frameworkSmokeTest=OpenGL" },
                                      std::string_view{ "--smokeOutput=C:\\smoke" },
                                      std::string_view{ "--smokeRun=attempt" } };
        CHECK( ParseOptions( glWithoutGPU, options, error ) == ParseResult::ERROR );
        const std::array missingBackend{ std::string_view{ "--frameworkSmokeTest" } };
        CHECK( ParseOptions( missingBackend, options, error ) == ParseResult::ERROR );
        const std::array invalidBackend{ std::string_view{ "--frameworkSmokeTest=Metal" } };
        CHECK( ParseOptions( invalidBackend, options, error ) == ParseResult::ERROR );
        const std::array emptyBackend{ std::string_view{ "--frameworkSmokeTest=" } };
        CHECK( ParseOptions( emptyBackend, options, error ) == ParseResult::ERROR );
        const std::array duplicateBackend{ std::string_view{ "--frameworkSmokeTest=Vulkan" },
                                           std::string_view{ "--frameworkSmokeTest=Vulkan" } };
        CHECK( ParseOptions( duplicateBackend, options, error ) == ParseResult::ERROR );
        const std::array conflictingAlias{ std::string_view{ "--frameworkSmokeTest=OpenGL" },
                                          std::string_view{ "--vulkanSmokeTest" } };
        CHECK( ParseOptions( conflictingAlias, options, error ) == ParseResult::ERROR );
    }

    TEST_CASE( "None smoke mode refuses options that need pictures or a graphics card", "[render_smoke][options]" )
    {
        using namespace RenderSmokeTest;

        Options options;
        std::string error;
        const std::array session{ std::string_view{ "--frameworkSmokeTest=None" },
                                  std::string_view{ "--smokeOutput=C:\\smoke" },
                                  std::string_view{ "--smokeRun=attempt" },
                                  std::string_view{ "--smokeFrames=90" },
                                  std::string_view{ "--smokeProject=Games" },
                                  std::string_view{ "--smokeScene=WarScene" },
                                  std::string_view{ "--smokeDebugger" },
                                  std::string_view{ "--smokeSupervisorGate" } };
        REQUIRE( ParseOptions( session, options, error ) == ParseResult::ENABLED );
        CHECK( options._backend == Backend::NONE );
        CHECK( options._targetPresents == 90u );
        CHECK_FALSE( options._apiBestPractices );
        CHECK_FALSE( options._apiSyncValidation );
        CHECK_FALSE( options._apiSyncDebugOutput );

        for ( const std::string_view refused : { "--smokeWindowCapture", "--smokeRenderDocCapture", "--smokePipelineTrace", "--smokePerfMode",
                                                 "--smokeGpuScopeTimings", "--smokeSerialViewRecording", "--smokeDisableBindingCache",
                                                 "--smokeEditorPaused", "--smokeFreezeSimulation", "--smokeFixedCaptureStep",
                                                 "--smokeResetSimulationAt=5", "--smokeMSAASamples=4", "--smokeParallaxQuality=2", "--smokeMidFrameAllocs=report",
                                                 "--smokeExpectedGPU=00000000030000000000000000000000", "--smokeMaterialView=ALBEDO",
                                                 "--smokeCameraScript=orbit", "--smokeCaptureEvery=5", "--smokeCaptureRange=1-10",
                                                 "--smokeBestPractices=on", "--smokeSyncValidation=on", "--smokeSyncDebugOutput=off" } )
        {
            CAPTURE( refused );
            const std::array arguments{ session[0], session[1], session[2], session[3], session[6], session[7], refused };
            CHECK( ParseOptions( arguments, options, error ) == ParseResult::ERROR );
            // The refusal names the option, so it does not come from an unrelated rule
            CHECK( error.starts_with( refused.substr( 0u, refused.find( '=' ) ) ) );
            CHECK( error.contains( "None backend" ) );
        }
    }

    TEST_CASE( "Render smoke options validate the requested material debug view", "[render_smoke][options]" )
    {
        using namespace RenderSmokeTest;

        Options options;
        std::string error;
        const std::array valid{ std::string_view{ "--vulkanSmokeTest" },
                                std::string_view{ "--smokeOutput=C:\\smoke" },
                                std::string_view{ "--smokeRun=attempt" },
                                std::string_view{ "--smokeMaterialView=SHADOW_MAPS" } };
        REQUIRE( ParseOptions( valid, options, error ) == ParseResult::ENABLED );
        CHECK( options._materialView == "SHADOW_MAPS" );

        const std::array invalid{ std::string_view{ "--vulkanSmokeTest" },
                                  std::string_view{ "--smokeMaterialView=UNKNOWN" } };
        CHECK( ParseOptions( invalid, options, error ) == ParseResult::ERROR );
        const std::array empty{ std::string_view{ "--vulkanSmokeTest" },
                                std::string_view{ "--smokeMaterialView=" } };
        CHECK( ParseOptions( empty, options, error ) == ParseResult::ERROR );
        const std::array duplicate{ std::string_view{ "--vulkanSmokeTest" },
                                    std::string_view{ "--smokeMaterialView=SHADOW_MAPS" },
                                    std::string_view{ "--smokeMaterialView=CSM_SPLITS" } };
        CHECK( ParseOptions( duplicate, options, error ) == ParseResult::ERROR );
        const std::array missingMode{ std::string_view{ "--smokeMaterialView=SHADOW_MAPS" } };
        CHECK( ParseOptions( missingMode, options, error ) == ParseResult::ERROR );
    }

    TEST_CASE( "OpenGL smoke selection verifies the Vulkan device UUID", "[render_smoke][gpu_identity]" )
    {
        using namespace RenderSmokeTest;
        constexpr std::array<U8, 16> uuid{{ 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07,
                                            0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f }};
        CHECK( IsValidGPUUUID( "000102030405060708090a0b0c0d0e0f" ) );
        CHECK( MatchesGPUUUID( uuid, "000102030405060708090A0B0C0D0E0F" ) );
        CHECK_FALSE( MatchesGPUUUID( uuid, "000102030405060708090a0b0c0d0e00" ) );
        CHECK_FALSE( MatchesGPUUUID( std::span{ uuid }.first( 15u ), "000102030405060708090a0b0c0d0e0f" ) );
        CHECK_FALSE( IsValidGPUUUID( "000102030405060708090a0b0c0d0e0g" ) );
        CHECK_FALSE( IsValidGPUUUID( "00010203" ) );
    }

    TEST_CASE( "Smoke framebuffer readbacks reject invalid dimensions", "[render_smoke][readback]" )
    {
        size_t bytes = 77u;
        CHECK( RenderSmokeTest::RGBA8ReadbackSize( 1920u, 1080u, bytes ) );
        CHECK( bytes == 1920u * 1080u * 4u );
        CHECK_FALSE( RenderSmokeTest::RGBA8ReadbackSize( 0u, 1080u, bytes ) );
        CHECK_FALSE( RenderSmokeTest::RGBA8ReadbackSize( 1920u, 0u, bytes ) );
        CHECK_FALSE( RenderSmokeTest::RGBA8ReadbackSize( 65536u, 1u, bytes ) );
        CHECK_FALSE( RenderSmokeTest::RGBA8ReadbackSize( 1u, 65536u, bytes ) );
        CHECK( bytes == 1920u * 1080u * 4u );
    }

    TEST_CASE( "The smoke supervisor gate requires a regular acknowledgement file", "[render_smoke][supervisor]" )
    {
        using namespace RenderSmokeTest;

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() /
                                                ( "divide-smoke-gate-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        const std::filesystem::path gate = directory / "supervisor.ready";
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ directory } );
            DIVIDE_UNUSED( removeError );
        };

        CHECK( WaitForSupervisorGate( directory.string(), 0u ) == SupervisorGateResult::TIMED_OUT );
        REQUIRE( createDirectory( ResourcePath{ gate } ) == FileError::NONE );
        CHECK( WaitForSupervisorGate( directory.string(), 0u ) == SupervisorGateResult::INVALID );
        REQUIRE( removeDirectory( ResourcePath{ gate } ) == FileError::NONE );
        std::FILE* output = OpenSharedOutput( gate );
        REQUIRE( output != nullptr );
        REQUIRE( std::fclose( output ) == 0 );
        CHECK( WaitForSupervisorGate( directory.string(), 0u ) == SupervisorGateResult::RELEASED );

        REQUIRE( deleteFile( ResourcePath{ gate } ) == FileError::NONE );
        std::atomic_bool signalled{ false };
        std::thread supervisor( [&]
        {
            std::this_thread::sleep_for( std::chrono::milliseconds{ 50 } );
            std::FILE* signal = OpenSharedOutput( gate );
            if ( signal != nullptr )
            {
                signalled.store( std::fclose( signal ) == 0 );
            }
        } );
        const SupervisorGateResult result = WaitForSupervisorGate( directory.string(), 2000u );
        supervisor.join();
        CHECK( signalled.load() );
        CHECK( result == SupervisorGateResult::RELEASED );
    }

    TEST_CASE( "Vulkan excludes only configured warning messages", "[render_smoke][validation]" )
    {
        using VKUtil::IsExcludedValidationAdvisory;
        constexpr std::string_view advisoryID = "BestPractices-specialuse-extension";
        constexpr std::string_view advisories[] = {
            "vkCreateDevice(): Attempting to enable extension VK_EXT_custom_border_color, "
            "but this extension is intended to support D3D emulation layers, and applications ported from D3D, "
            "by adding functionality specific to D3D and it is strongly recommended that it be otherwise avoided.",
            "vkCreateDevice(): Attempting to enable extension VK_EXT_custom_border_color, "
            "but this extension is intended to support OpenGL and/or OpenGL ES emulation layers, "
            "and applications ported from those APIs, by adding functionality specific to those APIs "
            "and it is strongly recommended that it be otherwise avoided."
        };

        for ( const std::string_view advisory : advisories )
        {
            CAPTURE( advisory );
            CHECK( IsExcludedValidationAdvisory( true, false, advisoryID, advisory ) );
            CHECK_FALSE( IsExcludedValidationAdvisory( false, false, advisoryID, advisory ) );
            CHECK_FALSE( IsExcludedValidationAdvisory( false, true, advisoryID, advisory ) );
            CHECK_FALSE( IsExcludedValidationAdvisory( true, true, advisoryID, advisory ) );
            CHECK_FALSE( IsExcludedValidationAdvisory( true, false, "BestPractices-specialuse-extension-other", advisory ) );
            CHECK_FALSE( IsExcludedValidationAdvisory( true, false, {}, advisory ) );
            CHECK_FALSE( IsExcludedValidationAdvisory( true, false, advisoryID, advisory.substr( 0u, advisory.size() - 1u ) ) );
        }

        CHECK_FALSE( IsExcludedValidationAdvisory( true, false, advisoryID, {} ) );
        CHECK_FALSE( IsExcludedValidationAdvisory( true, false, advisoryID,
            "vkCreateDevice(): Attempting to enable extension VK_EXT_custom_border_color, but this warning has a different reason." ) );
        CHECK_FALSE( IsExcludedValidationAdvisory( true, false, advisoryID,
            "vkCreateDevice(): Attempting to enable extension VK_EXT_other, but this extension is intended for emulation." ) );
        CHECK_FALSE( IsExcludedValidationAdvisory( true, false, "BestPractices-vkBindImageMemory-small-dedicated-allocation",
            "vkBindImageMemory(): Small dedicated allocation." ) );
        CHECK_FALSE( IsExcludedValidationAdvisory( true, false, "UNASSIGNED-BestPractices-Error-Result",
            "vkAllocateMemory(): Returned error VK_ERROR_OUT_OF_DEVICE_MEMORY." ) );
    }

    TEST_CASE( "Vulkan loader warnings are reported without counting as validation failures", "[render_smoke][validation]" )
    {
        using VKUtil::IsVulkanLoaderWarning;
        constexpr VkDebugUtilsMessageTypeFlagsEXT general = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT;
        constexpr VkDebugUtilsMessageTypeFlagsEXT validation = VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT;
        constexpr VkDebugUtilsMessageTypeFlagsEXT performance = VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        constexpr std::string_view loaderID = "Loader Message";

        CHECK( IsVulkanLoaderWarning( true, false, general, loaderID ) );

        CHECK_FALSE( IsVulkanLoaderWarning( false, true, general, loaderID ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, true, general, loaderID ) );
        CHECK_FALSE( IsVulkanLoaderWarning( false, false, general, loaderID ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, false, validation, loaderID ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, false, general | validation, loaderID ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, false, performance, loaderID ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, false, general, "Loader Message " ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, false, general, "loader message" ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, false, general, "BestPractices-specialuse-extension" ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, false, general, "UNASSIGNED-khronos-validation-createinstance-status-message" ) );
        CHECK_FALSE( IsVulkanLoaderWarning( true, false, general, {} ) );
    }

    TEST_CASE( "Only the first concurrent Vulkan failure owns diagnostic capture", "[render_smoke][validation]" )
    {
        RenderSmokeTest::FirstFailureLatch latch;
        std::atomic<U32> claims{ 0u };
        std::array<std::thread, 8> threads;
        for ( std::thread& thread : threads )
        {
            thread = std::thread( [&]
            {
                if ( latch.tryClaim() )
                {
                    claims.fetch_add( 1u );
                }
            } );
        }
        for ( std::thread& thread : threads )
        {
            thread.join();
        }
        CHECK( claims.load() == 1u );
        CHECK_FALSE( latch.tryClaim() );
    }

    TEST_CASE( "Only a queue-submit device-loss result defers validation termination", "[render_smoke][device_fault]" )
    {
        using RenderSmokeTest::IsQueueSubmitDeviceLossResult;
        constexpr std::string_view id = "BestPractices-Error-Result";
        constexpr std::string_view submitMessage = "vkQueueSubmit(): Returned error VK_ERROR_DEVICE_LOST. Details";
        constexpr std::string_view submit2Message = "vkQueueSubmit2(): Returned error VK_ERROR_DEVICE_LOST. Details";
        CHECK( IsQueueSubmitDeviceLossResult( true, id, submitMessage ) );
        CHECK( IsQueueSubmitDeviceLossResult( true, id, submit2Message ) );
        CHECK_FALSE( IsQueueSubmitDeviceLossResult( false, id, submitMessage ) );
        CHECK_FALSE( IsQueueSubmitDeviceLossResult( false, id, submit2Message ) );
        CHECK_FALSE( IsQueueSubmitDeviceLossResult( true, "different-id", submit2Message ) );
        CHECK_FALSE( IsQueueSubmitDeviceLossResult( true, id, "vkQueuePresentKHR(): Returned error VK_ERROR_DEVICE_LOST." ) );
        CHECK_FALSE( IsQueueSubmitDeviceLossResult( true, id, "vkQueueSubmit2(): Returned error VK_ERROR_OUT_OF_HOST_MEMORY." ) );
        CHECK_FALSE( IsQueueSubmitDeviceLossResult( true, id, "Earlier warning: vkQueueSubmit2(): Returned error VK_ERROR_DEVICE_LOST." ) );
    }

    TEST_CASE( "Only a timeline device-loss result defers validation termination", "[render_smoke][device_fault]" )
    {
        using RenderSmokeTest::IsTimelineDeviceLossResult;
        constexpr std::string_view id = "BestPractices-Error-Result";
        constexpr std::string_view counterMessage = "vkGetSemaphoreCounterValue(): Returned error VK_ERROR_DEVICE_LOST. Details";
        constexpr std::string_view waitMessage = "vkWaitSemaphores(): Returned error VK_ERROR_DEVICE_LOST. Details";
        CHECK( IsTimelineDeviceLossResult( true, id, counterMessage ) );
        CHECK( IsTimelineDeviceLossResult( true, id, waitMessage ) );
        CHECK_FALSE( IsTimelineDeviceLossResult( false, id, counterMessage ) );
        CHECK_FALSE( IsTimelineDeviceLossResult( false, id, waitMessage ) );
        CHECK_FALSE( IsTimelineDeviceLossResult( true, "different-id", waitMessage ) );
        CHECK_FALSE( IsTimelineDeviceLossResult( true, id, "vkQueueSubmit2(): Returned error VK_ERROR_DEVICE_LOST." ) );
        CHECK_FALSE( IsTimelineDeviceLossResult( true, id, "vkWaitSemaphores(): Returned error VK_ERROR_OUT_OF_HOST_MEMORY." ) );
        CHECK_FALSE( IsTimelineDeviceLossResult( true, id, "Earlier warning: vkGetSemaphoreCounterValue(): Returned error VK_ERROR_DEVICE_LOST." ) );
    }

    TEST_CASE( "Smoke reset fires once after the first counted present of each run",
               "[render_smoke][simulation_reset]" )
    {
        RenderSmokeTest::Progress progress{ 3u };
        for ( U32 run = 0u; run < 2u; ++run )
        {
            progress.markSceneReady();
            progress.beginFrame();
            CHECK_FALSE( progress.consumeSimulationReset( 1u ) );
            progress.markSceneFrame();
            CHECK_FALSE( progress.recordPresent( true, false, false ) );
            CHECK_FALSE( progress.consumeSimulationReset( 1u ) );

            progress.markSceneFrame();
            REQUIRE( progress.recordPresent( true, true, false ) );
            progress.beginFrame();
            CHECK_FALSE( progress.consumeSimulationReset( 0u ) );
            CHECK( progress.consumeSimulationReset( 1u ) );
            CHECK_FALSE( progress.consumeSimulationReset( 1u ) );

            progress.markSceneFrame();
            REQUIRE( progress.recordPresent( true, true, false ) );
            progress.beginFrame();
            CHECK_FALSE( progress.consumeSimulationReset( 1u ) );
            progress.reset( 3u );
        }
    }

    TEST_CASE( "Vulkan smoke completion requires scene presents and a completed capture", "[render_smoke][progress]" )
    {
        RenderSmokeTest::Progress progress{ 2u };
        progress.beginFrame();
        progress.markSceneFrame();
        CHECK_FALSE( progress.recordPresent( true, true, false ) );
        CHECK( progress.presentCount() == 0u );
        progress.markSceneReady();
        CHECK_FALSE( progress.recordPresent( true, true, false ) );
        progress.markSceneFrame();
        CHECK_FALSE( progress.recordPresent( false, true, false ) );
        CHECK_FALSE( progress.recordPresent( true, false, false ) );
        progress.markSceneFrame();
        CHECK_FALSE( progress.recordPresent( true, true, true ) );
        progress.markSceneFrame();
        REQUIRE( progress.recordPresent( true, true, false ) );
        CHECK( progress.presentCount() == 1u );
        CHECK_FALSE( progress.tryBeginCapture() );
        progress.markSceneFrame();
        progress.beginFrame();
        CHECK_FALSE( progress.recordPresent( true, true, false ) );
        progress.markSceneFrame();
        REQUIRE( progress.recordPresent( true, true, false ) );
        CHECK_FALSE( progress.readyToStop() );
        REQUIRE( progress.tryBeginCapture() );
        CHECK_FALSE( progress.tryBeginCapture() );
        progress.finishCapture( true );
        CHECK( progress.readyToStop() );
        progress.fail();
        CHECK_FALSE( progress.readyToStop() );

        progress.reset( 1u );
        progress.markSceneReady();
        progress.markSceneFrame();
        REQUIRE( progress.recordPresent( true, true, false ) );
        REQUIRE( progress.tryBeginCapture() );
        progress.finishCapture( false );
        CHECK_FALSE( progress.readyToStop() );
    }

    TEST_CASE( "A session without pictures completes after its simulation ticks", "[render_smoke][progress]" )
    {
        RenderSmokeTest::Progress progress{ 1u };
        progress.markSceneReady();
        CHECK_FALSE( progress.recordTick( false ) ); // A run with pictures never counts ticks

        progress.resetForTicks( 2u );
        CHECK_FALSE( progress.recordTick( false ) ); // The scene is still loading
        progress.markSceneReady();
        CHECK_FALSE( progress.readyToStop() );
        REQUIRE( progress.recordTick( false ) );
        CHECK_FALSE( progress.recordTick( true ) ); // A step of a frozen simulation proves nothing
        CHECK( progress.tickCount() == 1u );
        CHECK_FALSE( progress.readyToStop() );
        REQUIRE( progress.recordTick( false ) );
        CHECK( progress.tickCount() == 2u );
        CHECK( progress.presentCount() == 0u );
        CHECK( progress.readyToStop() );
        progress.fail();
        CHECK_FALSE( progress.recordTick( false ) );
        CHECK_FALSE( progress.readyToStop() );

        // The next run needs its pictures again
        progress.reset( 1u );
        CHECK( progress.tickCount() == 0u );
        progress.markSceneReady();
        CHECK_FALSE( progress.recordTick( false ) );
        CHECK_FALSE( progress.readyToStop() );
    }

    TEST_CASE( "Fixed capture waits for a scene frame if paused at the target", "[render_smoke][progress]" )
    {
        RenderSmokeTest::Progress progress{ 1u };
        progress.markSceneReady();
        progress.markSceneFrame();
        REQUIRE( progress.recordPresent( true, true, false ) );
        progress.beginFrame();
        CHECK_FALSE( progress.tryBeginCapture( true ) );
        CHECK_FALSE( progress.recordPresent( true, true, false ) );
        progress.beginFrame();
        progress.markSceneFrame();
        REQUIRE( progress.tryBeginCapture( true ) );
        REQUIRE( progress.recordPresent( true, true, false ) );
        progress.finishCapture( true );
        CHECK( progress.readyToStop() );
    }

    TEST_CASE( "A frame that still builds the requested material view is not captured", "[render_smoke][progress]" )
    {
        RenderSmokeTest::Progress progress{ 1u };
        progress.markSceneReady();
        progress.beginFrame();
        progress.markSceneFrame();
        progress.markViewPending();
        REQUIRE( progress.recordPresent( true, true, false ) );
        CHECK_FALSE( progress.tryBeginCapture() );

        // The next frame starts with the view ready
        progress.beginFrame();
        progress.markSceneFrame();
        REQUIRE( progress.recordPresent( true, true, false ) );
        CHECK( progress.tryBeginCapture() );
    }

    TEST_CASE( "Requested editor captures gate a successful smoke shutdown", "[render_smoke][progress]" )
    {
        RenderSmokeTest::Progress progress{ 1u, true };
        CHECK_FALSE( progress.awaitingWindowCapture() );
        progress.markSceneReady();
        progress.markSceneFrame();
        REQUIRE( progress.recordPresent( true, true, false ) );
        REQUIRE( progress.tryBeginCapture() );
        progress.finishCapture( true );
        CHECK( progress.awaitingWindowCapture() );
        CHECK_FALSE( progress.readyToStop() );
        progress.finishWindowCapture( true );
        CHECK_FALSE( progress.awaitingWindowCapture() );
        CHECK( progress.readyToStop() );

        progress.reset( 1u, true );
        progress.markSceneReady();
        progress.markSceneFrame();
        REQUIRE( progress.recordPresent( true, true, false ) );
        REQUIRE( progress.tryBeginCapture() );
        progress.finishCapture( true );
        progress.finishWindowCapture( false );
        CHECK_FALSE( progress.awaitingWindowCapture() );
        CHECK_FALSE( progress.readyToStop() );

        progress.reset( 1u, true );
        progress.finishWindowCapture( true );
        CHECK_FALSE( progress.readyToStop() );
    }

    TEST_CASE( "A recovered GPU must match and complete a fresh-device submission", "[render_smoke][recovery]" )
    {
        using RenderSmokeTest::RecoveryProgress;

        RecoveryProgress recovered;
        REQUIRE( recovered.matchDevice( true ) );
        REQUIRE( recovered.createDevice( true ) );
        REQUIRE( recovered.submit( true ) );
        CHECK_FALSE( recovered.recovered() );
        REQUIRE( recovered.completeFence( true ) );
        CHECK( recovered.recovered() );

        RecoveryProgress wrongGPU;
        CHECK_FALSE( wrongGPU.matchDevice( false ) );
        CHECK_FALSE( wrongGPU.createDevice( true ) );
        CHECK_FALSE( wrongGPU.recovered() );

        RecoveryProgress wrongOrder;
        CHECK_FALSE( wrongOrder.completeFence( true ) );
        CHECK_FALSE( wrongOrder.matchDevice( true ) );
        CHECK_FALSE( wrongOrder.recovered() );

        RecoveryProgress lostDevice;
        REQUIRE( lostDevice.matchDevice( true ) );
        CHECK_FALSE( lostDevice.createDevice( false ) );
        CHECK_FALSE( lostDevice.recovered() );

        RecoveryProgress stalledSubmission;
        REQUIRE( stalledSubmission.matchDevice( true ) );
        REQUIRE( stalledSubmission.createDevice( true ) );
        REQUIRE( stalledSubmission.submit( true ) );
        CHECK_FALSE( stalledSubmission.completeFence( false ) );
        CHECK_FALSE( stalledSubmission.recovered() );
    }

    TEST_CASE( "A smoke result requires clean shutdown and completed progress", "[render_smoke][result]" )
    {
        using RenderSmokeTest::IsSuccessfulResult;
        CHECK( IsSuccessfulResult( true, true, true ) );
        CHECK_FALSE( IsSuccessfulResult( false, true, true ) );
        CHECK_FALSE( IsSuccessfulResult( true, false, true ) );
        CHECK_FALSE( IsSuccessfulResult( true, true, false ) );
    }

    TEST_CASE( "The smoke result names what the run counted and captured", "[render_smoke][result]" )
    {
        using namespace RenderSmokeTest;

        Options options;
        options._runID = "attempt";
        options._targetPresents = 90u;
        options._backend = Backend::NONE;
        CHECK( FormatResultRecord( options, "success", 91u ) == "run_id=attempt\nstatus=success\nbackend=None\nticks=91\ntarget=90\n"
                                                                "capture=not_applicable\nwindow_capture=not_applicable\n" );

        options._backend = Backend::VULKAN;
        options._windowCapture = true;
        CHECK( FormatResultRecord( options, "success", 91u ) == "run_id=attempt\nstatus=success\nbackend=Vulkan\npresents=91\ntarget=90\n"
                                                                "capture=scene.png\nwindow_capture=editor.png\n" );

        options._backend = Backend::OPENGL;
        options._windowCapture = false;
        CHECK( FormatResultRecord( options, "user_closed", 3u ) == "run_id=attempt\nstatus=user_closed\nbackend=OpenGL\npresents=3\ntarget=90\n"
                                                                   "capture=scene.png\nwindow_capture=not_requested\n" );
    }

    TEST_CASE( "A confirmed quit before the target is a user stop only after a clean shutdown", "[render_smoke][result]" )
    {
        using RenderSmokeTest::ClassifyResult;
        using RenderSmokeTest::RunOutcome;
        CHECK( ClassifyResult( true, true, false, true ) == RunOutcome::USER_CLOSED );
        CHECK( ClassifyResult( true, true, true, true ) == RunOutcome::SUCCESS );
        CHECK( ClassifyResult( true, true, true, false ) == RunOutcome::SUCCESS );
        CHECK( ClassifyResult( true, true, false, false ) == RunOutcome::FAILED );
        CHECK( ClassifyResult( false, true, false, true ) == RunOutcome::FAILED );
        CHECK( ClassifyResult( true, false, false, true ) == RunOutcome::FAILED );
    }

    TEST_CASE( "Smoke accessors stay disabled until a run is configured", "[render_smoke][runtime]" )
    {
        // Ordinary runs and unit tests never call Configure(), so every per-frame hook guard must read as off.
        CHECK_FALSE( RenderSmokeTest::Enabled() );
        CHECK_FALSE( RenderSmokeTest::PausedEditorRequested() );
        CHECK_FALSE( RenderSmokeTest::WindowCaptureRequested() );
        CHECK_FALSE( RenderSmokeTest::RenderDocCaptureRequested() );
        CHECK_FALSE( RenderSmokeTest::PipelineTraceRequested() );
        CHECK_FALSE( RenderSmokeTest::PerfModeRequested() );
        CHECK_FALSE( RenderSmokeTest::GPUScopeTimingsRequested() );
        CHECK_FALSE( RenderSmokeTest::SerialViewRecordingRequested() );
        CHECK_FALSE( RenderSmokeTest::BindingCacheDisabledRequested() );
        CHECK_FALSE( RenderSmokeTest::FixedCaptureStepRequested() );
        CHECK_FALSE( RenderSmokeTest::MusicRequested() );
        CHECK( RenderSmokeTest::RequestedMSAASamples() == RenderSmokeTest::MSAA_SAMPLES_FROM_CONFIG );
        CHECK( RenderSmokeTest::RequestedParallaxQuality() == RenderSmokeTest::PARALLAX_QUALITY_FROM_CONFIG );
        CHECK( RenderSmokeTest::RequestedLogicalCores() == 0u );
        CHECK_FALSE( RenderSmokeTest::MidFrameAllocsActive() );
        CHECK_FALSE( RenderSmokeTest::MidFrameAllocsGateRequested() );
        CHECK_FALSE( RenderSmokeTest::InMidFrameAllocMeasurementWindow( Config::AllocationTracking::SMOKE_WARMUP_PRESENTS ) );
        CHECK_FALSE( RenderSmokeTest::ReadyToStop() );

        RenderSmokeTest::BeginFrame();
        RenderSmokeTest::MarkSceneFrame( 0u );
        RenderSmokeTest::RecordPresent( true, true, false );
        CHECK_FALSE( RenderSmokeTest::TryBeginCapture() );
        CHECK( RenderSmokeTest::PresentCount() == 0u );
    }

    TEST_CASE( "Smoke options validate mid-frame allocation modes and incompatible flags", "[render_smoke][options][mid_frame_alloc]" )
    {
        using namespace RenderSmokeTest;

        Options options{};
        std::string error;

        const std::array withoutBackend{ std::string_view{ "--smokeMidFrameAllocs=report" } };
        CHECK( ParseOptions( withoutBackend, options, error ) == ParseResult::ERROR );

        const std::array bareFlag{ std::string_view{ "--vulkanSmokeTest" },
                                   std::string_view{ "--smokeOutput=C:\\smoke" },
                                   std::string_view{ "--smokeRun=alloc-01" },
                                   std::string_view{ "--smokeFrames=90" },
                                   std::string_view{ "--smokeMidFrameAllocs" } };
        CHECK( ParseOptions( bareFlag, options, error ) == ParseResult::ERROR );

        const std::array unknownValue{ std::string_view{ "--vulkanSmokeTest" },
                                       std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=alloc-01" },
                                       std::string_view{ "--smokeFrames=90" },
                                       std::string_view{ "--smokeMidFrameAllocs=strict" } };
        CHECK( ParseOptions( unknownValue, options, error ) == ParseResult::ERROR );

        const std::array duplicateFlag{ std::string_view{ "--vulkanSmokeTest" },
                                        std::string_view{ "--smokeOutput=C:\\smoke" },
                                        std::string_view{ "--smokeRun=alloc-01" },
                                        std::string_view{ "--smokeFrames=90" },
                                        std::string_view{ "--smokeMidFrameAllocs=report" },
                                        std::string_view{ "--smokeMidFrameAllocs=report" } };
        CHECK( ParseOptions( duplicateFlag, options, error ) == ParseResult::ERROR );

#if DVD_ALLOCATION_TRACKING
        const std::array reportValid{ std::string_view{ "--vulkanSmokeTest" },
                                      std::string_view{ "--smokeOutput=C:\\smoke" },
                                      std::string_view{ "--smokeRun=alloc-01" },
                                      std::string_view{ "--smokeFrames=90" },
                                      std::string_view{ "--smokeMidFrameAllocs=report" } };
        REQUIRE( ParseOptions( reportValid, options, error ) == ParseResult::ENABLED );
        CHECK( options._midFrameAllocs == MidFrameAllocMode::REPORT );

        const std::array reportWithVariants{ std::string_view{ "--vulkanSmokeTest" },
                                             std::string_view{ "--smokeOutput=C:\\smoke" },
                                             std::string_view{ "--smokeRun=alloc-01" },
                                             std::string_view{ "--smokeFrames=90" },
                                             std::string_view{ "--smokePerfMode" },
                                             std::string_view{ "--smokeEditorPaused" },
                                             std::string_view{ "--smokeSerialViewRecording" },
                                             std::string_view{ "--smokeMidFrameAllocs=report" } };
        REQUIRE( ParseOptions( reportWithVariants, options, error ) == ParseResult::ENABLED );
        CHECK( options._midFrameAllocs == MidFrameAllocMode::REPORT );
        CHECK( options._perfMode );
        CHECK( options._pausedEditor );
        CHECK( options._serialViewRecording );

        const std::string warmupExactArg = "--smokeFrames=" + std::to_string( Config::AllocationTracking::SMOKE_WARMUP_PRESENTS );
        const std::array tooFewFrames{ std::string_view{ "--vulkanSmokeTest" },
                                       std::string_view{ "--smokeOutput=C:\\smoke" },
                                       std::string_view{ "--smokeRun=alloc-01" },
                                       std::string_view{ warmupExactArg },
                                       std::string_view{ "--smokeMidFrameAllocs=report" } };
        CHECK( ParseOptions( tooFewFrames, options, error ) == ParseResult::ERROR );

        if ( Memory::HasGlobalNewObserver() )
        {
            const std::array gateWithAllowedTools{ std::string_view{ "--vulkanSmokeTest" },
                                                   std::string_view{ "--smokeOutput=C:\\smoke" },
                                                   std::string_view{ "--smokeRun=alloc-02" },
                                                   std::string_view{ "--smokeFrames=90" },
                                                   std::string_view{ "--smokeDebugger" },
                                                   std::string_view{ "--smokeWindowCapture" },
                                                   std::string_view{ "--smokeMidFrameAllocs=gate" } };
            REQUIRE( ParseOptions( gateWithAllowedTools, options, error ) == ParseResult::ENABLED );
            CHECK( options._midFrameAllocs == MidFrameAllocMode::GATE );
            CHECK( options._debugger );
            CHECK( options._windowCapture );
        }

        for ( const std::string_view forbidden : { "--smokePipelineTrace",
                                                   "--smokePerfMode",
                                                   "--smokeEditorPaused",
                                                   "--smokeMaterialView=ALBEDO",
                                                   "--smokeSerialViewRecording" } )
        {
            const std::array badGate{ std::string_view{ "--vulkanSmokeTest" },
                                      std::string_view{ "--smokeOutput=C:\\smoke" },
                                      std::string_view{ "--smokeRun=alloc-03" },
                                      std::string_view{ "--smokeFrames=90" },
                                      forbidden,
                                      std::string_view{ "--smokeMidFrameAllocs=gate" } };
            CHECK( ParseOptions( badGate, options, error ) == ParseResult::ERROR );
        }

        const std::array gateWithRenderDoc{ std::string_view{ "--vulkanSmokeTest" },
                                            std::string_view{ "--smokeOutput=C:\\smoke" },
                                            std::string_view{ "--smokeRun=alloc-04" },
                                            std::string_view{ "--smokeFrames=90" },
                                            std::string_view{ "--smokeSupervisorGate" },
                                            std::string_view{ "--smokeRenderDocCapture" },
                                            std::string_view{ "--smokeMidFrameAllocs=gate" } };
        CHECK( ParseOptions( gateWithRenderDoc, options, error ) == ParseResult::ERROR );
#else
        const std::array nonInstrumented{ std::string_view{ "--vulkanSmokeTest" },
                                          std::string_view{ "--smokeOutput=C:\\smoke" },
                                          std::string_view{ "--smokeRun=alloc-01" },
                                          std::string_view{ "--smokeFrames=90" },
                                          std::string_view{ "--smokeMidFrameAllocs=report" } };
        CHECK( ParseOptions( nonInstrumented, options, error ) == ParseResult::ERROR );
#endif
    }

    TEST_CASE( "MidFrameAllocReducer enforces coverage precedence, budget rules, Optick capture, and schema uniqueness",
               "[render_smoke][mid_frame_alloc]" )
    {
        using namespace RenderSmokeTest;

        auto makeCleanSnapshot = []( const U32 epoch, const U8 fixedSteps = 1u ) noexcept
        {
            Memory::FrameAllocationSnapshot snap{};
            snap._epoch = epoch;
            snap._valid = true;
            snap._failureFlags = Memory::COVERAGE_OK;
            snap._presentSegments = 1u;
            snap._fixedSteps = fixedSteps;
            return snap;
        };

        SECTION( "Gate passes on complete zero-alloc evidence even with external diagnostics" )
        {
            MidFrameAllocReducer reducer{};
            reducer.reset( MidFrameAllocMode::GATE, 60u, 63u );
            reducer.markWindowStart( false, 5u );

            for ( U32 p = 60u; p < 63u; ++p )
            {
                Memory::FrameAllocationSnapshot snap = makeCleanSnapshot( p - 59u );
                snap._external[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._count = 3u;
                snap._external[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._bytes = 256u;
                reducer.recordSample( snap, p, p + 1u, false, 5u );
            }

            const MidFrameAllocSummary summary = reducer.finalize( true, false, 5u, true );
            CHECK( summary._coverageOk );
            CHECK( summary._budgetOk );
            CHECK( std::string_view{ summary._allocOutcome } == "gate_pass" );
            CHECK( std::string_view{ summary._failureReason } == "none" );
            CHECK( summary._measuredFrames == 3u );
            CHECK( summary._measuredPresents == 3u );
            CHECK( summary._fixedStepsTotal == 3u );
            CHECK( summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._count == 9u );
            CHECK( summary._externalTotals[to_base( Memory::ExternalAllocationOrigin::IMGUI )]._bytes == 768u );
        }

        SECTION( "Phase totals aggregate tagged requests and account for unknown tags and overflow" )
        {
            constexpr U16 recording = to_base( Memory::AllocationPhase::RENDER_RECORDING );
            constexpr U16 unattributed = to_base( Memory::AllocationPhase::UNATTRIBUTED );
            MidFrameAllocReducer reducer{};
            reducer.reset( MidFrameAllocMode::REPORT, 60u, 62u );
            reducer.markWindowStart( false, 1u );

            auto first = makeCleanSnapshot( 1u );
            first._tagBuckets[0] = { recording, 2u, 96u };
            first._tagBuckets[1] = { U16_MAX, 3u, 64u };
            first._tagOverflow = { 1u, 32u, 32u };
            auto second = makeCleanSnapshot( 2u );
            second._tagBuckets[0] = { unattributed, 1u, 16u };
            second._tagBuckets[1] = { recording, 1u, 24u };
            reducer.recordSample( first, 60u, 61u, false, 1u );
            reducer.recordSample( second, 61u, 62u, false, 1u );

            const auto summary = reducer.finalize( true, false, 1u, true );
            REQUIRE( summary._coverageOk );
            CHECK( summary._phaseTotals[recording]._count == 3u );
            CHECK( summary._phaseTotals[recording]._bytes == 120u );
            CHECK( summary._phaseTotals[unattributed]._count == 5u );
            CHECK( summary._phaseTotals[unattributed]._bytes == 112u );

            Options options{};
            options._midFrameAllocs = MidFrameAllocMode::REPORT;
            CHECK( FormatMidFrameAllocRecord( options, summary, false ).find( " tag_render_recording_count=3 " ) != std::string::npos );
            CHECK( FormatMidFrameAllocRecord( options, summary, true ).find( "\ntag_unattributed_bytes=112\n" ) != std::string::npos );

            reducer.reset( MidFrameAllocMode::REPORT, 60u, 61u );
            CHECK( reducer.finalize( true, false, 1u, true )._phaseTotals[recording]._count == 0u );
        }

        SECTION( "Disallowed and allowed allocations pass Report but fail Gate with budget outcome" )
        {
            Memory::FrameAllocationSnapshot dirty = makeCleanSnapshot( 2u );
            dirty._disallowed._count = 2u;
            dirty._disallowed._bytes = 128u;
            dirty._disallowed._peakRequest = 96u;
            dirty._originCounts[to_base( Memory::AllocationOrigin::GLOBAL_NEW )] = 2u;

            Memory::FrameAllocationSnapshot allowedOnly = makeCleanSnapshot( 1u );
            allowedOnly._allowed[1u]._count = 1u;
            allowedOnly._allowed[1u]._bytes = 64u;
            allowedOnly._allowed[1u]._peakRequest = 64u;

            for ( const MidFrameAllocMode mode : { MidFrameAllocMode::REPORT, MidFrameAllocMode::GATE } )
            {
                MidFrameAllocReducer reducer{};
                reducer.reset( mode, 60u, 62u );
                reducer.markWindowStart( false, 1u );
                reducer.recordSample( allowedOnly, 60u, 61u, false, 1u );
                reducer.recordSample( dirty, 61u, 62u, false, 1u );

                const MidFrameAllocSummary summary = reducer.finalize( true, false, 1u, true );
                CHECK( summary._coverageOk );
                CHECK_FALSE( summary._budgetOk );
                CHECK( summary._disallowedCountTotal == 2u );
                CHECK( summary._disallowedBytesTotal == 128u );
                CHECK( summary._disallowedPeakRequestMax == 96u );
                CHECK( summary._allowedCountTotal == 1u );
                CHECK( summary._allowedBytesTotal == 64u );
                CHECK( summary._firstOffendingEpoch == 1u );
                CHECK( summary._firstOffendingPresent == 61u );
                if ( mode == MidFrameAllocMode::REPORT )
                {
                    CHECK( std::string_view{ summary._allocOutcome } == "report_ok" );
                }
                else
                {
                    CHECK( std::string_view{ summary._allocOutcome } == "mid_frame_alloc_budget" );
                }
            }
        }

        SECTION( "Coverage failure takes precedence over budget failure" )
        {
            MidFrameAllocReducer reducer{};
            reducer.reset( MidFrameAllocMode::GATE, 60u, 62u );
            reducer.markWindowStart( false, 1u );

            Memory::FrameAllocationSnapshot bad = makeCleanSnapshot( 1u );
            bad._valid = false;
            bad._failureFlags = Memory::COVERAGE_OUTSTANDING_AT_SUSPEND;
            bad._disallowed._count = 5u;
            bad._disallowed._bytes = 512u;
            reducer.recordSample( bad, 60u, 61u, false, 1u );
            reducer.recordSample( makeCleanSnapshot( 2u ), 61u, 62u, false, 1u );

            const MidFrameAllocSummary summary = reducer.finalize( true, false, 1u, true );
            CHECK_FALSE( summary._coverageOk );
            CHECK_FALSE( summary._budgetOk );
            CHECK( std::string_view{ summary._allocOutcome } == "mid_frame_alloc_coverage" );
            CHECK( std::string_view{ summary._failureReason } == "outstanding_at_suspend" );
        }

        SECTION( "Minimized unarmed frames do not fail coverage, while unarmed presents and failed starts do" )
        {
            MidFrameAllocReducer okMin{};
            okMin.reset( MidFrameAllocMode::GATE, 60u, 61u );
            okMin.markWindowStart( false, 0u );
            okMin.recordUnarmedLoop( 60u, 60u, true, true, false, 0u );
            okMin.recordSample( makeCleanSnapshot( 1u ), 60u, 61u, false, 0u );
            const MidFrameAllocSummary minSummary = okMin.finalize( true, false, 0u, true );
            CHECK( minSummary._coverageOk );
            CHECK( minSummary._minimizedFrames == 1u );
            CHECK( minSummary._measuredFrames == 1u );
            CHECK( minSummary._measuredPresents == 1u );

            MidFrameAllocReducer unarmedPresent{};
            unarmedPresent.reset( MidFrameAllocMode::GATE, 60u, 61u );
            unarmedPresent.markWindowStart( false, 0u );
            unarmedPresent.recordUnarmedLoop( 60u, 61u, true, false, false, 0u );
            const MidFrameAllocSummary upSummary = unarmedPresent.finalize( true, false, 0u, true );
            CHECK_FALSE( upSummary._coverageOk );
            CHECK( std::string_view{ upSummary._failureReason } == "unarmed_present" );

            MidFrameAllocReducer failedStart{};
            failedStart.reset( MidFrameAllocMode::REPORT, 60u, 61u );
            failedStart.markWindowStart( false, 0u );
            failedStart.recordUnarmedLoop( 60u, 60u, false, false, false, 0u );
            failedStart.recordSample( makeCleanSnapshot( 1u ), 60u, 61u, false, 0u );
            const MidFrameAllocSummary fsSummary = failedStart.finalize( true, false, 0u, true );
            CHECK_FALSE( fsSummary._coverageOk );
            CHECK( std::string_view{ fsSummary._failureReason } == "frame_started_failed" );
        }

        SECTION( "Present gaps, missing presents, zero fixed steps, missing observer, and overflow fail coverage" )
        {
            MidFrameAllocReducer gap{};
            gap.reset( MidFrameAllocMode::GATE, 60u, 63u );
            gap.recordSample( makeCleanSnapshot( 1u ), 60u, 61u, false, 0u );
            gap.recordSample( makeCleanSnapshot( 2u ), 62u, 63u, false, 0u );
            CHECK( std::string_view{ gap.finalize( true, false, 0u, true )._failureReason } == "present_gap" );

            MidFrameAllocReducer incomplete{};
            incomplete.reset( MidFrameAllocMode::GATE, 60u, 62u );
            incomplete.recordSample( makeCleanSnapshot( 1u ), 60u, 61u, false, 0u );
            CHECK( std::string_view{ incomplete.finalize( true, false, 0u, true )._failureReason } == "incomplete_presents" );

            MidFrameAllocReducer zeroFixed{};
            zeroFixed.reset( MidFrameAllocMode::GATE, 60u, 61u );
            zeroFixed.recordSample( makeCleanSnapshot( 1u, 0u ), 60u, 61u, false, 0u );
            CHECK( std::string_view{ zeroFixed.finalize( true, false, 0u, true )._failureReason } == "zero_fixed_steps" );

            MidFrameAllocReducer noGlobalObs{};
            noGlobalObs.reset( MidFrameAllocMode::GATE, 60u, 61u );
            noGlobalObs.recordSample( makeCleanSnapshot( 1u ), 60u, 61u, false, 0u );
            CHECK( std::string_view{ noGlobalObs.finalize( true, false, 0u, false )._failureReason } == "missing_global_observer" );

            MidFrameAllocReducer overflow{};
            overflow.reset( MidFrameAllocMode::REPORT, 60u, 62u );
            Memory::FrameAllocationSnapshot huge = makeCleanSnapshot( 1u );
            huge._disallowed._bytes = std::numeric_limits<U64>::max() - 8u;
            Memory::FrameAllocationSnapshot more = makeCleanSnapshot( 2u );
            more._disallowed._bytes = 16u;
            overflow.recordSample( huge, 60u, 61u, false, 0u );
            overflow.recordSample( more, 61u, 62u, false, 0u );
            const MidFrameAllocSummary ovSummary = overflow.finalize( true, false, 0u, true );
            CHECK_FALSE( ovSummary._coverageOk );
            CHECK( std::string_view{ ovSummary._failureReason } == "reducer_overflow" );
        }

        SECTION( "Transient Optick capture fails Gate coverage and is echoed in Report" )
        {
            MidFrameAllocReducer gateOptick{};
            gateOptick.reset( MidFrameAllocMode::GATE, 60u, 61u );
            gateOptick.markWindowStart( false, 10u );
            // Capture started and stopped inside the frame so captureActive is false again, but generation bumped.
            gateOptick.recordSample( makeCleanSnapshot( 1u ), 60u, 61u, false, 11u );
            const MidFrameAllocSummary gateSummary = gateOptick.finalize( true, false, 11u, true );
            CHECK_FALSE( gateSummary._coverageOk );
            CHECK( gateSummary._optickCaptureDetected );
            CHECK( std::string_view{ gateSummary._failureReason } == "optick_capture_active" );
            CHECK( std::string_view{ gateSummary._allocOutcome } == "mid_frame_alloc_coverage" );

            MidFrameAllocReducer reportOptick{};
            reportOptick.reset( MidFrameAllocMode::REPORT, 60u, 61u );
            reportOptick.markWindowStart( false, 10u );
            reportOptick.recordSample( makeCleanSnapshot( 1u ), 60u, 61u, false, 11u );
            const MidFrameAllocSummary reportSummary = reportOptick.finalize( true, false, 11u, true );
            CHECK( reportSummary._coverageOk );
            CHECK( reportSummary._optickCaptureDetected );
            CHECK( std::string_view{ reportSummary._allocOutcome } == "report_ok" );
        }

        SECTION( "FormatMidFrameAllocRecord produces unique lowercase keys in both event and result formats" )
        {
            Options opts{};
            opts._runID = "attempt-01";
            opts._targetPresents = 61u;
            opts._midFrameAllocs = MidFrameAllocMode::REPORT;
            opts._perfMode = true;

            MidFrameAllocReducer reducer{};
            reducer.reset( MidFrameAllocMode::REPORT, 60u, 61u );
            Memory::FrameAllocationSnapshot snap = makeCleanSnapshot( 1u );
            snap._allowed[1u]._count = 2u;
            snap._allowed[1u]._bytes = 64u;
            reducer.recordSample( snap, 60u, 61u, false, 0u );
            const MidFrameAllocSummary summary = reducer.finalize( true, false, 0u, true );

            const std::string eventLine = FormatMidFrameAllocRecord( opts, summary, false );
            REQUIRE( eventLine.starts_with( "MID_FRAME_ALLOC " ) );

            std::vector<std::string> eventKeys;
            size_t pos = std::string_view{ "MID_FRAME_ALLOC " }.size();
            while ( pos < eventLine.size() )
            {
                const size_t nextSpace = eventLine.find( ' ', pos );
                const std::string token = eventLine.substr( pos, nextSpace == std::string::npos ? std::string::npos : nextSpace - pos );
                const size_t eq = token.find( '=' );
                REQUIRE( eq != std::string::npos );
                const std::string key = token.substr( 0u, eq );
                REQUIRE_FALSE( key.empty() );
                for ( const char ch : key )
                {
                    CHECK( ( ( ch >= 'a' && ch <= 'z' ) || ( ch >= '0' && ch <= '9' ) || ch == '_' ) );
                }
                CHECK( std::find( eventKeys.begin(), eventKeys.end(), key ) == eventKeys.end() );
                eventKeys.push_back( key );
                if ( nextSpace == std::string::npos )
                {
                    break;
                }
                pos = nextSpace + 1u;
            }
            CHECK( std::find( eventKeys.begin(), eventKeys.end(), "version" ) != eventKeys.end() );
            CHECK( std::find( eventKeys.begin(), eventKeys.end(), "alloc_outcome" ) != eventKeys.end() );
            CHECK( std::find( eventKeys.begin(), eventKeys.end(), "perf_mode" ) != eventKeys.end() );

            const std::string resultLines = FormatMidFrameAllocRecord( opts, summary, true );
            std::vector<std::string> resultKeys{ "run_id", "status", "backend", "presents", "target", "capture", "window_capture" };
            pos = 0u;
            while ( pos < resultLines.size() )
            {
                const size_t nl = resultLines.find( '\n', pos );
                REQUIRE( nl != std::string::npos );
                const std::string line = resultLines.substr( pos, nl - pos );
                const size_t eq = line.find( '=' );
                REQUIRE( eq != std::string::npos );
                const std::string key = line.substr( 0u, eq );
                CHECK( std::find( resultKeys.begin(), resultKeys.end(), key ) == resultKeys.end() );
                resultKeys.push_back( key );
                pos = nl + 1u;
            }
        }
    }

    TEST_CASE( "Smoke runs pin render API validation features and allow per-run overrides", "[render_smoke][options]" )
    {
        using namespace RenderSmokeTest;

        Options options;
        std::string error;
        constexpr std::string_view output{ "--smokeOutput=C:\\smoke" };
        constexpr std::string_view runID{ "--smokeRun=attempt-01" };
        constexpr std::string_view gpu{ "--smokeExpectedGPU=00000000030000000000000000000000" };

        const std::array vulkanDefaults{ std::string_view{ "--vulkanSmokeTest" }, output, runID };
        REQUIRE( ParseOptions( vulkanDefaults, options, error ) == ParseResult::ENABLED );
        CHECK( options._apiBestPractices );
        CHECK( options._apiSyncValidation );
        CHECK_FALSE( options._apiSyncDebugOutput );

        const std::array openGLDefaults{ std::string_view{ "--openGLSmokeTest" }, output, runID, gpu };
        REQUIRE( ParseOptions( openGLDefaults, options, error ) == ParseResult::ENABLED );
        CHECK( options._apiBestPractices );
        CHECK_FALSE( options._apiSyncValidation );
        CHECK_FALSE( options._apiSyncDebugOutput );

        const std::array vulkanCore{ std::string_view{ "--vulkanSmokeTest" }, output, runID,
                                     std::string_view{ "--smokeBestPractices=off" },
                                     std::string_view{ "--smokeSyncValidation=off" } };
        REQUIRE( ParseOptions( vulkanCore, options, error ) == ParseResult::ENABLED );
        CHECK_FALSE( options._apiBestPractices );
        CHECK_FALSE( options._apiSyncValidation );

        const std::array openGLSync{ std::string_view{ "--openGLSmokeTest" }, output, runID, gpu,
                                     std::string_view{ "--smokeBestPractices=off" },
                                     std::string_view{ "--smokeSyncDebugOutput=on" } };
        REQUIRE( ParseOptions( openGLSync, options, error ) == ParseResult::ENABLED );
        CHECK_FALSE( options._apiBestPractices );
        CHECK( options._apiSyncDebugOutput );

        const std::array perfDefaults{ std::string_view{ "--vulkanSmokeTest" }, output, runID, std::string_view{ "--smokePerfMode" } };
        REQUIRE( ParseOptions( perfDefaults, options, error ) == ParseResult::ENABLED );
        CHECK_FALSE( options._apiBestPractices );
        CHECK_FALSE( options._apiSyncValidation );
        CHECK_FALSE( options._apiSyncDebugOutput );

        for ( const std::string_view toggle : { std::string_view{ "--smokeBestPractices=on" }, std::string_view{ "--smokeSyncValidation=off" } } )
        {
            CAPTURE( toggle );
            const std::array withPerf{ std::string_view{ "--vulkanSmokeTest" }, output, runID, std::string_view{ "--smokePerfMode" }, toggle };
            CHECK( ParseOptions( withPerf, options, error ) == ParseResult::ERROR );
            const std::array duplicate{ std::string_view{ "--vulkanSmokeTest" }, output, runID, toggle, toggle };
            CHECK( ParseOptions( duplicate, options, error ) == ParseResult::ERROR );
            const std::array withoutMode{ toggle };
            CHECK( ParseOptions( withoutMode, options, error ) == ParseResult::ERROR );
        }

        for ( const std::string_view bad : { std::string_view{ "--smokeBestPractices=" }, std::string_view{ "--smokeBestPractices=true" },
                                             std::string_view{ "--smokeSyncValidation=On" }, std::string_view{ "--smokeSyncValidation=1" } } )
        {
            CAPTURE( bad );
            const std::array badValue{ std::string_view{ "--vulkanSmokeTest" }, output, runID, bad };
            CHECK( ParseOptions( badValue, options, error ) == ParseResult::ERROR );
        }

        const std::array syncValidationOnOpenGL{ std::string_view{ "--openGLSmokeTest" }, output, runID, gpu,
                                                 std::string_view{ "--smokeSyncValidation=on" } };
        CHECK( ParseOptions( syncValidationOnOpenGL, options, error ) == ParseResult::ERROR );
        const std::array syncDebugOutputOnVulkan{ std::string_view{ "--vulkanSmokeTest" }, output, runID,
                                                  std::string_view{ "--smokeSyncDebugOutput=on" } };
        CHECK( ParseOptions( syncDebugOutputOnVulkan, options, error ) == ParseResult::ERROR );
        const std::array openGLSyncWithPerf{ std::string_view{ "--openGLSmokeTest" }, output, runID, gpu,
                                             std::string_view{ "--smokePerfMode" },
                                             std::string_view{ "--smokeSyncDebugOutput=off" } };
        CHECK( ParseOptions( openGLSyncWithPerf, options, error ) == ParseResult::ERROR );
    }
}
