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

        [[nodiscard]] F32 Sum( const std::array<F32, CameraTrail::SAMPLE_COUNT>& weights )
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
        [[nodiscard]] F32 ReleaseResponse( const CameraTrail& trail, const std::array<F32, CameraTrail::SAMPLE_COUNT>& weights, const F32 secondsSinceRelease )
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
        [[nodiscard]] F32 DeepestSwingBack( const CameraTrail& trail, const std::array<F32, CameraTrail::SAMPLE_COUNT>& weights )
        {
            F32 lowest = 1.f;
            for ( U8 i = 0u; i < CameraTrail::SAMPLE_COUNT; ++i )
            {
                lowest = std::min( lowest, ReleaseResponse( trail, weights, trail.ageSeconds( i ) ) );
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
        std::array<F32, CameraTrail::SAMPLE_COUNT> weights{};
        const std::array<F32, 3> frequencies{ { GrassCameraPushSettings::MIN_SPRING_FREQUENCY, GrassCameraPushSettings{}._springFrequency, GrassCameraPushSettings::MAX_SPRING_FREQUENCY } };
        const std::array<F32, 3> dampings{ { GrassCameraPushSettings::MIN_SPRING_DAMPING, GrassCameraPushSettings{}._springDamping, GrassCameraPushSettings::MAX_SPRING_DAMPING } };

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

    TEST_CASE( "The grass push bounds factor covers a corner whose stem and edge both swing through the full bend", "[camera][vegetation]" )
    {
        CHECK( VegetationGrassCameraPushFactor( 0.f ) == 0.f );

        F32 previousFactor = 0.f;
        for ( const F32 degrees : { 10.f, 45.f, 70.f, GrassCameraPushSettings::MAX_BEND_ANGLE } )
        {
            CAPTURE( degrees );
            const F32 turn = degrees * to_F32( M_PI ) / 180.f;
            const F32 factor = VegetationGrassCameraPushFactor( degrees );
            CHECK( factor > previousFactor );
            previousFactor = factor;

            // The stem and the edge rotate rigidly about the root, about -Z, by the whole bend angle. Equal stem and
            // edge lengths are the worst case, where the factor is tight.
            for ( const float2 heightAndReach : { float2{ 1.f, 0.f }, float2{ 0.f, 1.f }, float2{ 1.f, 0.25f }, float2{ 0.6f, 0.6f } } )
            {
                CAPTURE( heightAndReach.x, heightAndReach.y );
                const float3 stem{ 0.f, heightAndReach.x, 0.f };
                const float3 edge{ heightAndReach.y, 0.f, 0.f };
                const float3 bentStem{ stem.y * std::sin( turn ), stem.y * std::cos( turn ), 0.f };
                const float3 bentEdge{ edge.x * std::cos( turn ), -edge.x * std::sin( turn ), 0.f };
                const F32 worstMove = bentStem.distance( stem ) + bentEdge.distance( edge );

                CHECK( worstMove <= factor * (stem + edge).length() + 1e-4f );
                if ( heightAndReach.x == heightAndReach.y )
                {
                    CHECK( worstMove == Catch::Approx( factor * (stem + edge).length() ).epsilon( 1e-4 ) );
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
