// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Physics/Headers/PhysicsAPIWrapper.h"

namespace Divide
{
    TEST_CASE( "Fixed physics steps are consumed from the accumulator", "[physics]" )
    {
        constexpr F32 step = 1.f / 60.f;
        constexpr U32 maxSteps = 4u;

        SECTION( "Less than one step runs nothing and keeps the accumulated time" )
        {
            F32 accumulator = step * 0.5f;
            CHECK( ConsumeFixedSteps( accumulator, step, maxSteps ) == 0u );
            CHECK( accumulator == Catch::Approx( step * 0.5f ) );
        }

        SECTION( "Every whole step runs and the remainder carries over" )
        {
            F32 accumulator = step * 3.5f;
            CHECK( ConsumeFixedSteps( accumulator, step, maxSteps ) == 3u );
            CHECK( accumulator == Catch::Approx( step * 0.5f ).margin( 1e-5f ) );
        }

        SECTION( "A backlog beyond the cap runs the cap and drops the rest" )
        {
            F32 accumulator = step * 100.25f;
            CHECK( ConsumeFixedSteps( accumulator, step, maxSteps ) == maxSteps );
            CHECK( accumulator >= 0.f );
            CHECK( accumulator < step );
        }

        SECTION( "A non-positive step never runs" )
        {
            F32 accumulator = 1.f;
            CHECK( ConsumeFixedSteps( accumulator, 0.f, maxSteps ) == 0u );
            CHECK( ConsumeFixedSteps( accumulator, -step, maxSteps ) == 0u );
            CHECK( accumulator == Catch::Approx( 1.f ) );
        }
    }

    TEST_CASE( "Collider sizes use the magnitude of mirrored scales", "[physics]" )
    {
        const float3 unitHalfExtent{ 1.f, 1.f, 1.f };

        SECTION( "Sphere radius" )
        {
            CHECK( ScaledSphereRadius( unitHalfExtent, float3{ 2.f, 2.f, 2.f } ) == Catch::Approx( 2.f ) );
            CHECK( ScaledSphereRadius( unitHalfExtent, float3{ -2.f, -2.f, -2.f } ) == Catch::Approx( 2.f ) );
            CHECK( ScaledSphereRadius( unitHalfExtent, float3{ 1.f, -3.f, 1.f } ) == Catch::Approx( 3.f ) );
        }

        SECTION( "Box half extents" )
        {
            constexpr F32 minHalfExtent = 0.01f;
            const float3 mirrored = ScaledBoxHalfExtents( float3{ 1.f, 2.f, 0.f }, float3{ -2.f, 1.f, 5.f }, minHalfExtent );
            CHECK( mirrored.x == Catch::Approx( 2.f ) );
            CHECK( mirrored.y == Catch::Approx( 2.f ) );
            CHECK( mirrored.z == Catch::Approx( minHalfExtent ) );
        }
    }

    TEST_CASE( "Pose position tolerance grows with distance from the origin", "[physics]" )
    {
        CHECK( PositionTolerance( float3{ 0.f, 0.f, 0.f } ) == Catch::Approx( 1e-3f ) );
        CHECK( PositionTolerance( float3{ 10.f, 5.f, -3.f } ) == Catch::Approx( 1e-3f ) );

        // max(1 mm, distance * 2e-6): pins both the floor and the relative scale so a looser
        // relativeTolerance cannot slip through a lower-bound-only check
        CHECK( PositionTolerance( float3{ 3000.f, 0.f, 0.f } ) == Catch::Approx( 3000.f * 2e-6f ) );
        CHECK( PositionTolerance( float3{ 0.f, 0.f, -10000.f } ) == Catch::Approx( 10000.f * 2e-6f ) );
        CHECK( PositionTolerance( float3{ 3000.f, 0.f, 0.f } ) < 1e-2f );
        CHECK( PositionTolerance( float3{ 0.f, 0.f, -10000.f } ) < 5e-2f );
    }

    TEST_CASE( "Body and node poses are compared within tolerance", "[physics]" )
    {
        constexpr F32 positionTolerance = 1e-3f;
        constexpr F32 rotationTolerance = 1e-5f;

        const float3 position{ 785.f, 24.f, 190.f };
        const quatf rotation( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 35.f } ) );
        const quatf negated( -rotation.X(), -rotation.Y(), -rotation.Z(), -rotation.W() );

        CHECK( IsSamePose( position, rotation, position, rotation, positionTolerance, rotationTolerance ) );
        CHECK( IsSamePose( position, rotation, position + float3{ 0.0005f, 0.f, 0.f }, rotation, positionTolerance, rotationTolerance ) );
        CHECK( IsSamePose( position, rotation, position, negated, positionTolerance, rotationTolerance ) );

        CHECK_FALSE( IsSamePose( position, rotation, position + float3{ 0.f, 0.01f, 0.f }, rotation, positionTolerance, rotationTolerance ) );

        const quatf rotated( WORLD_Y_AXIS, Angle::to_RADIANS( Angle::DEGREES_F{ 36.f } ) );
        CHECK_FALSE( IsSamePose( position, rotation, position, rotated, positionTolerance, rotationTolerance ) );
    }
} //namespace Divide
