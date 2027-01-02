// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "ECS/Components/Headers/BoundsUpdateState.h"
#include "ECS/Systems/Headers/TransformHierarchy.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingSphere.h"
#include "Rendering/Camera/Headers/Camera.h"

namespace Divide
{
    TEST_CASE( "Picking rays preserve origin and intersect parallel box slabs", "[bounds][raycast]" )
    {
        const OBB box{ BoundingBox{ -1.f, -1.f, -1.f, 1.f, 1.f, 1.f } };
        Ray ray{};
        ray._origin = float4{ -5.f, 0.f, 0.f, 1.f };
        ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
        const IntersectionRay intersectionRay = GetIntersectionRay(ray);
        const RayResult hit = box.intersect(intersectionRay, 0.f, 10.f);
        REQUIRE(hit.hit);
        CHECK(hit.dist == Catch::Approx(4.f));
        CHECK_FALSE(hit.inside);
        CHECK_FALSE(box.intersect(intersectionRay, 0.f, 3.f).hit);

        ray._origin = float4{ -5.f, 2.f, 0.f, 1.f };
        CHECK_FALSE(box.intersect(GetIntersectionRay(ray), 0.f, 10.f).hit);
        ray._origin = float4{ 0.f, 0.f, 0.f, 1.f };
        const RayResult inside = box.intersect(GetIntersectionRay(ray), 0.f, 10.f);
        REQUIRE(inside.hit);
        CHECK(inside.inside);
        CHECK(inside.dist == Catch::Approx(0.f));
        CHECK(box.intersect(intersectionRay, 4.5f, 10.f).dist == Catch::Approx(4.5f));

        ray._origin = float4{ -5.f, 3.f, 0.f, 1.f };
        ray._direction = float4{ 1.f, -0.1f, 0.f, 0.f };
        CHECK_FALSE(box.intersect(GetIntersectionRay(ray), 0.f, 100.f).hit);

        const OBB thinBox{ BoundingBox{ -0.001f, -0.5f, -0.5f, 0.001f, 0.5f, 0.5f } };
        ray._origin = float4{ 0.0009f, -2000.f, 0.f, 1.f };
        ray._direction = float4{ 1e-7f, 1.f, 0.f, 0.f };
        CHECK_FALSE(thinBox.intersect(GetIntersectionRay(ray), 0.f, 3000.f).hit);
    }

    TEST_CASE( "Camera lookAt preserves a world-space eye and orientation", "[camera][render_smoke]" )
    {
        Camera camera{ "camera-look-at-test", Camera::Mode::STATIC };
        const float3 eye{ 17.f, 3.f, -11.f };
        const float3 target{ 22.f, 5.f, -4.f };
        const float3 up{ 0.f, 1.f, 0.f };
        const mat4<F32> expected = Camera::LookAt( eye, target, up );
        const mat4<F32> actual = camera.lookAt( eye, target, up );

        CHECK( camera.snapshot()._eye.x == Catch::Approx( eye.x ).margin( 0.0001f ) );
        CHECK( camera.snapshot()._eye.y == Catch::Approx( eye.y ).margin( 0.0001f ) );
        CHECK( camera.snapshot()._eye.z == Catch::Approx( eye.z ).margin( 0.0001f ) );
        for ( size_t i = 0u; i < 16u; ++i )
        {
            CAPTURE( i );
            CHECK( actual.mat[i] == Catch::Approx( expected.mat[i] ).margin( 0.0001f ) );
        }

        const float4 viewEye = actual * float4{ eye.x, eye.y, eye.z, 1.f };
        const float4 viewTarget = actual * float4{ target.x, target.y, target.z, 1.f };
        CHECK( viewEye.x == Catch::Approx( 0.f ).margin( 0.0001f ) );
        CHECK( viewEye.y == Catch::Approx( 0.f ).margin( 0.0001f ) );
        CHECK( viewEye.z == Catch::Approx( 0.f ).margin( 0.0001f ) );
        CHECK( viewTarget.x == Catch::Approx( 0.f ).margin( 0.0001f ) );
        CHECK( viewTarget.y == Catch::Approx( 0.f ).margin( 0.0001f ) );
        CHECK( viewTarget.z < 0.f );

        const float3 offset{ -2.f, 4.f, 1.f };
        camera.setEye( eye + offset );
        const mat4<F32> moved = camera.viewMatrix();
        const mat4<F32> expectedMoved = Camera::LookAt( eye + offset, target + offset, up );
        for ( size_t i = 0u; i < 16u; ++i )
        {
            CAPTURE( i );
            CHECK( moved.mat[i] == Catch::Approx( expectedMoved.mat[i] ).margin( 0.0001f ) );
        }
    }

    TEST_CASE( "Mutable camera view projection refreshes before frustum updates", "[camera][render_smoke]" )
    {
        Camera camera{ "camera-view-projection-test", Camera::Mode::STATIC };
        camera.lookAt( float3{ 2.f, 3.f, 8.f }, float3{ 0.f, 0.f, 0.f }, float3{ 0.f, 1.f, 0.f } );
        camera.setProjection( 1.f, 60.f, float2{ 0.1f, 100.f } );
        REQUIRE( camera.updateLookAt() );

        const auto checkCombined = [&]()
        {
            const mat4<F32> actual = camera.viewProjectionMatrix();
            const mat4<F32> expected = mat4<F32>::Multiply( camera.projectionMatrix(), camera.viewMatrix() );
            for ( size_t i = 0u; i < 16u; ++i )
            {
                CAPTURE( i );
                CHECK( actual.mat[i] == Catch::Approx( expected.mat[i] ).margin( 0.0001f ) );
            }
            return actual;
        };

        const mat4<F32> initial = checkCombined();
        camera.setEye( float3{ 5.f, 4.f, 7.f } );
        const mat4<F32> afterView = checkCombined();
        CHECK( afterView.mat[12] != Catch::Approx( initial.mat[12] ) );

        REQUIRE( camera.updateLookAt() );
        camera.setProjection( 1.6f, 45.f, float2{ 0.2f, 250.f } );
        const mat4<F32> afterProjection = checkCombined();
        CHECK( afterProjection.mat[0] != Catch::Approx( afterView.mat[0] ) );

        REQUIRE( camera.updateLookAt() );
        camera.lookAt( float3{ -6.f, 4.f, 9.f }, float3{ 1.f, 1.f, 0.f }, float3{ 0.f, 1.f, 0.f } );
        camera.setProjection( 1.2f, 75.f, float2{ 0.5f, 500.f } );
        const mat4<F32> afterBoth = checkCombined();
        CHECK( afterBoth.mat[0] != Catch::Approx( afterProjection.mat[0] ) );
    }

    TEST_CASE( "Only reflected cameras are mirrored views", "[camera][reflection]" )
    {
        Camera camera{ "camera-mirrored-view-test", Camera::Mode::STATIC };
        camera.lookAt( float3{ 2.f, 3.f, 8.f }, float3{ 0.f, 0.f, 0.f }, float3{ 0.f, 1.f, 0.f } );
        CHECK_FALSE( Camera::IsMirroredView( camera.viewMatrix() ) );

        camera.setReflection( Plane<F32>( WORLD_Y_AXIS, 0.5f ) );
        CHECK( Camera::IsMirroredView( camera.viewMatrix() ) );

        camera.clearReflection();
        CHECK_FALSE( Camera::IsMirroredView( camera.viewMatrix() ) );

        // Cube captures orient every face with lookAt, including the faces that look straight up or down
        CHECK_FALSE( Camera::IsMirroredView( Camera::LookAt( VECTOR3_ZERO, WORLD_Y_NEG_AXIS, WORLD_Z_NEG_AXIS ) ) );
        CHECK_FALSE( Camera::IsMirroredView( Camera::LookAt( VECTOR3_ZERO, WORLD_Y_AXIS, WORLD_Z_AXIS ) ) );
    }

    TEST_CASE( "Cropped projections draw part of the view across the whole viewport", "[camera][reflection]" )
    {
        Camera camera{ "camera-projection-crop-test", Camera::Mode::STATIC };
        camera.lookAt( float3{ 2.f, 3.f, 8.f }, float3{ 0.f, 0.f, 0.f }, float3{ 0.f, 1.f, 0.f } );
        camera.setProjection( 1.5f, 60.f, float2{ 0.1f, 100.f } );
        REQUIRE( camera.updateLookAt() );

        const auto clipOf = []( const mat4<F32>& viewProjection, const float3& point )
        {
            return viewProjection * float4{ point, 1.f };
        };
        const auto checkMatrix = []( const mat4<F32>& actual, const mat4<F32>& expected )
        {
            for ( size_t i = 0u; i < 16u; ++i )
            {
                CAPTURE( i );
                CHECK( actual.mat[i] == Catch::Approx( expected.mat[i] ).margin( 0.0001f ) );
            }
        };

        const mat4<F32> fullProjection = camera.projectionMatrix();
        const mat4<F32> fullViewProjection = mat4<F32>::Multiply( fullProjection, camera.viewMatrix() );
        const float3 point{ 0.3f, 0.6f, -0.2f };
        const float4 fullClip = clipOf( fullViewProjection, point );

        // Centred on (0, 0.5), with half extents of (0.5, 0.25)
        camera.setProjectionCrop( float2{ -0.5f, 0.25f }, float2{ 0.5f, 0.75f } );
        REQUIRE( camera.updateLookAt() );

        // The crop rectangle's part of the view now spans the whole of NDC; depth and w do not change
        const float4 croppedClip = clipOf( mat4<F32>::Multiply( camera.projectionMatrix(), camera.viewMatrix() ), point );
        CHECK( croppedClip.x / croppedClip.w == Catch::Approx( (fullClip.x / fullClip.w - 0.f) / 0.5f ).margin( 0.0001f ) );
        CHECK( croppedClip.y / croppedClip.w == Catch::Approx( (fullClip.y / fullClip.w - 0.5f) / 0.25f ).margin( 0.0001f ) );
        CHECK( croppedClip.z == Catch::Approx( fullClip.z ).margin( 0.0001f ) );
        CHECK( croppedClip.w == Catch::Approx( fullClip.w ).margin( 0.0001f ) );
        checkMatrix( Camera::FullViewProjection( camera.snapshot() ), fullViewProjection );

        // The frustum follows the crop: the view's centre lies below it
        I8 planeCache = -1;
        CHECK( camera.getFrustum().ContainsSphere( float3{ 0.f, 0.f, 0.f }, 0.01f, planeCache ) == FrustumCollision::FRUSTUM_OUT );

        // A new crop replaces the old one rather than narrowing it further
        camera.setProjectionCrop( float2{ -1.f, -1.f }, float2{ 0.f, 0.f } );
        checkMatrix( camera.projectionMatrix(), mat4<F32>::Multiply( Camera::ProjectionCropMatrix( float4{ -1.f, -1.f, 0.f, 0.f } ), fullProjection ) );

        // Rebuilding for a new aspect ratio keeps the crop
        camera.setAspectRatio( 2.f );
        REQUIRE( camera.updateLookAt() );
        CHECK( camera.snapshot()._projectionCrop == float4{ -1.f, -1.f, 0.f, 0.f } );
        checkMatrix( camera.projectionMatrix(),
                     mat4<F32>::Multiply( Camera::ProjectionCropMatrix( float4{ -1.f, -1.f, 0.f, 0.f } ), Camera::Perspective( 60.f, 2.f, 0.1f, 100.f ) ) );

        // Copies keep it, and setting a projection clears it
        Camera copy{ "camera-projection-crop-copy", Camera::Mode::STATIC };
        copy.fromCamera( camera );
        CHECK( copy.snapshot()._projectionCrop == float4{ -1.f, -1.f, 0.f, 0.f } );
        checkMatrix( copy.projectionMatrix(), camera.projectionMatrix() );

        camera.setProjection( 1.5f, 60.f, float2{ 0.1f, 100.f } );
        CHECK( camera.snapshot()._projectionCrop == float4{ -1.f, -1.f, 1.f, 1.f } );
        checkMatrix( camera.projectionMatrix(), fullProjection );
    }

    TEST_CASE( "Camera copies keep the source's projection", "[camera]" )
    {
        // Depth is left out because it follows the depth convention. A perspective projection gives w = -z, an orthographic one w = 1.
        const auto checkProjected = []( const mat4<F32>& projection, const float3& viewPoint, const float2& clipXY, const F32 clipW )
        {
            CAPTURE( viewPoint.x, viewPoint.y, viewPoint.z );
            const float4 clip = projection * float4{ viewPoint, 1.f };
            CHECK( clip.x == Catch::Approx( clipXY.x ).margin( 0.0001f ) );
            CHECK( clip.y == Catch::Approx( clipXY.y ).margin( 0.0001f ) );
            CHECK( clip.w == Catch::Approx( clipW ).margin( 0.0001f ) );
        };
        const auto checkSameMatrix = []( const mat4<F32>& actual, const mat4<F32>& expected )
        {
            for ( size_t i = 0u; i < 16u; ++i )
            {
                CAPTURE( i );
                CHECK( actual.mat[i] == expected.mat[i] );
            }
        };

        // A 90 degree vertical field of view at an aspect ratio of 2 reaches x = 2 and y = 1 at a depth of 1
        const F32    aspectRatio = 2.f;
        const F32    verticalFoV = 90.f;
        const float2 zPlanes{ 1.f, 5.f };
        // Left, right, bottom, top: 8 wide and 4 high, centred on (2, 1)
        const float4 orthoRect{ -2.f, 6.f, -1.f, 3.f };

        // An off-centre perspective projection that no field of view and aspect ratio can rebuild
        mat4<F32> offCentre{ MAT4_ZERO };
        offCentre.m[0][0] =  0.75f;
        offCentre.m[1][1] =  1.25f;
        offCentre.m[2][0] =  0.2f;
        offCentre.m[2][1] = -0.1f;
        offCentre.m[2][2] = -1.25f;
        offCentre.m[2][3] = -1.f;
        offCentre.m[3][2] = -2.5f;

        SECTION( "An orthographic camera copies into a perspective one" )
        {
            Camera source{ "camera-copy-ortho-source", Camera::Mode::STATIC };
            source.setProjection( orthoRect, zPlanes );

            Camera copy{ "camera-copy-ortho-target", Camera::Mode::STATIC };
            copy.setProjection( aspectRatio, verticalFoV, zPlanes );
            copy.fromCamera( source );

            CHECK( copy.snapshot()._isOrthoCamera );
            CHECK_FALSE( copy.snapshot()._hasCustomProjection );
            CHECK( copy.orthoRect() == orthoRect );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 6.f, 3.f, -1.f }, float2{ 1.f, 1.f }, 1.f );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 2.f, 1.f, -4.f }, float2{ 0.f, 0.f }, 1.f );

            // The copy rebuilds as an orthographic camera too
            copy.setZPlanes( float2{ 2.f, 10.f } );
            REQUIRE( copy.updateLookAt() );
            CHECK( copy.snapshot()._isOrthoCamera );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ -2.f, -1.f, -8.f }, float2{ -1.f, -1.f }, 1.f );
        }

        SECTION( "A perspective camera copies into an orthographic one" )
        {
            Camera source{ "camera-copy-perspective-source", Camera::Mode::STATIC };
            source.setProjection( aspectRatio, verticalFoV, zPlanes );

            Camera copy{ "camera-copy-perspective-target", Camera::Mode::STATIC };
            copy.setProjection( orthoRect, zPlanes );
            copy.fromCamera( source );

            CHECK_FALSE( copy.snapshot()._isOrthoCamera );
            CHECK_FALSE( copy.snapshot()._hasCustomProjection );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 2.f, 1.f, -1.f }, float2{ 1.f, 1.f }, 1.f );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 4.f, -2.f, -4.f }, float2{ 2.f, -2.f }, 4.f );

            // The copy rebuilds as a perspective camera too
            copy.setAspectRatio( 1.f );
            REQUIRE( copy.updateLookAt() );
            CHECK_FALSE( copy.snapshot()._isOrthoCamera );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 3.f, 3.f, -3.f }, float2{ 3.f, 3.f }, 3.f );
        }

        SECTION( "A snapshot alone carries an orthographic projection and its crop" )
        {
            Camera source{ "camera-copy-snapshot-source", Camera::Mode::STATIC };
            source.setProjection( orthoRect, zPlanes );
            // The lower left quarter of the view: x from -2 to 2 and y from -1 to 1
            source.setProjectionCrop( float2{ -1.f, -1.f }, float2{ 0.f, 0.f } );

            // The copy has never held an orthographic rectangle
            Camera copy{ "camera-copy-snapshot-target", Camera::Mode::STATIC };
            copy.fromSnapshot( source.snapshot() );

            CHECK( copy.snapshot()._isOrthoCamera );
            CHECK( copy.snapshot()._projectionCrop == float4{ -1.f, -1.f, 0.f, 0.f } );
            CHECK( copy.orthoRect().left   == Catch::Approx( -2.f ).margin( 0.0001f ) );
            CHECK( copy.orthoRect().right  == Catch::Approx(  6.f ).margin( 0.0001f ) );
            CHECK( copy.orthoRect().bottom == Catch::Approx( -1.f ).margin( 0.0001f ) );
            CHECK( copy.orthoRect().top    == Catch::Approx(  3.f ).margin( 0.0001f ) );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 2.f, 1.f, -1.f }, float2{ 1.f, 1.f }, 1.f );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ -2.f, -1.f, -4.f }, float2{ -1.f, -1.f }, 1.f );

            // A rebuild keeps both the rectangle and the crop
            copy.setZPlanes( float2{ 2.f, 10.f } );
            REQUIRE( copy.updateLookAt() );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 0.f, 0.f, -8.f }, float2{ 0.f, 0.f }, 1.f );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 2.f, 1.f, -8.f }, float2{ 1.f, 1.f }, 1.f );
        }

        SECTION( "A directly set projection matrix survives a copy" )
        {
            Camera source{ "camera-copy-matrix-source", Camera::Mode::STATIC };
            source.setProjection( offCentre, zPlanes, false );
            CHECK( source.snapshot()._hasCustomProjection );

            Camera copy{ "camera-copy-matrix-target", Camera::Mode::STATIC };
            copy.setProjection( orthoRect, zPlanes );
            copy.fromCamera( source );

            CHECK( copy.snapshot()._hasCustomProjection );
            CHECK_FALSE( copy.snapshot()._isOrthoCamera );
            checkSameMatrix( copy.snapshot()._projectionMatrix, offCentre );
            checkSameMatrix( copy.snapshot()._invProjectionMatrix, source.snapshot()._invProjectionMatrix );

            // Asking the source to rebuild gives the matrix up, even before the rebuild happens
            source.setVerticalFoV( verticalFoV );
            source.setAspectRatio( aspectRatio );
            copy.fromCamera( source );

            CHECK_FALSE( copy.snapshot()._hasCustomProjection );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 2.f, 1.f, -1.f }, float2{ 1.f, 1.f }, 1.f );

            // A sheared orthographic projection, as a shadow cascade sets, that no rectangle can rebuild
            mat4<F32> sheared{ MAT4_ZERO };
            sheared.m[0][0] =  0.25f;
            sheared.m[1][0] =  0.1f;
            sheared.m[1][1] =  0.5f;
            sheared.m[2][2] = -0.25f;
            sheared.m[3][0] = -0.5f;
            sheared.m[3][1] = -0.5f;
            sheared.m[3][2] = -0.25f;
            sheared.m[3][3] =  1.f;
            source.setProjection( sheared, zPlanes, true );
            copy.fromCamera( source );

            CHECK( copy.snapshot()._hasCustomProjection );
            CHECK( copy.snapshot()._isOrthoCamera );
            checkSameMatrix( copy.snapshot()._projectionMatrix, sheared );
        }

        SECTION( "The rectangle of a directly set and cropped orthographic matrix is copied uncropped" )
        {
            const auto checkRect = [&orthoRect]( const Camera& camera )
            {
                CHECK( camera.orthoRect().compare( orthoRect, 0.0001f ) );
            };

            Camera source{ "camera-copy-cropped-ortho-source", Camera::Mode::STATIC };
            const mat4<F32> projection = Camera::Ortho( orthoRect.left,   //left
                                                        orthoRect.right,  //right
                                                        orthoRect.bottom, //bottom
                                                        orthoRect.top,    //top
                                                        zPlanes.min,      //zNear
                                                        zPlanes.max );    //zFar
            source.setProjection( projection, zPlanes, true );
            source.setProjectionCrop( float2{ -1.f, -1.f }, float2{ 0.f, 0.f } );
            checkRect( source );

            Camera copy{ "camera-copy-cropped-ortho-target", Camera::Mode::STATIC };
            copy.fromCamera( source );
            checkRect( copy );
            copy.fromSnapshot( source.snapshot() );
            checkRect( copy );

            // A rebuild applies the crop once
            copy.setZPlanes( float2{ 2.f, 10.f } );
            REQUIRE( copy.updateLookAt() );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 2.f, 1.f, -8.f }, float2{ 1.f, 1.f }, 1.f );
        }

        SECTION( "An orthographic matrix that swaps the axes keeps the rectangle finite" )
        {
            mat4<F32> turned{ MAT4_ZERO };
            turned.m[0][1] =  0.5f;
            turned.m[1][0] = -0.25f;
            turned.m[2][2] = -0.25f;
            turned.m[3][2] = -0.25f;
            turned.m[3][3] =  1.f;

            Camera source{ "camera-copy-turned-source", Camera::Mode::STATIC };
            source.setProjection( orthoRect, zPlanes );
            source.setProjection( turned, zPlanes, true );
            CHECK( source.orthoRect() == orthoRect );

            Camera copy{ "camera-copy-turned-target", Camera::Mode::STATIC };
            const float4 previous = copy.orthoRect();
            copy.fromSnapshot( source.snapshot() );
            CHECK( copy.orthoRect() == previous );
        }

        SECTION( "A crop on a directly set matrix copies once" )
        {
            Camera source{ "camera-copy-cropped-matrix-source", Camera::Mode::STATIC };
            source.setProjection( offCentre, zPlanes, false );
            source.setProjectionCrop( float2{ -1.f, -1.f }, float2{ 0.f, 0.f } );

            Camera copy{ "camera-copy-cropped-matrix-target", Camera::Mode::STATIC };
            copy.fromCamera( source );

            CHECK( copy.snapshot()._hasCustomProjection );
            CHECK( copy.snapshot()._projectionCrop == float4{ -1.f, -1.f, 0.f, 0.f } );
            checkSameMatrix( copy.snapshot()._projectionMatrix, source.snapshot()._projectionMatrix );
            // Uncropped, (1, 1, -2) lands on x = 0.35, y = 1.45 with w = 2. The lower left quarter doubles both and adds w.
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 1.f, 1.f, -2.f }, float2{ 2.7f, 4.9f }, 2.f );

            // Dropping the crop returns the matrix that was set
            copy.setProjectionCrop( float2{ -1.f, -1.f }, float2{ 1.f, 1.f } );
            CHECK( copy.snapshot()._hasCustomProjection );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 1.f, 1.f, -2.f }, float2{ 0.35f, 1.45f }, 2.f );
        }

        SECTION( "A cropped perspective projection copies with its crop" )
        {
            Camera source{ "camera-copy-crop-source", Camera::Mode::STATIC };
            source.setProjection( aspectRatio, verticalFoV, zPlanes );
            // The lower left quarter of the view
            source.setProjectionCrop( float2{ -1.f, -1.f }, float2{ 0.f, 0.f } );

            Camera copy{ "camera-copy-crop-target", Camera::Mode::STATIC };
            copy.fromCamera( source );

            CHECK_FALSE( copy.snapshot()._isOrthoCamera );
            CHECK_FALSE( copy.snapshot()._hasCustomProjection );
            CHECK( copy.snapshot()._projectionCrop == float4{ -1.f, -1.f, 0.f, 0.f } );
            // The view's lower left corner stays put and its centre moves to the upper right corner
            checkProjected( copy.snapshot()._projectionMatrix, float3{ -2.f, -1.f, -1.f }, float2{ -1.f, -1.f }, 1.f );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 0.f, 0.f, -4.f }, float2{ 4.f, 4.f }, 4.f );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 2.f, 1.f, -1.f }, float2{ 3.f, 3.f }, 1.f );

            // The copy keeps the crop when it rebuilds
            copy.setAspectRatio( 1.f );
            REQUIRE( copy.updateLookAt() );
            CHECK( copy.snapshot()._projectionCrop == float4{ -1.f, -1.f, 0.f, 0.f } );
            checkProjected( copy.snapshot()._projectionMatrix, float3{ 1.f, 1.f, -1.f }, float2{ 3.f, 3.f }, 1.f );
        }
    }

    TEST_CASE( "Frustum classification checks later planes after intersections", "[camera][frustum][render_smoke]" )
    {
        Frustum frustum;
        frustum.computePlanes( MAT4_IDENTITY, false );

        for ( const I8 cached : std::array<I8, 6>{{ -1, to_I8( FrustumPlane::PLANE_LEFT ),
                                                    to_I8( FrustumPlane::PLANE_TOP ),
                                                    to_I8( FrustumPlane::PLANE_FAR ),
                                                    to_I8( FrustumPlane::COUNT ), -99 }} )
        {
            CAPTURE( cached );
            I8 planeCache = cached;
            CHECK( frustum.ContainsSphere( float3{ -0.9f, 0.f, 1.4f }, 0.2f, planeCache ) == FrustumCollision::FRUSTUM_OUT );
            CHECK( planeCache == to_I8( FrustumPlane::PLANE_FAR ) );

            planeCache = cached;
            const BoundingBox box{ -1.1f, -0.1f, 1.2f, -0.8f, 0.1f, 1.4f };
            CHECK( frustum.ContainsBoundingBox( box, planeCache ) == FrustumCollision::FRUSTUM_OUT );
            CHECK( planeCache == to_I8( FrustumPlane::PLANE_FAR ) );
        }

        I8 planeCache = to_I8( FrustumPlane::PLANE_FAR );
        CHECK( frustum.ContainsSphere( float3{ 0.f, 0.f, 0.5f }, 0.1f, planeCache ) == FrustumCollision::FRUSTUM_IN );
        CHECK( planeCache == -1 );
        CHECK( frustum.ContainsSphere( float3{ -0.9f, 0.f, 0.5f }, 0.2f, planeCache ) == FrustumCollision::FRUSTUM_INTERSECT );
        CHECK( planeCache == to_I8( FrustumPlane::PLANE_LEFT ) );
        CHECK( frustum.ContainsSphere( float3{ 0.f, 0.f, -0.5f }, 0.1f, planeCache ) == FrustumCollision::FRUSTUM_OUT );
        CHECK( planeCache == to_I8( FrustumPlane::PLANE_NEAR ) );
        CHECK( frustum.ContainsSphere( float3{ 0.f, 0.f, 0.05f }, 0.1f, planeCache ) == FrustumCollision::FRUSTUM_INTERSECT );
        CHECK( planeCache == to_I8( FrustumPlane::PLANE_NEAR ) );

        const BoundingBox nearOutside{ -0.1f, -0.1f, -0.3f, 0.1f, 0.1f, -0.2f };
        CHECK( frustum.ContainsBoundingBox( nearOutside, planeCache ) == FrustumCollision::FRUSTUM_OUT );
        CHECK( planeCache == to_I8( FrustumPlane::PLANE_NEAR ) );
    }

    TEST_CASE( "Shadow bounds detect even small sphere changes", "[bounds][lighting][shadows]" )
    {
        const BoundingSphere previous{ float3{ 10.f, 20.f, 30.f }, 4.f };
        BoundingSphere current = previous;
        CHECK_FALSE(BoundingSphereChanged(previous, current));
        current._sphere.x = std::nextafter(previous._sphere.x, F32_MAX);
        CHECK(BoundingSphereChanged(previous, current));
        current = previous;
        current._sphere.y += 1.f;
        CHECK(BoundingSphereChanged(previous, current));
        current = previous;
        current._sphere.z += 1.f;
        CHECK(BoundingSphereChanged(previous, current));
        current = previous;
        current._sphere.w += 1.f;
        CHECK(BoundingSphereChanged(previous, current));
    }

    TEST_CASE( "Oriented bounds are independent snapshots of the published shadow sphere", "[bounds][threading][lighting]" )
    {
        const BoundingBox reference{ -1.f, -2.f, -3.f, 1.f, 2.f, 3.f };
        mat4<F32> transform{};
        transform.setTranslation(float3{ 10.f, 20.f, 30.f });
        BoundingBox world{};
        world.transform(reference, transform);
        BoundingSphere sphere{};
        sphere.fromBoundingBox(world);
        const BoundingSphere published = sphere;

        const OBB localBox = CalculateBoundsOBB(world, reference, false, transform);
        CHECK(localBox.position().x == Catch::Approx(10.f));
        CHECK(localBox.position().y == Catch::Approx(20.f));
        CHECK(localBox.position().z == Catch::Approx(30.f));
        CHECK(localBox.halfExtents().x == Catch::Approx(1.f));
        CHECK(localBox.halfExtents().y == Catch::Approx(2.f));
        CHECK(localBox.halfExtents().z == Catch::Approx(3.f));

        const BoundingBox aggregate{ -10.f, -8.f, -6.f, 4.f, 2.f, 12.f };
        const OBB worldBox = CalculateBoundsOBB(aggregate, reference, true, transform);
        CHECK(worldBox.position().x == Catch::Approx(-3.f));
        CHECK(worldBox.position().y == Catch::Approx(-3.f));
        CHECK(worldBox.position().z == Catch::Approx(3.f));
        CHECK(worldBox.halfExtents().x == Catch::Approx(7.f));
        CHECK(worldBox.halfExtents().y == Catch::Approx(5.f));
        CHECK(worldBox.halfExtents().z == Catch::Approx(9.f));
        CHECK_FALSE(BoundingSphereChanged(published, sphere));

        std::atomic_bool mismatch{ false };
        std::array<std::thread, 4u> readers;
        for (std::thread& reader : readers)
        {
            reader = std::thread([&]
            {
                for (U32 i = 0u; i < 1000u; ++i)
                {
                    const OBB box = CalculateBoundsOBB(world, reference, false, transform);
                    if (box.position().x != localBox.position().x ||
                        box.position().y != localBox.position().y ||
                        box.position().z != localBox.position().z ||
                        box.halfExtents().x != localBox.halfExtents().x ||
                        box.halfExtents().y != localBox.halfExtents().y ||
                        box.halfExtents().z != localBox.halfExtents().z)
                    {
                        mismatch.store(true);
                    }
                }
            });
        }
        for (std::thread& reader : readers)
        {
            reader.join();
        }
        CHECK_FALSE(mismatch.load());
        CHECK_FALSE(BoundingSphereChanged(published, sphere));
    }

    TEST_CASE( "Dirty bounds use the current world transform when recomputed", "[bounds][scene_graph][render_smoke]" )
    {
        const BoundingBox reference{-1.f, -2.f, -3.f, 1.f, 2.f, 3.f};
        BoundingBox bounds{};
        BoundsUpdateState state;
        CHECK_FALSE(state.dirty());
        CHECK_FALSE(state.consumeDirty());

        state.markDirty(1u);
        mat4<F32> transform{};
        transform.setTranslation(float3{2.f, 3.f, 4.f});
        state.markDirty(2u);
        transform.setTranslation(float3{20.f, 30.f, 40.f});
        REQUIRE(state.consumeDirty());
        state.update(bounds, reference, false, transform);
        CHECK(bounds._min.x == Catch::Approx(19.f));
        CHECK(bounds._min.y == Catch::Approx(28.f));
        CHECK(bounds._min.z == Catch::Approx(37.f));
        CHECK(bounds._max.x == Catch::Approx(21.f));
        CHECK_FALSE(state.dirty());

        transform.setTranslation(float3{50.f, 60.f, 70.f});
        CHECK_FALSE(state.consumeDirty());
        CHECK(bounds._min.x == Catch::Approx(19.f));

        state.markDirty(1u);
        REQUIRE(state.consumeDirty());
        state.update(bounds, reference, false, transform);
        CHECK(bounds._min.x == Catch::Approx(49.f));
        CHECK(bounds._min.y == Catch::Approx(58.f));
        CHECK(bounds._min.z == Catch::Approx(67.f));

        state.markDirty(1u);
        REQUIRE(state.consumeDirty());
        state.update(bounds, reference, true, transform);
        CHECK(bounds._min.x == Catch::Approx(reference._min.x));
        CHECK(bounds._max.z == Catch::Approx(reference._max.z));
        CHECK_FALSE(state.dirty());
    }

    TEST_CASE( "Bounds update events follow recomputation without dropping new dirtiness", "[bounds][scene_graph][threading]" )
    {
        BoundsUpdateState state;
        CHECK_FALSE(state.consumeDirty());
        CHECK_FALSE(state.recomputed());

        state.markDirty(1u);
        REQUIRE(state.consumeDirty());
        CHECK(state.recomputed());

        state.markDirty(2u);
        CHECK(state.recomputed());
        REQUIRE(state.consumeDirty());
        CHECK(state.recomputed());
        CHECK_FALSE(state.consumeDirty());
        CHECK_FALSE(state.recomputed());
    }

    TEST_CASE( "Bounds changes during recomputation remain pending for every instance", "[bounds][scene_graph][threading][render_smoke]" )
    {
        BoundsChangeCounter changes;
        BoundsChangeTracker first;
        BoundsChangeTracker second;
        first.capture(changes.revision());
        second.capture(changes.revision());
        first.complete();
        second.complete();

        changes.markChanged();
        REQUIRE(first.changed(changes.revision()));
        REQUIRE(second.changed(changes.revision()));
        first.capture(changes.revision());
        changes.markChanged();
        first.complete();
        CHECK(first.changed(changes.revision()));
        CHECK(second.changed(changes.revision()));

        second.capture(changes.revision());
        second.complete();
        CHECK_FALSE(second.changed(changes.revision()));
        CHECK(first.changed(changes.revision()));
        first.capture(changes.revision());
        first.complete();
        CHECK_FALSE(first.changed(changes.revision()));

        BoundsUpdateState dirty;
        dirty.markDirty(1u);
        REQUIRE(dirty.consumeDirty());
        dirty.markDirty(2u);
        CHECK(dirty.dirty());
        CHECK(dirty.consumeDirty());
        CHECK_FALSE(dirty.dirty());
    }

    TEST_CASE( "World bounds overrides replace node bounds only once applied", "[bounds][scene_graph]" )
    {
        const BoundingBox nodeBounds{ -1.f, -1.f, -1.f, 1.f, 1.f, 1.f };
        const BoundingBox chunkBounds{ 100.f, -5.f, 200.f, 356.f, 40.f, 456.f };

        BoundsOverride worldBounds;
        CHECK_FALSE(worldBounds.pending());
        CHECK_FALSE(worldBounds.active());
        CHECK(worldBounds.apply(nodeBounds) == nodeBounds);
        CHECK_FALSE(worldBounds.active());

        worldBounds.set( chunkBounds, BoundsSpace::WORLD );
        CHECK(worldBounds.pending());
        CHECK_FALSE(worldBounds.active());

        CHECK(worldBounds.apply(nodeBounds) == chunkBounds);
        CHECK_FALSE(worldBounds.pending());
        CHECK(worldBounds.active());

        // Later changes to the node's own bounds no longer replace the override.
        const BoundingBox grownNodeBounds{ -1000.f, -50.f, -1000.f, 1000.f, 80.f, 1000.f };
        CHECK(worldBounds.apply(grownNodeBounds) == chunkBounds);

        BoundingBox paddedChunkBounds = chunkBounds;
        paddedChunkBounds.add(float3{ 360.f, 45.f, 460.f });
        worldBounds.set( paddedChunkBounds, BoundsSpace::WORLD );
        CHECK(worldBounds.pending());
        CHECK(worldBounds.active());
        CHECK(worldBounds.apply(grownNodeBounds) == paddedChunkBounds);
        CHECK_FALSE(worldBounds.pending());
    }

    TEST_CASE( "A bounds override changes space only once applied", "[bounds][scene_graph]" )
    {
        const BoundingBox nodeBounds{ -1.f, -1.f, -1.f, 1.f, 1.f, 1.f };
        const BoundingBox poseBounds{ -2.f, 0.f, -2.f, 2.f, 3.f, 2.f };

        BoundsOverride bounds;
        bounds.set( nodeBounds, BoundsSpace::WORLD );
        CHECK( bounds.apply( nodeBounds ) == nodeBounds );
        CHECK( bounds.space() == BoundsSpace::WORLD );

        bounds.set( poseBounds, BoundsSpace::LOCAL );
        CHECK( bounds.space() == BoundsSpace::WORLD );
        CHECK( bounds.apply( nodeBounds ) == poseBounds );
        CHECK( bounds.space() == BoundsSpace::LOCAL );
    }

    TEST_CASE( "Stale reference bounds rebuild one instance's ancestors only", "[bounds][scene_graph]" )
    {
        struct Node
        {
            vector<Node*> _children;
            BoundingBox _own{};
            BoundingBox _box{};
            U32 _resets = 0u;
            bool _stale = false;
        };

        const auto refresh = []( Node& node )
        {
            RefreshStaleBounds( node,
                []( Node& current ) { return std::exchange( current._stale, false ); },
                []( Node& current ) { current._box.set( current._own ); ++current._resets; },
                []( Node& current, const auto& visit ) { for ( Node* child : current._children ) { visit( *child ); } },
                []( Node& current, const Node& child ) { current._box.add( child._box ); } );
        };

        const BoundingBox unit{ float3{ -1.f }, float3{ 1.f } };
        const BoundingBox wide{ float3{ -5.f }, float3{ 5.f } };

        Node leafA{ ._own = wide }, leafB{ ._own = unit };
        Node meshA{ ._children = { &leafA }, ._own = unit }, meshB{ ._children = { &leafB }, ._own = unit };
        Node root{ ._children = { &meshA, &meshB }, ._own = unit };
        const std::array<Node*, 5> nodes{ &root, &meshA, &meshB, &leafA, &leafB };
        for ( Node* node : nodes )
        {
            node->_stale = true;
        }
        // The order must not matter: a parent pulls its stale descendants up to date first
        for ( Node* node : nodes )
        {
            refresh( *node );
        }
        CHECK( root._box._max.x == 5.f );
        CHECK( meshB._box._max.x == 1.f );

        // One pose shrinks, so its ancestors must shrink too, and the other instance stays untouched
        leafA._own.set( unit );
        leafA._stale = meshA._stale = root._stale = true;
        refresh( leafA );
        refresh( meshA );
        refresh( root );
        CHECK( root._box._max.x == 1.f );
        CHECK( meshA._box._max.x == 1.f );
        CHECK( root._resets == 2u );
        CHECK( meshA._resets == 2u );
        CHECK( leafA._resets == 2u );
        CHECK( meshB._resets == 1u );
        CHECK( leafB._resets == 1u );
    }

    TEST_CASE( "New hierarchy transforms interpolate from their initial world pose", "[transform][scene_graph][render_smoke]" )
    {
        struct TestTransform
        {
            TransformComponent::Values _local{};
            TransformComponent::Values _world{};
            TestTransform* _parent = nullptr;
            U32 _broadcastMask = 0u;
            U64 _resolvedEpoch = 0u;
        };
        const auto parentOf = []( TestTransform& transform ) { return transform._parent; };
        const auto entryOf = []( TestTransform& transform ) -> TransformHierarchyEntry
        {
            return { transform._local, transform._world, transform._broadcastMask, transform._resolvedEpoch, false };
        };

        TestTransform parent;
        parent._local._values._translation = { 785.f, 15.f, 80.f };
        parent._local._values._scale = { 0.03f, 0.03f, 0.03f };
        parent._local._values._orientation = quatf( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 35.f } ) );
        parent._broadcastMask = to_base( TransformType::ALL );
        TestTransform child;
        child._parent = &parent;
        child._local._values._translation = { -63.f, -2.5f, -35.f };
        child._broadcastMask = to_base( TransformType::ALL );

        ResolveWorldTransform( child, 1u, parentOf, entryOf );
        for ( const F32 alpha : { 0.f, 0.5f, 1.f } )
        {
            CAPTURE( alpha );
            const TransformValues interpolated = Lerp( child._world._previousValues, child._world._values, alpha );
            CHECK( interpolated._translation.x == Catch::Approx( child._world._values._translation.x ) );
            CHECK( interpolated._translation.y == Catch::Approx( child._world._values._translation.y ) );
            CHECK( interpolated._translation.z == Catch::Approx( child._world._values._translation.z ) );
            CHECK( interpolated._scale.x == Catch::Approx( 0.03f ) );
            CHECK( interpolated._scale.y == Catch::Approx( 0.03f ) );
            CHECK( interpolated._scale.z == Catch::Approx( 0.03f ) );
            CHECK( interpolated._orientation.X() == Catch::Approx( child._world._values._orientation.X() ).margin( 0.0001f ) );
            CHECK( interpolated._orientation.Y() == Catch::Approx( child._world._values._orientation.Y() ).margin( 0.0001f ) );
            CHECK( interpolated._orientation.Z() == Catch::Approx( child._world._values._orientation.Z() ).margin( 0.0001f ) );
            CHECK( interpolated._orientation.W() == Catch::Approx( child._world._values._orientation.W() ).margin( 0.0001f ) );
        }
    }

    TEST_CASE( "World interpolation settles after motion stops", "[transform][scene_graph][render_smoke]" )
    {
        struct TestTransform
        {
            TransformComponent::Values _local{};
            TransformComponent::Values _world{};
            TestTransform* _parent = nullptr;
            U32 _broadcastMask = 0u;
            U64 _resolvedEpoch = 0u;
        };
        const auto parentOf = []( TestTransform& transform ) { return transform._parent; };
        const auto entryOf = []( TestTransform& transform ) -> TransformHierarchyEntry
        {
            return { transform._local, transform._world, transform._broadcastMask, transform._resolvedEpoch, false };
        };

        TestTransform parent;
        parent._local._values._translation = { 10.f, 0.f, 0.f };
        parent._broadcastMask = to_base( TransformType::ALL );
        TestTransform child;
        child._parent = &parent;
        child._local._values._translation = { 2.f, 0.f, 0.f };
        child._broadcastMask = to_base( TransformType::ALL );
        ResolveWorldTransform( child, 1u, parentOf, entryOf );

        AdvanceWorldTransformHistory( parent._world );
        AdvanceWorldTransformHistory( child._world );
        parent._local._values._translation.x = 20.f;
        parent._world._computed = false;
        parent._broadcastMask = to_base( TransformType::TRANSLATION );
        child._broadcastMask = 0u;
        ResolveWorldTransform( child, 2u, parentOf, entryOf );
        CHECK( child._world._previousValues._translation.x == Catch::Approx( 12.f ) );
        CHECK( child._world._values._translation.x == Catch::Approx( 22.f ) );
        CHECK( Lerp( child._world._previousValues, child._world._values, 0.25f )._translation.x == Catch::Approx( 14.5f ) );
        CHECK( Lerp( child._world._previousValues, child._world._values, 0.75f )._translation.x == Catch::Approx( 19.5f ) );

        AdvanceWorldTransformHistory( parent._world );
        AdvanceWorldTransformHistory( child._world );
        parent._broadcastMask = child._broadcastMask = 0u;
        ResolveWorldTransform( child, 3u, parentOf, entryOf );
        for ( const F32 alpha : { 0.f, 0.5f, 1.f } )
        {
            CAPTURE( alpha );
            CHECK( Lerp( child._world._previousValues, child._world._values, alpha )._translation.x == Catch::Approx( 22.f ) );
        }
        CHECK_FALSE( child._world._historyNeedsAdvance );

        child._world = {};
        ResolveWorldTransform( child, 4u, parentOf, entryOf );
        CHECK( child._world._previousValues._translation.x == Catch::Approx( 22.f ) );
        CHECK( child._world._values._translation.x == Catch::Approx( 22.f ) );
    }

    TEST_CASE( "Parent transform changes reach descendant bounds in the same update", "[bounds][scene_graph][render_smoke]" )
    {
        struct TestTransform
        {
            TransformComponent::Values _local{};
            TransformComponent::Values _world{};
            TestTransform* _parent = nullptr;
            U32 _broadcastMask = 0u;
            U64 _resolvedEpoch = 0u;
        };

        const auto parentOf = [](TestTransform& transform) { return transform._parent; };
        const auto entryOf = [](TestTransform& transform) -> TransformHierarchyEntry
        {
            return { transform._local, transform._world, transform._broadcastMask, transform._resolvedEpoch, false };
        };
        const auto setPosition = [](TestTransform& transform, const F32 x)
        {
            transform._local._values._translation = float3{ x, 0.f, 0.f };
            transform._local._matrix.setTranslation(transform._local._values._translation);
            transform._world._computed = false;
            transform._broadcastMask |= to_base(TransformType::TRANSLATION);
        };

        TestTransform root;
        TestTransform child;
        TestTransform grandchild;
        child._parent = &root;
        grandchild._parent = &child;
        setPosition(root, 10.f);
        setPosition(child, 2.f);
        setPosition(grandchild, 3.f);

        ResolveWorldTransform(grandchild, 1u, parentOf, entryOf);
        ResolveWorldTransform(child, 1u, parentOf, entryOf);
        CHECK(root._world._values._translation.x == Catch::Approx(10.f));
        CHECK(child._world._values._translation.x == Catch::Approx(12.f));
        CHECK(grandchild._world._values._translation.x == Catch::Approx(15.f));

        root._broadcastMask = child._broadcastMask = grandchild._broadcastMask = 0u;
        setPosition(root, 20.f);
        ResolveWorldTransform(grandchild, 2u, parentOf, entryOf);
        CHECK(child._world._values._translation.x == Catch::Approx(22.f));
        CHECK(grandchild._world._values._translation.x == Catch::Approx(25.f));
        CHECK(grandchild._world._previousValues._translation.x == Catch::Approx(15.f));
        CHECK(child._broadcastMask == to_base(TransformType::TRANSLATION));
        CHECK(grandchild._broadcastMask == to_base(TransformType::TRANSLATION));

        const BoundingBox reference{ -1.f, -1.f, -1.f, 1.f, 1.f, 1.f };
        BoundsUpdateState rootBoundsState;
        BoundsUpdateState childBoundsState;
        BoundsUpdateState grandchildBoundsState;
        BoundingBox rootBounds;
        BoundingBox childBounds;
        BoundingBox grandchildBounds;
        rootBoundsState.markDirty(root._broadcastMask);
        childBoundsState.markDirty(child._broadcastMask);
        grandchildBoundsState.markDirty(grandchild._broadcastMask);
        REQUIRE(rootBoundsState.consumeDirty());
        REQUIRE(childBoundsState.consumeDirty());
        REQUIRE(grandchildBoundsState.consumeDirty());
        rootBoundsState.update(rootBounds, reference, false, root._world._matrix);
        childBoundsState.update(childBounds, reference, false, child._world._matrix);
        grandchildBoundsState.update(grandchildBounds, reference, false, grandchild._world._matrix);
        childBounds.add(grandchildBounds);
        rootBounds.add(childBounds);
        CHECK(rootBounds._min.x == Catch::Approx(19.f));
        CHECK(rootBounds._max.x == Catch::Approx(26.f));
        CHECK_FALSE(rootBoundsState.dirty());
        CHECK_FALSE(childBoundsState.dirty());
        CHECK_FALSE(grandchildBoundsState.dirty());
    }

    TEST_CASE( "Topology changes invalidate the old and new ancestor bounds", "[bounds][scene_graph][render_smoke]" )
    {
        struct Node
        {
            Node* _parent = nullptr;
            bool _dirty = false;
        };
        Node root;
        Node oldParent{ &root };
        Node intermediary{ &root };
        Node newParent{ &intermediary };

        const auto parentOf = [](Node& node) { return node._parent; };
        const auto mark = [](Node& node) { node._dirty = true; };
        MarkAncestorBoundsChanged(&oldParent, parentOf, mark);
        MarkAncestorBoundsChanged(&newParent, parentOf, mark);
        CHECK(root._dirty);
        CHECK(oldParent._dirty);
        CHECK(intermediary._dirty);
        CHECK(newParent._dirty);
    }

    TEST_CASE( "Reparenting preserves composed transforms and pending local edits", "[bounds][scene_graph][render_smoke]" )
    {
        TransformValues oldParent;
        oldParent._translation = { 12.f, -8.f, 3.f };
        oldParent._scale = { 2.f, 3.f, -4.f };
        oldParent._orientation = quatf(WORLD_Y_AXIS, Angle::to_RADIANS(Angle::DEGREES_F{ 35.f }));

        TransformValues newParent;
        newParent._translation = { -5.f, 4.f, 10.f };
        newParent._scale = { -3.f, 2.f, 0.5f };
        newParent._orientation = quatf(WORLD_X_AXIS, Angle::to_RADIANS(Angle::DEGREES_F{ -25.f }));

        TransformValues pendingLocal;
        pendingLocal._translation = { 7.f, 2.f, -9.f };
        pendingLocal._scale = { 0.5f, 4.f, 2.f };
        pendingLocal._orientation = quatf(WORLD_Z_AXIS, Angle::to_RADIANS(Angle::DEGREES_F{ 20.f }));

        const auto checkEquivalent = [](const TransformValues& actual, const TransformValues& expected)
        {
            CHECK(actual._translation.x == Catch::Approx(expected._translation.x).margin(0.001f));
            CHECK(actual._translation.y == Catch::Approx(expected._translation.y).margin(0.001f));
            CHECK(actual._translation.z == Catch::Approx(expected._translation.z).margin(0.001f));
            CHECK(actual._scale.x == Catch::Approx(expected._scale.x).margin(0.001f));
            CHECK(actual._scale.y == Catch::Approx(expected._scale.y).margin(0.001f));
            CHECK(actual._scale.z == Catch::Approx(expected._scale.z).margin(0.001f));
            CHECK(actual._orientation.X() == Catch::Approx(expected._orientation.X()).margin(0.001f));
            CHECK(actual._orientation.Y() == Catch::Approx(expected._orientation.Y()).margin(0.001f));
            CHECK(actual._orientation.Z() == Catch::Approx(expected._orientation.Z()).margin(0.001f));
            CHECK(actual._orientation.W() == Catch::Approx(expected._orientation.W()).margin(0.001f));
        };

        for (const bool localRotation : { false, true })
        {
            CAPTURE(localRotation);
            const TransformValues expected = ComposeWorldTransform(pendingLocal, &oldParent, localRotation);
            TransformValues reparented;
            REQUIRE(TryReparentTransform(pendingLocal, &oldParent, &newParent, localRotation, reparented));
            checkEquivalent(ComposeWorldTransform(reparented, &newParent, localRotation), expected);

            TransformValues detached;
            REQUIRE(TryReparentTransform(pendingLocal, &oldParent, nullptr, localRotation, detached));
            checkEquivalent(detached, expected);

            TransformValues attached;
            REQUIRE(TryReparentTransform(pendingLocal, nullptr, &newParent, localRotation, attached));
            checkEquivalent(ComposeWorldTransform(attached, &newParent, localRotation), pendingLocal);
        }

        TransformValues unchanged = pendingLocal;
        newParent._scale.y = 0.f;
        CHECK_FALSE(TryReparentTransform(pendingLocal, &oldParent, &newParent, false, unchanged));
        checkEquivalent(unchanged, pendingLocal);
        newParent._scale.y = 2.f;
        newParent._orientation = quatf(0.f, 0.f, 0.f, 0.f);
        CHECK_FALSE(TryReparentTransform(pendingLocal, &oldParent, &newParent, false, unchanged));
        checkEquivalent(unchanged, pendingLocal);
        newParent._orientation = quatf{};
        newParent._translation.x = std::numeric_limits<F32>::quiet_NaN();
        CHECK_FALSE(TryReparentTransform(pendingLocal, &oldParent, &newParent, true, unchanged));
        checkEquivalent(unchanged, pendingLocal);
    }

    TEST_CASE( "Cached OBBs are recomputed lazily and only after invalidation", "[bounds][threading][render_smoke]" )
    {
        BoundsOBBCache cache;
        U32 computeCount = 0u;
        float3 centre{ 1.f, 2.f, 3.f };
        const auto compute = [&]
        {
            ++computeCount;
            BoundingBox box{ centre - float3{ 1.f }, centre + float3{ 1.f } };
            OBB result{};
            result.fromBoundingBox( box );
            return result;
        };

        CHECK( computeCount == 0u );
        const OBB first = cache.get( compute );
        CHECK( computeCount == 1u );
        CHECK( first.position().x == Catch::Approx( 1.f ) );

        const OBB second = cache.get( compute );
        CHECK( computeCount == 1u );
        CHECK( second.position().y == Catch::Approx( 2.f ) );

        centre = float3{ 10.f, 20.f, 30.f };
        CHECK( cache.get( compute ).position().x == Catch::Approx( 1.f ) );
        CHECK( computeCount == 1u );

        cache.invalidate();
        const OBB moved = cache.get( compute );
        CHECK( computeCount == 2u );
        CHECK( moved.position().x == Catch::Approx( 10.f ) );
        CHECK( moved.position().z == Catch::Approx( 30.f ) );
        CHECK( cache.get( compute ).position().z == Catch::Approx( 30.f ) );
        CHECK( computeCount == 2u );
    }

    TEST_CASE( "Concurrent OBB readers and invalidations only observe complete results", "[bounds][threading][render_smoke]" )
    {
        BoundsOBBCache cache;
        std::atomic<F32> centreX{ 0.f };
        std::atomic_bool stop{ false };
        std::atomic_uint torn{ 0u };
        const auto compute = [&]
        {
            const F32 x = centreX.load();
            BoundingBox box{ float3{ x - 1.f, -1.f, -1.f }, float3{ x + 1.f, 1.f, 1.f } };
            OBB result{};
            result.fromBoundingBox( box );
            return result;
        };

        std::array<std::thread, 4u> readers;
        for ( std::thread& reader : readers )
        {
            reader = std::thread( [&]
            {
                while ( !stop.load( std::memory_order_acquire ) )
                {
                    const OBB obb = cache.get( compute );
                    // Every published OBB came from a single whole number centre, so the extents never tear.
                    if ( obb.position().x != std::floor( obb.position().x ) || obb.halfExtents().x != 1.f )
                    {
                        torn.fetch_add( 1u );
                    }
                }
            } );
        }
        for ( U32 i = 1u; i <= 2000u; ++i )
        {
            centreX.store( to_F32( i ) );
            cache.invalidate();
            std::this_thread::yield();
        }
        stop.store( true, std::memory_order_release );
        for ( std::thread& reader : readers )
        {
            reader.join();
        }

        CHECK( torn.load() == 0u );
        cache.invalidate();
        CHECK( cache.get( compute ).position().x == Catch::Approx( 2000.f ) );
    }

    TEST_CASE( "Bounds updates that are neither dirty nor pending need no completion", "[bounds][render_smoke]" )
    {
        BoundsChangeTracker tracker;
        BoundsUpdateState update;

        tracker.capture( 3u );
        REQUIRE( tracker.capturedChanged() );
        update.markDirty( 1u );
        REQUIRE( update.consumeDirty() );
        tracker.complete();

        // A later frame with an unchanged source revision: skipping the component must be equivalent to running it.
        tracker.capture( 3u );
        CHECK_FALSE( tracker.capturedChanged() );
        CHECK_FALSE( update.dirty() );
        CHECK_FALSE( update.consumeDirty() );
        CHECK_FALSE( update.recomputed() );
        tracker.complete();
        CHECK_FALSE( tracker.capturedChanged() );

        tracker.capture( 4u );
        CHECK( tracker.capturedChanged() );
    }

    namespace
    {
        [[nodiscard]] bool SphereEncloses( const BoundingSphere& outer, const BoundingSphere& inner )
        {
            const F32 distance = ( inner._sphere.center - outer._sphere.center ).length();
            return distance + inner._sphere.radius <= outer._sphere.radius + 0.0001f;
        }
    }

    TEST_CASE( "Bounding spheres merge into the smallest enclosing sphere", "[bounds][bounding_sphere]" )
    {
        SECTION( "A sphere that already contains the other is unchanged" )
        {
            BoundingSphere sphere{ float3{ 0.f, 0.f, 0.f }, 5.f };
            sphere.add( BoundingSphere{ float3{ 1.f, 0.f, 0.f }, 1.f } );
            CHECK( sphere._sphere.center.x == Catch::Approx( 0.f ) );
            CHECK( sphere._sphere.radius == Catch::Approx( 5.f ) );
        }

        SECTION( "A sphere contained by the other is replaced by it" )
        {
            BoundingSphere sphere{ float3{ 0.f, 0.f, 0.f }, 1.f };
            sphere.add( BoundingSphere{ float3{ 1.f, 0.f, 0.f }, 5.f } );
            CHECK( sphere._sphere.center.x == Catch::Approx( 1.f ) );
            CHECK( sphere._sphere.center.y == Catch::Approx( 0.f ) );
            CHECK( sphere._sphere.radius == Catch::Approx( 5.f ) );
        }

        SECTION( "Identical and concentric spheres keep the larger radius" )
        {
            BoundingSphere sphere{ float3{ 2.f, 3.f, 4.f }, 2.f };
            sphere.add( sphere );
            CHECK( sphere._sphere.radius == Catch::Approx( 2.f ) );
            sphere.add( BoundingSphere{ float3{ 2.f, 3.f, 4.f }, 6.f } );
            CHECK( sphere._sphere.center.z == Catch::Approx( 4.f ) );
            CHECK( sphere._sphere.radius == Catch::Approx( 6.f ) );
        }

        SECTION( "Overlapping spheres grow along the line between their centres" )
        {
            BoundingSphere sphere{ float3{ 0.f, 0.f, 0.f }, 2.f };
            const BoundingSphere other{ float3{ 3.f, 0.f, 0.f }, 2.f };
            sphere.add( other );
            CHECK( sphere._sphere.center.x == Catch::Approx( 1.5f ) );
            CHECK( sphere._sphere.center.y == Catch::Approx( 0.f ) );
            CHECK( sphere._sphere.radius == Catch::Approx( 3.5f ) );
            CHECK( SphereEncloses( sphere, BoundingSphere{ float3{ 0.f, 0.f, 0.f }, 2.f } ) );
            CHECK( SphereEncloses( sphere, other ) );
        }

        SECTION( "Disjoint spheres of different sizes are both enclosed" )
        {
            BoundingSphere sphere{ float3{ 0.f, 0.f, 0.f }, 1.f };
            const BoundingSphere other{ float3{ 0.f, 10.f, 0.f }, 3.f };
            sphere.add( other );
            CHECK( sphere._sphere.radius == Catch::Approx( 7.f ) );
            CHECK( sphere._sphere.center.y == Catch::Approx( 6.f ) );
            CHECK( SphereEncloses( sphere, BoundingSphere{ float3{ 0.f, 0.f, 0.f }, 1.f } ) );
            CHECK( SphereEncloses( sphere, other ) );
        }
    }

    TEST_CASE( "Bounding spheres only contain boxes whose every corner is inside", "[bounds][bounding_sphere]" )
    {
        const BoundingSphere sphere{ float3{ 0.f, 0.f, 0.f }, 2.f };
        CHECK( sphere.containsBoundingBox( BoundingBox{ float3{ -1.f, -1.f, -1.f }, float3{ 1.f, 1.f, 1.f } } ) );
        // Corner distance is sqrt(3 * 1.2^2) ~= 2.078, just outside a radius of 2.
        CHECK_FALSE( sphere.containsBoundingBox( BoundingBox{ float3{ -1.2f, -1.2f, -1.2f }, float3{ 1.2f, 1.2f, 1.2f } } ) );
        // Some corners inside and some outside is still not contained.
        CHECK_FALSE( sphere.containsBoundingBox( BoundingBox{ float3{ -1.f, -1.f, -1.f }, float3{ 3.f, 1.f, 1.f } } ) );
        // Entirely outside, which the old inverted check reported as contained.
        CHECK_FALSE( sphere.containsBoundingBox( BoundingBox{ float3{ 10.f, 10.f, 10.f }, float3{ 11.f, 11.f, 11.f } } ) );
        // A box touching the sphere with its farthest corner counts as contained.
        const BoundingSphere tight{ float3{ 0.f, 0.f, 0.f }, std::sqrt( 3.f ) + 0.0001f };
        CHECK( tight.containsBoundingBox( BoundingBox{ float3{ -1.f, -1.f, -1.f }, float3{ 1.f, 1.f, 1.f } } ) );
        // Off-centre spheres measure from their own centre.
        const BoundingSphere offset{ float3{ 5.f, 0.f, 0.f }, 2.f };
        CHECK( offset.containsBoundingBox( BoundingBox{ float3{ 4.5f, -0.5f, -0.5f }, float3{ 5.5f, 0.5f, 0.5f } } ) );
        CHECK_FALSE( offset.containsBoundingBox( BoundingBox{ float3{ -1.f, -1.f, -1.f }, float3{ 1.f, 1.f, 1.f } } ) );
    }

    TEST_CASE( "Previous bounds keep the place that was last reported", "[bounds][bounding_sphere]" )
    {
        PreviousBounds previous{};
        CHECK_FALSE( previous.take().has_value() );

        // Two changes before anyone reports them: the node was last reported at the first place
        previous.record( BoundingSphere{ float3{ 1.f, 0.f, 0.f }, 1.f } );
        previous.record( BoundingSphere{ float3{ 2.f, 0.f, 0.f }, 1.f } );

        const std::optional<BoundingSphere> reported = previous.take();
        REQUIRE( reported.has_value() );
        CHECK( reported->_sphere.center.x == 1.f );
        CHECK_FALSE( previous.take().has_value() );

        previous.record( BoundingSphere{ float3{ 3.f, 0.f, 0.f }, 1.f } );
        const std::optional<BoundingSphere> next = previous.take();
        REQUIRE( next.has_value() );
        CHECK( next->_sphere.center.x == 3.f );
    }

    TEST_CASE( "Bounding sphere squared surface distance is clamped inside the sphere", "[bounds][bounding_sphere]" )
    {
        const BoundingSphere sphere{ float3{ 0.f, 0.f, 0.f }, 3.f };
        // Distance 5 from the centre is 2 from the surface, so the squared distance is 4 (not 5^2 - 3^2).
        CHECK( sphere.getDistanceSQFromPoint( float3{ 5.f, 0.f, 0.f } ) == Catch::Approx( 4.f ) );
        CHECK( sphere.getDistanceSQFromPoint( float3{ 0.f, 0.f, -7.f } ) == Catch::Approx( 16.f ) );
        CHECK( sphere.getDistanceSQFromPoint( float3{ 3.f, 0.f, 0.f } ) == Catch::Approx( 0.f ).margin( 0.0001f ) );
        CHECK( sphere.getDistanceSQFromPoint( float3{ 1.f, 1.f, 0.f } ) == Catch::Approx( 0.f ) );
        CHECK( sphere.getDistanceSQFromPoint( float3{ 0.f, 0.f, 0.f } ) == Catch::Approx( 0.f ) );

        const F32 outside = sphere.getDistanceFromPoint( float3{ 5.f, 0.f, 0.f } );
        CHECK( sphere.getDistanceSQFromPoint( float3{ 5.f, 0.f, 0.f } ) == Catch::Approx( outside * outside ) );
        CHECK( sphere.getDistanceFromPoint( float3{ 1.f, 0.f, 0.f } ) < 0.f );
    }
}
