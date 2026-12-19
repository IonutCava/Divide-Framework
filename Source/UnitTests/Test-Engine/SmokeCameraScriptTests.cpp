// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Headers/SmokeCameraScript.h"
#include "Rendering/Camera/Headers/CameraTrack.h"

namespace Divide
{
    namespace
    {
        using namespace RenderSmokeTest;

        [[nodiscard]] ParseResult ParseWith( const std::initializer_list<std::string_view> extra, Options& options, std::string& error )
        {
            std::vector<std::string_view> arguments{ "--frameworkSmokeTest=Vulkan", "--smokeOutput=C:\\smoke", "--smokeRun=attempt-01" };
            arguments.insert( arguments.end(), extra.begin(), extra.end() );
            return ParseOptions( arguments, options, error );
        }

        [[nodiscard]] bool Near( const F32 lhs, const F32 rhs, const F32 tolerance = 1e-3f )
        {
            return std::abs( lhs - rhs ) <= tolerance;
        }

        [[nodiscard]] bool NearVec( const float3& lhs, const float3& rhs, const F32 tolerance = 1e-3f )
        {
            return Near( lhs.x, rhs.x, tolerance ) && Near( lhs.y, rhs.y, tolerance ) && Near( lhs.z, rhs.z, tolerance );
        }

        [[nodiscard]] CameraPose EvaluateAt( const CameraTrack& track, const F32 time, const CameraPose& start )
        {
            CameraPose pose = start;
            track.evaluate( time, {}, pose );
            return pose;
        }
    }

    TEST_CASE( "Smoke camera options are opt-in and leave ordinary runs unchanged", "[render_smoke][camera_script]" )
    {
        Options options{};
        std::string error;
        REQUIRE( ParseWith( {}, options, error ) == ParseResult::ENABLED );
        CHECK( options._cameraScript.empty() );
        CHECK( options._cameraStepUS == Config::SmokeCapture::DEFAULT_CAMERA_STEP_US );
        CHECK_FALSE( options._freezeSimulation );
        CHECK_FALSE( options._fixedCaptureStep );
        CHECK( options._frameCapture._every == 0u );

        REQUIRE( ParseWith( { "--smokeCameraScript=orbit", "--smokeCameraStepUS=33333", "--smokeFreezeSimulation" }, options, error ) == ParseResult::ENABLED );
        CHECK( options._cameraScript == "orbit" );
        CHECK( options._cameraStepUS == 33333u );
        CHECK( options._freezeSimulation );

        REQUIRE( ParseWith( { "--smokeCameraScript=C:\\tracks\\shimmer.camtrack" }, options, error ) == ParseResult::ENABLED );
        CHECK( options._cameraScript == "C:\\tracks\\shimmer.camtrack" );

        CHECK( ParseWith( { "--smokeCameraScript=orbit.luau" }, options, error ) == ParseResult::ERROR );
        CHECK( error.find( "Luau" ) != std::string::npos );
        CHECK( ParseWith( { "--smokeCameraScript=spiral" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeCameraScript=" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeCameraScript=orbit", "--smokeCameraScript=orbit" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeCameraStepUS=16667" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeCameraScript=orbit", "--smokeCameraStepUS=0" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeCameraScript=orbit", "--smokeCameraStepUS=1000001" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFreezeSimulation", "--smokeFreezeSimulation" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=300", "--smokeCameraScript=orbit", "--smokeMidFrameAllocs=gate" }, options, error ) == ParseResult::ERROR );

        const std::array withoutMode{ std::string_view{ "--smokeCameraScript=orbit" } };
        CHECK( ParseOptions( withoutMode, options, error ) == ParseResult::ERROR );
    }

    TEST_CASE( "Smoke frame capture options select a bounded set of presents", "[render_smoke][camera_script]" )
    {
        Options options{};
        std::string error;
        REQUIRE( ParseWith( { "--smokeFrames=600", "--smokeCaptureEvery=10" }, options, error ) == ParseResult::ENABLED );
        CHECK( options._frameCapture._every == 10u );
        CHECK( options._frameCapture._first == 1u );
        CHECK( options._frameCapture._last == 600u );

        REQUIRE( ParseWith( { "--smokeFrames=600", "--smokeCaptureRange=100-150" }, options, error ) == ParseResult::ENABLED );
        CHECK( options._frameCapture._every == 1u );
        CHECK( options._frameCapture._first == 100u );
        CHECK( options._frameCapture._last == 150u );

        REQUIRE( ParseWith( { "--smokeFrames=600", "--smokeCaptureRange=100-150", "--smokeCaptureEvery=5" }, options, error ) == ParseResult::ENABLED );
        CHECK( FrameCaptureCount( options._frameCapture ) == 11u );

        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureRange=150-100" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureRange=100" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureRange=0-10" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureRange=1-601" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureEvery=0" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureEvery=700" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureEvery=1", "--smokeCaptureEvery=1" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=2000", "--smokeCaptureEvery=1" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=2000", "--smokeCaptureEvery=2" }, options, error ) == ParseResult::ENABLED );
        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureEvery=10", "--smokePerfMode" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFrames=600", "--smokeCaptureEvery=10", "--smokeMidFrameAllocs=report" }, options, error ) == ParseResult::ERROR );

        const std::array openGL{ std::string_view{ "--frameworkSmokeTest=OpenGL" },
                                 std::string_view{ "--smokeOutput=C:\\smoke" },
                                 std::string_view{ "--smokeRun=attempt-01" },
                                 std::string_view{ "--smokeExpectedGPU=00000000030000000000000000000000" },
                                 std::string_view{ "--smokeCaptureEvery=10" } };
        CHECK( ParseOptions( openGL, options, error ) == ParseResult::ERROR );
    }

    TEST_CASE( "Fixed capture owns the camera step and requires an unpaused frame capture", "[render_smoke][camera_script]" )
    {
        Options options{};
        std::string error;
        constexpr std::string_view fixed = "--smokeFixedCaptureStep";
        constexpr std::string_view capture = "--smokeCaptureRange=2-5";
        constexpr std::string_view camera = "--smokeCameraScript=orbit";
        REQUIRE( ParseWith( { capture, camera }, options, error ) == ParseResult::ENABLED );
        CHECK_FALSE( options._fixedCaptureStep );
        CHECK( options._cameraStepUS == Config::SmokeCapture::DEFAULT_CAMERA_STEP_US );
        REQUIRE( ParseWith( { fixed, capture, camera }, options, error ) == ParseResult::ENABLED );
        CHECK( options._fixedCaptureStep );
        CHECK( options._cameraStepUS == FIXED_UPDATE_RATE_US );
        REQUIRE( ParseWith( { "--smokeCaptureEvery=3", fixed }, options, error ) == ParseResult::ENABLED );
        CHECK( options._fixedCaptureStep );
        CHECK( ParseWith( { fixed }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { fixed, capture, fixed }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeFixedCaptureStep=16667", capture }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { fixed, camera, "--smokeCameraStepUS=16667", capture }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { fixed, capture, "--smokeFreezeSimulation" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { "--smokeEditorPaused", capture, fixed }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { fixed, capture, "--smokeResetSimulationAt=5", "--smokeFrames=10" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { fixed, capture, "--smokePerfMode" }, options, error ) == ParseResult::ERROR );
        CHECK( ParseWith( { fixed, capture, "--smokeMidFrameAllocs=report" }, options, error ) == ParseResult::ERROR );
        const std::array withoutMode{ fixed };
        CHECK( ParseOptions( withoutMode, options, error ) == ParseResult::ERROR );
    }

    TEST_CASE( "Fixed capture advances once per counted present despite hitches and retries", "[render_smoke][camera_script]" )
    {
        LoopTimingData timing{};
        timing.update( MAX_FRAME_TIME_US, FIXED_UPDATE_RATE_US );
        timing.freezeGameTime( false );
        UpdateCaptureTiming( timing, MAX_FRAME_TIME_US + 1u, 0u );
        CHECK( timing.gameCurrentTimeUS() == 0u );
        CHECK( timing.accumulator() == 0u );

        UpdateCaptureTiming( timing, 4u * MAX_FRAME_TIME_US, 1u );
        CHECK( timing.appTimeDeltaUS() == MAX_FRAME_TIME_US );
        CHECK( timing.appCurrentTimeUS() == 4u * MAX_FRAME_TIME_US );
        CHECK( timing.gameTimeDeltaUS() == FIXED_UPDATE_RATE_US );
        CHECK( timing.accumulator() == FIXED_UPDATE_RATE_US );
        CHECK( timing.gameCurrentTimeUS() == CameraScriptTimeUS( 1u, FIXED_UPDATE_RATE_US ) );

        UpdateCaptureTiming( timing, 6u * MAX_FRAME_TIME_US, 1u );
        CHECK( timing.gameTimeDeltaUS() == 0u );
        CHECK( timing.accumulator() == 0u );
        CHECK( timing.gameCurrentTimeUS() == FIXED_UPDATE_RATE_US );

        timing.freezeGameTime( true );
        UpdateCaptureTiming( timing, 7u * MAX_FRAME_TIME_US, 2u );
        CHECK( timing.accumulator() == 0u );
        CHECK( timing.gameCurrentTimeUS() == FIXED_UPDATE_RATE_US );
        timing.freezeGameTime( false );
        UpdateCaptureTiming( timing, 7u * MAX_FRAME_TIME_US + 1u, 2u );
        CHECK( timing.appTimeDeltaUS() == 1u );
        CHECK( timing.accumulator() == FIXED_UPDATE_RATE_US );
        CHECK( timing.gameCurrentTimeUS() == CameraScriptTimeUS( 2u, FIXED_UPDATE_RATE_US ) );
    }

    TEST_CASE( "Smoke frame capture and camera timing are fixed per present", "[render_smoke][camera_script]" )
    {
        constexpr FrameCaptureRange range{ ._first = 100u, ._last = 150u, ._every = 5u };
        STATIC_CHECK( !ShouldCaptureFrame( 99u, range ) );
        STATIC_CHECK( ShouldCaptureFrame( 100u, range ) );
        STATIC_CHECK( !ShouldCaptureFrame( 101u, range ) );
        STATIC_CHECK( ShouldCaptureFrame( 150u, range ) );
        STATIC_CHECK( !ShouldCaptureFrame( 155u, range ) );
        STATIC_CHECK( !ShouldCaptureFrame( 100u, FrameCaptureRange{} ) );

        STATIC_CHECK( FrameCaptureCount( range ) == 11u );
        STATIC_CHECK( FrameCaptureCount( { ._first = 1u, ._last = 600u, ._every = 10u } ) == 60u );
        STATIC_CHECK( FrameCaptureCount( { ._first = 3u, ._last = 9u, ._every = 4u } ) == 2u );
        STATIC_CHECK( FrameCaptureCount( { ._first = 5u, ._last = 7u, ._every = 10u } ) == 0u );
        STATIC_CHECK( FrameCaptureCount( { ._first = 1u, ._last = 10u, ._every = 0u } ) == 0u );

        STATIC_CHECK( CameraScriptTimeUS( 0u, 16667u ) == 0u );
        STATIC_CHECK( CameraScriptTimeUS( 1u, 16667u ) == 16667u );
        STATIC_CHECK( CameraScriptTimeUS( 119u, 16667u ) == 1983373u );
        STATIC_CHECK( CameraScriptTimeUS( U32_MAX, std::numeric_limits<U64>::max() ) == std::numeric_limits<U64>::max() );
    }

    TEST_CASE( "Camera track decimals parse portably and reject non-finite or malformed tokens", "[render_smoke][smoke][camera]" )
    {
        const auto parses = []( const std::string_view token, const F32 expected )
        {
            F32 value = -12345.f;
            INFO( token );
            CHECK( ParseDecimal( token, value ) );
            CHECK( Near( value, expected, std::abs( expected ) * 1e-6f ) );
        };
        parses( "0", 0.f );
        parses( "42", 42.f );
        parses( "2.5", 2.5f );
        parses( "0.05", 0.05f );
        parses( ".5", 0.5f );
        parses( "7.", 7.f );
        parses( "-2.5", -2.5f );
        parses( "-0.125", -0.125f );
        parses( "1e1", 10.f );
        parses( "1.5E-3", 0.0015f );
        parses( "2e+2", 200.f );
        parses( "25000.75", 25000.75f );
        parses( "000123.4500", 123.45f );
        parses( "12345678901234567890123", 1.2345678901234568e22f );
        parses( "3.4028235e38", std::numeric_limits<F32>::max() );
        parses( "-3.4028235e38", -std::numeric_limits<F32>::max() );
        parses( "1e-37", 1e-37f );
        parses( "0e-999", 0.f );
        parses( "0." + std::string( 10000u, '0' ) + "1e10001", 1.f );

        const auto rejects = []( const std::string_view token )
        {
            F32 value = 3.f;
            INFO( token );
            CHECK_FALSE( ParseDecimal( token, value ) );
            CHECK( value == 3.f );
        };
        rejects( "" );
        rejects( "-" );
        rejects( "." );
        rejects( "+1" );
        rejects( "1.5x" );
        rejects( "1.2.3" );
        rejects( "1e" );
        rejects( "1e+" );
        rejects( "--1" );
        rejects( " 1" );
        rejects( "0x10" );
        rejects( "nan" );
        rejects( "NaN" );
        rejects( "inf" );
        rejects( "-inf" );
        rejects( "infinity" );
        rejects( "1e39" );
        rejects( "-1e39" );
        rejects( "1e99999" );
        rejects( "3.4028236e38" );
        rejects( "1e-50" );
        rejects( "-1e-50" );
        rejects( "e5" );
        rejects( ".e1" );
    }

    TEST_CASE( "Camera track files parse every item and name the failing line", "[render_smoke][camera_script]" )
    {
        CameraScript script{};
        std::string error;
        constexpr std::string_view text =
            "# comment\r\n"
            "\r\n"
            "camtrack 1\r\n"
            "frame start   # trailing comment\r\n"
            "path CATMULL_ROM\r\n"
            "key 0 start fov 60\r\n"
            "key 1.5\teye 1 2 3 ypr 10 -20 5 ease IN_OUT_SINE\r\n"
            "key 2 spin 720 0 0\r\n"
            "key 2 look 0 0 25 roll 15\r\n"
            "key 3 eye 0 1e1 -2.5\n";
        REQUIRE( ParseCameraScript( text, script, error ) );
        CHECK( error.empty() );
        CHECK( script._frame == CameraScriptFrame::START );
        CHECK( script._path == CameraPath::CATMULL_ROM );
        REQUIRE( script._keys.size() == 5u );
        CHECK( script._keys[0]._rotation == CameraScriptRotation::START );
        CHECK( script._keys[0]._hasFoV );
        CHECK( script._keys[1]._hasEye );
        CHECK( script._keys[1]._rotation == CameraScriptRotation::EULER );
        CHECK( Near( script._keys[1]._euler.yaw, 10.f ) );
        CHECK( Near( script._keys[1]._euler.pitch, -20.f ) );
        CHECK( Near( script._keys[1]._euler.roll, 5.f ) );
        CHECK( script._keys[1]._ease._type == EaseType::IN_OUT_SINE );
        CHECK( script._keys[2]._rotation == CameraScriptRotation::SPIN );
        CHECK( script._keys[3]._rotation == CameraScriptRotation::LOOK_AT );
        CHECK( Near( script._keys[3]._euler.roll, 15.f ) );
        CHECK( NearVec( script._keys[4]._eye, float3{ 0.f, 10.f, -2.5f } ) );

        const auto failsOnLine = [&]( const std::string_view body, const std::string_view line )
        {
            CameraScript unchanged{};
            std::string message;
            const bool parsed = ParseCameraScript( body, unchanged, message );
            INFO( body );
            INFO( message );
            CHECK_FALSE( parsed );
            CHECK( message.starts_with( line ) );
            CHECK( unchanged._keys.empty() );
        };
        failsOnLine( "camtrack 2\nkey 0 start\n", "line 1:" );
        failsOnLine( "key 0 start\n", "line 1:" );
        failsOnLine( "camtrack 1\nkey 0 start\nframe start\n", "line 3:" );
        failsOnLine( "camtrack 1\npath BEZIER\n", "line 2:" );
        failsOnLine( "camtrack 1\nframe world\nframe start\n", "line 3:" );
        failsOnLine( "camtrack 1\nkey 1 eye 0 0 0\nkey 0 eye 0 0 0\n", "line 3:" );
        failsOnLine( "camtrack 1\nkey -1 eye 0 0 0\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 eye 0 0\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 eye 0 0 nan\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 eye 0 0 +1\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 start eye 0 0 0\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 ypr 0 0 0 look 0 0 1\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 roll 5 look 0 0 1\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 fov 180\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 eye 0 0 0 ease CUBIC_BEZIER\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 eye 0 0 0 ease FAST\n", "line 2:" );
        failsOnLine( "camtrack 1\nkey 0 eye 0 0 0 wobble\n", "line 2:" );
        failsOnLine( "camtrack 1\nzoom 2\n", "line 2:" );

        CHECK_FALSE( ParseCameraScript( "camtrack 1\n", script, error ) );
        CHECK_FALSE( ParseCameraScript( "", script, error ) );
        CHECK_FALSE( ParseCameraScript( std::string( Config::SmokeCapture::MAX_CAMERA_SCRIPT_BYTES + 1u, ' ' ), script, error ) );

        std::string tooMany = "camtrack 1\n";
        for ( size_t i = 0u; i <= Config::SmokeCapture::MAX_CAMERA_SCRIPT_KEYS; ++i )
        {
            tooMany += "key 0 fov 60\n";
        }
        CHECK_FALSE( ParseCameraScript( tooMany, script, error ) );
    }

    TEST_CASE( "Camera track files accept every ease curve except cubic Bezier", "[render_smoke][camera_script]" )
    {
        for ( U8 i = 0u; i < to_U8( EaseType::COUNT ); ++i )
        {
            const EaseType type = static_cast<EaseType>( i );
            const std::string text = std::string{ "camtrack 1\nkey 0 fov 60 ease " } + TypeUtil::EaseTypeToString( type ) + "\n";
            CameraScript script{};
            std::string error;
            INFO( TypeUtil::EaseTypeToString( type ) );
            CHECK( ParseCameraScript( text, script, error ) == ( type != EaseType::CUBIC_BEZIER ) );
        }
    }

    TEST_CASE( "Start-relative camera scripts follow the start heading", "[render_smoke][camera_script]" )
    {
        CameraScript script{};
        std::string error;
        REQUIRE( ParseCameraScript( "camtrack 1\nframe start\nkey 0 start\nkey 1 eye 0 20 0 look 0 0 25\nkey 2 ypr 10 5 0\n", script, error ) );

        CameraPose start{};
        start._eye.set( 10.f, 2.f, 5.f );
        start._orientation = CameraOrientation( 90.f, 0.f, 0.f );

        CameraTrack track{};
        BuildCameraTrack( script, start, track );
        CHECK( Near( track.duration(), 2.f ) );

        const CameraPose atStart = EvaluateAt( track, 0.f, start );
        CHECK( NearVec( atStart._eye, start._eye ) );
        CHECK( std::abs( std::abs( atStart._orientation.dot( start._orientation ) ) - 1.f ) < 1e-4f );

        // Yaw 90 faces +X, so "forward" is +X and "right" is +Z
        const CameraPose risen = EvaluateAt( track, 1.f, start );
        CHECK( NearVec( risen._eye, float3{ 10.f, 22.f, 5.f } ) );
        const vec3<Angle::DEGREES_F> lookEuler = CameraEuler( risen._orientation );
        CHECK( Near( lookEuler.yaw, 90.f, 0.05f ) );
        CHECK( Near( lookEuler.pitch, Angle::to_DEGREES( Angle::RADIANS_F{ std::atan2( 20.f, 25.f ) } ), 0.05f ) );

        const vec3<Angle::DEGREES_F> relativeEuler = CameraEuler( EvaluateAt( track, 2.f, start )._orientation );
        CHECK( Near( relativeEuler.yaw, 100.f, 0.05f ) );
        CHECK( Near( relativeEuler.pitch, 5.f, 0.05f ) );

        CameraScript world{};
        REQUIRE( ParseCameraScript( "camtrack 1\nkey 0 eye 1 2 3 ypr 10 5 0\n", world, error ) );
        CameraTrack worldTrack{};
        BuildCameraTrack( world, start, worldTrack );
        const CameraPose worldPose = EvaluateAt( worldTrack, 0.f, start );
        CHECK( NearVec( worldPose._eye, float3{ 1.f, 2.f, 3.f } ) );
        CHECK( Near( CameraEuler( worldPose._orientation ).yaw, 10.f, 0.05f ) );
    }

    TEST_CASE( "The built-in orbit resolves by name and other names are rejected", "[render_smoke][camera_script]" )
    {
        CHECK( IsBuiltInCameraScript( "orbit" ) );
        CHECK_FALSE( IsBuiltInCameraScript( "orbit.camtrack" ) );

        CameraScript script{};
        REQUIRE( BuiltInCameraScript( "orbit", script ) );
        CHECK_FALSE( script._keys.empty() );
        CHECK_FALSE( BuiltInCameraScript( "spiral", script ) );
    }
}
