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
} //namespace Divide
