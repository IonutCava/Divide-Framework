// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/RenderResolution.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    namespace
    {
        constexpr F32 WIDESCREEN = 16.f / 9.f;
    }

    TEST_CASE( "Field of view converts between horizontal and vertical through the tangent", "[camera][fov]" )
    {
        const auto vertical = []( const F32 horizontalFoV, const D64 aspectRatio )
        {
            return F32{ Angle::to_VerticalFoV( Angle::DEGREES_F{ horizontalFoV }, aspectRatio ) };
        };
        const auto horizontal = []( const F32 verticalFoV, const D64 aspectRatio )
        {
            return F32{ Angle::to_HorizontalFoV( Angle::DEGREES_F{ verticalFoV }, aspectRatio ) };
        };

        CHECK( vertical( 90.f, 16.0 / 9.0 ) == Catch::Approx( 58.7155f ) );
        CHECK( vertical( 90.f, 4.0 / 3.0 ) == Catch::Approx( 73.7398f ) );
        CHECK( vertical( 90.f, 9.0 / 16.0 ) == Catch::Approx( 121.2845f ) );
        CHECK( horizontal( 58.7155f, 16.0 / 9.0 ) == Catch::Approx( 90.f ) );

        // A square view has one field of view, which cube faces rely on
        for ( const F32 angle : { 40.f, 90.f, 140.f } )
        {
            CHECK( vertical( angle, 1.0 ) == Catch::Approx( angle ) );
            CHECK( horizontal( angle, 1.0 ) == Catch::Approx( angle ) );
        }
    }

    TEST_CASE( "A camera returns the horizontal field of view it was given", "[camera][fov]" )
    {
        Camera camera{ "fov-test", Camera::Mode::FREE_FLY };
        for ( const F32 aspectRatio : { 32.f / 9.f, 21.f / 9.f, WIDESCREEN, 4.f / 3.f, 1.f, 9.f / 16.f } )
        {
            for ( const F32 horizontalFoV : { 40.f, 78.f, 90.f, 110.f, 140.f } )
            {
                CAPTURE( aspectRatio, horizontalFoV );
                camera.setAspectRatio( aspectRatio );
                camera.setHorizontalFoV( horizontalFoV );
                CHECK( F32{ camera.getHorizontalFoV() } == Catch::Approx( horizontalFoV ) );
            }
        }
    }

    TEST_CASE( "Players see equally wide whether their field of view was saved or set", "[camera][fov]" )
    {
        // WarScene's first player loads a saved vertical field of view. Every player added later copies the default camera, which
        // the scene sets to 110 degrees horizontally.
        const float2 zPlanes{ 0.1f, 1000.f };
        Camera saved{ "saved-player", Camera::Mode::FREE_FLY };
        saved.setProjection( 1.77f, 77.7975693f, zPlanes );
        ResizePerspectiveCamera( saved, WIDESCREEN );

        Camera defaultCamera{ "default-camera", Camera::Mode::FREE_FLY };
        defaultCamera.setProjection( WIDESCREEN, 60.f, zPlanes );
        defaultCamera.setHorizontalFoV( 110.f );
        Camera added{ "added-player", Camera::Mode::FREE_FLY };
        added.fromCamera( defaultCamera );

        CHECK( F32{ added.getHorizontalFoV() } == Catch::Approx( 110.f ) );
        CHECK( F32{ added.snapshot()._fov } == Catch::Approx( F32{ saved.snapshot()._fov } ) );
    }

    TEST_CASE( "A saved camera takes the shape of the window and sees equally wide in it", "[camera][fov]" )
    {
        constexpr F32 ULTRAWIDE = 21.f / 9.f;
        const float2 zPlanes{ 0.1f, 1000.f };
        Camera source{ "saved-window", Camera::Mode::FREE_FLY };
        source.setProjection( 1.77f, 60.f, zPlanes );
        XML::Document document{};
        source.saveToXML( document.root() );

        Camera loaded{ "saved-window", Camera::Mode::FREE_FLY };
        loaded.setProjection( ULTRAWIDE, 45.f, zPlanes );
        loaded.loadFromXML( document.root() );
        ResizePerspectiveCamera( loaded, ULTRAWIDE );

        CHECK( loaded.snapshot()._aspectRatio == ULTRAWIDE );
        CHECK( F32{ loaded.getHorizontalFoV() } == Catch::Approx( F32{ source.getHorizontalFoV() } ) );
        const mat4<F32>& projection = loaded.projectionMatrix();
        CHECK( std::abs( projection.mat[5] / projection.mat[0] ) == Catch::Approx( ULTRAWIDE ) );
    }
} // namespace Divide
