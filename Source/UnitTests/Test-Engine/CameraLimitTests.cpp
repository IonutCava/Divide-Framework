// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace
    {
        constexpr const char* LIMITED_CAMERA_NAME = "camera_limit_test";

        [[nodiscard]] float3 Forward( const Camera& camera )
        {
            return WORLD_Z_NEG_AXIS * camera.snapshot()._orientation;
        }

        [[nodiscard]] float3 Right( const Camera& camera )
        {
            return WORLD_X_AXIS * camera.snapshot()._orientation;
        }

        [[nodiscard]] F32 ElevationDegrees( const Camera& camera )
        {
            return Angle::to_DEGREES( Angle::RADIANS_F{ std::asin( CLAMPED( Forward( camera ).y, -1.f, 1.f ) ) } ).value;
        }

        [[nodiscard]] F32 HeadingDegrees( const Camera& camera )
        {
            const float3 forward = Forward( camera );
            return Angle::to_DEGREES( Angle::RADIANS_F{ std::atan2( -forward.x, -forward.z ) } ).value;
        }

        constexpr const char* DEFAULT_LIMITS = "<pitchLimits enabled=\"true\" min=\"-75\" max=\"75\" />"
                                               "<rollLimits enabled=\"true\" min=\"-89\" max=\"89\" />";

        /// A free-fly camera turning about the world up axis, as the editor's camera does, by default with pitch limited to
        /// +/-75 degrees and roll to +/-89, as third-person and orbit cameras are
        [[nodiscard]] Camera* CreateLimitedCamera( const std::string_view limits = DEFAULT_LIMITS )
        {
            Camera* camera = Camera::CreateCamera( LIMITED_CAMERA_NAME, Camera::Mode::FREE_FLY );
            camera->setGlobalAxis( true, false, false );

            XML::Document document;
            const string xml = Util::StringFormat( "<camera><camera_limit_test>{}<speedFactor turn=\"1\" move=\"1\" zoom=\"1\" />"
                                                   "</camera_limit_test></camera>", limits );
            REQUIRE( document.parse( xml.c_str(), XML::Whitespace::TRIM, "camera" ) );
            camera->loadFromXML( document.root() );
            camera->setRotation( quatf{} );
            auto updated = camera->updateLookAt();
            DIVIDE_UNUSED( updated );
            return camera;
        }

        /// Applies the turn in one-degree steps, as small mouse motions do
        void TurnInSteps( Camera& camera, const F32 yawDegrees, const F32 pitchDegrees )
        {
            const U32 steps = to_U32( std::max( std::abs( yawDegrees ), std::abs( pitchDegrees ) ) );
            for ( U32 step = 0u; step < steps; ++step )
            {
                camera.rotate( Angle::DEGREES_F{ yawDegrees / to_F32( steps ) }, Angle::DEGREES_F{ pitchDegrees / to_F32( steps ) }, Angle::DEGREES_F{ 0.f } );
                auto updated = camera.updateLookAt();
                DIVIDE_UNUSED( updated );
            }
        }
    } // namespace

    TEST_CASE( "Camera pitch limits hold past a quarter turn of yaw", "[camera]" )
    {
        // rotate() scales by the turn speed and the last frame time: one second at a turn speed of 1 is one degree per degree
        Camera::Update( Time::SecondsToMicroseconds( 1 ) );
        Camera* camera = CreateLimitedCamera();
        SCOPE_EXIT { Camera::DestroyCamera( camera ); };

        SECTION( "A full turn of yaw keeps the camera level and unrolled" )
        {
            for ( U32 step = 0u; step < 360u; ++step )
            {
                const float3 before = Forward( *camera );
                TurnInSteps( *camera, 1.f, 0.f );
                const float3 after = Forward( *camera );
                CHECK( std::abs( after.y ) < 1e-3f );
                CHECK( std::abs( Right( *camera ).y ) < 1e-3f );
                // Each one-degree turn moves the view by about one degree, never by a flip
                CHECK( Dot( before, after ) > std::cos( Angle::to_RADIANS( Angle::DEGREES_F{ 2.f } ).value ) );
            }
        }
        SECTION( "Turning while looking down keeps the view's elevation" )
        {
            TurnInSteps( *camera, 0.f, 10.f );
            const F32 elevation = ElevationDegrees( *camera );
            REQUIRE( std::abs( elevation ) == Catch::Approx( 10.f ).margin( 0.1f ) );
            for ( U32 step = 0u; step < 360u; ++step )
            {
                TurnInSteps( *camera, 1.f, 0.f );
                CHECK( ElevationDegrees( *camera ) == Catch::Approx( elevation ).margin( 0.1f ) );
            }
        }
        SECTION( "Pitch keeps its limit when facing backwards" )
        {
            TurnInSteps( *camera, 150.f, 0.f );
            TurnInSteps( *camera, 0.f, 30.f );
            const F32 tilted = ElevationDegrees( *camera );
            CHECK( std::abs( tilted ) == Catch::Approx( 30.f ).margin( 0.5f ) );

            // Further the same way stops at the limit
            TurnInSteps( *camera, 0.f, 100.f );
            CHECK( std::abs( ElevationDegrees( *camera ) ) == Catch::Approx( 75.f ).margin( 1.f ) );
        }
    }

    TEST_CASE( "Camera limits hold their sides past a quarter turn of yaw", "[camera]" )
    {
        Camera::Update( Time::SecondsToMicroseconds( 1 ) );

        SECTION( "Uneven pitch limits keep looking up and looking down apart" )
        {
            // A positive pitch looks down: this allows 60 degrees up and 75 down
            Camera* camera = CreateLimitedCamera( "<pitchLimits enabled=\"true\" min=\"-60\" max=\"75\" />" );
            SCOPE_EXIT { Camera::DestroyCamera( camera ); };

            TurnInSteps( *camera, 150.f, 0.f );
            TurnInSteps( *camera, 0.f, -100.f );
            CHECK( ElevationDegrees( *camera ) == Catch::Approx( 60.f ).margin( 1.f ) );
            TurnInSteps( *camera, 0.f, 200.f );
            CHECK( ElevationDegrees( *camera ) == Catch::Approx( -75.f ).margin( 1.f ) );
        }
        SECTION( "Yaw limits past a quarter turn stop the camera at each side" )
        {
            Camera* camera = CreateLimitedCamera( "<pitchLimits enabled=\"true\" min=\"-75\" max=\"75\" />"
                                                  "<yawLimits enabled=\"true\" min=\"-160\" max=\"160\" />" );
            SCOPE_EXIT { Camera::DestroyCamera( camera ); };

            // Level, so the limited Euler yaw is the view's heading
            TurnInSteps( *camera, 120.f, 0.f );
            const F32 inside = HeadingDegrees( *camera );
            CHECK( std::abs( inside ) == Catch::Approx( 120.f ).margin( 0.5f ) );

            // Each one-degree turn moves the view by about one degree until the limit, then holds it there. Unlimited, the
            // turn would end at a heading of -140 degrees.
            for ( U32 step = 0u; step < 100u; ++step )
            {
                const float3 before = Forward( *camera );
                TurnInSteps( *camera, 1.f, 0.f );
                CHECK( Dot( before, Forward( *camera ) ) > std::cos( Angle::to_RADIANS( Angle::DEGREES_F{ 2.f } ).value ) );
            }
            const F32 first = HeadingDegrees( *camera );
            CHECK( std::abs( first ) == Catch::Approx( 160.f ).margin( 1.f ) );
            CHECK( std::abs( ElevationDegrees( *camera ) ) < 0.1f );

            // Unlimited, this would end at a heading of 80 degrees
            TurnInSteps( *camera, -440.f, 0.f );
            const F32 second = HeadingDegrees( *camera );
            CHECK( std::abs( second ) == Catch::Approx( 160.f ).margin( 1.f ) );
            CHECK( first * second < 0.f );
            CHECK( std::abs( ElevationDegrees( *camera ) ) < 0.1f );
        }
    }
} // namespace Divide
