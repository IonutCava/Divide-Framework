// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "AI/PathFinding/NavMeshes/DetourTileCache/Headers/DivideTileCache.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMesh.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshContext.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshLoader.h"
#include "Platform/File/Headers/FileManagement.h"

#include <chrono>

namespace Divide::AI::Navigation
{
    namespace
    {
        constexpr U64 CONFIG_HASH = 0x1234u;
        constexpr U64 GEOMETRY_HASH = 0xABCDu;

        struct TemporaryTileCacheFile
        {
            std::filesystem::path _path;

            ~TemporaryTileCacheFile()
            {
                const FileError removeError = deleteFile( ResourcePath{ _path } );
                const FileError removeTempError = deleteFile( ResourcePath{ _path.string() + ".tmp" } );
                DIVIDE_UNUSED( removeError );
                DIVIDE_UNUSED( removeTempError );
            }
        };

        // 64 x 64 world units, 1 unit cells, 32 cell tiles: a 2 x 2 grid with a 4 cell border
        TileGridInfo MakeGrid()
        {
            const F32 bmin[3] = { 0.f, 0.f, 0.f };
            const F32 bmax[3] = { 64.f, 10.f, 64.f };
            TileGridInfo grid;
            REQUIRE( CalcTileGrid( bmin, bmax, 1.f, 0.5f, 32, 4, grid ) );
            return grid;
        }

        TileCacheFileHeader MakeValidHeader( U64& fileSizeOut )
        {
            const TileGridInfo grid = MakeGrid();
            I32 maxTiles = 0;
            I32 maxPolys = 0;
            REQUIRE( CalcNavMeshTileBudget( grid, maxTiles, maxPolys ) );

            TileCacheFileHeader header;
            header._magic = TILE_CACHE_MAGIC;
            header._version = TILE_CACHE_VERSION;
            header._configHash = CONFIG_HASH;
            header._geometryHash = GEOMETRY_HASH;
            for ( U8 i = 0u; i < 3u; ++i )
            {
                header._origin[i] = grid._origin[i];
                header._maxBound[i] = grid._maxBound[i];
            }
            header._cellSize = grid._cellSize;
            header._cellHeight = grid._cellHeight;
            header._tileSize = grid._tileSize;
            header._borderSize = grid._borderSize;
            header._tilesX = grid._tilesX;
            header._tilesY = grid._tilesY;
            header._maxTiles = maxTiles;
            header._tileCount = 1;
            header._payloadBytes = sizeof( TileCacheTileRecord ) + sizeof( dtTileCacheLayerHeader );
            fileSizeOut = sizeof( TileCacheFileHeader ) + header._payloadBytes;
            return header;
        }

        constexpr U32 BAY_CELLS     = 64u; ///< metres along each side
        constexpr F32 WADING_DEPTH  = 1.f;
        constexpr F32 WATER_BOTTOM  = -8.f;
        constexpr F32 BAY_WEST      = 16.f;
        constexpr F32 BAY_EAST      = 48.f;
        constexpr F32 BAY_SHORE     = 52.f;
        constexpr F32 BAY_BED_SLOPE = 0.25f;
        constexpr F32 POOL_DEPTH    = 2.f;
        constexpr I32 POOL_RADIUS   = 3; ///< cells of 1 m an agent keeps from the edges of the pools

        /// The bed of a bay, up to 4 m under its water level at height 0. It opens at z = 0 and ends at BAY_SHORE.
        [[nodiscard]] float3 BayGround( const F32 x, const F32 z ) noexcept
        {
            const F32 metresFromShore = std::min( { x - BAY_WEST, BAY_EAST - x, BAY_SHORE - z } );
            return float3{ x, -BAY_BED_SLOPE * std::max( metresFromShore, 0.f ), z };
        }

        [[nodiscard]] NavigationMeshLoader::NavGeometryEntry MakeBayGround()
        {
            NavigationMeshLoader::NavGeometryEntry ground;
            ground._areaType = SamplePolyAreas::SAMPLE_POLYAREA_GROUND;
            constexpr U32 VERTICES_PER_SIDE = BAY_CELLS + 1u;
            for ( U32 i = 0u; i < VERTICES_PER_SIDE * VERTICES_PER_SIDE; ++i )
            {
                const U32 column = i % VERTICES_PER_SIDE;
                const U32 row    = i / VERTICES_PER_SIDE;
                ground._positions.push_back( BayGround( to_F32( column ), to_F32( row ) ) );
            }
            for ( U32 i = 0u; i < BAY_CELLS * BAY_CELLS; ++i )
            {
                const U32 corner = i % BAY_CELLS + i / BAY_CELLS * VERTICES_PER_SIDE;
                ground._triangles.emplace_back( corner, corner + VERTICES_PER_SIDE + 1u, corner + 1u );
                ground._triangles.emplace_back( corner, corner + VERTICES_PER_SIDE, corner + VERTICES_PER_SIDE + 1u );
            }
            return ground;
        }

        [[nodiscard]] NavigationMeshLoader::NavGeometryEntry MakeBayWater( const NavigationMeshLoader::MeshDetailLevel detail )
        {
            const BoundingBox volume{ float3{ BAY_WEST, WATER_BOTTOM, 0.f }, float3{ BAY_EAST, 0.f, BAY_SHORE } };
            NavigationMeshLoader::NavGeometryEntry water;
            water._areaType    = SamplePolyAreas::SAMPLE_POLYAREA_WATER;
            water._detailLevel = detail;
            water._boxPoints   = volume.getPoints();
            if ( detail == NavigationMeshLoader::MeshDetailLevel::MAXIMUM )
            {
                water._positions = { float3{ BAY_WEST, 0.f, 0.f }, float3{ BAY_WEST, 0.f, BAY_SHORE },
                                     float3{ BAY_EAST, 0.f, BAY_SHORE }, float3{ BAY_EAST, 0.f, 0.f } };
                water._triangles = { uint3{ 0u, 1u, 2u }, uint3{ 0u, 2u, 3u } };
            }
            return water;
        }

        [[nodiscard]] std::shared_ptr<NavMeshSnapshot> BakeScene( const NavigationMeshLoader::NavSceneSnapshot& scene,
                                                                  const F32 wadingDepth,
                                                                  const I32 walkableRadius )
        {
            NavModelData data;
            REQUIRE( NavigationMeshLoader::BuildModelData( scene, data, wadingDepth ) );

            rcConfig config{};
            config.cs                     = 1.f;
            config.ch                     = 0.5f;
            config.walkableHeight         = 4;
            config.walkableClimb          = 2;
            config.walkableRadius         = walkableRadius;
            config.walkableSlopeAngle     = 45.f;
            config.maxSimplificationError = 1.3f;
            config.tileSize               = 32;
            rcCalcBounds( data.getVerts(), to_I32( data.getVertCount() ), config.bmin, config.bmax );

            const std::unique_ptr<DivideTileCache> tileCache = DivideTileCache::Create( config );
            REQUIRE( tileCache != nullptr );
            const TileRange fullRange{ 0, 0, tileCache->grid()._tilesX - 1, tileCache->grid()._tilesY - 1 };
            rcContextDivide context( false );
            StagedTiles staged;
            REQUIRE( tileCache->stageTiles( data, fullRange, context, nullptr, staged ) );
            NavMeshPtr navMesh = tileCache->createNavMesh();
            REQUIRE( navMesh != nullptr );
            REQUIRE( tileCache->commitTiles( staged, *navMesh, nullptr ) == TileCommitResult::COMMITTED );

            const auto snapshot = std::make_shared<NavMeshSnapshot>();
            snapshot->_navMesh  = navMesh.release();
            snapshot->_navQuery = dtAllocNavMeshQuery();
            REQUIRE( dtStatusSucceed( snapshot->_navQuery->init( snapshot->_navMesh, 2048 ) ) );
            return snapshot;
        }

        [[nodiscard]] std::shared_ptr<NavMeshSnapshot> BakeBay( const NavigationMeshLoader::MeshDetailLevel waterDetail,
                                                                const F32 wadingDepth )
        {
            NavigationMeshLoader::NavSceneSnapshot scene;
            scene._entries.push_back( MakeBayGround() );
            scene._entries.push_back( MakeBayWater( waterDetail ) );
            return BakeScene( scene, wadingDepth, 0 );
        }

        /// Flat ground with a dry strip along z between two deep pools, which leave no other way from north to south.
        [[nodiscard]] std::shared_ptr<NavMeshSnapshot> BakePools( const F32 stripWidth )
        {
            const F32 size      = to_F32( BAY_CELLS );
            const F32 poolWidth = (size - stripWidth) * 0.5f;

            NavigationMeshLoader::NavGeometryEntry ground;
            ground._areaType  = SamplePolyAreas::SAMPLE_POLYAREA_GROUND;
            ground._positions = { float3{ 0.f, -POOL_DEPTH, 0.f }, float3{ 0.f, -POOL_DEPTH, size },
                                  float3{ size, -POOL_DEPTH, size }, float3{ size, -POOL_DEPTH, 0.f } };
            ground._triangles = { uint3{ 0u, 1u, 2u }, uint3{ 0u, 2u, 3u } };

            NavigationMeshLoader::NavGeometryEntry pool;
            pool._areaType    = SamplePolyAreas::SAMPLE_POLYAREA_WATER;
            pool._detailLevel = NavigationMeshLoader::MeshDetailLevel::BOUNDINGBOX;

            const BoundingBox west{ float3{ 0.f, WATER_BOTTOM, 16.f }, float3{ poolWidth, 0.f, 48.f } };
            const BoundingBox east{ float3{ size - poolWidth, WATER_BOTTOM, 16.f }, float3{ size, 0.f, 48.f } };
            NavigationMeshLoader::NavSceneSnapshot scene;
            scene._entries.push_back( ground );
            pool._boxPoints = west.getPoints();
            scene._entries.push_back( pool );
            pool._boxPoints = east.getPoints();
            scene._entries.push_back( pool );
            return BakeScene( scene, WADING_DEPTH, POOL_RADIUS );
        }

        /// Whether ground 3, 4 and 5 cells high is walkable with a volume from volumeBottom to volumeTop, in cells
        [[nodiscard]] std::array<bool, 3> WalkableInVolume( const F32 volumeBottom, const F32 volumeTop )
        {
            constexpr F32 CELL_HEIGHT = 0.5f;
            const float3 boundsMin{ 0.f, 0.f, 0.f };
            const float3 boundsMax{ 3.f, 8.f, 1.f };
            rcContextDivide context( false );
            rcHeightfield solid;
            const bool isCreated = rcCreateHeightfield( &context,      //context
                                                        solid,         //heightfield
                                                        3,             //sizeX
                                                        1,             //sizeZ
                                                        boundsMin._v,  //minBounds
                                                        boundsMax._v,  //maxBounds
                                                        1.f,           //cellSize
                                                        CELL_HEIGHT ); //cellHeight
            REQUIRE( isCreated );
            for ( I32 x = 0; x < 3; ++x )
            {
                const bool isAdded = rcAddSpan( &context,         //context
                                                solid,            //heightfield
                                                x,                //x
                                                0,                //z
                                                0u,               //spanMin
                                                to_U16( x + 3 ),  //spanMax
                                                RC_WALKABLE_AREA, //areaID
                                                1 );              //flagMergeThreshold
                REQUIRE( isAdded );
            }
            rcCompactHeightfield compact;
            REQUIRE( rcBuildCompactHeightfield( &context, 4, 2, solid, compact ) );

            NavModelData data;
            data._blockedVolumes.emplace_back( float3{ 0.f, volumeBottom * CELL_HEIGHT, 0.f },
                                               float3{ 3.f, volumeTop * CELL_HEIGHT, 1.f } );
            REQUIRE( ErodeWalkableArea( context, data, 0, compact ) );

            std::array<bool, 3> isWalkable{};
            for ( size_t x = 0u; x < isWalkable.size(); ++x )
            {
                isWalkable[x] = compact.areas[compact.cells[x].index] != RC_NULL_AREA;
            }
            return isWalkable;
        }

        /// 0 when no polygon is within 2 m to the side and 1 m up or down
        [[nodiscard]] dtPolyRef FindPolygon( const NavMeshSnapshot& snapshot, const float3& position )
        {
            const float3 extents{ 2.f, 1.f, 2.f };
            const dtQueryFilter filter{};
            dtPolyRef polygon = 0u;
            const dtNavMeshQuery& query = *snapshot._navQuery;
            REQUIRE( dtStatusSucceed( query.findNearestPoly( position._v, extents._v, &filter, &polygon, nullptr ) ) );
            return polygon;
        }

        [[nodiscard]] U16 PolygonFlags( const NavMeshSnapshot& snapshot, const dtPolyRef polygon )
        {
            U16 flags = 0u;
            REQUIRE( dtStatusSucceed( snapshot._navMesh->getPolyFlags( polygon, &flags ) ) );
            return flags;
        }

        /// The number of polygons along the shortest path, or 0 if it does not reach its end
        [[nodiscard]] I32 FindPath( const NavMeshSnapshot& snapshot,
                                    const float3& start,
                                    const float3& end,
                                    std::array<dtPolyRef, MAX_PATHPOLY>& pathOut )
        {
            const dtPolyRef startPolygon = FindPolygon( snapshot, start );
            const dtPolyRef endPolygon   = FindPolygon( snapshot, end );
            REQUIRE( startPolygon != 0u );
            REQUIRE( endPolygon != 0u );

            const dtQueryFilter filter{};
            I32 pathLength = 0;
            const dtStatus pathStatus = snapshot._navQuery->findPath( startPolygon,   //startRef
                                                                      endPolygon,     //endRef
                                                                      start._v,       //startPos
                                                                      end._v,         //endPos
                                                                      &filter,        //filter
                                                                      pathOut.data(), //path
                                                                      &pathLength,    //pathCount
                                                                      MAX_PATHPOLY ); //maxPath
            REQUIRE( dtStatusSucceed( pathStatus ) );
            REQUIRE( pathLength > 0 );
            return pathOut[to_size( pathLength - 1 )] == endPolygon ? pathLength : 0;
        }

        /// The largest z along the shortest path. Fails the test if the path does not reach its end.
        [[nodiscard]] F32 PathDetour( const NavMeshSnapshot& snapshot, const float3& start, const float3& end )
        {
            std::array<dtPolyRef, MAX_PATHPOLY> path{};
            const I32 pathLength = FindPath( snapshot, start, end, path );
            REQUIRE( pathLength > 0 );

            std::array<F32, MAX_PATHVERT * 3> corners{};
            I32 cornerCount = 0;
            const dtStatus cornerStatus = snapshot._navQuery->findStraightPath( start._v,       //startPos
                                                                                end._v,         //endPos
                                                                                path.data(),    //path
                                                                                pathLength,     //pathSize
                                                                                corners.data(), //straightPath
                                                                                nullptr,        //straightPathFlags
                                                                                nullptr,        //straightPathRefs
                                                                                &cornerCount,   //straightPathCount
                                                                                MAX_PATHVERT ); //maxStraightPath
            REQUIRE( dtStatusSucceed( cornerStatus ) );
            F32 largest = -F32_MAX;
            for ( I32 i = 0; i < cornerCount; ++i )
            {
                largest = std::max( largest, corners[to_size( i ) * 3u + 2u] );
            }
            return largest;
        }
    }

    TEST_CASE( "Tile grid covers the geometry bounds and rejects invalid parameters", "[navmesh][tilecache]" )
    {
        const TileGridInfo grid = MakeGrid();
        CHECK( grid._tilesX == 2 );
        CHECK( grid._tilesY == 2 );
        CHECK( grid.tileCount() == 4 );
        CHECK( grid.tileWorldSize() == Catch::Approx( 32.f ) );

        // A partial last tile still counts
        const F32 bmin[3] = { 0.f, 0.f, 0.f };
        const F32 bmaxPartial[3] = { 65.f, 10.f, 33.f };
        TileGridInfo partial;
        REQUIRE( CalcTileGrid( bmin, bmaxPartial, 1.f, 0.5f, 32, 4, partial ) );
        CHECK( partial._tilesX == 3 );
        CHECK( partial._tilesY == 2 );

        const F32 bmaxSubCell[3] = { 64.4f, 10.f, 64.4f };
        TileGridInfo subCell;
        REQUIRE( CalcTileGrid( bmin, bmaxSubCell, 1.f, 0.5f, 32, 4, subCell ) );
        CHECK( subCell._tilesX == 3 );
        CHECK( subCell._tilesY == 3 );

        TileGridInfo rejected;
        const F32 bmax[3] = { 64.f, 10.f, 64.f };
        CHECK_FALSE( CalcTileGrid( bmin, bmax, 0.f, 0.5f, 32, 4, rejected ) );   // cell size
        CHECK_FALSE( CalcTileGrid( bmin, bmax, 1.f, 0.f, 32, 4, rejected ) );    // cell height
        CHECK_FALSE( CalcTileGrid( bmin, bmax, 1.f, 0.5f, 4, 4, rejected ) );    // tile too small
        CHECK_FALSE( CalcTileGrid( bmin, bmax, 1.f, 0.5f, 4096, 4, rejected ) ); // tile too large
        CHECK_FALSE( CalcTileGrid( bmin, bmax, 1.f, 0.5f, 32, -1, rejected ) );  // negative border
        CHECK_FALSE( CalcTileGrid( bmin, bmax, 1.f, 0.5f, 32, std::numeric_limits<I32>::max(), rejected ) );
        CHECK_FALSE( CalcTileGrid( bmax, bmin, 1.f, 0.5f, 32, 4, rejected ) );   // inverted bounds
    }

    TEST_CASE( "Tile budget keeps Detour polygon references within 32 bits", "[navmesh][tilecache]" )
    {
        I32 maxTiles = 0;
        I32 maxPolys = 0;
        REQUIRE( CalcNavMeshTileBudget( MakeGrid(), maxTiles, maxPolys ) );
        CHECK( maxTiles >= 4 * EXPECTED_LAYERS_PER_TILE );
        CHECK( (maxTiles & (maxTiles - 1)) == 0 );
        CHECK( (maxPolys & (maxPolys - 1)) == 0 );
        CHECK( maxTiles * maxPolys == (1 << DETOUR_TILE_PLUS_POLY_BITS) );

        TileGridInfo outdoors = MakeGrid();
        outdoors._tilesX = 80;
        outdoors._tilesY = 80;
        REQUIRE( CalcNavMeshTileBudget( outdoors, maxTiles, maxPolys ) );
        CHECK( maxTiles > outdoors.tileCount() );
        CHECK( maxPolys >= (1 << MIN_POLY_BITS) );
        CHECK( maxTiles * maxPolys == (1 << DETOUR_TILE_PLUS_POLY_BITS) );

        TileGridInfo huge = MakeGrid();
        huge._tilesX = 4096;
        huge._tilesY = 4096;
        CHECK_FALSE( CalcNavMeshTileBudget( huge, maxTiles, maxPolys ) );

        TileGridInfo empty = MakeGrid();
        empty._tilesX = 0;
        CHECK_FALSE( CalcNavMeshTileBudget( empty, maxTiles, maxPolys ) );
    }

    TEST_CASE( "Affected tile range is limited to tiles whose border-expanded bounds overlap the edit", "[navmesh][tilecache]" )
    {
        const TileGridInfo grid = MakeGrid();
        TileRange range;

        {
            // Deep inside tile (1, 0); the 4 unit border does not reach tile 0 in X
            const F32 bmin[3] = { 40.f, 0.f, 10.f };
            const F32 bmax[3] = { 42.f, 5.f, 12.f };
            REQUIRE( CalcAffectedTileRange( grid, bmin, bmax, range ) );
            CHECK( range._minX == 1 );
            CHECK( range._maxX == 1 );
            CHECK( range._minY == 0 );
            CHECK( range._maxY == 0 );
            CHECK( range.tileCount() == 1 );
        }
        {
            // Near the seam: the neighbour is rebuilt because its border overlaps the edit
            const F32 bmin[3] = { 30.f, 0.f, 10.f };
            const F32 bmax[3] = { 31.f, 5.f, 12.f };
            REQUIRE( CalcAffectedTileRange( grid, bmin, bmax, range ) );
            CHECK( range._minX == 0 );
            CHECK( range._maxX == 1 );
            CHECK( range.tileCount() == 2 );
        }
        {
            // Border touching exactly is still affected
            const F32 bmin[3] = { 28.f, 0.f, 10.f };
            const F32 bmax[3] = { 28.f, 5.f, 12.f };
            REQUIRE( CalcAffectedTileRange( grid, bmin, bmax, range ) );
            CHECK( range.contains( 1, 0 ) );
        }
        {
            // Larger than the grid is clipped to it
            const F32 bmin[3] = { -100.f, 0.f, -100.f };
            const F32 bmax[3] = { 100.f, 5.f, 100.f };
            REQUIRE( CalcAffectedTileRange( grid, bmin, bmax, range ) );
            CHECK( range.tileCount() == 4 );
        }
        {
            const F32 bmin[3] = { 200.f, 0.f, 10.f };
            const F32 bmax[3] = { 210.f, 5.f, 12.f };
            CHECK_FALSE( CalcAffectedTileRange( grid, bmin, bmax, range ) );
            CHECK( range.empty() );
        }
        {
            const F32 bmin[3] = { 10.f, 0.f, 10.f };
            const F32 bmax[3] = { 5.f, 0.f, 12.f };
            CHECK_FALSE( CalcAffectedTileRange( grid, bmin, bmax, range ) );
            const F32 nanMin[3] = { std::numeric_limits<F32>::quiet_NaN(), 0.f, 0.f };
            const F32 okMax[3] = { 5.f, 0.f, 5.f };
            CHECK_FALSE( CalcAffectedTileRange( grid, nanMin, okMax, range ) );
        }
    }

    TEST_CASE( "Grid containment detects geometry that no longer fits the tile grid", "[navmesh][tilecache]" )
    {
        const TileGridInfo grid = MakeGrid();
        {
            const F32 bmin[3] = { 1.f, 0.f, 1.f };
            const F32 bmax[3] = { 60.f, 8.f, 60.f };
            CHECK( GridContainsBounds( grid, bmin, bmax ) );
        }
        {
            const F32 bmin[3] = { -5.f, 0.f, 1.f };
            const F32 bmax[3] = { 60.f, 8.f, 60.f };
            CHECK_FALSE( GridContainsBounds( grid, bmin, bmax ) );
        }
        {
            const F32 bmin[3] = { 1.f, 0.f, 1.f };
            const F32 bmax[3] = { 60.f, 80.f, 60.f };
            CHECK_FALSE( GridContainsBounds( grid, bmin, bmax ) );
        }
        {
            const F32 bmin[3] = { 1.f, 0.f, 1.f };
            const F32 bmax[3] = { 200.f, 8.f, 60.f };
            CHECK_FALSE( GridContainsBounds( grid, bmin, bmax ) );
        }
    }

    TEST_CASE( "Tile cache header validation never accepts stale, partial or foreign files", "[navmesh][tilecache]" )
    {
        U64 fileSize = 0u;
        TileCacheFileHeader header = MakeValidHeader( fileSize );
        CHECK( ValidateTileCacheHeader( header, CONFIG_HASH, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::VALID );

        CHECK( ValidateTileCacheHeader( header, CONFIG_HASH + 1u, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::CONFIG_MISMATCH );
        CHECK( ValidateTileCacheHeader( header, CONFIG_HASH, GEOMETRY_HASH + 1u, fileSize ) == TileCacheHeaderStatus::GEOMETRY_MISMATCH );
        CHECK( ValidateTileCacheHeader( header, CONFIG_HASH, GEOMETRY_HASH, fileSize - 1u ) == TileCacheHeaderStatus::SIZE_MISMATCH );
        CHECK( ValidateTileCacheHeader( header, CONFIG_HASH, GEOMETRY_HASH, fileSize + 1u ) == TileCacheHeaderStatus::SIZE_MISMATCH );
        CHECK( ValidateTileCacheHeader( header, CONFIG_HASH, GEOMETRY_HASH, sizeof( TileCacheFileHeader ) - 1u ) == TileCacheHeaderStatus::SIZE_MISMATCH );

        TileCacheFileHeader bad = header;
        bad._magic = 0;
        CHECK( ValidateTileCacheHeader( bad, CONFIG_HASH, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::BAD_MAGIC );

        bad = header;
        bad._version = TILE_CACHE_VERSION + 1;
        CHECK( ValidateTileCacheHeader( bad, CONFIG_HASH, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::BAD_VERSION );

        bad = header;
        bad._tilesX += 1;
        CHECK( ValidateTileCacheHeader( bad, CONFIG_HASH, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::INVALID_GRID );

        bad = header;
        bad._tileSize = 0;
        CHECK( ValidateTileCacheHeader( bad, CONFIG_HASH, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::INVALID_GRID );

        bad = header;
        bad._tileCount = 0;
        CHECK( ValidateTileCacheHeader( bad, CONFIG_HASH, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::INVALID_TILE_COUNT );

        bad = header;
        bad._tileCount = header._maxTiles + 1;
        CHECK( ValidateTileCacheHeader( bad, CONFIG_HASH, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::INVALID_TILE_COUNT );

        // Claims more tiles than the payload can hold
        bad = header;
        bad._tileCount = 2;
        CHECK( ValidateTileCacheHeader( bad, CONFIG_HASH, GEOMETRY_HASH, fileSize ) == TileCacheHeaderStatus::SIZE_MISMATCH );

        for ( U8 i = 0u; i < to_U8( TileCacheHeaderStatus::COUNT ); ++i )
        {
            CHECK( std::string_view{ TileCacheHeaderStatusName( static_cast<TileCacheHeaderStatus>(i) ) } != "unknown" );
        }
    }

    TEST_CASE( "Tile cache checksum is deterministic and content sensitive", "[navmesh][tilecache]" )
    {
        const U8 a[4] = { 1u, 2u, 3u, 4u };
        const U8 b[4] = { 1u, 2u, 3u, 5u };

        const U64 first = UpdateTileCacheChecksum( TILE_CACHE_CHECKSUM_SEED, a, sizeof( a ) );
        CHECK( first == UpdateTileCacheChecksum( TILE_CACHE_CHECKSUM_SEED, a, sizeof( a ) ) );
        CHECK( first != UpdateTileCacheChecksum( TILE_CACHE_CHECKSUM_SEED, b, sizeof( b ) ) );
        CHECK( UpdateTileCacheChecksum( TILE_CACHE_CHECKSUM_SEED, a, 0u ) == TILE_CACHE_CHECKSUM_SEED );

        // Chunked updates match a single pass
        U64 chunked = UpdateTileCacheChecksum( TILE_CACHE_CHECKSUM_SEED, a, 2u );
        chunked = UpdateTileCacheChecksum( chunked, a + 2, 2u );
        CHECK( chunked == first );
    }

    TEST_CASE( "Tile cache persists layers and rebuilds Detour tiles", "[navmesh][tilecache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const F32 slope = GENERATE( 0.f, 45.f );
        const SamplePolyAreas area = GENERATE( SamplePolyAreas::SAMPLE_POLYAREA_GROUND, SamplePolyAreas::SAMPLE_AREA_OBSTACLE );
        NavModelData data;
        NavigationMeshLoader::AddVertex( &data, float3( 0.f, 1.f, 0.f ) );
        NavigationMeshLoader::AddVertex( &data, float3( 0.f, 1.f, 64.f ) );
        NavigationMeshLoader::AddVertex( &data, float3( 64.f, 1.f, 64.f ) );
        NavigationMeshLoader::AddVertex( &data, float3( 64.f, 1.f, 0.f ) );
        NavigationMeshLoader::AddTriangle( &data, uint3( 0u, 1u, 2u ), 0u, area );
        NavigationMeshLoader::AddTriangle( &data, uint3( 0u, 2u, 3u ), 0u, area );

        rcConfig config{};
        config.cs = 1.f;
        config.ch = 0.5f;
        config.walkableHeight = 2;
        config.walkableClimb = 1;
        config.walkableRadius = 0;
        config.walkableSlopeAngle = slope;
        config.maxEdgeLen = 12;
        config.maxSimplificationError = 1.3f;
        config.maxVertsPerPoly = 6;
        config.detailSampleDist = 6.f;
        config.detailSampleMaxError = 1.f;
        config.tileSize = 32;
        const F32 boundsMin[3] = { 0.f, 0.f, 0.f };
        const F32 boundsMax[3] = { 64.f, 4.f, 64.f };
        rcVcopy( config.bmin, boundsMin );
        rcVcopy( config.bmax, boundsMax );

        std::unique_ptr<DivideTileCache> tileCache = DivideTileCache::Create( config );
        REQUIRE( tileCache != nullptr );
        const TileGridInfo& grid = tileCache->grid();
        const TileRange fullRange{ 0, 0, grid._tilesX - 1, grid._tilesY - 1 };
        REQUIRE( grid.tileCount() == 4 );
        rcContextDivide context( false );
        StagedTiles staged;
        REQUIRE( tileCache->stageTiles( data, fullRange, context, nullptr, staged ) );
        for ( const StagedTile& tile : staged )
        {
            for ( const StagedTileLayer& layer : tile._layers )
            {
                // Layers are stored compressed: well under the header plus the height, area and connection grids.
                const dtTileCacheLayerHeader* layerHeader = reinterpret_cast<const dtTileCacheLayerHeader*>( layer._data.get() );
                const I32 uncompressedSize = to_I32( sizeof( dtTileCacheLayerHeader ) ) + to_I32( layerHeader->width ) * to_I32( layerHeader->height ) * 3;
                CHECK( layer._size < uncompressedSize / 2 );
            }
        }

        NavMeshPtr navMesh = tileCache->createNavMesh();
        REQUIRE( navMesh != nullptr );
        REQUIRE( tileCache->commitTiles( staged, *navMesh, nullptr ) == TileCommitResult::COMMITTED );
        REQUIRE( tileCache->compressedTileCount() == 4 );

        const dtTileRef untouchedTile = navMesh->getTileRefAt( 0, 0, 0 );
        // The final layer count would fit, but the first replacement alone would exceed capacity.
        StagedTiles overCapacity( 2u );
        overCapacity[0]._layers.resize( to_size( navMesh->getMaxTiles() - 2 ) );
        overCapacity[1]._tx = 1;
        CHECK( tileCache->commitTiles( overCapacity, *navMesh, nullptr ) == TileCommitResult::REJECTED );
        CHECK( tileCache->compressedTileCount() == 4 );
        CHECK( navMesh->getTileRefAt( 0, 0, 0 ) == untouchedTile );

        TileRange changedRange;
        const F32 changedMin[3] = { 40.f, 0.f, 10.f };
        const F32 changedMax[3] = { 42.f, 4.f, 12.f };
        REQUIRE( CalcAffectedTileRange( grid, changedMin, changedMax, changedRange ) );
        REQUIRE( changedRange.tileCount() == 1 );
        REQUIRE( changedRange.contains( 1, 0 ) );

        StagedTiles changedTiles;
        REQUIRE( tileCache->stageTiles( data, changedRange, context, nullptr, changedTiles ) );
        REQUIRE( tileCache->commitTiles( changedTiles, *navMesh, nullptr ) == TileCommitResult::COMMITTED );
        CHECK( navMesh->getTileRefAt( 0, 0, 0 ) == untouchedTile );
        CHECK( navMesh->getTileRefAt( 1, 0, 0 ) != 0u );
        CHECK( tileCache->compressedTileCount() == 4 );

        TemporaryTileCacheFile cacheFile{
            getTemporaryDirectory().fileSystemPath() /
            ("DivideFrameworkTileCache_" +
             std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) +
             ".tilecache")
        };
        const std::string filePath = cacheFile._path.string();
        CHECK( tileCache->save( filePath.c_str(), CONFIG_HASH, GEOMETRY_HASH ) );
        CHECK( tileCache->save( filePath.c_str(), CONFIG_HASH, GEOMETRY_HASH ) );

        std::unique_ptr<DivideTileCache> loadedCache = DivideTileCache::Load( filePath.c_str(), config, CONFIG_HASH, GEOMETRY_HASH );
        REQUIRE( loadedCache != nullptr );
        CHECK( loadedCache->compressedTileCount() == tileCache->compressedTileCount() );

        NavMeshPtr loadedMesh = loadedCache->createNavMesh();
        REQUIRE( loadedMesh != nullptr );
        REQUIRE( loadedCache->buildAllNavMeshTiles( *loadedMesh, nullptr ) );

        CHECK( loadedMesh->getTileRefAt( 0, 0, 0 ) != 0u );
        for ( I32 ty = 0; ty < grid._tilesY; ++ty )
        {
            for ( I32 tx = 0; tx < grid._tilesX; ++tx )
            {
                // Tiles rebuilt from the decompressed layers match the ones built before saving.
                const dtMeshTile* original = navMesh->getTileAt( tx, ty, 0 );
                const dtMeshTile* reloaded = loadedMesh->getTileAt( tx, ty, 0 );
                REQUIRE( original != nullptr );
                REQUIRE( reloaded != nullptr );
                CHECK( original->header->polyCount > 0 );
                CHECK( original->header->polyCount == reloaded->header->polyCount );
                CHECK( original->header->vertCount == reloaded->header->vertCount );
                CHECK( std::equal( original->verts, original->verts + to_size( original->header->vertCount ) * 3u, reloaded->verts ) );
            }
        }

        // A layer the cache refuses after the old ones were removed: the edit is partly applied, not rejected
        const I32 tilesBefore = tileCache->compressedTileCount();
        StagedTiles corrupt( 1u );
        StagedTileLayer& badLayer = corrupt[0]._layers.emplace_back();
        badLayer._size = to_I32( sizeof( dtTileCacheLayerHeader ) );
        badLayer._data.reset( static_cast<U8*>( dtAlloc( sizeof( dtTileCacheLayerHeader ), DT_ALLOC_PERM ) ) );
        REQUIRE( badLayer._data != nullptr );
        std::memset( badLayer._data.get(), 0, sizeof( dtTileCacheLayerHeader ) );
        CHECK( tileCache->commitTiles( corrupt, *navMesh, nullptr ) == TileCommitResult::PARTIAL );
        CHECK( tileCache->compressedTileCount() < tilesBefore );
    }

    TEST_CASE( "Ground under deep water is not walkable", "[navmesh][tilecache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const float3 deepBed    = BayGround( 32.f, 10.f );
        const float3 shallowBed = BayGround( BAY_WEST + 3.f, 10.f );
        const float3 westShore  = BayGround( 4.f, 8.f );
        const float3 eastShore  = BayGround( 60.f, 8.f );
        const U16 walkFlags     = to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_WALK );
        const U16 swimFlags     = to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_SWIM );

        SECTION( "Paths go round it through the shallows" )
        {
            const auto snapshot = BakeBay( NavigationMeshLoader::MeshDetailLevel::BOUNDINGBOX, WADING_DEPTH );
            CHECK( FindPolygon( *snapshot, deepBed ) == 0u );
            const dtPolyRef shallows = FindPolygon( *snapshot, shallowBed );
            REQUIRE( shallows != 0u );
            CHECK( PolygonFlags( *snapshot, shallows ) == walkFlags );

            // The bed is WADING_DEPTH deep 4 m from the shore and a cell height deeper 6 m from it.
            // The contours are simplified by up to 1.3 m.
            const F32 detour = PathDetour( *snapshot, westShore, eastShore );
            CHECK( detour > BAY_SHORE - 7.5f );
            CHECK( detour < BAY_SHORE );
        }

        SECTION( "A larger wading depth keeps the whole bed" )
        {
            const auto snapshot = BakeBay( NavigationMeshLoader::MeshDetailLevel::BOUNDINGBOX, -deepBed.y + 1.f );
            const dtPolyRef bed = FindPolygon( *snapshot, deepBed );
            REQUIRE( bed != 0u );
            CHECK( PolygonFlags( *snapshot, bed ) == walkFlags );
        }

        SECTION( "The full geometry of the water adds a surface for swimmers above it" )
        {
            const auto snapshot = BakeBay( NavigationMeshLoader::MeshDetailLevel::MAXIMUM, WADING_DEPTH );
            CHECK( FindPolygon( *snapshot, deepBed ) == 0u );
            const dtPolyRef surface = FindPolygon( *snapshot, float3{ deepBed.x, 0.f, deepBed.z } );
            REQUIRE( surface != 0u );
            CHECK( PolygonFlags( *snapshot, surface ) == swimFlags );
        }
    }

    TEST_CASE( "Agents keep their radius from ground under deep water", "[navmesh][tilecache]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const float3 north{ 32.f, -POOL_DEPTH, 8.f };
        const float3 south{ 32.f, -POOL_DEPTH, 56.f };
        std::array<dtPolyRef, MAX_PATHPOLY> path{};

        SECTION( "A strip narrower than the agent between two pools is closed" )
        {
            CHECK( FindPath( *BakePools( 6.f ), north, south, path ) == 0 );
        }

        SECTION( "A wide strip stays open" )
        {
            CHECK( FindPath( *BakePools( 16.f ), north, south, path ) > 0 );
        }
    }

    TEST_CASE( "Ground level with the top of a blocked volume stays walkable", "[navmesh][tilecache]" )
    {
        CHECK( WalkableInVolume( 0.f, 4.f ) == std::array<bool, 3>{ false, true, true } );
        CHECK( WalkableInVolume( 0.f, 4.5f ) == std::array<bool, 3>{ false, false, true } );
    }

    TEST_CASE( "Ground below the bottom of a blocked volume stays walkable", "[navmesh][tilecache]" )
    {
        CHECK( WalkableInVolume( 3.8f, 8.f ) == std::array<bool, 3>{ true, false, false } );
        CHECK( WalkableInVolume( 4.f, 8.f ) == std::array<bool, 3>{ true, false, false } );
    }

    TEST_CASE( "Polygon flags follow the area id, with null areas disabled", "[navmesh][tilecache]" )
    {
        CHECK( PolyFlagsForArea( RC_NULL_AREA ) == to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_DISABLED ) );
        CHECK( PolyFlagsForArea( to_U8( to_base( SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) + 1u ) ) == to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_WALK ) );
        CHECK( PolyFlagsForArea( to_U8( to_base( SamplePolyAreas::SAMPLE_POLYAREA_WATER ) + 1u ) ) == to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_SWIM ) );
        CHECK( (PolyFlagsForArea( to_U8( to_base( SamplePolyAreas::SAMPLE_POLYAREA_DOOR ) + 1u ) ) & to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_DOOR )) != 0u );
        CHECK( (PolyFlagsForArea( to_U8( to_base( SamplePolyAreas::SAMPLE_POLYAREA_JUMP ) + 1u ) ) & to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_JUMP )) != 0u );
        CHECK( PolyFlagsForArea( 200u ) == to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_DISABLED ) );
    }
}
