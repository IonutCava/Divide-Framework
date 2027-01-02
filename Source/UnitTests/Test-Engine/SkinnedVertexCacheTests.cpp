// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Geometry/Animations/Headers/SkinnedVertexCache.h"

namespace Divide
{
    using Cache = Animation::SkinnedVertexCache;
    using Animation::PoseKey;

    namespace
    {
        constexpr U64 MESH = 7u;

        [[nodiscard]] PoseKey Pose( const U64 pose )
        {
            return { ._source = 1u, ._pose = pose };
        }

        [[nodiscard]] Cache MakeCache( const U32 capacity )
        {
            Cache cache;
            cache.reset( capacity );
            cache.beginFrame();
            return cache;
        }
    } // namespace

    TEST_CASE( "Characters in the same pose share skinned vertices", "[animation][skinned_vertex_cache]" )
    {
        Cache cache = MakeCache( 100u );

        const Cache::Block first  = cache.acquire( Pose( 1u ), MESH, 10u );
        const Cache::Block second = cache.acquire( Pose( 1u ), MESH, 10u );
        CHECK( first._needsSkinning );
        CHECK_FALSE( second._needsSkinning );
        CHECK( first._base == second._base );
        CHECK( cache.demand() == 10u );

        // Another mesh, pose or animator needs its own vertices
        CHECK( cache.acquire( Pose( 1u ), MESH + 1u, 10u )._needsSkinning );
        CHECK( cache.acquire( Pose( 2u ), MESH, 10u )._needsSkinning );
        CHECK( cache.acquire( { ._source = 2u, ._pose = 1u }, MESH, 10u )._needsSkinning );
        CHECK( cache.demand() == 40u );
    }

    TEST_CASE( "Skinned vertices stay until their room is needed", "[animation][skinned_vertex_cache]" )
    {
        Cache cache = MakeCache( 30u );
        const U32 oldest = cache.acquire( Pose( 1u ), MESH, 10u )._base;
        cache.beginFrame();
        const U32 middle = cache.acquire( Pose( 2u ), MESH, 10u )._base;
        cache.beginFrame();
        const U32 newest = cache.acquire( Pose( 3u ), MESH, 10u )._base;

        SECTION( "A pose that returns is not skinned again" )
        {
            cache.beginFrame();
            const Cache::Block again = cache.acquire( Pose( 1u ), MESH, 10u );
            CHECK_FALSE( again._needsSkinning );
            CHECK( again._base == oldest );
        }
        SECTION( "The block that was unused for longest is replaced first" )
        {
            cache.beginFrame();
            CHECK( cache.acquire( Pose( 4u ), MESH, 10u )._base == oldest );
            CHECK( cache.find( Pose( 1u ), MESH ) == Cache::INVALID_BASE );
            CHECK( cache.find( Pose( 2u ), MESH ) == middle );
            CHECK( cache.find( Pose( 3u ), MESH ) == newest );
        }
        SECTION( "Looking a block up keeps it for the frame" )
        {
            cache.beginFrame();
            CHECK( cache.find( Pose( 1u ), MESH ) == oldest );
            CHECK( cache.acquire( Pose( 4u ), MESH, 10u )._base == middle );
        }
    }

    TEST_CASE( "Skinned vertices in use this frame are never replaced", "[animation][skinned_vertex_cache]" )
    {
        Cache cache = MakeCache( 20u );
        const U32 first  = cache.acquire( Pose( 1u ), MESH, 10u )._base;
        const U32 second = cache.acquire( Pose( 2u ), MESH, 10u )._base;

        const Cache::Block missing = cache.acquire( Pose( 3u ), MESH, 10u );
        CHECK( missing._base == Cache::INVALID_BASE );
        CHECK_FALSE( missing._needsSkinning );
        CHECK( cache.find( Pose( 3u ), MESH ) == Cache::INVALID_BASE );
        CHECK( cache.demand() == 30u );
        CHECK( cache.find( Pose( 1u ), MESH ) == first );
        CHECK( cache.find( Pose( 2u ), MESH ) == second );

        // It gets its place as soon as there is room
        cache.beginFrame();
        const Cache::Block placed = cache.acquire( Pose( 3u ), MESH, 10u );
        CHECK( placed._needsSkinning );
        CHECK( placed._base == first );
    }

    TEST_CASE( "Neighbouring free vertices join into one block", "[animation][skinned_vertex_cache]" )
    {
        Cache cache = MakeCache( 40u );
        for ( const U64 pose : { 2u, 1u, 3u, 4u } )
        {
            auto ret = cache.acquire( Pose( pose ), MESH, 10u );
            DIVIDE_UNUSED( ret );
        }

        cache.beginFrame();
        const U32 kept = cache.find( Pose( 4u ), MESH );
        CHECK( kept == 30u );
        const Cache::Block large = cache.acquire( Pose( 5u ), MESH + 1u, 30u );
        CHECK( large._needsSkinning );
        CHECK( large._base == 0u );
        CHECK( cache.find( Pose( 4u ), MESH ) == kept );
    }

    TEST_CASE( "A mesh larger than the pool replaces nothing", "[animation][skinned_vertex_cache]" )
    {
        Cache cache = MakeCache( 20u );
        const U32 small = cache.acquire( Pose( 1u ), MESH, 10u )._base;
        cache.beginFrame();
        CHECK( cache.acquire( Pose( 1u ), MESH + 1u, 21u )._base == Cache::INVALID_BASE );
        CHECK( cache.demand() == 21u );
        CHECK( cache.find( Pose( 1u ), MESH ) == small );
    }

    TEST_CASE( "Skinned meshes without room are asked for again in every frame", "[animation][skinned_vertex_cache]" )
    {
        for ( const U32 capacity : { 0u, 20u } )
        {
            Cache cache = MakeCache( capacity );
            for ( U32 frame = 0u; frame < 3u; ++frame )
            {
                cache.beginFrame();
                CHECK( cache.demand() == 0u );
                // Two characters in the same pose count once
                for ( U32 i = 0u; i < 2u; ++i )
                {
                    const Cache::Block block = cache.acquire( Pose( 1u ), MESH, 21u );
                    CHECK( block._base == Cache::INVALID_BASE );
                    CHECK_FALSE( block._needsSkinning );
                }
                CHECK( cache.demand() == 21u );
            }
        }
    }

    TEST_CASE( "Skinned meshes without room leave nothing behind", "[animation][skinned_vertex_cache]" )
    {
        Cache cache = MakeCache( 20u );
        for ( U64 pose = 1u; pose <= 1000u; ++pose )
        {
            cache.beginFrame();
            CHECK( cache.acquire( Pose( pose ), MESH, 21u )._base == Cache::INVALID_BASE );
            CHECK( cache.entryCount() == 1u );
        }
        cache.beginFrame();
        CHECK( cache.entryCount() == 0u );
    }

    TEST_CASE( "Resetting the skinned vertex cache forgets every block", "[animation][skinned_vertex_cache]" )
    {
        Cache cache = MakeCache( 20u );
        auto ret = cache.acquire( Pose( 1u ), MESH, 10u );
        DIVIDE_UNUSED( ret );
        cache.reset( 10u );
        cache.beginFrame();
        CHECK( cache.capacity() == 10u );
        CHECK( cache.find( Pose( 1u ), MESH ) == Cache::INVALID_BASE );
        CHECK( cache.acquire( Pose( 1u ), MESH, 10u )._needsSkinning );

        cache.reset( 0u );
        CHECK( cache.acquire( Pose( 1u ), MESH, 10u )._base == Cache::INVALID_BASE );
    }

    TEST_CASE( "Skinned vertex blocks never overlap while poses come and go", "[animation][skinned_vertex_cache]" )
    {
        constexpr U32 CAPACITY = 4000u;
        Cache cache = MakeCache( CAPACITY );

        std::mt19937 random{ 42u };
        for ( U32 frame = 0u; frame < 200u; ++frame )
        {
            cache.beginFrame();
            // Enough different poses to grow the hash table and to replace blocks in every frame
            std::map<U32, U32> used;
            for ( U32 i = 0u; i < 40u; ++i )
            {
                const U64 pose  = random() % 600u;
                const U32 count = 1u + to_U32( pose % 97u );
                const U32 base  = cache.acquire( Pose( pose ), MESH, count )._base;
                if ( base != Cache::INVALID_BASE )
                {
                    used[base] = count;
                }
            }

            U32 end = 0u;
            bool separate = true;
            for ( const auto [base, count] : used )
            {
                separate = separate && base >= end;
                end = base + count;
            }
            REQUIRE( separate );
            REQUIRE( end <= CAPACITY );
        }
    }

} // namespace Divide
