// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/AllocationTrackerTestAccess.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Scenes/Headers/SimulationBaseline.h"

namespace Divide
{
    namespace
    {
        constexpr I64 g_guidA = 101;
        constexpr I64 g_guidB = 202;
        constexpr I64 g_guidC = 303;

        [[nodiscard]] TransformValues MakeValues( const F32 seed, const bool rotated )
        {
            TransformValues values;
            values._translation = float3( seed, seed + 1.f, seed + 2.f );
            values._scale       = float3( seed + 3.f, seed + 4.f, seed + 5.f );
            values._orientation = rotated ? quatf( 0.f, 1.f, 0.f, 0.f ) : quatf( 0.f, 0.f, 0.f, 1.f );
            return values;
        }
    }

    TEST_CASE( "An inactive simulation baseline ignores captures and rebases", "[simulation_reset]" )
    {
        SimulationBaseline baseline;
        CHECK_FALSE( baseline.active() );

        baseline.captureTransform( g_guidA, MakeValues( 1.f, false ) );
        baseline.rebaseTransform( g_guidA, to_U32( TransformType::ALL ), MakeValues( 2.f, true ) );

        CHECK( baseline.findTransform( g_guidA ) == nullptr );
        CHECK( baseline.transformCount() == 0u );
    }

    TEST_CASE( "Rebasing a scene default changes only the requested field", "[simulation_reset]" )
    {
        SimulationBaseline baseline;
        baseline.begin( 1u );
        baseline.sceneDefaults() = { { 6u, 30u }, { 3u, 4u }, 2.f };

        SimulationBaseline::SceneDefaults live{ { 22u, 15u }, { 9u, 10u }, 7.f };

        baseline.rebaseSceneDefault( SceneDefaultsField::TIME_HOUR, live );
        CHECK( baseline.sceneDefaults()._timeOfDay._hour == 22u );
        CHECK( baseline.sceneDefaults()._timeOfDay._minutes == 30u );
        CHECK( baseline.sceneDefaults()._sunDate._day == 3u );
        CHECK( baseline.sceneDefaults()._dayNightSpeedFactor == Catch::Approx( 2.f ) );

        baseline.rebaseSceneDefault( SceneDefaultsField::TIME_MINUTE, live );
        CHECK( baseline.sceneDefaults()._timeOfDay._minutes == 15u );

        baseline.rebaseSceneDefault( SceneDefaultsField::SUN_MONTH, live );
        CHECK( baseline.sceneDefaults()._sunDate._day == 3u );
        CHECK( baseline.sceneDefaults()._sunDate._month == 10u );
        CHECK( baseline.sceneDefaults()._dayNightSpeedFactor == Catch::Approx( 2.f ) );

        baseline.rebaseSceneDefault( SceneDefaultsField::SUN_DAY, live );
        CHECK( baseline.sceneDefaults()._sunDate._day == 9u );

        baseline.rebaseSceneDefault( SceneDefaultsField::DAY_NIGHT_SPEED_FACTOR, live );
        CHECK( baseline.sceneDefaults()._dayNightSpeedFactor == Catch::Approx( 7.f ) );
    }

    TEST_CASE( "An inactive baseline ignores scene default rebases", "[simulation_reset]" )
    {
        SimulationBaseline                      baseline;
        const SimulationBaseline::SceneDefaults live{ { 22u, 15u }, { 9u, 10u }, 7.f };
        baseline.rebaseSceneDefault( SceneDefaultsField::TIME_HOUR, live );
        CHECK( baseline.sceneDefaults()._timeOfDay._hour == 0u );
    }

    TEST_CASE( "A simulation baseline returns the transforms it captured", "[simulation_reset]" )
    {
        SimulationBaseline baseline;
        baseline.begin( 4u );
        CHECK( baseline.active() );

        const TransformValues valuesA = MakeValues( 1.f, false );
        const TransformValues valuesB = MakeValues( 10.f, true );
        baseline.captureTransform( g_guidA, valuesA );
        baseline.captureTransform( g_guidB, valuesB );

        CHECK( baseline.transformCount() == 2u );
        REQUIRE( baseline.findTransform( g_guidA ) != nullptr );
        REQUIRE( baseline.findTransform( g_guidB ) != nullptr );
        CHECK( *baseline.findTransform( g_guidA ) == valuesA );
        CHECK( *baseline.findTransform( g_guidB ) == valuesB );
        CHECK( baseline.findTransform( g_guidC ) == nullptr );

        baseline.refreshMemoryStat();
        CHECK( baseline.stats()._memoryBytes >= 2u * sizeof( TransformValues ) );
    }

    TEST_CASE( "Rebasing a simulation baseline changes only the requested transform parts", "[simulation_reset]" )
    {
        const TransformValues original = MakeValues( 1.f, false );
        const TransformValues live     = MakeValues( 50.f, true );

        SimulationBaseline baseline;
        baseline.begin( 1u );

        SECTION( "translation" )
        {
            baseline.captureTransform( g_guidA, original );
            baseline.rebaseTransform( g_guidA, to_U32( TransformType::TRANSLATION ), live );

            const TransformValues* stored = baseline.findTransform( g_guidA );
            REQUIRE( stored != nullptr );
            CHECK( stored->_translation == live._translation );
            CHECK( stored->_orientation == original._orientation );
            CHECK( stored->_scale == original._scale );
        }

        SECTION( "rotation" )
        {
            baseline.captureTransform( g_guidA, original );
            baseline.rebaseTransform( g_guidA, to_U32( TransformType::ROTATION ), live );

            const TransformValues* stored = baseline.findTransform( g_guidA );
            REQUIRE( stored != nullptr );
            CHECK( stored->_translation == original._translation );
            CHECK( stored->_orientation == live._orientation );
            CHECK( stored->_scale == original._scale );
        }

        SECTION( "scale" )
        {
            baseline.captureTransform( g_guidA, original );
            baseline.rebaseTransform( g_guidA, to_U32( TransformType::SCALE ), live );

            const TransformValues* stored = baseline.findTransform( g_guidA );
            REQUIRE( stored != nullptr );
            CHECK( stored->_translation == original._translation );
            CHECK( stored->_orientation == original._orientation );
            CHECK( stored->_scale == live._scale );
        }

        SECTION( "an unknown node is added whole" )
        {
            baseline.rebaseTransform( g_guidB, to_U32( TransformType::TRANSLATION ), live );

            CHECK( baseline.transformCount() == 1u );
            const TransformValues* stored = baseline.findTransform( g_guidB );
            REQUIRE( stored != nullptr );
            CHECK( *stored == live );
        }
    }

    TEST_CASE( "Forgetting a transform leaves the other entries findable", "[simulation_reset]" )
    {
        SimulationBaseline baseline;
        baseline.begin( 3u );

        const TransformValues valuesA = MakeValues( 1.f, false );
        const TransformValues valuesB = MakeValues( 10.f, true );
        const TransformValues valuesC = MakeValues( 20.f, false );
        baseline.captureTransform( g_guidA, valuesA );
        baseline.captureTransform( g_guidB, valuesB );
        baseline.captureTransform( g_guidC, valuesC );

        baseline.forgetTransform( g_guidA );

        CHECK( baseline.transformCount() == 2u );
        CHECK( baseline.findTransform( g_guidA ) == nullptr );
        REQUIRE( baseline.findTransform( g_guidB ) != nullptr );
        REQUIRE( baseline.findTransform( g_guidC ) != nullptr );
        CHECK( *baseline.findTransform( g_guidB ) == valuesB );
        CHECK( *baseline.findTransform( g_guidC ) == valuesC );

        baseline.forgetTransform( g_guidC );
        CHECK( baseline.transformCount() == 1u );
        CHECK( baseline.findTransform( g_guidC ) == nullptr );
        REQUIRE( baseline.findTransform( g_guidB ) != nullptr );
        CHECK( *baseline.findTransform( g_guidB ) == valuesB );
    }

    TEST_CASE( "Ending a simulation baseline empties it but keeps its stats until the next begin",
               "[simulation_reset]" )
    {
        SimulationBaseline baseline;
        baseline.begin( 2u );
        baseline.captureTransform( g_guidA, MakeValues( 1.f, false ) );
        baseline.stats()._capturedTransforms = 1u;
        baseline.stats()._restoredTransforms = 7u;

        baseline.end();

        CHECK_FALSE( baseline.active() );
        CHECK( baseline.transformCount() == 0u );
        CHECK( baseline.findTransform( g_guidA ) == nullptr );
        CHECK( baseline.stats()._capturedTransforms == 1u );
        CHECK( baseline.stats()._restoredTransforms == 7u );

        baseline.begin( 2u );
        CHECK( baseline.active() );
        CHECK( baseline.stats()._capturedTransforms == 0u );
        CHECK( baseline.stats()._restoredTransforms == 0u );
        CHECK( baseline.transformCount() == 0u );
    }

    TEST_CASE(
        "Pre-reserved simulation baseline reuses flat buffers with zero tracked heap allocations across Play/Stop",
        "[simulation_reset][mid_frame_alloc]" )
    {
        constexpr size_t   nodeCount = 64u;
        SimulationBaseline baseline;
        baseline.reserve( nodeCount );

        Attorney::AllocationTrackerTest::ResetSession();
        const U32 epoch = Attorney::AllocationTrackerTest::BeginMidFrameTracking();

        for ( U32 cycle = 0u; cycle < 3u; ++cycle )
        {
            baseline.begin( nodeCount );
            for ( size_t i = 0u; i < nodeCount; ++i )
            {
                baseline.captureTransform( static_cast<I64>( i + 1u ),
                                           MakeValues( static_cast<F32>( i + cycle ), ( i & 1u ) != 0u ) );
            }
            baseline.playerCameras().emplace_back( SimulationBaseline::PlayerCameraDefault{ ._playerIndex = 0u } );

            // Rebase and forget half the entries to exercise backward-shift deletion on probe chains
            for ( size_t i = 0u; i < nodeCount; i += 2u )
            {
                baseline.rebaseTransform( static_cast<I64>( i + 1u ),
                                          to_U32( TransformType::TRANSLATION ),
                                          MakeValues( 500.f + static_cast<F32>( i ), true ) );
                baseline.forgetTransform( static_cast<I64>( i + 1u ) );
            }

            CHECK( baseline.transformCount() == nodeCount / 2u );
            for ( size_t i = 0u; i < nodeCount; ++i )
            {
                const TransformValues* found = baseline.findTransform( static_cast<I64>( i + 1u ) );
                if ( ( i & 1u ) == 0u )
                {
                    CHECK( found == nullptr );
                }
                else
                {
                    REQUIRE( found != nullptr );
                    CHECK( *found == MakeValues( static_cast<F32>( i + cycle ), true ) );
                }
            }

            baseline.end();
        }

        const Memory::FrameAllocationSnapshot snapshot = Attorney::AllocationTrackerTest::EndMidFrameTracking();
        Attorney::AllocationTrackerTest::ResetSession();

        if ( epoch != 0u )
        {
            CHECK( snapshot._disallowed._count == 0u );
            CHECK( snapshot._disallowed._bytes == 0u );
            CHECK( snapshot.totalAllowed()._count == 0u );
        }

        baseline.releaseMemory();
        baseline.refreshMemoryStat();
        CHECK( baseline.stats()._memoryBytes == 0u );
    }

    TEST_CASE( "Rebasing a player camera changes only that player's pose", "[simulation_reset]" )
    {
        SimulationBaseline baseline;
        baseline.begin( 0u );
        for ( U8 i = 0u; i < 2u; ++i )
        {
            baseline.playerCameras().emplace_back( SimulationBaseline::PlayerCameraDefault{ ._zPlanes = { 0.2f, 900.f }, ._fov = 55.f, ._playerIndex = i } );
        }

        const float3 eye( 1.f, 2.f, 3.f );
        const quatf  orientation( 0.f, 1.f, 0.f, 0.f );
        const float3 otherEye = baseline.playerCameras()[1]._eye;
        baseline.rebasePlayerCamera( 0u, eye, orientation );

        CHECK( baseline.playerCameras()[0]._eye == eye );
        CHECK( baseline.playerCameras()[0]._orientation._elements == orientation._elements );
        CHECK( baseline.playerCameras()[0]._zPlanes == float2( 0.2f, 900.f ) );
        CHECK( baseline.playerCameras()[0]._fov == Catch::Approx( 55.f ) );
        CHECK( baseline.playerCameras()[1]._eye == otherEye );
    }

    TEST_CASE( "Every component type has a simulation reset policy", "[simulation_reset]" )
    {
        for ( U32 i = 1u; i <= to_U32( ComponentType::COUNT ); ++i )
        {
            const ComponentType type = static_cast<ComponentType>( 1u << i );
            INFO( "Component type without a reset policy: " << TypeUtil::ComponentTypeToString( type ) );
            CHECK( ResetPolicyFor( type ) != SimulationResetPolicy::COUNT );
        }
    }

    TEST_CASE( "Only the documented component types have no simulation reset yet", "[simulation_reset]" )
    {
        constexpr std::array<ComponentType, 9> expectedUnsupported{ ComponentType::RENDERING,
                                                                    ComponentType::NAVIGATION,
                                                                    ComponentType::UNIT,
                                                                    ComponentType::SCRIPT,
                                                                    ComponentType::DIRECTIONAL_LIGHT,
                                                                    ComponentType::POINT_LIGHT,
                                                                    ComponentType::SPOT_LIGHT,
                                                                    ComponentType::DECAL,
                                                                    ComponentType::HEAT_HAZE };

        for ( U32 i = 1u; i <= to_U32( ComponentType::COUNT ); ++i )
        {
            const ComponentType type = static_cast<ComponentType>( 1u << i );
            const bool          expected =
                std::find( expectedUnsupported.begin(), expectedUnsupported.end(), type ) != expectedUnsupported.end();
            INFO(
                "Unsupported policy differs from the contract table for: " << TypeUtil::ComponentTypeToString( type ) );
            CHECK( ( ResetPolicyFor( type ) == SimulationResetPolicy::UNSUPPORTED ) == expected );
        }
    }
}
