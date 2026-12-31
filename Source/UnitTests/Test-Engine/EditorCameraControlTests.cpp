// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Editor/Headers/EditorCameraControl.h"
#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{
    namespace
    {
        using Drag = EditorCameraControl::Drag;

        constexpr F32 FRAME_SECONDS = 1.f / 60.f;
        constexpr F32 VIEW_HEIGHT   = 1000.f;
        constexpr F32 TOLERANCE     = 0.001f;

        struct EditorView
        {
            EditorView()
            {
                _camera.setProjection( 16.f / 9.f, Angle::DEGREES_F{ 60.f }, { 0.1f, 1000.f } );
                _camera.lookAt( VECTOR3_ZERO, WORLD_Z_NEG_AXIS, WORLD_Y_AXIS );
                _camera.speedFactor().move = 10.f;
            }

            void drag( const Drag drag, const I32 xPixels, const I32 yPixels )
            {
                _control.drag( drag );
                _control.onMouseMoved( _camera, xPixels, yPixels, VIEW_HEIGHT );
                _control.drag( Drag::NONE );
            }

            [[nodiscard]] float3 eye() const { return _camera.snapshot()._eye; }
            [[nodiscard]] float3 forward() { return _camera.viewMatrix().getForwardDirection(); }

            Camera _camera{ "editor-camera-control-test", Camera::Mode::FREE_FLY };
            EditorCameraControl _control;
        };

        void CheckClose( const float3& value, const float3& expected )
        {
            CAPTURE( value.x, value.y, value.z, expected.x, expected.y, expected.z );
            CHECK( value.distance( expected ) < TOLERANCE );
        }

        void CheckProjection( Camera& camera )
        {
            const auto isFinite = []( const F32 value )
            {
                return std::isfinite( value );
            };

            const mat4<F32> projection = camera.projectionMatrix();
            CHECK( std::ranges::all_of( projection.mat, isFinite ) );
            CHECK( std::ranges::all_of( camera.snapshot()._invProjectionMatrix.mat, isFinite ) );
            CHECK( projection.m[0][0] > 0.f );
            CHECK( projection.m[1][1] > 0.f );
        }
    }

    TEST_CASE( "Mouse look turns the editor camera by the distance the mouse moved", "[editor][camera]" )
    {
        const I32 quarterTurn = to_I32( std::round( 90.f / Config::EditorCamera::DEGREES_PER_PIXEL ) );
        const F32 angle = Angle::to_RADIANS( Angle::DEGREES_F{ to_F32( quarterTurn ) * Config::EditorCamera::DEGREES_PER_PIXEL } );

        SECTION( "Right, in one step or in many" )
        {
            EditorView once;
            once.drag( Drag::LOOK, quarterTurn, 0 );
            CheckClose( once.forward(), { std::sin( angle ), 0.f, -std::cos( angle ) } );

            EditorView often;
            for ( I32 i = 0; i < quarterTurn; ++i )
            {
                often.drag( Drag::LOOK, 1, 0 );
            }
            CheckClose( often.forward(), once.forward() );
            CheckClose( often.eye(), VECTOR3_ZERO );
        }

        SECTION( "Down, stopping before the camera tips over" )
        {
            EditorView view;
            view.drag( Drag::LOOK, 0, 100 );
            CHECK( view.forward().y == Catch::Approx( -std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ 100.f * Config::EditorCamera::DEGREES_PER_PIXEL } ) ) ) );

            view.drag( Drag::LOOK, 0, 10'000 );
            CHECK( view.forward().z < 0.f );
            view.drag( Drag::LOOK, 0, -20'000 );
            CHECK( view.forward().y > 0.99f );
            CHECK( view.forward().z < 0.f );
        }

        SECTION( "From straight down, keeping the heading" )
        {
            EditorView view;
            view._camera.lookAt( WORLD_Y_AXIS * 10.f, VECTOR3_ZERO, WORLD_X_AXIS );
            view.drag( Drag::LOOK, 0, -100 );
            const F32 pitch = Angle::to_RADIANS( Angle::DEGREES_F{ 100.f * Config::EditorCamera::DEGREES_PER_PIXEL - Config::EditorCamera::MAX_PITCH_DEGREES } );
            CheckClose( view.forward(), { std::cos( pitch ), std::sin( pitch ), 0.f } );
            CheckClose( view.eye(), WORLD_Y_AXIS * 10.f );
        }
    }

    TEST_CASE( "The editor camera handles all input between two updates in order", "[editor][camera]" )
    {
        EditorView view;

        SECTION( "Panning after a turn follows the new right direction" )
        {
            view.drag( Drag::LOOK, to_I32( std::round( 90.f / Config::EditorCamera::DEGREES_PER_PIXEL ) ), 0 );
            const float3 right = view._camera.viewMatrix().getRightDirection();
            CHECK( right.z > 0.99f );
            view.drag( Drag::PAN, 40, 0 );
            CHECK( view.eye().length() > 0.1f );
            CheckClose( Normalized( view.eye() ), right * -1.f );
        }

        SECTION( "Panning before a turn follows the old one" )
        {
            view.drag( Drag::PAN, 40, 0 );
            const float3 eye = view.eye();
            CHECK( eye.x < -0.1f );
            view.drag( Drag::LOOK, 300, 0 );
            CheckClose( view.eye(), eye );
        }

        SECTION( "Showing something after a pan puts it in the centre" )
        {
            const float3 centre{ 40.f, 3.f, 12.f };
            view.drag( Drag::PAN, 100, 0 );
            view._control.frame( view._camera, BoundingSphere{ centre, 5.f } );
            view._control.update( view._camera, FRAME_SECONDS );
            CheckClose( view.eye() + view.forward() * view._control.pivotDistance(), centre );
        }
    }

    TEST_CASE( "The editor camera flies only while it looks around", "[editor][camera]" )
    {
        const auto fly = []( EditorView& view, const F32 seconds, const F32 frameSeconds )
        {
            for ( I32 i = 0; i < to_I32( std::round( seconds / frameSeconds ) ); ++i )
            {
                view._control.update( view._camera, frameSeconds );
            }
        };

        CHECK( EditorCameraControl::IsFlyKey( Input::KeyCode::KC_W ) );
        CHECK_FALSE( EditorCameraControl::IsFlyKey( Input::KeyCode::KC_F ) );
        CHECK_FALSE( EditorCameraControl::IsFlyKey( Input::KeyCode::KC_LSHIFT ) );

        EditorView view;
        view._control.onKey( Input::KeyCode::KC_W, true );

        fly( view, 1.f, FRAME_SECONDS );
        CheckClose( view.eye(), VECTOR3_ZERO );

        view._control.drag( Drag::LOOK );
        fly( view, 1.f, FRAME_SECONDS );
        CHECK( view.eye().z == Catch::Approx( -10.f ).margin( 1.f ) );

        SECTION( "The distance does not depend on the frame rate" )
        {
            EditorView slow;
            slow._control.onKey( Input::KeyCode::KC_W, true );
            slow._control.drag( Drag::LOOK );
            fly( slow, 1.f, 1.f / 20.f );
            CHECK( slow.eye().z == Catch::Approx( view.eye().z ).margin( 0.4f ) );
        }

        SECTION( "Shift is faster" )
        {
            const F32 start = view.eye().z;
            view._control.onKey( Input::KeyCode::KC_LSHIFT, true );
            fly( view, 1.f, FRAME_SECONDS );
            CHECK( start - view.eye().z == Catch::Approx( 10.f * Config::EditorCamera::FAST_FACTOR ).margin( 4.f ) );
        }

        SECTION( "It comes to rest after the mouse button is released" )
        {
            view._control.drag( Drag::NONE );
            fly( view, 1.f, FRAME_SECONDS );
            const float3 rest = view.eye();
            fly( view, 1.f, FRAME_SECONDS );
            CHECK( view.eye() == rest );
        }
    }

    TEST_CASE( "Orbiting keeps the distance to the point the editor camera looks at", "[editor][camera]" )
    {
        EditorView view;
        view._control.frame( view._camera, BoundingSphere{ float3{ 5.f, 2.f, -20.f }, 2.f } );
        const F32 distance = view.eye().distance( { 5.f, 2.f, -20.f } );

        view.drag( Drag::ORBIT, 300, 120 );
        CHECK( view.eye().distance( { 5.f, 2.f, -20.f } ) == Catch::Approx( distance ) );
        CheckClose( view.eye() + view.forward() * distance, { 5.f, 2.f, -20.f } );
        CHECK( view.eye().y > 2.f );
    }

    TEST_CASE( "Panning keeps what the editor camera looks at under the cursor", "[editor][camera]" )
    {
        EditorView view;
        view._control.frame( view._camera, BoundingSphere{ float3{ 0.f, 0.f, -20.f }, 2.f } );
        const Rect<I32> viewport{ 0, 0, 1778, 1000 };
        view._camera.updateLookAt();
        const float2 before = view._camera.project( { 0.f, 0.f, -20.f }, viewport );

        view.drag( Drag::PAN, 100, 0 );
        view._camera.updateLookAt();
        const float2 after = view._camera.project( { 0.f, 0.f, -20.f }, viewport );
        CHECK( after.x - before.x == Catch::Approx( 100.f ).margin( 1.f ) );
        CHECK( after.y - before.y == Catch::Approx( 0.f ).margin( 1.f ) );
    }

    TEST_CASE( "The wheel moves the editor camera by a share of the distance", "[editor][camera]" )
    {
        EditorView view;
        view._control.frame( view._camera, BoundingSphere{ float3{ 0.f, 0.f, -100.f }, 10.f } );
        const F32 distance = view._control.pivotDistance();

        view._control.onWheel( view._camera, 3 );
        CHECK( view._control.pivotDistance() == Catch::Approx( distance / std::pow( Config::EditorCamera::ZOOM_FACTOR, 3.f ) ) );
        CHECK( view.eye().distance( { 0.f, 0.f, -100.f } ) == Catch::Approx( view._control.pivotDistance() ) );
        view._control.onWheel( view._camera, -3 );
        CHECK( view._control.pivotDistance() == Catch::Approx( distance ) );

        SECTION( "It never gets stuck" )
        {
            view._control.onWheel( view._camera, 100 );
            const F32 closest = view.eye().z;
            view._control.onWheel( view._camera, 1 );
            CHECK( view.eye().z < closest );
        }

        SECTION( "Zooming in on something small gets closer to it" )
        {
            const float3 centre{ 0.f, 0.f, -20.f };
            view._control.frame( view._camera, BoundingSphere{ centre, 0.05f } );
            const F32 framed = view.eye().distance( centre );
            view._control.onWheel( view._camera, 1 );
            CHECK( view.eye().distance( centre ) < framed );
        }

        SECTION( "It changes the speed while the camera looks around, within limits" )
        {
            const float3 eye = view.eye();
            view._control.drag( Drag::LOOK );
            view._control.onWheel( view._camera, 1 );
            CHECK( view._camera.speedFactor().move == Catch::Approx( 10.f * Config::EditorCamera::SPEED_FACTOR ) );
            CHECK( view._control.showSpeed() );
            view._control.onWheel( view._camera, 1000 );
            CHECK( view._camera.speedFactor().move == Config::EditorCamera::MAX_SPEED );
            view._control.onWheel( view._camera, -1000 );
            CHECK( view._camera.speedFactor().move == Config::EditorCamera::MIN_SPEED );
            CHECK( view.eye() == eye );
        }
    }

    TEST_CASE( "Showing something fits it into the editor camera's view", "[editor][camera]" )
    {
        const F32 aspectRatio = GENERATE( 16.f / 9.f, 0.5f );
        CAPTURE( aspectRatio );
        EditorView view;
        view._camera.setAspectRatio( aspectRatio );
        const float3 centre{ 40.f, 3.f, 12.f };

        const float3 forward = view.forward();
        view._control.frame( view._camera, BoundingSphere{ centre, 5.f } );
        CheckClose( view.forward(), forward );
        view._camera.updateLookAt();
        CHECK( view._camera.getFrustum().ContainsSphere( centre, 4.9f ) == FrustumCollision::FRUSTUM_IN );

        SECTION( "The whole scene is seen from above" )
        {
            view._control.frameFromHome( view._camera, BoundingSphere{ centre, 50.f } );
            CHECK( view.forward().y == Catch::Approx( std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ Config::EditorCamera::HOME_PITCH_DEGREES } ) ) ) );
            CheckClose( view.eye() + view.forward() * view._control.pivotDistance(), centre );
        }

        SECTION( "The far plane moves out for something large, and only then" )
        {
            constexpr F32 RADIUS = 50.f;
            constexpr F32 SCENE_FAR_PLANE = 60.f;
            view._camera.setProjection( float2{ 0.1f, SCENE_FAR_PLANE } );
            view._control.frame( view._camera, BoundingSphere{ centre, 1.f } );
            CHECK( view._camera.snapshot()._zPlanes.max == SCENE_FAR_PLANE );

            view._control.frame( view._camera, BoundingSphere{ centre, RADIUS } );
            view._camera.updateLookAt();
            CHECK( view._camera.getFrustum().ContainsSphere( centre, RADIUS * 0.98f ) == FrustumCollision::FRUSTUM_IN );
            CHECK( view._camera.snapshot()._zPlanes.min == 0.1f );
        }

        SECTION( "A node without a size gets some space around it" )
        {
            view._control.frame( view._camera, BoundingSphere{ centre, 0.f } );
            CHECK( view.eye().distance( centre ) > Config::EditorCamera::DEFAULT_FRAMED_RADIUS );
        }
    }

    TEST_CASE( "A scene opens with a view of its objects", "[editor][camera]" )
    {
        const auto box = []( const float3& centre, const F32 halfSize )
        {
            return BoundingBox{ centre - float3{ halfSize }, centre + float3{ halfSize } };
        };
        const BoundingBox ground = box( VECTOR3_ZERO, 1000.f );

        SECTION( "The ground does not count next to small objects" )
        {
            const std::array<BoundingBox, 3> objects{ box( { 10.f, 1.f, 0.f }, 1.f ), ground, box( { 30.f, 1.f, 0.f }, 1.f ) };
            const BoundingSphere overview = OverviewBounds( objects );
            CheckClose( overview._sphere.center, { 20.f, 1.f, 0.f } );
            CHECK( overview._sphere.radius < 15.f );

            const BoundingSphere oneObject = OverviewBounds( std::span{ objects }.first( 2u ) );
            CheckClose( oneObject._sphere.center, { 10.f, 1.f, 0.f } );
        }

        SECTION( "One object far from the others does not count" )
        {
            const std::array<BoundingBox, 4> objects{ box( { 0.f, 900.f, 0.f }, 1.f ), box( VECTOR3_ZERO, 1.f ), box( { 20.f, 0.f, 0.f }, 1.f ), box( { 0.f, 0.f, 20.f }, 1.f ) };
            const BoundingSphere overview = OverviewBounds( objects );
            CheckClose( overview._sphere.center, { 10.f, 0.f, 10.f } );
        }

        SECTION( "Two objects near each other both count" )
        {
            const std::array<BoundingBox, 2> objects{ box( VECTOR3_ZERO, 1.f ), box( { 30.f, 0.f, 0.f }, 1.f ) };
            CheckClose( OverviewBounds( objects )._sphere.center, { 15.f, 0.f, 0.f } );
        }

        SECTION( "The ground counts when there is nothing else, from a limited distance" )
        {
            const BoundingSphere overview = OverviewBounds( std::span{ &ground, 1u } );
            CheckClose( overview._sphere.center, VECTOR3_ZERO );
            CHECK( overview._sphere.radius == Config::EditorCamera::MAX_OVERVIEW_RADIUS );
        }

        SECTION( "A scene without objects has no size" )
        {
            CHECK( OverviewBounds( {} )._sphere.radius == 0.f );
        }
    }

    TEST_CASE( "Values typed into the camera fields keep the projection usable", "[editor][camera]" )
    {
        EditorView            view;
        Camera&               camera   = view._camera;
        const CameraSnapshot& snapshot = camera.snapshot();

        SECTION( "Aspect ratio" )
        {
            const F32 tooSmall = GENERATE( 0.f, -2.f );
            SetCameraLens( camera, CameraLensField::ASPECT_RATIO, tooSmall );
            CHECK( snapshot._aspectRatio == 0.1f );
            CheckProjection( camera );

            SetCameraLens( camera, CameraLensField::ASPECT_RATIO, 1000.f );
            CHECK( snapshot._aspectRatio == 10.f );
            CheckProjection( camera );

            SetCameraLens( camera, CameraLensField::ASPECT_RATIO, 0.5f );
            CHECK( snapshot._aspectRatio == 0.5f );
        }

        SECTION( "Vertical field of view" )
        {
            const F32 tooSmall = GENERATE( 0.f, -60.f );
            SetCameraLens( camera, CameraLensField::VERTICAL_FOV, tooSmall );
            CHECK( snapshot._fov.value == 1.f );
            CheckProjection( camera );

            const F32 tooLarge = GENERATE( 180.f, 360.f );
            SetCameraLens( camera, CameraLensField::VERTICAL_FOV, tooLarge );
            CHECK( snapshot._fov.value == 179.f );
            CheckProjection( camera );

            SetCameraLens( camera, CameraLensField::VERTICAL_FOV, 75.f );
            CHECK( snapshot._fov.value == 75.f );
        }

        SECTION( "Near plane" )
        {
            const F32 tooSmall = GENERATE( 0.f, -5.f );
            SetCameraLens( camera, CameraLensField::NEAR_PLANE, tooSmall );
            CHECK( snapshot._zPlanes.min == Camera::s_minNearZ );
            CheckProjection( camera );

            const F32 tooLarge = GENERATE( 1000.f, 5000.f );
            SetCameraLens( camera, CameraLensField::NEAR_PLANE, tooLarge );
            CHECK( snapshot._zPlanes.min > 900.f );
            CHECK( snapshot._zPlanes.min < 1000.f );
            CHECK( snapshot._zPlanes.max == 1000.f );
            CheckProjection( camera );
        }

        SECTION( "The near plane never moves the far plane" )
        {
            constexpr F32 CLOSE_FAR_PLANE = 0.05f;
            camera.setProjection( float4{ -5.f, 5.f, -5.f, 5.f }, float2{ 0.01f, CLOSE_FAR_PLANE } );
            SetCameraLens( camera, CameraLensField::NEAR_PLANE, 0.1f );
            CHECK( snapshot._zPlanes.min > 0.f );
            CHECK( snapshot._zPlanes.min < CLOSE_FAR_PLANE );
            CHECK( snapshot._zPlanes.max == CLOSE_FAR_PLANE );
            CheckProjection( camera );

            camera.setProjection( float4{ -5.f, 5.f, -5.f, 5.f }, float2{ -1.f, 0.f } );
            SetCameraLens( camera, CameraLensField::NEAR_PLANE, -0.5f );
            CHECK( snapshot._zPlanes.min == -0.5f );
            CHECK( snapshot._zPlanes.max == 0.f );
            CheckProjection( camera );
        }

        SECTION( "The near plane of an orthographic camera can move behind it" )
        {
            camera.setProjection( float4{ -5.f, 5.f, -5.f, 5.f }, float2{ -1.f, 1.f } );
            for ( const F32 nearPlane : { 0.f, -0.5f } )
            {
                SetCameraLens( camera, CameraLensField::NEAR_PLANE, nearPlane );
                CHECK( snapshot._zPlanes.min == nearPlane );
                CheckProjection( camera );
            }
        }

        SECTION( "Far plane" )
        {
            const F32 nearPlane = GENERATE( 0.1f, 50.f, 5.0e8f );
            const F32 tooSmall  = GENERATE( 0.f, -5.f, 0.1f );
            CAPTURE( nearPlane, tooSmall );
            camera.setProjection( float2{ nearPlane, 1.0e9f } );
            SetCameraLens( camera, CameraLensField::FAR_PLANE, tooSmall );
            CHECK( snapshot._zPlanes.min == nearPlane );
            CHECK( snapshot._zPlanes.max > nearPlane );
            CheckProjection( camera );

            SetCameraLens( camera, CameraLensField::FAR_PLANE, std::numeric_limits<F32>::max() );
            CHECK( snapshot._zPlanes.max > nearPlane );
            CheckProjection( camera );
        }

        SECTION( "The near plane stays when the far plane leaves no room for another value" )
        {
            const F32 typed = GENERATE( 0.f, 0.05f, 5.f );
            camera.setProjection( float2{ 0.1f, 0.105f } );
            SetCameraLens( camera, CameraLensField::NEAR_PLANE, typed );
            CHECK( snapshot._zPlanes.min == 0.1f );
            CHECK( snapshot._zPlanes.max == 0.105f );
            CheckProjection( camera );
        }

        SECTION( "An edit that changes nothing keeps a ready-made projection" )
        {
            const float2 zPlanes{ 0.1f, 0.105f };

            mat4<F32> projection = snapshot._projectionMatrix;
            projection.m[2][0]   = 0.2f;
            camera.setProjection( projection, zPlanes, false );
            SetCameraLens( camera, CameraLensField::NEAR_PLANE, 5.f );
            CHECK( camera.projectionMatrix() == projection );
        }

        SECTION( "The far plane stays when the near plane leaves no room for another value" )
        {
            const F32 typed = GENERATE( 0.f, 9.96e8f, 2.0e9f );
            camera.setProjection( float2{ 9.95e8f, 1.0e9f } );
            SetCameraLens( camera, CameraLensField::FAR_PLANE, typed );
            CHECK( snapshot._zPlanes.min == 9.95e8f );
            CHECK( snapshot._zPlanes.max == 1.0e9f );
        }

        SECTION( "The far plane of a perspective camera leaves room for the lowest near plane" )
        {
            camera.setProjection( float2{ 0.01f, 80.f } );
            SetCameraLens( camera, CameraLensField::FAR_PLANE, 0.f );
            CHECK( snapshot._zPlanes.min == 0.01f );
            SetCameraLens( camera, CameraLensField::NEAR_PLANE, 0.f );
            CHECK( snapshot._zPlanes.min == Camera::s_minNearZ );
            CheckProjection( camera );
        }

        SECTION( "The far plane of a shadow camera changes without its near plane" )
        {
            constexpr F32 SHADOW_NEAR_PLANE = 0.0001f;
            camera.setProjection( float4{ -5.f, 5.f, -5.f, 5.f }, float2{ SHADOW_NEAR_PLANE, 80.f } );
            SetCameraLens( camera, CameraLensField::FAR_PLANE, 0.f );
            CHECK( snapshot._isOrthoCamera );
            CHECK( snapshot._zPlanes.min == SHADOW_NEAR_PLANE );
            CHECK( snapshot._zPlanes.max > SHADOW_NEAR_PLANE );
            CheckProjection( camera );
        }

        SECTION( "The clip planes of a camera with a ready-made orthographic projection" )
        {
            const float2 zPlanes{ 0.1f, 80.f };

            const mat4<F32> projection = Camera::Ortho( -6.f,          //left
                                                        2.f,           //right
                                                        -4.f,          //bottom
                                                        4.f,           //top
                                                        zPlanes.min,   //zNear
                                                        zPlanes.max ); //zFar
            camera.setProjection( projection, zPlanes, true );
            CHECK( camera.orthoRect().compare( float4{ -6.f, 2.f, -4.f, 4.f }, TOLERANCE ) );

            SetCameraLens( camera, CameraLensField::FAR_PLANE, 40.f );
            CHECK( snapshot._zPlanes.max == 40.f );
            CHECK( camera.orthoRect().compare( float4{ -6.f, 2.f, -4.f, 4.f }, TOLERANCE ) );
            CheckProjection( camera );
        }

        SECTION( "A restored value may be outside the limits" )
        {
            camera.setProjection( 16.f / 9.f, Angle::DEGREES_F{ 60.f }, { 1.f, 1000.f } );
            RestoreCameraLens( camera, CameraLensField::NEAR_PLANE, 0.01f );
            CHECK( snapshot._zPlanes.min == 0.01f );
            RestoreCameraLens( camera, CameraLensField::ASPECT_RATIO, 12.f );
            CHECK( snapshot._aspectRatio == 12.f );
            CheckProjection( camera );
        }

        SECTION( "A restored plane stays on its side of the other one" )
        {
            camera.setProjection( 16.f / 9.f, Angle::DEGREES_F{ 60.f }, { 10.f, 50.f } );
            RestoreCameraLens( camera, CameraLensField::NEAR_PLANE, 80.f );
            CHECK( snapshot._zPlanes.min < snapshot._zPlanes.max );
            CheckProjection( camera );
            RestoreCameraLens( camera, CameraLensField::FAR_PLANE, 5.f );
            CHECK( snapshot._zPlanes.min < snapshot._zPlanes.max );
            CheckProjection( camera );
        }

        SECTION( "An orthographic rectangle needs a width and a height" )
        {
            const float4 rect{ -5.f, 5.f, -4.f, 4.f };
            camera.setProjection( rect, float2{ 0.1f, 80.f } );
            SetCameraOrthoRect( camera, float4{ 5.f, 5.f, -4.f, 4.f } );
            CHECK( camera.orthoRect() == rect );
            SetCameraOrthoRect( camera, float4{ -5.f, 5.f, 4.f, 4.f } );
            CHECK( camera.orthoRect() == rect );
            CheckProjection( camera );

            const float4 narrow{ -0.0001f, 0.0001f, -4.f, 4.f };
            SetCameraOrthoRect( camera, narrow );
            CHECK( camera.orthoRect() == narrow );
            CheckProjection( camera );
        }
    }
} //namespace Divide
