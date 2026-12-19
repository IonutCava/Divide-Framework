// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Math/Headers/Easing.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraAnimator.h"
#include "Core/Headers/LoopTimingData.h"

namespace Divide
{
    namespace
    {
        constexpr U64 g_secondUS = 1'000'000u;
        constexpr U64 g_halfSecondUS = 500'000u;

        [[nodiscard]] vec3<Angle::DEGREES_F> YawPitchRoll( const F32 yaw, const F32 pitch, const F32 roll = 0.f )
        {
            vec3<Angle::DEGREES_F> euler{};
            euler.yaw = yaw;
            euler.pitch = pitch;
            euler.roll = roll;
            return euler;
        }

        [[nodiscard]] bool SameRotation( const quatf& lhs, const quatf& rhs, const F32 tolerance = 1e-4f )
        {
            return std::abs( std::abs( lhs.dot( rhs ) ) - 1.f ) < tolerance;
        }

        [[nodiscard]] F32 YawOf( const quatf& orientation )
        {
            return CameraEuler( orientation ).yaw;
        }

        [[nodiscard]] F32 PitchOf( const quatf& orientation )
        {
            return CameraEuler( orientation ).pitch;
        }

        [[nodiscard]] CameraTrack_ptr EyeTrack( const float3& from, const float3& to, const F32 duration )
        {
            CameraTrack_ptr track = std::make_shared<CameraTrack>();
            track->addEyeKey( 0.f, from );
            track->addEyeKey( duration, to );
            return track;
        }

        struct AnimatorScope
        {
            AnimatorScope() { CameraAnimator::Reset(); }
            ~AnimatorScope() { CameraAnimator::Reset(); }
        };

        void AdvanceAnimator( const U64 deltaUS, const bool simulationPaused = false, const CameraTargetResolver& resolver = {} )
        {
            CameraAnimator::Update( deltaUS, deltaUS, simulationPaused, resolver );
        }
    }

    TEST_CASE( "Camera path type names round-trip", "[camera][render_smoke]" )
    {
        CHECK( TypeUtil::StringToCameraPath( TypeUtil::CameraPathToString( CameraPath::CATMULL_ROM ) ) == CameraPath::CATMULL_ROM );
        CHECK( TypeUtil::StringToCameraPath( TypeUtil::CameraPathToString( CameraPath::LINEAR ) ) == CameraPath::LINEAR );
    }

    TEST_CASE( "Camera orientation helpers match Camera::setRotation for single-axis rotations", "[camera][render_smoke]" )
    {
        Camera camera{ "camera-track-euler-test", Camera::Mode::FREE_FLY };
        for ( const F32 angle : { -150.f, -45.f, 15.f, 80.f, 135.f } )
        {
            CAPTURE( angle );
            camera.setRotation( angle, 0.f, 0.f );
            CHECK( SameRotation( camera.snapshot()._orientation, CameraOrientation( angle, 0.f, 0.f ) ) );
            camera.setRotation( 0.f, angle, 0.f );
            CHECK( SameRotation( camera.snapshot()._orientation, CameraOrientation( 0.f, angle, 0.f ) ) );
            camera.setRotation( 0.f, 0.f, angle );
            CHECK( SameRotation( camera.snapshot()._orientation, CameraOrientation( 0.f, 0.f, angle ) ) );
        }
    }

    TEST_CASE( "Camera yaw turns about world up and pitch tilts about the camera's right axis", "[camera][render_smoke]" )
    {
        const auto viewSpace = []( const quatf& orientation, const float3& point )
        {
            Camera camera{ "camera-track-direction-test", Camera::Mode::STATIC };
            camera.setEye( VECTOR3_ZERO );
            camera.setOrientation( orientation );
            return camera.viewMatrix() * float4{ point.x, point.y, point.z, 1.f };
        };
        const auto checkCentred = []( const float4& viewPoint )
        {
            CHECK( viewPoint.x == Catch::Approx( 0.f ).margin( 1e-3f ) );
            CHECK( viewPoint.y == Catch::Approx( 0.f ).margin( 1e-3f ) );
            CHECK( viewPoint.z < 0.f );
        };

        checkCentred( viewSpace( CameraOrientation( 90.f, 0.f, 0.f ), { 10.f, 0.f, 0.f } ) );
        checkCentred( viewSpace( CameraOrientation( 0.f, 30.f, 0.f ), float3{ 0.f, -0.5f, -0.8660254f } * 10.f ) );

        // Heading first, then elevation, then a bank that keeps the view direction
        const float3 rightAndDown{ 0.8660254f, -0.5f, 0.f };
        checkCentred( viewSpace( CameraOrientation( 90.f, 30.f, 0.f ), rightAndDown * 10.f ) );
        checkCentred( viewSpace( CameraOrientation( 90.f, 30.f, 45.f ), rightAndDown * 10.f ) );
    }

    TEST_CASE( "Camera Euler readback round-trips human-friendly angles", "[camera][render_smoke]" )
    {
        for ( const F32 yaw : { -170.f, -90.f, 0.f, 45.f, 135.f, 179.f } )
        {
            for ( const F32 pitch : { -80.f, -15.f, 0.f, 30.f, 85.f } )
            {
                for ( const F32 roll : { -120.f, 0.f, 60.f } )
                {
                    CAPTURE( yaw, pitch, roll );
                    const vec3<Angle::DEGREES_F> euler = CameraEuler( CameraOrientation( yaw, pitch, roll ) );
                    CHECK( F32{ euler.yaw } == Catch::Approx( yaw ).margin( 0.01f ) );
                    CHECK( F32{ euler.pitch } == Catch::Approx( pitch ).margin( 0.01f ) );
                    CHECK( F32{ euler.roll } == Catch::Approx( roll ).margin( 0.01f ) );
                }
            }
        }

        const quatf straightUp = CameraOrientation( 30.f, 90.f, 0.f );
        CHECK( SameRotation( CameraOrientation( CameraEuler( straightUp ) ), straightUp ) );
        CHECK( PitchOf( straightUp ) == Catch::Approx( 90.f ).margin( 0.01f ) );
    }

    TEST_CASE( "Look-at keys aim the camera like Camera::lookAt", "[camera][render_smoke]" )
    {
        const float3 eye{ 17.f, 3.f, -11.f };
        const float3 target{ 22.f, 5.f, -4.f };

        CameraTrack track;
        track.addEyeKey( 0.f, eye );
        track.addLookAtKey( 0.f, target );

        CameraPose pose{};
        track.evaluate( 0.f, {}, pose );

        Camera reference{ "camera-track-look-at-reference", Camera::Mode::STATIC };
        reference.lookAt( eye, target, WORLD_Y_AXIS );
        CHECK( SameRotation( pose._orientation, reference.snapshot()._orientation ) );

        Camera camera{ "camera-track-look-at-test", Camera::Mode::STATIC };
        ApplyCameraPose( camera, pose, track.channels() );
        const float4 viewTarget = camera.viewMatrix() * float4{ target.x, target.y, target.z, 1.f };
        CHECK( viewTarget.x == Catch::Approx( 0.f ).margin( 1e-3f ) );
        CHECK( viewTarget.y == Catch::Approx( 0.f ).margin( 1e-3f ) );
        CHECK( viewTarget.z < 0.f );
    }

    TEST_CASE( "Camera tracks interpolate eye keys with easing, splines and cuts", "[camera][render_smoke]" )
    {
        CameraPose pose{};

        CameraTrack linear;
        linear.addEyeKey( 2.f, { 10.f, 0.f, 0.f } );
        linear.addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        CHECK( linear.duration() == Catch::Approx( 2.f ) );
        CHECK( linear.channels() == CameraTrackChannel::EYE );
        linear.evaluate( 1.f, {}, pose );
        CHECK( pose._eye.x == Catch::Approx( 5.f ) );
        linear.evaluate( -1.f, {}, pose );
        CHECK( pose._eye.x == Catch::Approx( 0.f ) );
        linear.evaluate( 5.f, {}, pose );
        CHECK( pose._eye.x == Catch::Approx( 10.f ) );

        CameraTrack eased;
        eased.addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        eased.addEyeKey( 2.f, { 10.f, 0.f, 0.f }, EaseCurve{ ._type = EaseType::IN_QUAD } );
        eased.evaluate( 1.f, {}, pose );
        CHECK( pose._eye.x == Catch::Approx( 2.5f ) );

        CameraTrack spline;
        spline.eyePath( CameraPath::CATMULL_ROM );
        spline.addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        spline.addEyeKey( 1.f, { 10.f, 0.f, 0.f } );
        spline.addEyeKey( 2.f, { 10.f, 10.f, 0.f } );
        spline.addEyeKey( 3.f, { 0.f, 10.f, 0.f } );
        spline.evaluate( 1.f, {}, pose );
        CHECK( pose._eye.distance( { 10.f, 0.f, 0.f } ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
        spline.evaluate( 2.f, {}, pose );
        CHECK( pose._eye.distance( { 10.f, 10.f, 0.f } ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
        spline.evaluate( 1.5f, {}, pose );
        CHECK( pose._eye.x > 10.001f );
        CHECK( pose._eye.y == Catch::Approx( 5.f ).margin( 1e-3f ) );

        CameraTrack cut;
        cut.addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        cut.addEyeKey( 1.f, { 1.f, 0.f, 0.f } );
        cut.addEyeKey( 1.f, { 5.f, 0.f, 0.f } );
        cut.evaluate( 0.5f, {}, pose );
        CHECK( pose._eye.x == Catch::Approx( 0.5f ) );
        cut.evaluate( 1.f, {}, pose );
        CHECK( pose._eye.x == Catch::Approx( 5.f ) );
    }

    TEST_CASE( "Rotation keys take the shortest arc unless they spin", "[camera][render_smoke]" )
    {
        CameraPose pose{};

        CameraTrack shortest;
        shortest.addRotationKey( 0.f, YawPitchRoll( 170.f, 0.f ) );
        shortest.addRotationKey( 1.f, YawPitchRoll( -170.f, 0.f ) );
        shortest.evaluate( 0.5f, {}, pose );
        CHECK( std::abs( YawOf( pose._orientation ) ) == Catch::Approx( 180.f ).margin( 0.1f ) );

        CameraTrack spin;
        spin.addRotationKey( 0.f, YawPitchRoll( 0.f, 0.f ) );
        spin.addSpinKey( 1.f, YawPitchRoll( 360.f, 0.f ) );
        spin.evaluate( 0.25f, {}, pose );
        CHECK( YawOf( pose._orientation ) == Catch::Approx( 90.f ).margin( 0.1f ) );
        spin.evaluate( 0.5f, {}, pose );
        CHECK( std::abs( YawOf( pose._orientation ) ) == Catch::Approx( 180.f ).margin( 0.1f ) );
        spin.evaluate( 1.f, {}, pose );
        CHECK( SameRotation( pose._orientation, CameraOrientation( 0.f, 0.f, 0.f ) ) );

        CameraTrack fullTurnWithoutSpin;
        fullTurnWithoutSpin.addRotationKey( 0.f, YawPitchRoll( 0.f, 0.f ) );
        fullTurnWithoutSpin.addRotationKey( 1.f, YawPitchRoll( 360.f, 0.f ) );
        fullTurnWithoutSpin.evaluate( 0.5f, {}, pose );
        CHECK( YawOf( pose._orientation ) == Catch::Approx( 0.f ).margin( 0.1f ) );
    }

    TEST_CASE( "Look-at node keys use resolved targets and fall back otherwise", "[camera][render_smoke]" )
    {
        constexpr I64 nodeGUID = 42;

        CameraTrack track;
        track.addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        track.addLookAtNodeKey( 0.f, nodeGUID, { 0.f, 0.f, -10.f } );
        track.addLookAtNodeKey( 1.f, nodeGUID, { 0.f, 0.f, -10.f } );
        REQUIRE( track.targetNodes().size() == 1u );
        CHECK( track.targetNodes()[0] == nodeGUID );

        CameraPose pose{};
        track.evaluate( 0.f, {}, pose );
        CHECK( YawOf( pose._orientation ) == Catch::Approx( 0.f ).margin( 0.01f ) );
        CHECK( PitchOf( pose._orientation ) == Catch::Approx( 0.f ).margin( 0.01f ) );

        const std::array<float3, 1> resolved{ float3{ 10.f, 0.f, 0.f } };
        track.evaluate( 0.f, resolved, pose );
        CHECK( YawOf( pose._orientation ) == Catch::Approx( 90.f ).margin( 0.01f ) );
    }

    TEST_CASE( "FoV, clip-plane and depth-of-field channels are eased and clamped", "[camera][render_smoke]" )
    {
        CameraPose pose{};
        pose._eye = { 1.f, 2.f, 3.f };
        const quatf initialOrientation = CameraOrientation( 20.f, 10.f, 0.f );
        pose._orientation = initialOrientation;

        CameraTrack fov;
        fov.addFoVKey( 0.f, 60.f );
        fov.addFoVKey( 1.f, 30.f );
        fov.evaluate( 0.5f, {}, pose );
        CHECK( F32{ pose._fov } == Catch::Approx( 45.f ) );
        CHECK( pose._eye.distance( { 1.f, 2.f, 3.f } ) == Catch::Approx( 0.f ) );
        CHECK( SameRotation( pose._orientation, initialOrientation ) );

        CameraTrack narrow;
        narrow.addFoVKey( 0.f, 0.f );
        narrow.evaluate( 0.f, {}, pose );
        CHECK( F32{ pose._fov } == Catch::Approx( 1.f ) );

        CameraTrack clip;
        clip.addClipPlanesKey( 0.f, { 0.01f, 100.f } );
        clip.addClipPlanesKey( 1.f, { 5.f, 1.f } );
        clip.evaluate( 0.f, {}, pose );
        CHECK( pose._zPlanes.min == Catch::Approx( Camera::s_minNearZ ) );
        CHECK( pose._zPlanes.max == Catch::Approx( 100.f ) );
        clip.evaluate( 1.f, {}, pose );
        CHECK( pose._zPlanes.min == Catch::Approx( 5.f ) );
        CHECK( pose._zPlanes.max > pose._zPlanes.min );

        CameraTrack extremeClip;
        constexpr F32 maxF32 = std::numeric_limits<F32>::max();
        extremeClip.addClipPlanesKey( 0.f, { maxF32, maxF32 } );
        extremeClip.evaluate( 0.f, {}, pose );
        CHECK( pose._zPlanes.max > pose._zPlanes.min );
        CHECK( std::isfinite( pose._zPlanes.min ) );
        CHECK( std::isfinite( pose._zPlanes.max ) );
        CHECK_FALSE( std::isinf( pose._zPlanes.max ) );

        CameraTrack depthOfField;
        depthOfField.addDepthOfFieldKey( 0.f, 5.f, 2.8f );
        depthOfField.addDepthOfFieldKey( 2.f, 25.f, 16.f );
        depthOfField.addDepthOfFieldKey( 3.f, -3.f, 0.5f );
        depthOfField.evaluate( 1.f, {}, pose );
        CHECK( pose._depthOfField.x == Catch::Approx( 15.f ) );
        CHECK( pose._depthOfField.y == Catch::Approx( 9.4f ) );
        depthOfField.evaluate( 3.f, {}, pose );
        CHECK( pose._depthOfField.x == Catch::Approx( 0.f ) );
        CHECK( pose._depthOfField.y == Catch::Approx( g_FStopValues[0] ) );
        CHECK( depthOfField.channels() == CameraTrackChannel::DEPTH_OF_FIELD );
    }

    TEST_CASE( "Playback time maps once, loop and ping-pong modes", "[camera][render_smoke]" )
    {
        bool finished = false;
        CameraPlayOptions options{};

        CHECK( CameraPlaybackTrackTime( 1.f, 4.f, options, finished ) == Catch::Approx( 1.f ) );
        CHECK_FALSE( finished );
        CHECK( CameraPlaybackTrackTime( 5.f, 4.f, options, finished ) == Catch::Approx( 4.f ) );
        CHECK( finished );

        options._duration = 2.f;
        CHECK( CameraPlaybackTrackTime( 1.f, 4.f, options, finished ) == Catch::Approx( 2.f ) );
        CHECK_FALSE( finished );

        options._duration = 0.f;
        options._mode = CameraPlayMode::LOOP;
        CHECK( CameraPlaybackTrackTime( 5.f, 4.f, options, finished ) == Catch::Approx( 1.f ) );
        CHECK_FALSE( finished );

        options._mode = CameraPlayMode::PING_PONG;
        CHECK( CameraPlaybackTrackTime( 3.f, 4.f, options, finished ) == Catch::Approx( 3.f ) );
        CHECK( CameraPlaybackTrackTime( 5.f, 4.f, options, finished ) == Catch::Approx( 3.f ) );
        CHECK_FALSE( finished );

        options._mode = CameraPlayMode::ONCE;
        CHECK( CameraPlaybackTrackTime( 0.f, 0.f, options, finished ) == Catch::Approx( 0.f ) );
        CHECK( finished );

        options._duration = 3.f;
        CHECK( CameraPlaybackTrackTime( 1.f, 0.f, options, finished ) == Catch::Approx( 0.f ) );
        CHECK_FALSE( finished );
        CHECK( CameraPlaybackTrackTime( 3.f, 0.f, options, finished ) == Catch::Approx( 0.f ) );
        CHECK( finished );
    }

    TEST_CASE( "Camera animator plays a track and hands the camera back", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-once-test", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        const CameraPlaybackID id = CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f ) );
        REQUIRE( id != INVALID_CAMERA_PLAYBACK );
        CHECK_FALSE( CameraAnimator::IsDriving( *camera ) );

        AdvanceAnimator( 0u );
        CHECK( CameraAnimator::IsDriving( *camera ) );
        CHECK( camera->mode() == Camera::Mode::SCRIPTED );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );

        AdvanceAnimator( g_secondUS );
        CHECK( CameraAnimator::IsPlaying( id ) );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 5.f ) );

        AdvanceAnimator( g_secondUS );
        CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
        CHECK_FALSE( CameraAnimator::IsDriving( *camera ) );
        CHECK( camera->mode() == Camera::Mode::FREE_FLY );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 10.f ) );
    }

    TEST_CASE( "Camera animator restores the start pose when asked", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-restore-test", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        camera->setEye( { 3.f, 4.f, 5.f } );

        const CameraPlayOptions options{ ._endAction = CameraEndAction::RESTORE };
        const CameraPlaybackID id = CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 1.f ), options );
        AdvanceAnimator( 0u );

        CameraPose prePlaybackPose{};
        REQUIRE( CameraAnimator::GetPrePlaybackPose( *camera, prePlaybackPose ) );
        CHECK( prePlaybackPose._eye.distance( { 3.f, 4.f, 5.f } ) == Catch::Approx( 0.f ) );

        AdvanceAnimator( g_secondUS );
        CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
        CHECK( camera->snapshot()._eye.distance( { 3.f, 4.f, 5.f } ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
    }

    TEST_CASE( "Camera animator holds paused-simulation cameras unless they opt out", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* sceneCamera = Camera::CreateCamera( "camera-animator-scene-pause-test", Camera::Mode::FREE_FLY );
        Camera* editorCamera = Camera::CreateCamera( "camera-animator-editor-pause-test", Camera::Mode::FREE_FLY );
        SCOPE_EXIT
        {
            Camera::DestroyCamera( sceneCamera );
            Camera::DestroyCamera( editorCamera );
        };
        editorCamera->followsSimulationPause( false );

        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );
        CameraAnimator::Play( *sceneCamera, track );
        CameraAnimator::Play( *editorCamera, track );

        AdvanceAnimator( 0u, true );
        AdvanceAnimator( g_secondUS, true );
        CHECK( sceneCamera->snapshot()._eye.x == Catch::Approx( 0.f ) );
        CHECK( editorCamera->snapshot()._eye.x == Catch::Approx( 5.f ) );

        AdvanceAnimator( g_halfSecondUS, false );
        CHECK( sceneCamera->snapshot()._eye.x == Catch::Approx( 2.5f ) );
        CHECK( editorCamera->snapshot()._eye.x == Catch::Approx( 7.5f ) );
    }

    TEST_CASE( "Camera animator pause, seek and stop requests", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-requests-test", Camera::Mode::FIRST_PERSON );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        const CameraPlaybackID id = CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f ) );
        AdvanceAnimator( 0u );

        CameraAnimator::SetPaused( id, true );
        AdvanceAnimator( g_secondUS );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );

        CameraAnimator::SetPaused( id, false );
        CameraAnimator::Seek( id, 1.5f );
        AdvanceAnimator( 0u );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 7.5f ) );

        CameraAnimator::Stop( id );
        AdvanceAnimator( 0u );
        CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
        CHECK( camera->mode() == Camera::Mode::FIRST_PERSON );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 7.5f ) );
    }

    TEST_CASE( "Camera animator replacements keep the original pose and mode", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-replace-test", Camera::Mode::FIRST_PERSON );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        camera->setEye( { 1.f, 1.f, 1.f } );
        camera->setVerticalFoV( 60.f );

        CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 5.f, 0.f, 0.f }, 1.f ) );
        AdvanceAnimator( 0u );
        AdvanceAnimator( g_halfSecondUS );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 2.5f ) );

        CameraTrack_ptr fovTrack = std::make_shared<CameraTrack>();
        fovTrack->addFoVKey( 0.f, 30.f );
        fovTrack->addFoVKey( 1.f, 40.f );
        const CameraPlaybackID id = CameraAnimator::Play( *camera, fovTrack, { ._endAction = CameraEndAction::RESTORE } );
        AdvanceAnimator( 0u );
        CHECK( camera->mode() == Camera::Mode::SCRIPTED );

        CameraPose prePlaybackPose{};
        REQUIRE( CameraAnimator::GetPrePlaybackPose( *camera, prePlaybackPose ) );
        CHECK( prePlaybackPose._eye.distance( { 1.f, 1.f, 1.f } ) == Catch::Approx( 0.f ) );

        AdvanceAnimator( g_secondUS );
        CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
        CHECK( camera->mode() == Camera::Mode::FIRST_PERSON );
        CHECK( camera->snapshot()._eye.distance( { 1.f, 1.f, 1.f } ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        CHECK( F32{ camera->snapshot()._fov } == Catch::Approx( 60.f ) );
    }

    TEST_CASE( "Camera animator ends playbacks of destroyed cameras", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-destroyed-test", Camera::Mode::FREE_FLY );

        const CameraPlaybackID id = CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f ) );
        AdvanceAnimator( 0u );
        REQUIRE( CameraAnimator::IsPlaying( id ) );

        CHECK( Camera::DestroyCamera( camera ) );
        AdvanceAnimator( g_secondUS );
        CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
    }

    TEST_CASE( "Camera animator owner and depth-of-field queries", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-owner-test", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        CameraTrack_ptr track = std::make_shared<CameraTrack>();
        track->addDepthOfFieldKey( 0.f, 5.f, 2.8f );
        track->addDepthOfFieldKey( 2.f, 25.f, 16.f );

        constexpr U32 ownerID = 7u;
        CameraAnimator::Play( *camera, track, { ._ownerID = ownerID, ._mode = CameraPlayMode::LOOP } );
        AdvanceAnimator( 0u );
        AdvanceAnimator( g_secondUS );
        CHECK( CameraAnimator::OwnerHasPlaybacks( ownerID ) );

        float2 depthOfField{};
        REQUIRE( CameraAnimator::GetDepthOfField( *camera, depthOfField ) );
        CHECK( depthOfField.x == Catch::Approx( 15.f ) );
        CHECK( depthOfField.y == Catch::Approx( 9.4f ) );

        CameraAnimator::StopOwner( ownerID );
        AdvanceAnimator( 0u );
        CHECK_FALSE( CameraAnimator::OwnerHasPlaybacks( ownerID ) );
        CHECK_FALSE( CameraAnimator::GetDepthOfField( *camera, depthOfField ) );
    }

    TEST_CASE( "Camera animator aims look-at node keys through the target resolver", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-node-test", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        camera->setEye( { 0.f, 0.f, 0.f } );

        constexpr I64 nodeGUID = 1234;
        CameraTrack_ptr track = std::make_shared<CameraTrack>();
        track->addLookAtNodeKey( 0.f, nodeGUID, { 0.f, 0.f, -10.f } );
        CameraAnimator::Play( *camera, track, { ._duration = 1.f } );

        bool nodeExists = true;
        const CameraTargetResolver resolver = [&nodeExists]( const I64 guid, float3& positionOut )
        {
            if ( !nodeExists || guid != nodeGUID )
            {
                return false;
            }

            positionOut = { 10.f, 0.f, 0.f };
            return true;
        };

        AdvanceAnimator( 0u, false, resolver );
        CHECK( YawOf( camera->snapshot()._orientation ) == Catch::Approx( 90.f ).margin( 0.01f ) );

        nodeExists = false;
        AdvanceAnimator( g_halfSecondUS / 2u, false, resolver );
        CHECK( YawOf( camera->snapshot()._orientation ) == Catch::Approx( 90.f ).margin( 0.01f ) );
        CHECK( CameraAnimator::Stats()._lookAtNodesMissing == 1u );
    }

    TEST_CASE( "Camera animator ignores look-at nodes added to a shared track after start", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-late-lookat", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        camera->setEye( { 0.f, 0.f, 0.f } );

        CameraTrack_ptr track = std::make_shared<CameraTrack>();
        track->addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        track->addEyeKey( 1.f, { 0.f, 0.f, 0.f } );
        const CameraPlaybackID id = CameraAnimator::Play( *camera, track, { ._duration = 1.f } );
        REQUIRE( id != INVALID_CAMERA_PLAYBACK );
        AdvanceAnimator( 0u );
        CHECK( CameraAnimator::IsPlaying( id ) );

        // Mutate after StartPlayback sized _targetPositions; resolve must not write past that count.
        // The fallback differs from the camera's initial orientation and from what the resolver would produce.
        constexpr I64 lateNodeGUID = 5678;
        track->addLookAtNodeKey( 0.f, lateNodeGUID, { -10.f, 0.f, 0.f } );
        REQUIRE( track->targetNodes().size() == 1u );

        bool resolverCalled = false;
        const CameraTargetResolver resolver = [&resolverCalled]( const I64 guid, float3& positionOut )
        {
            resolverCalled = true;
            if ( guid != lateNodeGUID )
            {
                return false;
            }

            positionOut = { 10.f, 0.f, 0.f };
            return true;
        };

        AdvanceAnimator( 0u, false, resolver );
        CHECK( CameraAnimator::IsPlaying( id ) );
        CHECK_FALSE( resolverCalled );
        CHECK( CameraAnimator::Stats()._lookAtNodesResolved == 0u );
        CHECK( CameraAnimator::Stats()._lookAtNodesMissing == 0u );
        CHECK( YawOf( camera->snapshot()._orientation ) == Catch::Approx( -90.f ).margin( 0.01f ) );
    }

    TEST_CASE( "Camera animator advances simulation cameras on the sim delta only", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* sceneCamera = Camera::CreateCamera( "camera-animator-sim-delta-test", Camera::Mode::FREE_FLY );
        Camera* editorCamera = Camera::CreateCamera( "camera-animator-app-delta-test", Camera::Mode::FREE_FLY );
        SCOPE_EXIT
        {
            Camera::DestroyCamera( sceneCamera );
            Camera::DestroyCamera( editorCamera );
        };
        editorCamera->followsSimulationPause( false );

        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );
        CameraAnimator::Play( *sceneCamera, track );
        CameraAnimator::Play( *editorCamera, track );
        CameraAnimator::Update( 0u, 0u, false, {} );

        CameraAnimator::Update( g_secondUS, 0u, false, {} );
        CHECK( sceneCamera->snapshot()._eye.x == Catch::Approx( 5.f ) );
        CHECK( editorCamera->snapshot()._eye.x == Catch::Approx( 0.f ) );
        CHECK( CameraAnimator::Stats()._activePlaybacks == 2u );

        CameraAnimator::Update( 0u, g_secondUS, false, {} );
        CHECK( sceneCamera->snapshot()._eye.x == Catch::Approx( 5.f ) );
        CHECK( editorCamera->snapshot()._eye.x == Catch::Approx( 5.f ) );
    }

    TEST_CASE( "Camera animator sim elapsed matches for lumped and split fixed ticks", "[camera][render_smoke]" )
    {
        Camera* camera = Camera::CreateCamera( "camera-animator-tick-lumping", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );
        constexpr U64 tickUS = 33'333u;

        F32 lumpedX = 0.f;
        {
            const AnimatorScope scope{};
            CameraAnimator::Play( *camera, track );
            CameraAnimator::Update( 0u, 0u, false, {} );
            CameraAnimator::Update( tickUS * 4u, 0u, false, {} );
            lumpedX = camera->snapshot()._eye.x;
        }

        camera->setEye( { 0.f, 0.f, 0.f } );
        {
            const AnimatorScope scope{};
            CameraAnimator::Play( *camera, track );
            CameraAnimator::Update( 0u, 0u, false, {} );
            for ( U8 i = 0u; i < 4u; ++i )
            {
                CameraAnimator::Update( tickUS, 0u, false, {} );
            }
            CHECK( camera->snapshot()._eye.x == Catch::Approx( lumpedX ).margin( 1e-5f ) );
        }
    }

    TEST_CASE( "Camera animator fractional speed matches for lumped and split fixed ticks", "[camera][render_smoke]" )
    {
        Camera* camera = Camera::CreateCamera( "camera-animator-fractional-speed", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );
        constexpr U64 tickUS = 33'333u;
        const CameraPlayOptions options{ ._speed = 0.5f };

        F32 lumpedX = 0.f;
        {
            const AnimatorScope scope{};
            CameraAnimator::Play( *camera, track, options );
            CameraAnimator::Update( 0u, 0u, false, {} );
            CameraAnimator::Update( tickUS * 4u, 0u, false, {} );
            lumpedX = camera->snapshot()._eye.x;
        }

        camera->setEye( { 0.f, 0.f, 0.f } );
        {
            const AnimatorScope scope{};
            CameraAnimator::Play( *camera, track, options );
            CameraAnimator::Update( 0u, 0u, false, {} );
            for ( U8 i = 0u; i < 4u; ++i )
            {
                CameraAnimator::Update( tickUS, 0u, false, {} );
            }
            CHECK( camera->snapshot()._eye.x == Catch::Approx( lumpedX ).margin( 1e-5f ) );
        }
    }

    TEST_CASE( "Camera animator cancels Play when Stop shares the same Update drain", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-pending-stop", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        camera->setEye( { 1.f, 2.f, 3.f } );

        const CameraPlayOptions options{ ._endAction = CameraEndAction::RESTORE };
        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );

        // Assert right after the cancel-processing Update — a later Update with RESTORE can hide a brief start.
        const auto expectCancelled = [&]( const CameraPlaybackID id )
        {
            CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
            CHECK_FALSE( CameraAnimator::IsDriving( *camera ) );
            CHECK( camera->snapshot()._eye.distance( { 1.f, 2.f, 3.f } ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        };

        // Injected drain order: Stop then Play
        {
            const CameraPlaybackID id = Attorney::CameraAnimatorTests::injectStopPlayDrainOrder( *camera, track, options, true );
            expectCancelled( id );
            AdvanceAnimator( g_secondUS );
            expectCancelled( id );
        }

        // Injected drain order: Play then Stop
        camera->setEye( { 1.f, 2.f, 3.f } );
        {
            const CameraPlaybackID id = Attorney::CameraAnimatorTests::injectStopPlayDrainOrder( *camera, track, options, false );
            expectCancelled( id );
            AdvanceAnimator( g_secondUS );
            expectCancelled( id );
        }

        // Cross-thread: Stop enqueued from another producer before Update cancels Play
        camera->setEye( { 1.f, 2.f, 3.f } );
        {
            const CameraPlaybackID id = CameraAnimator::Play( *camera, track, options );
            std::thread stopper( [id]
            {
                CameraAnimator::Stop( id );
            } );
            stopper.join();

            AdvanceAnimator( 0u );
            expectCancelled( id );
            AdvanceAnimator( g_secondUS );
            expectCancelled( id );
        }

        // Start then stop across Updates still applies the end action
        camera->setEye( { 1.f, 2.f, 3.f } );
        {
            const CameraPlaybackID id = CameraAnimator::Play( *camera, track, options );
            AdvanceAnimator( 0u );
            CHECK( CameraAnimator::IsPlaying( id ) );
            CameraAnimator::Stop( id );
            AdvanceAnimator( 0u );
            CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
            CHECK( camera->snapshot()._eye.distance( { 1.f, 2.f, 3.f } ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        }
    }

    TEST_CASE( "Camera animator keeps Plays enqueued after StopAll in the same drain", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-stop-all-then-play", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );

        CameraAnimator::StopAll();
        const CameraPlaybackID id = CameraAnimator::Play( *camera, track );
        AdvanceAnimator( 0u );
        CHECK( CameraAnimator::IsPlaying( id ) );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );

        CameraAnimator::Reset();
        const CameraPlaybackID cancelled = CameraAnimator::Play( *camera, track );
        CameraAnimator::StopAll();
        AdvanceAnimator( 0u );
        CHECK_FALSE( CameraAnimator::IsPlaying( cancelled ) );
        CHECK_FALSE( CameraAnimator::IsDriving( *camera ) );
    }

    TEST_CASE( "Camera animator evaluates a replacement while simulation is paused", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-paused-replace", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        camera->setVerticalFoV( 45.f );

        CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f ) );
        AdvanceAnimator( 0u, false );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );

        AdvanceAnimator( 0u, true );

        CameraTrack_ptr fovTrack = std::make_shared<CameraTrack>();
        fovTrack->addFoVKey( 0.f, 60.f );
        fovTrack->addFoVKey( 1.f, 60.f );
        CameraAnimator::Play( *camera, fovTrack );
        AdvanceAnimator( 0u, true );

        CHECK( CameraAnimator::IsDriving( *camera ) );
        CHECK( camera->snapshot()._fov == Catch::Approx( 60.f ) );
    }

    TEST_CASE( "Catmull-Rom eye paths do not bend across cuts", "[camera][render_smoke]" )
    {
        CameraPose pose{};

        CameraTrack middleCut;
        middleCut.eyePath( CameraPath::CATMULL_ROM );
        middleCut.addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        middleCut.addEyeKey( 1.f, { 10.f, 0.f, 0.f } );
        middleCut.addEyeKey( 1.f, { 0.f, 100.f, 0.f } );
        middleCut.addEyeKey( 2.f, { 10.f, 100.f, 0.f } );
        for ( const F32 time : { 0.25f, 0.5f, 0.99f } )
        {
            middleCut.evaluate( time, {}, pose );
            CHECK( pose._eye.y == Catch::Approx( 0.f ).margin( 1e-4f ) );
        }
        for ( const F32 time : { 1.01f, 1.5f, 1.75f } )
        {
            middleCut.evaluate( time, {}, pose );
            CHECK( pose._eye.y == Catch::Approx( 100.f ).margin( 1e-4f ) );
        }

        CameraTrack startCut;
        startCut.eyePath( CameraPath::CATMULL_ROM );
        startCut.addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        startCut.addEyeKey( 0.f, { 5.f, 50.f, 0.f } );
        startCut.addEyeKey( 1.f, { 10.f, 50.f, 0.f } );
        startCut.addEyeKey( 2.f, { 20.f, 50.f, 0.f } );
        startCut.evaluate( 0.5f, {}, pose );
        CHECK( pose._eye.y == Catch::Approx( 50.f ).margin( 1e-4f ) );

        CameraTrack endCut;
        endCut.eyePath( CameraPath::CATMULL_ROM );
        endCut.addEyeKey( 0.f, { 0.f, 0.f, 0.f } );
        endCut.addEyeKey( 1.f, { 10.f, 0.f, 0.f } );
        endCut.addEyeKey( 2.f, { 20.f, 0.f, 0.f } );
        endCut.addEyeKey( 2.f, { 0.f, 77.f, 0.f } );
        endCut.evaluate( 1.5f, {}, pose );
        CHECK( pose._eye.y == Catch::Approx( 0.f ).margin( 1e-4f ) );
    }

    TEST_CASE( "Playback time keeps sub-second phase over very long loops", "[camera][render_smoke]" )
    {
        bool finished = false;
        CameraPlayOptions options{};
        constexpr D64 longElapsed = 10'000'000.125;

        options._mode = CameraPlayMode::LOOP;
        CHECK( CameraPlaybackTrackTime( longElapsed, 4.f, options, finished ) == Catch::Approx( 0.125f ).margin( 1e-6f ) );
        CHECK_FALSE( finished );

        options._mode = CameraPlayMode::PING_PONG;
        CHECK( CameraPlaybackTrackTime( longElapsed, 4.f, options, finished ) == Catch::Approx( 0.125f ).margin( 1e-6f ) );
        CHECK_FALSE( finished );

        options._mode = CameraPlayMode::LOOP;
        options._duration = 2.f;
        CHECK( CameraPlaybackTrackTime( longElapsed, 4.f, options, finished ) == Catch::Approx( 0.25f ).margin( 1e-6f ) );

        options._mode = CameraPlayMode::ONCE;
        options._duration = 0.f;
        CHECK( CameraPlaybackTrackTime( std::numeric_limits<D64>::infinity(), 4.f, options, finished ) == Catch::Approx( 4.f ) );
        CHECK( finished );
        CHECK( CameraPlaybackTrackTime( std::numeric_limits<D64>::quiet_NaN(), 4.f, options, finished ) == Catch::Approx( 0.f ) );
        CHECK_FALSE( finished );
    }

    TEST_CASE( "Camera animator keeps loop phase after a very long elapsed time", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-long-loop", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 4.f, 0.f, 0.f }, 4.f );
        constexpr U64 longElapsedUS = 10'000'000'125'000ull;

        for ( const CameraPlayMode mode : { CameraPlayMode::LOOP, CameraPlayMode::PING_PONG } )
        {
            CameraAnimator::Reset();
            const CameraPlaybackID id = CameraAnimator::Play( *camera, track, { ._mode = mode } );
            REQUIRE( id != INVALID_CAMERA_PLAYBACK );
            AdvanceAnimator( 0u );
            AdvanceAnimator( longElapsedUS );
            CHECK( CameraAnimator::IsPlaying( id ) );
            CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.125f ).margin( 1e-4f ) );
        }
    }

    TEST_CASE( "Camera animator rejects or clamps invalid timing values", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-invalid-timing", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        constexpr F32 nan = std::numeric_limits<F32>::quiet_NaN();
        constexpr F32 inf = std::numeric_limits<F32>::infinity();
        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );

        // Non-finite speed or duration rejects the Play
        CHECK( CameraAnimator::Play( *camera, track, { ._speed = nan } ) == INVALID_CAMERA_PLAYBACK );
        CHECK( CameraAnimator::Play( *camera, track, { ._speed = inf } ) == INVALID_CAMERA_PLAYBACK );
        CHECK( CameraAnimator::Play( *camera, track, { ._speed = -inf } ) == INVALID_CAMERA_PLAYBACK );
        CHECK( CameraAnimator::Play( *camera, track, { ._duration = nan } ) == INVALID_CAMERA_PLAYBACK );
        CHECK( CameraAnimator::Play( *camera, track, { ._duration = inf } ) == INVALID_CAMERA_PLAYBACK );
        AdvanceAnimator( 0u );
        CHECK_FALSE( CameraAnimator::IsDriving( *camera ) );

        // A huge finite speed is clamped; the pose stays finite and the playback completes
        const CameraPlaybackID fast = CameraAnimator::Play( *camera, track, { ._speed = 1.0e30f } );
        REQUIRE( fast != INVALID_CAMERA_PLAYBACK );
        AdvanceAnimator( 0u );
        AdvanceAnimator( g_halfSecondUS );
        CHECK( std::isfinite( camera->snapshot()._eye.x ) );
        CHECK_FALSE( CameraAnimator::IsPlaying( fast ) );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 10.f ) );

        // Negative speed clamps to zero as before
        camera->setEye( { 0.f, 0.f, 0.f } );
        const CameraPlaybackID still = CameraAnimator::Play( *camera, track, { ._speed = -5.f } );
        AdvanceAnimator( 0u );
        AdvanceAnimator( g_secondUS );
        CHECK( CameraAnimator::IsPlaying( still ) );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );

        // Non-finite seeks are dropped; negative seeks clamp to zero; huge seeks clamp to the track cap
        const CameraPlaybackID seekable = CameraAnimator::Play( *camera, track );
        AdvanceAnimator( 0u );
        CHECK_FALSE( CameraAnimator::IsPlaying( still ) );
        CameraAnimator::Seek( seekable, 1.f );
        AdvanceAnimator( 0u );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 5.f ) );
        for ( const F32 invalid : { nan, inf, -inf } )
        {
            CameraAnimator::Seek( seekable, invalid );
            AdvanceAnimator( 0u );
            CHECK( camera->snapshot()._eye.x == Catch::Approx( 5.f ) );
        }
        CameraAnimator::Seek( seekable, -3.f );
        AdvanceAnimator( 0u );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );
        CameraAnimator::Seek( seekable, 1.0e30f );
        AdvanceAnimator( 0u );
        CHECK( std::isfinite( camera->snapshot()._eye.x ) );
        CHECK_FALSE( CameraAnimator::IsPlaying( seekable ) );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 10.f ) );
    }

    TEST_CASE( "Camera animator duration rescales the track and once completion is unchanged", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-duration-rescale", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        const CameraPlaybackID id = CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 4.f ), { ._duration = 2.f } );
        AdvanceAnimator( 0u );
        AdvanceAnimator( g_secondUS );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 5.f ) );
        CHECK( CameraAnimator::IsPlaying( id ) );
        AdvanceAnimator( g_secondUS );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 10.f ) );
        CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
    }

    TEST_CASE( "Camera animator previews the render alpha without advancing playback", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-render-alpha", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );
        const F32 halfTickX = to_F32( FIXED_UPDATE_RATE_US ) * 0.5f * 1.0e-6f * 5.f;

        const CameraPlaybackID id = CameraAnimator::Play( *camera, track );
        CameraAnimator::Update( 0u, 0u, false, {}, 0.5f );
        // First sample is unaffected by alpha
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );

        // Zero ticks this frame: the pose still moves smoothly, and repeating the frame does not accumulate
        CameraAnimator::Update( 0u, 0u, false, {}, 0.5f );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( halfTickX ).margin( 1e-5f ) );
        CameraAnimator::Update( 0u, 0u, false, {}, 0.5f );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( halfTickX ).margin( 1e-5f ) );
        CameraAnimator::Update( 0u, 0u, false, {}, 0.f );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );

        // Out-of-range or non-finite alpha is bounded
        CameraAnimator::Update( 0u, 0u, false, {}, std::numeric_limits<F32>::quiet_NaN() );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );
        CameraAnimator::Update( 0u, 0u, false, {}, std::numeric_limits<F32>::infinity() );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 0.f ) );
        CameraAnimator::Update( 0u, 0u, false, {}, 50.f );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( halfTickX * 2.f ).margin( 1e-5f ) );
        CHECK( CameraAnimator::IsPlaying( id ) );
    }

    TEST_CASE( "Camera animator once playback completes on fixed time, not the render alpha", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-alpha-once", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        const CameraPlaybackID id = CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 1.f ) );
        CameraAnimator::Update( 0u, 0u, false, {}, 0.f );

        constexpr U64 remainingUS = 1'000u;
        CameraAnimator::Update( g_secondUS - remainingUS, 0u, false, {}, 1.f );
        CHECK( CameraAnimator::IsPlaying( id ) );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 10.f ) );

        CameraAnimator::Update( remainingUS, 0u, false, {}, 0.f );
        CHECK_FALSE( CameraAnimator::IsPlaying( id ) );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 10.f ) );
    }

    TEST_CASE( "Camera animator ignores the render alpha when frozen, paused or opted out", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* sceneCamera = Camera::CreateCamera( "camera-animator-alpha-scene", Camera::Mode::FREE_FLY );
        Camera* editorCamera = Camera::CreateCamera( "camera-animator-alpha-editor", Camera::Mode::FREE_FLY );
        SCOPE_EXIT
        {
            Camera::DestroyCamera( sceneCamera );
            Camera::DestroyCamera( editorCamera );
        };
        editorCamera->followsSimulationPause( false );

        const CameraTrack_cptr track = EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f );
        const CameraPlaybackID sceneID = CameraAnimator::Play( *sceneCamera, track );
        CameraAnimator::Play( *editorCamera, track );
        CameraAnimator::Update( 0u, 0u, false, {}, 0.f );

        // Opt-out camera ignores alpha; the scene camera previews it
        CameraAnimator::Update( 0u, 0u, false, {}, 1.f );
        CHECK( editorCamera->snapshot()._eye.x == Catch::Approx( 0.f ) );
        CHECK( sceneCamera->snapshot()._eye.x > 0.f );

        // Frozen simulation: alpha (reported as 1 by the kernel) is not applied
        CameraAnimator::Seek( sceneID, 1.f );
        CameraAnimator::Update( 0u, 0u, true, {}, 1.f );
        CHECK( sceneCamera->snapshot()._eye.x == Catch::Approx( 5.f ) );

        // Paused playback: alpha is not applied
        CameraAnimator::SetPaused( sceneID, true );
        CameraAnimator::Seek( sceneID, 0.5f );
        CameraAnimator::Update( 0u, 0u, false, {}, 1.f );
        CHECK( sceneCamera->snapshot()._eye.x == Catch::Approx( 2.5f ) );
    }

    TEST_CASE( "Camera animator applies pending Stop before replacing a playback", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* camera = Camera::CreateCamera( "camera-animator-stop-before-replace", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };
        camera->setEye( { 7.f, 8.f, 9.f } );
        camera->setVerticalFoV( 45.f );

        const CameraPlayOptions restore{ ._endAction = CameraEndAction::RESTORE };
        const CameraPlaybackID eyeId = CameraAnimator::Play( *camera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f ), restore );
        AdvanceAnimator( 0u );
        AdvanceAnimator( g_halfSecondUS );
        CHECK( camera->snapshot()._eye.x == Catch::Approx( 2.5f ) );

        CameraAnimator::Stop( eyeId );

        CameraTrack_ptr fovTrack = std::make_shared<CameraTrack>();
        fovTrack->addFoVKey( 0.f, 60.f );
        fovTrack->addFoVKey( 1.f, 60.f );
        CameraAnimator::Play( *camera, fovTrack, { ._endAction = CameraEndAction::HOLD } );

        AdvanceAnimator( 0u );
        CHECK( camera->snapshot()._eye.distance( { 7.f, 8.f, 9.f } ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        CHECK( camera->snapshot()._fov == Catch::Approx( 60.f ) );
    }

    TEST_CASE( "Camera animator reset drops one camera's playback without restoring over the reset pose", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* playerCamera = Camera::CreateCamera( "camera-animator-reset-player", Camera::Mode::FREE_FLY );
        Camera* editorCamera = Camera::CreateCamera( "camera-animator-reset-editor", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( playerCamera ); Camera::DestroyCamera( editorCamera ); };
        playerCamera->setEye( { 3.f, 4.f, 5.f } );

        const CameraPlayOptions restore{ ._endAction = CameraEndAction::RESTORE };
        const CameraPlaybackID playerID = CameraAnimator::Play( *playerCamera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f ), restore );
        const CameraPlaybackID editorID = CameraAnimator::Play( *editorCamera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f ), restore );
        AdvanceAnimator( 0u );
        AdvanceAnimator( g_secondUS );
        REQUIRE( playerCamera->mode() == Camera::Mode::SCRIPTED );

        // Queued but not yet applied: must not start after the reset
        const CameraPlaybackID queuedID = CameraAnimator::Play( *playerCamera, EyeTrack( { 0.f, 0.f, 0.f }, { 1.f, 0.f, 0.f }, 1.f ), restore );
        CameraAnimator::ResetCamera( *playerCamera );
        playerCamera->setEye( { 1.f, 2.f, 3.f } );

        CHECK( playerCamera->mode() == Camera::Mode::FREE_FLY );
        CHECK_FALSE( CameraAnimator::IsPlaying( playerID ) );
        CHECK_FALSE( CameraAnimator::IsDriving( *playerCamera ) );
        CHECK( CameraAnimator::IsPlaying( editorID ) );
        CHECK( editorCamera->mode() == Camera::Mode::SCRIPTED );
        CHECK_FALSE( CameraAnimator::IsPlaying( queuedID ) );

        AdvanceAnimator( g_halfSecondUS );
        CHECK( playerCamera->snapshot()._eye.distance( { 1.f, 2.f, 3.f } ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
        CHECK( editorCamera->snapshot()._eye.x > 0.f );
    }

    TEST_CASE( "Resetting one camera leaves another camera's queued replacement and stop for Update", "[camera][render_smoke]" )
    {
        const AnimatorScope scope{};
        Camera* playerCamera = Camera::CreateCamera( "camera-animator-reset-retain-player", Camera::Mode::FREE_FLY );
        Camera* otherCamera = Camera::CreateCamera( "camera-animator-reset-retain-other", Camera::Mode::FREE_FLY );
        SCOPE_EXIT { Camera::DestroyCamera( playerCamera ); Camera::DestroyCamera( otherCamera ); };

        const CameraPlayOptions loop{ ._mode = CameraPlayMode::LOOP, ._endAction = CameraEndAction::HOLD };
        const CameraPlaybackID originalID = CameraAnimator::Play( *otherCamera, EyeTrack( { 0.f, 0.f, 0.f }, { 10.f, 0.f, 0.f }, 2.f ), loop );
        AdvanceAnimator( 0u );
        AdvanceAnimator( g_halfSecondUS );
        REQUIRE( CameraAnimator::IsPlaying( originalID ) );

        const CameraPlaybackID replacementID = CameraAnimator::Play( *otherCamera, EyeTrack( { 0.f, 0.f, 0.f }, { 1.f, 0.f, 0.f }, 1.f ), loop );
        CameraAnimator::ResetCamera( *playerCamera );
        CameraAnimator::Stop( replacementID );

        CHECK( CameraAnimator::IsPlaying( originalID ) );
        AdvanceAnimator( 0u );
        CHECK( CameraAnimator::IsPlaying( originalID ) );
        CHECK_FALSE( CameraAnimator::IsPlaying( replacementID ) );
    }

} //namespace Divide
