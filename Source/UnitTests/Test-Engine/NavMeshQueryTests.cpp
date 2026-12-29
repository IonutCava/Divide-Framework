// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "NavMeshTestHelpers.h"

#include "AI/PathFinding/Headers/DivideCrowd.h"
#include "AI/PathFinding/Headers/DivideRecast.h"

namespace Divide::AI::Navigation
{
    namespace
    {
        constexpr F32 CELL_METRES  = 2.f;
        constexpr U16 CELLS        = 20u;
        constexpr F32 SIDE_METRES  = CELL_METRES * CELLS;
        /// Away from the world origin, where a failed search leaves its result
        const float2 ORIGIN{ 100.f, 200.f };

        [[nodiscard]] bool IsLeftHalf( const U16 column, const U16 ) noexcept
        {
            return column < CELLS / 2u;
        }
        /// The same random points every time, so a failure can be repeated
        constexpr U32 SEED = 20261222u;

        [[nodiscard]] bool IsEverywhere( const U16, const U16 ) noexcept
        {
            return true;
        }
        [[nodiscard]] bool IsOnLeftHalf( const float3& point ) noexcept
        {
            return point.x >= ORIGIN.x && point.x <= ORIGIN.x + SIDE_METRES * 0.5f &&
                   point.z >= ORIGIN.y && point.z <= ORIGIN.y + SIDE_METRES;
        }
    }

    TEST_CASE( "Random navigation points cover the whole mesh", "[ai][navmesh]" )
    {
        const NavMeshSnapshotPtr snapshot = UnitTests::MakeGridNavMesh( ORIGIN, CELL_METRES, CELLS, IsLeftHalf );
        const DivideRecast recast{};
        SeedRandom( SEED );

        constexpr U32 SEARCHES = 400u;
        std::array<U32, 4> quarters{};
        U32 found = 0u;
        for ( U32 i = 0u; i < SEARCHES; ++i )
        {
            float3 point{ 0.f };
            if ( recast.getRandomNavMeshPoint( *snapshot, point ) )
            {
                ++found;
                CHECK( IsOnLeftHalf( point ) );
                ++quarters[std::min<size_t>( to_size( ( point.z - ORIGIN.y ) / SIDE_METRES * 4.f ), 3u )];
            }
        }
        CHECK( found == SEARCHES );
        for ( const U32 count : quarters )
        {
            CHECK( count > SEARCHES / 10u );
        }
    }

    TEST_CASE( "Random navigation points around a position stay on the mesh and in the circle", "[ai][navmesh]" )
    {
        const NavMeshSnapshotPtr snapshot = UnitTests::MakeGridNavMesh( ORIGIN, CELL_METRES, CELLS, IsLeftHalf );
        const DivideRecast recast{};
        SeedRandom( SEED );
        const float3 extents{ 1.f, 2.f, 1.f };
        constexpr F32 RADIUS = 8.f;
        constexpr U8 TRIES   = 30u;

        // Close to the edge of the mesh, so part of the circle has no ground
        const float3 centre{ ORIGIN.x + SIDE_METRES * 0.5f - 2.f, 0.f, ORIGIN.y + SIDE_METRES * 0.5f };
        F32 farthest = 0.f;
        for ( U32 i = 0u; i < 200u; ++i )
        {
            float3 point{ 0.f };
            REQUIRE( recast.getRandomPointAroundCircle( *snapshot, centre, RADIUS, extents, point, TRIES ) );
            CHECK( IsOnLeftHalf( point ) );
            const F32 distance = centre.distance( point );
            CHECK( distance <= RADIUS );
            farthest = std::max( farthest, distance );
        }
        CHECK( farthest > RADIUS * 0.5f );
    }

    TEST_CASE( "A random point search with no mesh in reach fails", "[ai][navmesh]" )
    {
        const NavMeshSnapshotPtr snapshot = UnitTests::MakeGridNavMesh( ORIGIN, CELL_METRES, CELLS, IsLeftHalf );
        const DivideRecast recast{};
        SeedRandom( SEED );

        float3 point{ 0.f };
        CHECK_FALSE( recast.getRandomPointAroundCircle( *snapshot, float3{ 0.f }, 8.f, float3{ 1.f }, point, 30u ) );
    }

    TEST_CASE( "A random point search on a snapshot without a mesh fails", "[ai][navmesh]" )
    {
        const NavMeshSnapshot empty{};
        const DivideRecast recast{};

        float3 point{ 0.f };
        CHECK_FALSE( recast.getRandomNavMeshPoint( empty, point ) );
        CHECK_FALSE( recast.getRandomPointAroundCircle( empty, float3{ 0.f }, 8.f, float3{ 1.f }, point, 30u ) );
    }

    TEST_CASE( "Random navigation points leave out blocked ground", "[ai][navmesh]" )
    {
        const NavMeshSnapshotPtr snapshot = UnitTests::MakeGridNavMesh( ORIGIN, CELL_METRES, CELLS, IsEverywhere );
        UnitTests::SetGridFlags( *snapshot, SamplePolyFlags::SAMPLE_POLYFLAGS_DISABLED, []( const float2 centre ) { return centre.x > ORIGIN.x + SIDE_METRES * 0.5f; } );
        const DivideRecast recast{};
        SeedRandom( SEED );

        // The second centre is on blocked ground, next to the open half
        const float3 extents{ 3.f, 2.f, 3.f };
        const float3 open{ ORIGIN.x + SIDE_METRES * 0.5f - 1.f, 0.f, ORIGIN.y + SIDE_METRES * 0.5f };
        const float3 blocked{ open.x + 2.f, open.y, open.z };
        for ( U32 i = 0u; i < 100u; ++i )
        {
            float3 point{ 0.f };
            REQUIRE( recast.getRandomNavMeshPoint( *snapshot, point ) );
            CHECK( IsOnLeftHalf( point ) );
            REQUIRE( recast.getRandomPointAroundCircle( *snapshot, open, 8.f, extents, point, 30u ) );
            CHECK( IsOnLeftHalf( point ) );
            REQUIRE( recast.getRandomPointAroundCircle( *snapshot, blocked, 8.f, extents, point, 30u ) );
            CHECK( IsOnLeftHalf( point ) );
        }
    }

    TEST_CASE( "A crowd counts only the agents it holds", "[ai][navmesh]" )
    {
        const NavMeshSnapshotPtr snapshot = UnitTests::MakeGridNavMesh( ORIGIN, CELL_METRES, CELLS, IsLeftHalf );
        const auto crowd = std::make_unique<DivideDtCrowd>( snapshot, UnitTests::TEST_AGENT_RADIUS, UnitTests::TEST_AGENT_HEIGHT );
        const float3 position{ ORIGIN.x + 4.f, 0.f, ORIGIN.y + 4.f };

        const I32 capacity = crowd->getMaxNbAgents();
        for ( I32 i = 0; i < capacity; ++i )
        {
            REQUIRE( crowd->addAgent( position, 2.f, 8.f ) == i );
        }
        CHECK( crowd->getNbAgents() == capacity );

        CHECK( crowd->addAgent( position, 2.f, 8.f ) == -1 );
        CHECK( crowd->getNbAgents() == capacity );

        crowd->removeAgent( 3 );
        CHECK( crowd->getNbAgents() == capacity - 1 );
        // An agent that is already gone, the result of a failed add, and one past the end
        crowd->removeAgent( 3 );
        crowd->removeAgent( -1 );
        crowd->removeAgent( capacity );
        CHECK( crowd->getNbAgents() == capacity - 1 );
        CHECK( crowd->addAgent( position, 2.f, 8.f ) == 3 );
        CHECK( crowd->getNbAgents() == capacity );
    }

    TEST_CASE( "A crowd on a mesh without a query leaves its agents without a target", "[ai][navmesh]" )
    {
        const auto snapshot = std::const_pointer_cast<NavMeshSnapshot>( UnitTests::MakeGridNavMesh( ORIGIN, CELL_METRES, CELLS, IsLeftHalf ) );
        const auto crowd = std::make_unique<DivideDtCrowd>( snapshot, UnitTests::TEST_AGENT_RADIUS, UnitTests::TEST_AGENT_HEIGHT );
        const float3 start{ ORIGIN.x + 4.f, 0.f, ORIGIN.y + 4.f };
        const float3 target{ ORIGIN.x + 8.f, 0.f, ORIGIN.y + 8.f };
        const I32 agent = crowd->addAgent( start, 2.f, 8.f );
        REQUIRE( agent == 0 );

        dtNavMeshQuery* const query = std::exchange( snapshot->_navQuery, nullptr );
        CHECK_FALSE( crowd->isValidNavMesh() );
        for ( const bool adjust : { false, true } )
        {
            crowd->setMoveTarget( target, adjust );
            crowd->setMoveTarget( agent, target, adjust );
            CHECK( crowd->getAgent( agent )->targetState == DT_CROWDAGENT_TARGET_NONE );
        }

        snapshot->_navQuery = query;
        crowd->setMoveTarget( agent, target, false );
        CHECK( crowd->getAgent( agent )->targetState == DT_CROWDAGENT_TARGET_REQUESTING );
    }
} // namespace Divide::AI::Navigation
