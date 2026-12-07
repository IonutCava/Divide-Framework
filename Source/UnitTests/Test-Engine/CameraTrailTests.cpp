// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Rendering/Camera/Headers/CameraTrail.h"

namespace Divide
{
    namespace
    {
        constexpr U64 g_intervalUS = CameraTrail::SAMPLE_INTERVAL_US;
        constexpr I64 g_cameraGUID = 7;

        [[nodiscard]] F32 Sum( const eastl::array<F32, CameraTrail::SAMPLE_COUNT>& weights )
        {
            F32 sum = 0.f;
            for ( const F32 weight : weights )
            {
                sum += weight;
            }
            return sum;
        }

        /// How far a blade that was held fully bent stays bent once the camera lets go of it: the trail samples older
        /// than the release still push, the newer ones do not.
        [[nodiscard]] F32 ReleaseResponse( const CameraTrail& trail, const eastl::array<F32, CameraTrail::SAMPLE_COUNT>& weights, const F32 secondsSinceRelease )
        {
            F32 response = 0.f;
            for ( U8 i = 0u; i < CameraTrail::SAMPLE_COUNT; ++i )
            {
                if ( trail.ageSeconds( i ) >= secondsSinceRelease )
                {
                    response += weights[i];
                }
            }
            return response;
        }

        /// Furthest released grass swings past upright, as a negative fraction of the full bend.
        [[nodiscard]] F32 DeepestSwingBack( const CameraTrail& trail, const eastl::array<F32, CameraTrail::SAMPLE_COUNT>& weights )
        {
            F32 lowest = 1.f;
            for ( U8 i = 0u; i < CameraTrail::SAMPLE_COUNT; ++i )
            {
                lowest = eastl::min( lowest, ReleaseResponse( trail, weights, trail.ageSeconds( i ) ) );
            }
            return lowest;
        }
    }

    TEST_CASE( "Camera trail samples at a fixed interval whatever the frame rate", "[camera][vegetation]" )
    {
        CameraTrail trail;
        trail.record( float3{ 0.f, 1.f, 0.f }, 1'000'000u, g_cameraGUID );
        for ( const float3& eye : trail._eyes )
        {
            CHECK( eye == float3{ 0.f, 1.f, 0.f } );
        }

        // Two and a half intervals in one frame, moving along +X at one metre per interval.
        trail.record( float3{ 2.5f, 1.f, 0.f }, 1'000'000u + g_intervalUS * 5u / 2u, g_cameraGUID );
        CHECK( trail._eyes[0].x == Catch::Approx( 2.f ) );
        CHECK( trail._eyes[1].x == Catch::Approx( 1.f ) );
        CHECK( trail._eyes[2].x == Catch::Approx( 0.f ) );
        CHECK( trail.ageSeconds( 0u ) == Catch::Approx( Time::MicrosecondsToSeconds<F32, U64>( g_intervalUS / 2u ) ) );
        CHECK( trail.ageSeconds( 1u ) == Catch::Approx( Time::MicrosecondsToSeconds<F32, U64>( g_intervalUS * 3u / 2u ) ) );

        // A frame shorter than what is left of the interval adds nothing.
        trail.record( float3{ 2.7f, 1.f, 0.f }, 1'000'000u + g_intervalUS * 27u / 10u, g_cameraGUID );
        CHECK( trail._eyes[0].x == Catch::Approx( 2.f ) );
        CHECK( trail._latestEye.x == Catch::Approx( 2.7f ) );
    }

    TEST_CASE( "Camera trail restarts on a new camera, a long gap or time running backwards", "[camera][vegetation]" )
    {
        const auto restarted = []( const CameraTrail& trail, const float3& eye )
        {
            for ( const float3& sample : trail._eyes )
            {
                if ( sample != eye )
                {
                    return false;
                }
            }
            return true;
        };

        CameraTrail trail;
        trail.record( VECTOR3_ZERO, 1'000'000u, g_cameraGUID );
        trail.record( float3{ 5.f, 0.f, 0.f }, 1'000'000u + g_intervalUS * 3u, g_cameraGUID );
        REQUIRE_FALSE( restarted( trail, float3{ 5.f, 0.f, 0.f } ) );

        const float3 otherCameraEye{ 100.f, 0.f, 0.f };
        trail.record( otherCameraEye, 1'000'000u + g_intervalUS * 4u, g_cameraGUID + 1 );
        CHECK( restarted( trail, otherCameraEye ) );

        const float3 afterGapEye{ 200.f, 0.f, 0.f };
        trail.record( afterGapEye, 1'000'000u + g_intervalUS * (5u + CameraTrail::SAMPLE_COUNT), g_cameraGUID + 1 );
        CHECK( restarted( trail, afterGapEye ) );

        const float3 earlierEye{ 300.f, 0.f, 0.f };
        trail.record( earlierEye, 500'000u, g_cameraGUID + 1 );
        CHECK( restarted( trail, earlierEye ) );

        // Flying fast keeps the history; jumping to a node 500 m away within one frame does not.
        trail.record( float3{ 310.f, 0.f, 0.f }, 500'000u + g_intervalUS * 2u, g_cameraGUID + 1 );
        REQUIRE_FALSE( restarted( trail, float3{ 310.f, 0.f, 0.f } ) );
        const float3 movedToNodeEye{ 810.f, 0.f, 0.f };
        trail.record( movedToNodeEye, 500'000u + g_intervalUS * 2u + 16'000u, g_cameraGUID + 1 );
        CHECK( restarted( trail, movedToNodeEye ) );
    }

    TEST_CASE( "Grass camera push weights behave like a damped spring", "[camera][vegetation]" )
    {
        eastl::array<F32, CameraTrail::SAMPLE_COUNT> weights{};
        const eastl::array<F32, 3> frequencies{ { GrassCameraPushSettings::MIN_SPRING_FREQUENCY, GrassCameraPushSettings{}._springFrequency, GrassCameraPushSettings::MAX_SPRING_FREQUENCY } };
        const eastl::array<F32, 3> dampings{ { GrassCameraPushSettings::MIN_SPRING_DAMPING, GrassCameraPushSettings{}._springDamping, GrassCameraPushSettings::MAX_SPRING_DAMPING } };

        // A camera at rest must give the plain push at every point of the sample interval, or still grass would shimmer.
        for ( const F32 frequency : frequencies )
        {
            for ( const F32 damping : dampings )
            {
                for ( U64 step = 0u; step < 8u; ++step )
                {
                    CameraTrail trail;
                    trail.record( VECTOR3_ZERO, 1'000'000u, g_cameraGUID );
                    trail.record( VECTOR3_ZERO, 1'000'000u + g_intervalUS * 3u + g_intervalUS * step / 8u, g_cameraGUID );
                    VegetationGrassCameraPushWeights( trail, frequency, damping, weights );
                    CHECK( Sum( weights ) == Catch::Approx( 1.f ).margin( 1e-4 ) );
                }
            }
        }

        CameraTrail trail;
        trail.record( VECTOR3_ZERO, 1'000'000u, g_cameraGUID );
        trail.record( VECTOR3_ZERO, 1'000'000u + g_intervalUS * 3u, g_cameraGUID );

        // A sample taken this instant has had no time to move the blade, so adding one never makes the grass jump.
        VegetationGrassCameraPushWeights( trail, 2.f, 0.35f, weights );
        CHECK( weights[0] == Catch::Approx( 0.f ).margin( 1e-6 ) );

        // Released grass swings back past upright, then settles.
        CHECK( DeepestSwingBack( trail, weights ) < -0.1f );
        CHECK( ReleaseResponse( trail, weights, 0.f ) == Catch::Approx( 1.f ).margin( 1e-4 ) );
        CHECK( std::abs( ReleaseResponse( trail, weights, 0.9f ) ) < 0.02f );

        // Heavy damping settles without that swing.
        VegetationGrassCameraPushWeights( trail, 2.f, GrassCameraPushSettings::MAX_SPRING_DAMPING, weights );
        CHECK( DeepestSwingBack( trail, weights ) > -0.02f );
    }

    TEST_CASE( "A bent grass card keeps its edges at their width, above its base and inside the push bounds factor", "[camera][vegetation]" )
    {
        // Mirrors grassCameraPushBend() in common/vegetationCameraPush.cmn for a blade pushed along +X.
        const auto bentCentre = []( const F32 height, const F32 bendTurn )
        {
            const F32 angle = 0.5f * bendTurn;
            const F32 chord = angle > 1e-3f ? std::sin( angle ) / angle : 1.f;
            return float3{ std::sin( angle ), std::cos( angle ), 0.f } * (height * chord);
        };
        const auto bend = [&bentCentre]( const float3& fromRoot, const F32 bendTurn )
        {
            const float3 centre = bentCentre( fromRoot.y, bendTurn );
            const F32 edgeReach = fromRoot.x;
            const F32 turn = edgeReach > 1e-4f ? eastl::min( bendTurn, std::asin( CLAMPED( centre.y / edgeReach, 0.f, 1.f ) ) ) : bendTurn;
            // Turning about -Z.
            const F32 x = fromRoot.x * std::cos( turn );
            const F32 y = -fromRoot.x * std::sin( turn );
            return centre + float3{ x, y, fromRoot.z };
        };

        for ( const F32 degrees : { 10.f, 45.f, 70.f, GrassCameraPushSettings::MAX_BEND_ANGLE } )
        {
            CAPTURE( degrees );
            const F32 turn = degrees * to_F32( M_PI ) / 180.f;
            const F32 factor = VegetationGrassCameraPushFactor( degrees );

            // Corners of cards 0.6 m wide, centred on the root or offset from it like the outer cards of a clump,
            // from root to tip, in every orientation around the push.
            for ( const F32 offset : { 0.f, 0.2f } )
            {
                for ( U8 yaw = 0u; yaw < 8u; ++yaw )
                {
                    const F32 yawAngle = yaw * to_F32( M_PI ) / 4.f;
                    const float3 halfWidth{ 0.3f * std::cos( yawAngle ), 0.f, 0.3f * std::sin( yawAngle ) };
                    const float3 cardOffset{ offset * std::sin( yawAngle ), 0.f, -offset * std::cos( yawAngle ) };
                    for ( const F32 height : { 0.f, 0.1f, 0.4f, 1.2f } )
                    {
                        CAPTURE( offset, yaw, height );
                        const float3 centre = bentCentre( height, turn );
                        for ( const float3& corner : { float3{ 0.f, height, 0.f } + cardOffset - halfWidth,
                                                       float3{ 0.f, height, 0.f } + cardOffset + halfWidth } )
                        {
                            const float3 bent = bend( corner, turn );
                            const float3 sideways{ corner.x, 0.f, corner.z };

                            CHECK( bent.distance( centre ) == Catch::Approx( sideways.length() ).epsilon( 1e-4 ) );
                            CHECK( bent.y >= -1e-5f );
                            CHECK( bent.distance( corner ) <= factor * corner.length() + 1e-4f );
                        }
                    }
                }
            }
        }
    }

    TEST_CASE( "Grass camera push bounds hold every root the trail can bend", "[camera][vegetation]" )
    {
        CameraTrail trail;
        trail.record( float3{ -3.f, 2.f, 4.f }, 1'000'000u, g_cameraGUID );
        trail.record( float3{ 9.f, 5.f, -6.f }, 1'000'000u + g_intervalUS * 6u, g_cameraGUID );

        const F32 pushRadius = 1.75f;
        const float4 bounds = VegetationGrassCameraPushBounds( trail, pushRadius );
        for ( const float3& eye : trail._eyes )
        {
            CHECK( eye.distance( bounds.xyz ) + pushRadius <= bounds.w + 1e-4f );
        }
    }
}
