// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraTrack.h"
#include "Rendering/RenderPass/Headers/ViewAttachment.h"

#define Z_TEST_SIGMA 0.00001f
#define INV_Z_TEST_SIGMA 0.99999f
#include "../../../Assets/Shaders/glsl/common/depthConvention.cmn"

namespace Divide
{
    namespace
    {
        /// The vertex shader's Transform(): scale, rotate as QuaternionRotate does, then translate
        [[nodiscard]] float3 ShaderTransform( const TransformValues& transform, const float3& vertex )
        {
            const float3 scaled = vertex * transform._scale;
            const float3 axis = transform._orientation._elements.xyz;
            const F32 w = transform._orientation._elements.w;
            return transform._translation + scaled + Cross( axis, Cross( axis, scaled ) + scaled * w ) * 2.f;
        }

        [[nodiscard]] float3 ToView( const CameraSnapshot& camera, const float3& world )
        {
            return ( camera._viewMatrix * float4{ world, 1.f } ).xyz;
        }

        void CheckNear( const float3& a, const float3& b )
        {
            CHECK_THAT( a.x, Catch::Matchers::WithinAbs( b.x, 1e-3f ) );
            CHECK_THAT( a.y, Catch::Matchers::WithinAbs( b.y, 1e-3f ) );
            CHECK_THAT( a.z, Catch::Matchers::WithinAbs( b.z, 1e-3f ) );
        }
    }

    TEST_CASE( "A view-attached node keeps its place in front of any camera", "[camera][view_attachment]" )
    {
        Camera camera{ "view-attachment-test", Camera::Mode::FREE_FLY };
        camera.setProjection( 16.f / 9.f, 60.f, float2{ 0.1f, 1000.f } );

        TransformValues viewSpace{};
        viewSpace._translation.set( 0.3f, -0.25f, -0.6f );
        viewSpace._orientation.fromEuler( Angle::to_RADIANS( Angle::DEGREES_F( 10.f ) ), Angle::to_RADIANS( Angle::DEGREES_F( 35.f ) ), Angle::to_RADIANS( Angle::DEGREES_F( -20.f ) ) );
        viewSpace._scale.set( 0.5f );
        const float3 vertex{ 0.1f, 0.2f, -0.7f };
        const float3 expected = ShaderTransform( viewSpace, vertex );

        for ( const float2 look : { float2{ 0.f, 0.f }, float2{ 90.f, 0.f }, float2{ -135.f, 40.f }, float2{ 20.f, -75.f } } )
        {
            CAPTURE( look.x, look.y );
            camera.setEye( 12.f, 3.f, -40.f );
            camera.setOrientation( CameraOrientation( look.x, look.y, 0.f ) );
            camera.updateLookAt();
            const CameraSnapshot& snapshot = camera.snapshot();

            CheckNear( ToView( snapshot, ShaderTransform( PlaceInView( viewSpace, snapshot, ViewAttachment{ ._scale = 1.f } ), vertex ) ), expected );

            // Shrinking moves every point towards the eye along its own view ray, so the image does not change
            constexpr F32 scale = 0.25f;
            CheckNear( ToView( snapshot, ShaderTransform( PlaceInView( viewSpace, snapshot, ViewAttachment{ ._scale = scale } ), vertex ) ) / scale, expected );
        }
    }

    TEST_CASE( "A node draws only in the views it belongs to", "[view_attachment]" )
    {
        constexpr PlayerIndex NONE = ViewAttachment::NO_PLAYER;

        // Attached to the second player: in no other view, shadow or reflection
        STATIC_CHECK( DrawsInView( 1u, NONE, 1u, 1u ) );
        STATIC_CHECK_FALSE( DrawsInView( 1u, NONE, 0u, 0u ) );
        STATIC_CHECK_FALSE( DrawsInView( 1u, NONE, NONE, NONE ) );

        // Hidden from the second player: missing from that view and nowhere else
        STATIC_CHECK_FALSE( DrawsInView( NONE, 1u, 1u, 1u ) );
        STATIC_CHECK( DrawsInView( NONE, 1u, 0u, 0u ) );
        STATIC_CHECK( DrawsInView( NONE, 1u, NONE, NONE ) );

        // A refraction looks from the player's eye without being their view
        STATIC_CHECK_FALSE( DrawsInView( NONE, 1u, NONE, 1u ) );
        STATIC_CHECK( DrawsInView( NONE, 1u, NONE, 0u ) );
        STATIC_CHECK_FALSE( DrawsInView( 1u, NONE, NONE, 1u ) );

        // An ordinary node draws everywhere
        STATIC_CHECK( DrawsInView( NONE, NONE, 0u, 0u ) );
        STATIC_CHECK( DrawsInView( NONE, NONE, NONE, NONE ) );
    }

    TEST_CASE( "A view-attached pose turns the node about the eye in view space", "[camera][view_attachment]" )
    {
        Camera camera{ "view-attachment-pose-test", Camera::Mode::FREE_FLY };
        camera.setProjection( 16.f / 9.f, 60.f, float2{ 0.1f, 1000.f } );
        camera.setEye( -7.f, 2.f, 31.f );
        camera.setOrientation( CameraOrientation( 130.f, -25.f, 0.f ) );
        camera.updateLookAt();

        TransformValues viewSpace{};
        viewSpace._translation.set( 0.f, 0.f, -0.5f );

        ViewAttachment attachment{ ._poseTranslation = float3{ 0.1f, 0.2f, 0.f }, ._scale = 0.5f };
        // A positive turn about the up axis swings the front of the node to the left
        attachment._poseOrientation = quatf( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F( 90.f ) ) );
        const float3 tip{ 0.f, 0.f, -1.f };
        const float3 posed = ToView( camera.snapshot(), ShaderTransform( PlaceInView( viewSpace, camera.snapshot(), attachment ), tip ) ) / attachment._scale;
        CheckNear( posed, float3{ -1.4f, 0.2f, 0.f } );
    }

    TEST_CASE( "View-attached depth is ordered and in front of the world", "[camera][view_attachment][depth_convention]" )
    {
        constexpr F32 nearPlane = 0.1f;
        const float4 worldForward = Camera::Perspective<true, false>( 60.f, 1.f, nearPlane, 1000.f ) * float4{ 0.f, 0.f, -0.25f, 1.f };
        const float4 worldReversed = Camera::Perspective<true, true>( 60.f, 1.f, nearPlane, 1000.f ) * float4{ 0.f, 0.f, -0.25f, 1.f };

        CHECK_FALSE( IS_VIEW_ATTACHED_DEPTH_FORWARD( worldForward.z / worldForward.w ) );
        CHECK_FALSE( IS_VIEW_ATTACHED_DEPTH_REVERSED( worldReversed.z / worldReversed.w ) );

        // An orthographic view has no reserved range
        const mat4<F32> perspective = Camera::Perspective<true, false>( 60.f, 1.f, nearPlane, 1000.f );
        const mat4<F32> orthographic = Camera::Ortho<true, false>( -10.f, 10.f, -10.f, 10.f, nearPlane, 1000.f );
        CHECK( IsViewAttached( DEPTH_REVERSED ? 0.6f : 0.4f, perspective.m ) );
        CHECK_FALSE( IsViewAttached( DEPTH_REVERSED ? 0.6f : 0.4f, orthographic.m ) );

        F32 previousForward = 0.f;
        F32 previousReversed = 1.f;
        // Well inside the camera's near plane up to far beyond any weapon
        for ( const F32 distance : { 0.01f, 0.05f, 0.1f, 0.3f, 2.f } )
        {
            CAPTURE( distance );
            const F32 forward = VIEW_ATTACHED_CLIP_Z_FORWARD( distance ) / distance;
            const F32 reversed = VIEW_ATTACHED_CLIP_Z_REVERSED( distance ) / distance;
            CHECK( forward > previousForward );
            CHECK( reversed < previousReversed );
            CHECK( IS_VIEW_ATTACHED_DEPTH_FORWARD( forward ) );
            CHECK( IS_VIEW_ATTACHED_DEPTH_REVERSED( reversed ) );
            CHECK( forward < worldForward.z / worldForward.w );
            CHECK( reversed > worldReversed.z / worldReversed.w );
            previousForward = forward;
            previousReversed = reversed;
        }
    }
}
