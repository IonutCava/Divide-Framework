// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Physics/Headers/PhysicsAPIWrapper.h"
#include "Core/Headers/LoopTimingData.h"

namespace Divide
{
    TEST_CASE( "A paused game tick simulates no time", "[physics]" )
    {
        CHECK( SimulatedTickSeconds( 0u, 1.f ) == 0.f );
        CHECK( SimulatedTickSeconds( FIXED_UPDATE_RATE_US, 0.f ) == 0.f );
        CHECK( SimulatedTickSeconds( FIXED_UPDATE_RATE_US, -1.f ) == 0.f );
    }

    TEST_CASE( "A game tick simulates its length scaled by simulation speed", "[physics]" )
    {
        const F32 tickSec = Time::MicrosecondsToSeconds<F32>( FIXED_UPDATE_RATE_US );
        CHECK( SimulatedTickSeconds( FIXED_UPDATE_RATE_US, 1.f ) == Catch::Approx( tickSec ) );
        CHECK( SimulatedTickSeconds( FIXED_UPDATE_RATE_US, 0.5f ) == Catch::Approx( tickSec * 0.5f ) );
    }

    TEST_CASE( "Collision sub-steps never exceed the sub-step length", "[physics]" )
    {
        constexpr F32 subStepSec = 1.f / to_F32( PHYSICS_COLLISION_STEPS_PER_SECOND );

        for ( const F32 speed : { 0.25f, 1.f, 2.f, 10.f } )
        {
            const F32 stepSec = SimulatedTickSeconds( FIXED_UPDATE_RATE_US, speed );
            const I32 steps = CollisionStepsFor( stepSec );
            CHECK( stepSec / to_F32( steps ) <= subStepSec * 1.0001f );
            CHECK( ( steps == 1 || stepSec / to_F32( steps - 1 ) > subStepSec ) );
        }

        CHECK( CollisionStepsFor( 0.f ) == 1 );
    }

    TEST_CASE( "Physics phase timing reports the worst present, summed over its ticks", "[physics]" )
    {
        PhysicsPhaseTimer timer;

        timer.addTick( 800u );
        timer.addTick( 800u );
        timer.addTick( 800u );
        timer.addTick( 800u );
        timer.endPresent();

        timer.addTick( 500u );
        timer.endPresent();

        timer.endPresent();

        CHECK( timer._maxPresentUS == 3200u );
        CHECK( timer._totalUS == 3700u );
        CHECK( timer._currentPresentUS == 0u );

        timer.resetWindow();
        CHECK( timer._maxPresentUS == 0u );
        CHECK( timer._totalUS == 0u );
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
