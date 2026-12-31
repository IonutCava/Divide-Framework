/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#include "Headers/DivideTileCache.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshLoader.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshAtomicFile.h"

#include <lz4.h>
#include <lz4hc.h>
#include "Utility/Headers/Localization.h"

namespace Divide::AI::Navigation
{
    namespace
    {
        constexpr F32 MAX_GRID_CELLS = 1.0e6f;

        class HeapTileCacheAllocator final : public dtTileCacheAlloc
        {
          public:
            void* alloc( const size_t size ) override { return dtAlloc( size, DT_ALLOC_TEMP ); }
            void free( void* ptr ) override { dtFree( ptr ); }
        };

        /// LZ4 HC when baking, the fast LZ4 decoder when a tile is rebuilt. See decision 0041.
        class Lz4TileCompressor final : public dtTileCacheCompressor
        {
          public:
            int maxCompressedSize( const int bufferSize ) override
            {
                return LZ4_compressBound( bufferSize );
            }

            dtStatus compress( const unsigned char* buffer, const int bufferSize, unsigned char* compressed, const int maxCompressedSize, int* compressedSize ) override
            {
                const I32 written = LZ4_compress_HC( reinterpret_cast<const char*>( buffer ), reinterpret_cast<char*>( compressed ),
                                                     bufferSize, maxCompressedSize, Config::Navigation::TILE_CACHE_LZ4HC_LEVEL );
                // The output holds LZ4_compressBound bytes, so only a failed encoder state allocation lands here.
                if ( written <= 0 )
                {
                    return DT_FAILURE | DT_OUT_OF_MEMORY;
                }

                *compressedSize = written;
                return DT_SUCCESS;
            }

            dtStatus decompress( const unsigned char* compressed, const int compressedSize, unsigned char* buffer, const int maxBufferSize, int* bufferSize ) override
            {
                const I32 read = LZ4_decompress_safe( reinterpret_cast<const char*>( compressed ), reinterpret_cast<char*>( buffer ),
                                                      compressedSize, maxBufferSize );
                if ( read < 0 )
                {
                    return DT_FAILURE | DT_INVALID_PARAM;
                }

                *bufferSize = read;
                return DT_SUCCESS;
            }
        };

        class TileMeshProcess final : public dtTileCacheMeshProcess
        {
          public:
            void process( dtNavMeshCreateParams* params, unsigned char* polyAreas, unsigned short* polyFlags ) override
            {
                for ( I32 i = 0; i < params->polyCount; ++i )
                {
                    polyFlags[i] = PolyFlagsForArea( polyAreas[i] );
                }
            }
        };

        bool IsFiniteRange( const F32 minValue, const F32 maxValue ) noexcept
        {
            return std::isfinite( minValue ) && std::isfinite( maxValue ) && minValue <= maxValue;
        }

        using HeightfieldPtr = std::unique_ptr<rcHeightfield, decltype( &rcFreeHeightField )>;
        using CompactHeightfieldPtr = std::unique_ptr<rcCompactHeightfield, decltype( &rcFreeCompactHeightfield )>;
        using LayerSetPtr = std::unique_ptr<rcHeightfieldLayerSet, decltype( &rcFreeHeightfieldLayerSet )>;

        /// Triangles bucketed by every tile of a range whose border-expanded bounds they overlap.
        class TileTriangleBins
        {
          public:
            void build( const NavModelData& data, const TileGridInfo& grid, const TileRange& range )
            {
                _range = range;
                _width = range._maxX - range._minX + 1;
                const size_t tileCount = to_size( _width ) * to_size( range._maxY - range._minY + 1 );
                _offsets.assign( tileCount + 1u, 0u );

                const U32 triangleCount = data.getTriCount();
                for ( U32 t = 0u; t < triangleCount; ++t )
                {
                    TileRange r;
                    if ( triangleRange( data, grid, t, r ) )
                    {
                        forEachTile( r, [this]( const size_t index, const U32 ) { ++_offsets[index + 1u]; }, 0u );
                    }
                }

                for ( size_t i = 1u; i < _offsets.size(); ++i )
                {
                    _offsets[i] += _offsets[i - 1u];
                }

                _triangles.resize( _offsets.back() );
                _cursors.assign( _offsets.begin(), _offsets.end() - 1 );
                for ( U32 t = 0u; t < triangleCount; ++t )
                {
                    TileRange r;
                    if ( triangleRange( data, grid, t, r ) )
                    {
                        forEachTile( r, [this]( const size_t index, const U32 triangle ) { _triangles[_cursors[index]++] = triangle; }, t );
                    }
                }
            }

            [[nodiscard]] std::pair<const U32*, size_t> trianglesFor( const I32 tx, const I32 ty ) const noexcept
            {
                const size_t index = to_size( ty - _range._minY ) * to_size( _width ) + to_size( tx - _range._minX );
                const U32* data = _triangles.empty() ? nullptr : _triangles.data() + _offsets[index];
                return { data, _offsets[index + 1u] - _offsets[index] };
            }

          private:
            bool triangleRange( const NavModelData& data, const TileGridInfo& grid, const U32 triangle, TileRange& rangeOut ) const noexcept
            {
                const F32* verts = data.getVerts();
                const I32* tris = data.getTris() + to_size( triangle ) * 3u;
                F32 boundsMin[3] = { F32_MAX, 0.f, F32_MAX };
                F32 boundsMax[3] = { -F32_MAX, 0.f, -F32_MAX };
                for ( U8 v = 0u; v < 3u; ++v )
                {
                    const F32* vertex = verts + to_size( tris[v] ) * 3u;
                    boundsMin[0] = std::min( boundsMin[0], vertex[0] );
                    boundsMin[2] = std::min( boundsMin[2], vertex[2] );
                    boundsMax[0] = std::max( boundsMax[0], vertex[0] );
                    boundsMax[2] = std::max( boundsMax[2], vertex[2] );
                }

                if ( !CalcAffectedTileRange( grid, boundsMin, boundsMax, rangeOut ) )
                {
                    return false;
                }

                rangeOut._minX = std::max( rangeOut._minX, _range._minX );
                rangeOut._minY = std::max( rangeOut._minY, _range._minY );
                rangeOut._maxX = std::min( rangeOut._maxX, _range._maxX );
                rangeOut._maxY = std::min( rangeOut._maxY, _range._maxY );
                return !rangeOut.empty();
            }

            template<typename Func>
            void forEachTile( const TileRange& r, Func&& func, const U32 triangle )
            {
                for ( I32 y = r._minY; y <= r._maxY; ++y )
                {
                    for ( I32 x = r._minX; x <= r._maxX; ++x )
                    {
                        func( to_size( y - _range._minY ) * to_size( _width ) + to_size( x - _range._minX ), triangle );
                    }
                }
            }

          private:
            TileRange _range;
            I32 _width = 0;
            vector<size_t> _offsets;
            vector<size_t> _cursors;
            vector<U32> _triangles;
        };
    }

    U16 PolyFlagsForArea( const U8 area ) noexcept
    {
        const U16 walkFlag = to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_WALK );
        if ( area == RC_NULL_AREA )
        {
            return to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_DISABLED );
        }

        switch ( static_cast<SamplePolyAreas>(area - 1u) )
        {
            case SamplePolyAreas::SAMPLE_POLYAREA_GROUND:
            case SamplePolyAreas::SAMPLE_POLYAREA_ROAD:
            case SamplePolyAreas::SAMPLE_POLYAREA_GRASS:
                return walkFlag;
            case SamplePolyAreas::SAMPLE_POLYAREA_WATER:
                return to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_SWIM );
            case SamplePolyAreas::SAMPLE_POLYAREA_DOOR:
                return walkFlag | to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_DOOR );
            case SamplePolyAreas::SAMPLE_POLYAREA_JUMP:
                return walkFlag | to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_JUMP );
            default:
                break;
        }

        return to_U16( SamplePolyFlags::SAMPLE_POLYFLAGS_DISABLED );
    }

    bool ErodeWalkableArea( rcContext& ctx,
                            const NavModelData& data,
                            const I32 walkableRadius,
                            rcCompactHeightfield& heightfieldInOut )
    {
        for ( const BoundingBox& volume : data._blockedVolumes )
        {
            // rcMarkBoxArea rounds both ends down to whole cells
            float3 bottom = volume._min;
            float3 top    = volume._max;
            bottom.y += heightfieldInOut.ch * (1.f - Config::Navigation::BLOCKED_VOLUME_MARGIN);
            top.y    -= heightfieldInOut.ch * Config::Navigation::BLOCKED_VOLUME_MARGIN;
            rcMarkBoxArea( &ctx, bottom._v, top._v, RC_NULL_AREA, heightfieldInOut );
        }
        return rcErodeWalkableArea( &ctx, walkableRadius, heightfieldInOut );
    }

    bool CalcTileGrid( const F32* bmin, const F32* bmax, const F32 cellSize, const F32 cellHeight, const I32 tileSize, const I32 borderSize, TileGridInfo& gridOut ) noexcept
    {
        if ( !(cellSize > 0.f) || !(cellHeight > 0.f) || !std::isfinite( cellSize ) || !std::isfinite( cellHeight ) ||
             tileSize < MIN_TILE_SIZE || tileSize > MAX_TILE_SIZE ||
             borderSize < 0 || borderSize > (255 - tileSize) / 2 )
        {
            return false;
        }

        for ( U8 i = 0u; i < 3u; ++i )
        {
            if ( !IsFiniteRange( bmin[i], bmax[i] ) )
            {
                return false;
            }
        }

        const F32 cellsX = (bmax[0] - bmin[0]) / cellSize;
        const F32 cellsZ = (bmax[2] - bmin[2]) / cellSize;
        if ( cellsX > MAX_GRID_CELLS || cellsZ > MAX_GRID_CELLS )
        {
            return false;
        }

        const I32 gridWidth = std::max( 1, to_I32( std::ceil( cellsX ) ) );
        const I32 gridHeight = std::max( 1, to_I32( std::ceil( cellsZ ) ) );

        gridOut = {};
        for ( U8 i = 0u; i < 3u; ++i )
        {
            gridOut._origin[i] = bmin[i];
            gridOut._maxBound[i] = bmax[i];
        }
        gridOut._cellSize = cellSize;
        gridOut._cellHeight = cellHeight;
        gridOut._tileSize = tileSize;
        gridOut._borderSize = borderSize;
        gridOut._tilesX = (gridWidth + tileSize - 1) / tileSize;
        gridOut._tilesY = (gridHeight + tileSize - 1) / tileSize;
        return true;
    }

    bool CalcNavMeshTileBudget( const TileGridInfo& grid, I32& maxTilesOut, I32& maxPolysPerTileOut ) noexcept
    {
        if ( grid._tilesX <= 0 || grid._tilesY <= 0 )
        {
            return false;
        }

        constexpr I64 MAX_SLOTS = I64{ 1 } << (DETOUR_TILE_PLUS_POLY_BITS - MIN_POLY_BITS);
        const I64 cells = to_I64( grid._tilesX ) * to_I64( grid._tilesY );
        if ( cells > MAX_SLOTS )
        {
            return false;
        }

        // Most outdoor tiles have one layer. Share spare slots across the grid.
        // commitTiles checks the actual layer count before replacing any tiles.
        const I64 slots = std::min( MAX_SLOTS, cells * EXPECTED_LAYERS_PER_TILE );
        I32 tileBits = 0;
        while ( (I64{ 1 } << tileBits) < slots )
        {
            ++tileBits;
        }

        maxTilesOut = 1 << tileBits;
        maxPolysPerTileOut = 1 << (DETOUR_TILE_PLUS_POLY_BITS - tileBits);
        return true;
    }

    bool CalcAffectedTileRange( const TileGridInfo& grid, const F32* boundsMin, const F32* boundsMax, TileRange& rangeOut ) noexcept
    {
        rangeOut = {};
        if ( grid._tilesX <= 0 || grid._tilesY <= 0 || !(grid.tileWorldSize() > 0.f) ||
             !IsFiniteRange( boundsMin[0], boundsMax[0] ) || !IsFiniteRange( boundsMin[2], boundsMax[2] ) )
        {
            return false;
        }

        const F32 tileWorldSize = grid.tileWorldSize();
        const F32 border = to_F32( grid._borderSize ) * grid._cellSize;
        // A tile is affected when its border-expanded rectangle overlaps the bounds; touching edges count.
        const auto axisRange = [&]( const I32 axis, const I32 tileCount, I32& minOut, I32& maxOut )
        {
            const F32 low = std::ceil( (boundsMin[axis] - grid._origin[axis] - border) / tileWorldSize ) - 1.f;
            const F32 high = std::floor( (boundsMax[axis] - grid._origin[axis] + border) / tileWorldSize );
            if ( high < 0.f || low > to_F32( tileCount - 1 ) )
            {
                return false;
            }

            minOut = to_I32( std::max( low, 0.f ) );
            maxOut = to_I32( std::min( high, to_F32( tileCount - 1 ) ) );
            return true;
        };

        if ( !axisRange( 0, grid._tilesX, rangeOut._minX, rangeOut._maxX ) ||
             !axisRange( 2, grid._tilesY, rangeOut._minY, rangeOut._maxY ) )
        {
            rangeOut = {};
            return false;
        }

        return true;
    }

    bool GridContainsBounds( const TileGridInfo& grid, const F32* boundsMin, const F32* boundsMax ) noexcept
    {
        if ( !IsFiniteRange( boundsMin[0], boundsMax[0] ) ||
             !IsFiniteRange( boundsMin[1], boundsMax[1] ) ||
             !IsFiniteRange( boundsMin[2], boundsMax[2] ) )
        {
            return false;
        }

        const F32 epsilon = grid._cellSize * 0.001f;
        const F32 gridMaxX = grid._origin[0] + to_F32( grid._tilesX ) * grid.tileWorldSize() + grid._cellSize;
        const F32 gridMaxZ = grid._origin[2] + to_F32( grid._tilesY ) * grid.tileWorldSize() + grid._cellSize;
        return boundsMin[0] >= grid._origin[0] - epsilon && boundsMax[0] <= gridMaxX &&
               boundsMin[1] >= grid._origin[1] - epsilon && boundsMax[1] <= grid._maxBound[1] + epsilon &&
               boundsMin[2] >= grid._origin[2] - epsilon && boundsMax[2] <= gridMaxZ;
    }

    U64 UpdateTileCacheChecksum( U64 checksum, const void* data, const size_t size ) noexcept
    {
        const U8* bytes = static_cast<const U8*>(data);
        for ( size_t i = 0u; i < size; ++i )
        {
            checksum ^= bytes[i];
            checksum *= 1099511628211ULL;
        }
        return checksum;
    }

    const char* TileCacheHeaderStatusName( const TileCacheHeaderStatus status ) noexcept
    {
        switch ( status )
        {
            case TileCacheHeaderStatus::VALID:              return "valid";
            case TileCacheHeaderStatus::BAD_MAGIC:          return "unrecognised file";
            case TileCacheHeaderStatus::BAD_VERSION:        return "unsupported version";
            case TileCacheHeaderStatus::CONFIG_MISMATCH:    return "generation settings changed";
            case TileCacheHeaderStatus::GEOMETRY_MISMATCH:  return "source geometry changed";
            case TileCacheHeaderStatus::INVALID_GRID:       return "invalid tile grid";
            case TileCacheHeaderStatus::INVALID_TILE_COUNT: return "invalid tile count";
            case TileCacheHeaderStatus::SIZE_MISMATCH:      return "truncated or oversized file";
            default: break;
        }
        return "unknown";
    }

    TileCacheHeaderStatus ValidateTileCacheHeader( const TileCacheFileHeader& header, const U64 configHash, const U64 geometryHash, const U64 fileSize ) noexcept
    {
        if ( header._magic != TILE_CACHE_MAGIC )
        {
            return TileCacheHeaderStatus::BAD_MAGIC;
        }
        if ( header._version != TILE_CACHE_VERSION )
        {
            return TileCacheHeaderStatus::BAD_VERSION;
        }
        if ( header._configHash != configHash )
        {
            return TileCacheHeaderStatus::CONFIG_MISMATCH;
        }
        if ( header._geometryHash != geometryHash )
        {
            return TileCacheHeaderStatus::GEOMETRY_MISMATCH;
        }

        TileGridInfo grid;
        I32 maxTiles = 0;
        I32 maxPolys = 0;
        if ( !CalcTileGrid( header._origin, header._maxBound, header._cellSize, header._cellHeight, header._tileSize, header._borderSize, grid ) ||
             grid._tilesX != header._tilesX ||
             grid._tilesY != header._tilesY ||
             !CalcNavMeshTileBudget( grid, maxTiles, maxPolys ) ||
             maxTiles != header._maxTiles )
        {
            return TileCacheHeaderStatus::INVALID_GRID;
        }

        if ( header._tileCount <= 0 || header._tileCount > header._maxTiles )
        {
            return TileCacheHeaderStatus::INVALID_TILE_COUNT;
        }

        constexpr U64 minTileBytes = sizeof( TileCacheTileRecord ) + sizeof( dtTileCacheLayerHeader );
        if ( fileSize < sizeof( TileCacheFileHeader ) ||
             header._payloadBytes != fileSize - sizeof( TileCacheFileHeader ) ||
             header._payloadBytes < to_U64( header._tileCount ) * minTileBytes )
        {
            return TileCacheHeaderStatus::SIZE_MISMATCH;
        }

        return TileCacheHeaderStatus::VALID;
    }

    DivideTileCache::~DivideTileCache() = default;

    std::unique_ptr<DivideTileCache> DivideTileCache::Create( const rcConfig& config )
    {
        std::unique_ptr<DivideTileCache> cache( new DivideTileCache() );
        if ( !cache->init( config ) )
        {
            cache.reset();
        }
        return cache;
    }

    bool DivideTileCache::init( const rcConfig& config )
    {
        _config = config;
        _config.borderSize = config.walkableRadius + TILE_BORDER_PADDING;

        if ( !CalcTileGrid( config.bmin, config.bmax, config.cs, config.ch, config.tileSize, _config.borderSize, _grid ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_GRID_INVALID_TILE_SIZE" ),
                              config.tileSize, MIN_TILE_SIZE, MAX_TILE_SIZE, config.cs );
            return false;
        }

        if ( !CalcNavMeshTileBudget( _grid, _maxTiles, _maxPolysPerTile ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_GRID_X_TOO_LARGE" ),
                              _grid._tilesX, _grid._tilesY );
            return false;
        }

        _allocator = std::make_unique<HeapTileCacheAllocator>();
        _compressor = std::make_unique<Lz4TileCompressor>();
        _meshProcess = std::make_unique<TileMeshProcess>();

        dtTileCacheParams params{};
        rcVcopy( params.orig, _grid._origin );
        params.cs = _grid._cellSize;
        params.ch = _grid._cellHeight;
        params.width = _grid._tileSize;
        params.height = _grid._tileSize;
        params.walkableHeight = to_F32( _config.walkableHeight ) * _grid._cellHeight;
        params.walkableRadius = to_F32( _config.walkableRadius ) * _grid._cellSize;
        params.walkableClimb = to_F32( _config.walkableClimb ) * _grid._cellHeight;
        params.maxSimplificationError = _config.maxSimplificationError;
        params.maxTiles = _maxTiles;
        params.maxObstacles = 16;

        _cache.reset( dtAllocTileCache() );
        if ( !_cache || dtStatusFailed( _cache->init( &params, _allocator.get(), _compressor.get(), _meshProcess.get() ) ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_FAILED_INITIALISE_NAVIGATION_TILE_CACHE" ) );
            return false;
        }

        return true;
    }

    I32 DivideTileCache::compressedTileCount() const noexcept
    {
        I32 count = 0;
        for ( I32 i = 0; i < _cache->getTileCount(); ++i )
        {
            const dtCompressedTile* tile = _cache->getTile( i );
            if ( tile != nullptr && tile->header != nullptr )
            {
                ++count;
            }
        }
        return count;
    }

    NavMeshPtr DivideTileCache::createNavMesh() const
    {
        NavMeshPtr navMesh( dtAllocNavMesh(), &dtFreeNavMesh );

        dtNavMeshParams params{};
        rcVcopy( params.orig, _grid._origin );
        params.tileWidth = _grid.tileWorldSize();
        params.tileHeight = _grid.tileWorldSize();
        params.maxTiles = _maxTiles;
        params.maxPolys = _maxPolysPerTile;

        if ( navMesh && dtStatusFailed( navMesh->init( &params ) ) )
        {
            navMesh.reset();
        }
        return navMesh;
    }

    bool DivideTileCache::matchesNavMesh( const dtNavMeshParams& params ) const noexcept
    {
        constexpr F32 tolerance = 0.0001f;
        const F32 tileWorldSize = _grid.tileWorldSize();
        return params.maxTiles == _maxTiles &&
               params.maxPolys == _maxPolysPerTile &&
               std::abs( params.tileWidth - tileWorldSize ) <= tolerance &&
               std::abs( params.tileHeight - tileWorldSize ) <= tolerance &&
               std::abs( params.orig[0] - _grid._origin[0] ) <= tolerance &&
               std::abs( params.orig[1] - _grid._origin[1] ) <= tolerance &&
               std::abs( params.orig[2] - _grid._origin[2] ) <= tolerance;
    }

    bool DivideTileCache::buildTileLayers( const NavModelData& data, const U32* triangles, const size_t triangleCount, const I32 tx, const I32 ty, rcContext& ctx, StagedTile& tileOut )
    {
        tileOut._tx = tx;
        tileOut._ty = ty;
        tileOut._layers.clear();
        if ( triangleCount == 0u )
        {
            return true;
        }

        const F32 tileWorldSize = _grid.tileWorldSize();
        const F32 borderWorld = to_F32( _grid._borderSize ) * _grid._cellSize;
        rcConfig tileConfig = _config;
        tileConfig.width = _grid._tileSize + _grid._borderSize * 2;
        tileConfig.height = tileConfig.width;
        tileConfig.bmin[0] = _grid._origin[0] + to_F32( tx ) * tileWorldSize - borderWorld;
        tileConfig.bmin[1] = _grid._origin[1];
        tileConfig.bmin[2] = _grid._origin[2] + to_F32( ty ) * tileWorldSize - borderWorld;
        tileConfig.bmax[0] = tileConfig.bmin[0] + to_F32( tileConfig.width ) * _grid._cellSize;
        tileConfig.bmax[1] = _grid._maxBound[1];
        tileConfig.bmax[2] = tileConfig.bmin[2] + to_F32( tileConfig.height ) * _grid._cellSize;

        const I32* sourceTriangles = data.getTris();
        const vector<SamplePolyAreas>& areaTypes = data.getAreaTypes();
        _scratchTriangles.resize( triangleCount * 3u );
        _scratchAreas.assign( triangleCount, RC_NULL_AREA );
        for ( size_t i = 0u; i < triangleCount; ++i )
        {
            const I32* source = sourceTriangles + to_size( triangles[i] ) * 3u;
            _scratchTriangles[i * 3u + 0u] = source[0];
            _scratchTriangles[i * 3u + 1u] = source[1];
            _scratchTriangles[i * 3u + 2u] = source[2];
        }

        const I32 vertexCount = to_I32( data.getVertCount() );
        const I32 localTriangleCount = to_I32( triangleCount );
        MarkNavigationTriangles( &ctx, tileConfig.walkableSlopeAngle, data.getVerts(), vertexCount,
                                 _scratchTriangles.data(), localTriangleCount, areaTypes.data(), _scratchAreas.data(), triangles );

        HeightfieldPtr solid( rcAllocHeightfield(), &rcFreeHeightField );
        if ( !solid ||
             !rcCreateHeightfield( &ctx, *solid, tileConfig.width, tileConfig.height, tileConfig.bmin, tileConfig.bmax, tileConfig.cs, tileConfig.ch ) ||
             !rcRasterizeTriangles( &ctx, data.getVerts(), vertexCount, _scratchTriangles.data(), _scratchAreas.data(), localTriangleCount, *solid, tileConfig.walkableClimb ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_FAILED_RASTERIZE_HEIGHTFIELD" ), tx, ty );
            return false;
        }

        rcFilterLowHangingWalkableObstacles( &ctx, tileConfig.walkableClimb, *solid );
        rcFilterLedgeSpans( &ctx, tileConfig.walkableHeight, tileConfig.walkableClimb, *solid );
        rcFilterWalkableLowHeightSpans( &ctx, tileConfig.walkableHeight, *solid );

        CompactHeightfieldPtr compact( rcAllocCompactHeightfield(), &rcFreeCompactHeightfield );
        if ( !compact ||
             !rcBuildCompactHeightfield( &ctx, tileConfig.walkableHeight, tileConfig.walkableClimb, *solid, *compact ) ||
             !ErodeWalkableArea( ctx, data, tileConfig.walkableRadius, *compact ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_FAILED_BUILD_COMPACT_HEIGHTFIELD" ), tx, ty );
            return false;
        }
        solid.reset();

        LayerSetPtr layerSet( rcAllocHeightfieldLayerSet(), &rcFreeHeightfieldLayerSet );
        if ( !layerSet ||
             !rcBuildHeightfieldLayers( &ctx, *compact, tileConfig.borderSize, tileConfig.walkableHeight, *layerSet ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_FAILED_BUILD_HEIGHTFIELD_LAYERS" ), tx, ty );
            return false;
        }

        if ( layerSet->nlayers > MAX_TILE_LAYERS )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_HAS_VERTICAL_LAYERS_MAXIMUM" ), tx, ty, layerSet->nlayers, MAX_TILE_LAYERS );
            return false;
        }

        tileOut._layers.reserve( to_size( layerSet->nlayers ) );
        for ( I32 i = 0; i < layerSet->nlayers; ++i )
        {
            const rcHeightfieldLayer& layer = layerSet->layers[i];

            dtTileCacheLayerHeader header{};
            header.magic = DT_TILECACHE_MAGIC;
            header.version = DT_TILECACHE_VERSION;
            header.tx = tx;
            header.ty = ty;
            header.tlayer = i;
            rcVcopy( header.bmin, layer.bmin );
            rcVcopy( header.bmax, layer.bmax );
            header.width = to_U8( layer.width );
            header.height = to_U8( layer.height );
            header.minx = to_U8( layer.minx );
            header.maxx = to_U8( layer.maxx );
            header.miny = to_U8( layer.miny );
            header.maxy = to_U8( layer.maxy );
            header.hmin = to_U16( layer.hmin );
            header.hmax = to_U16( layer.hmax );

            U8* layerData = nullptr;
            I32 layerSize = 0;
            if ( dtStatusFailed( dtBuildTileCacheLayer( _compressor.get(), &header, layer.heights, layer.areas, layer.cons, &layerData, &layerSize ) ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_FAILED_COMPRESS_LAYER" ), tx, ty, i );
                return false;
            }

            // Detour sizes the buffer for incompressible data and the cache keeps it. Store only the compressed bytes.
            const TileDataPtr worstCase( layerData );
            TileDataPtr fitted( static_cast<U8*>( dtAlloc( to_size( layerSize ), DT_ALLOC_PERM ) ) );
            if ( !fitted )
            {
                Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_FAILED_STORE_LAYER" ), tx, ty, i );
                return false;
            }
            std::memcpy( fitted.get(), worstCase.get(), to_size( layerSize ) );
            tileOut._layers.push_back( StagedTileLayer{ MOV( fitted ), layerSize } );
        }

        return true;
    }

    bool DivideTileCache::stageTiles( const NavModelData& data, const TileRange& range, rcContext& ctx, const std::atomic_bool* cancel, StagedTiles& stagedOut )
    {
        stagedOut.clear();
        if ( !_cache || range.empty() ||
             range._minX < 0 || range._minY < 0 || range._maxX >= _grid._tilesX || range._maxY >= _grid._tilesY ||
             data.getAreaTypes().size() != data.getTriCount() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_STAGING_REJECTED_INVALID_TILE" ) );
            return false;
        }

        TileTriangleBins bins;
        bins.build( data, _grid, range );

        stagedOut.reserve( to_size( range.tileCount() ) );
        for ( I32 ty = range._minY; ty <= range._maxY; ++ty )
        {
            for ( I32 tx = range._minX; tx <= range._maxX; ++tx )
            {
                if ( cancel != nullptr && cancel->load() )
                {
                    stagedOut.clear();
                    return false;
                }

                const auto [triangles, triangleCount] = bins.trianglesFor( tx, ty );
                StagedTile tile;
                if ( !buildTileLayers( data, triangles, triangleCount, tx, ty, ctx, tile ) )
                {
                    stagedOut.clear();
                    return false;
                }
                stagedOut.push_back( MOV( tile ) );
            }
        }

        return true;
    }

    TileCommitResult DivideTileCache::commitTiles( StagedTiles& staged, dtNavMesh& navMesh, Mutex* navMeshLock )
    {
        // A growing tile cannot borrow slots from a later replacement.
        size_t occupied = to_size( compressedTileCount() );
        for ( const StagedTile& tile : staged )
        {
            dtCompressedTileRef oldTiles[MAX_TILE_LAYERS];
            const size_t removed = to_size( _cache->getTilesAt( tile._tx, tile._ty, oldTiles, MAX_TILE_LAYERS ) );
            if ( removed > occupied || tile._layers.size() > to_size( _maxTiles ) - (occupied - removed) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_CACHE_CAPACITY_INSUFFICIENT_THIS" ),
                                  _maxTiles );
                staged.clear();
                return TileCommitResult::REJECTED;
            }
            occupied = occupied - removed + tile._layers.size();
        }

        const auto lockIfNeeded = [navMeshLock]() -> std::unique_lock<Mutex>
        {
            return navMeshLock != nullptr ? std::unique_lock<Mutex>( *navMeshLock ) : std::unique_lock<Mutex>();
        };

        bool success = true;
        for ( StagedTile& tile : staged )
        {
            dtCompressedTileRef oldTiles[MAX_TILE_LAYERS];
            const I32 oldCount = _cache->getTilesAt( tile._tx, tile._ty, oldTiles, MAX_TILE_LAYERS );
            for ( I32 i = 0; i < oldCount; ++i )
            {
                _cache->removeTile( oldTiles[i], nullptr, nullptr );
            }

            I32 layerCount = 0;
            for ( StagedTileLayer& layer : tile._layers )
            {
                dtCompressedTileRef ref = 0u;
                if ( dtStatusFailed( _cache->addTile( layer._data.get(), layer._size, DT_COMPRESSEDTILE_FREE_DATA, &ref ) ) )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_FAILED_STORE_LAYER_TILE" ), tile._tx, tile._ty, layerCount );
                    success = false;
                    break;
                }
                layer._data.release();

                {
                    const std::unique_lock<Mutex> lock = lockIfNeeded();
                    if ( dtStatusFailed( _cache->buildNavMeshTile( ref, &navMesh ) ) )
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_NAV_NAVIGATION_TILE_FAILED_BUILD_LAYER" ), tile._tx, tile._ty, layerCount );
                        success = false;
                        break;
                    }
                }
                ++layerCount;
            }

            if ( !success )
            {
                break;
            }

            const std::unique_lock<Mutex> lock = lockIfNeeded();
            for ( I32 layer = layerCount; layer < MAX_TILE_LAYERS; ++layer )
            {
                const dtTileRef staleRef = navMesh.getTileRefAt( tile._tx, tile._ty, layer );
                if ( staleRef != 0u )
                {
                    navMesh.removeTile( staleRef, nullptr, nullptr );
                }
            }
        }

        staged.clear();
        return success ? TileCommitResult::COMMITTED : TileCommitResult::PARTIAL;
    }

    bool DivideTileCache::buildAllNavMeshTiles( dtNavMesh& navMesh, const std::atomic_bool* cancel )
    {
        for ( I32 i = 0; i < _cache->getTileCount(); ++i )
        {
            const dtCompressedTile* tile = _cache->getTile( i );
            if ( tile == nullptr || tile->header == nullptr )
            {
                continue;
            }

            if ( (cancel != nullptr && cancel->load()) ||
                 dtStatusFailed( _cache->buildNavMeshTile( _cache->getTileRef( tile ), &navMesh ) ) )
            {
                return false;
            }
        }
        return true;
    }

    bool DivideTileCache::save( const char* filePath, const U64 configHash, const U64 geometryHash ) const
    {
        TileCacheFileHeader header{};
        header._magic = TILE_CACHE_MAGIC;
        header._version = TILE_CACHE_VERSION;
        header._configHash = configHash;
        header._geometryHash = geometryHash;
        rcVcopy( header._origin, _grid._origin );
        rcVcopy( header._maxBound, _grid._maxBound );
        header._cellSize = _grid._cellSize;
        header._cellHeight = _grid._cellHeight;
        header._tileSize = _grid._tileSize;
        header._borderSize = _grid._borderSize;
        header._tilesX = _grid._tilesX;
        header._tilesY = _grid._tilesY;
        header._maxTiles = _maxTiles;

        U64 checksum = TILE_CACHE_CHECKSUM_SEED;
        for ( I32 i = 0; i < _cache->getTileCount(); ++i )
        {
            const dtCompressedTile* tile = _cache->getTile( i );
            if ( tile == nullptr || tile->header == nullptr || tile->data == nullptr || tile->dataSize <= 0 )
            {
                continue;
            }

            const TileCacheTileRecord record{ tile->dataSize, 0 };
            checksum = UpdateTileCacheChecksum( checksum, &record, sizeof( record ) );
            checksum = UpdateTileCacheChecksum( checksum, tile->data, to_size( tile->dataSize ) );
            header._payloadBytes += sizeof( record ) + to_size( tile->dataSize );
            ++header._tileCount;
        }
        header._payloadChecksum = checksum;

        if ( header._tileCount == 0 )
        {
            return false;
        }

        return WriteFileAtomically( ResourcePath{ filePath }, [&]( FILE* file )
        {
            if ( std::fwrite( &header, sizeof( header ), 1u, file ) != 1u )
            {
                return false;
            }

            for ( I32 i = 0; i < _cache->getTileCount(); ++i )
            {
                const dtCompressedTile* tile = _cache->getTile( i );
                if ( tile == nullptr || tile->header == nullptr || tile->data == nullptr || tile->dataSize <= 0 )
                {
                    continue;
                }

                const TileCacheTileRecord record{ tile->dataSize, 0 };
                if ( std::fwrite( &record, sizeof( record ), 1u, file ) != 1u ||
                     std::fwrite( tile->data, to_size( tile->dataSize ), 1u, file ) != 1u )
                {
                    return false;
                }
            }

            return true;
        } );
    }

    std::unique_ptr<DivideTileCache> DivideTileCache::Load( const char* filePath, const rcConfig& config, const U64 configHash, const U64 geometryHash )
    {
        U64 cacheFileSize = 0u;
        if ( fileSize( ResourcePath{ filePath }, cacheFileSize ) != FileError::NONE )
        {
            Console::printfn( LOCALE_STR( "LOG_NAV_NAVIGATION_TILE_CACHE_NOT_FOUND_FULL" ), filePath );
            return nullptr;
        }

        FilePtr file( std::fopen( filePath, "rb" ) );
        TileCacheFileHeader header{};
        if ( !file || std::fread( &header, sizeof( header ), 1u, file.get() ) != 1u )
        {
            Console::warnfn( LOCALE_STR( "WARN_NAV_NAVIGATION_TILE_CACHE_COULD_NOT_BE" ), filePath );
            return nullptr;
        }

        const TileCacheHeaderStatus status = ValidateTileCacheHeader( header, configHash, geometryHash, cacheFileSize );
        if ( status != TileCacheHeaderStatus::VALID )
        {
            Console::warnfn( LOCALE_STR( "WARN_NAV_NAVIGATION_TILE_CACHE_REJECTED_FULL_TILED" ), filePath, TileCacheHeaderStatusName( status ) );
            return nullptr;
        }

        rcConfig cacheConfig = config;
        rcVcopy( cacheConfig.bmin, header._origin );
        rcVcopy( cacheConfig.bmax, header._maxBound );
        const auto readTiles = [&]( DivideTileCache* target ) -> bool
        {
            if ( target == nullptr ||
                 target->_grid._tilesX != header._tilesX ||
                 target->_grid._tilesY != header._tilesY ||
                 target->_grid._tileSize != header._tileSize ||
                 target->_grid._borderSize != header._borderSize ||
                 target->_maxTiles != header._maxTiles ||
                 std::abs( target->_grid._cellSize - header._cellSize ) > 0.f ||
                 std::abs( target->_grid._cellHeight - header._cellHeight ) > 0.f )
            {
                Console::warnfn( LOCALE_STR( "WARN_NAV_NAVIGATION_TILE_CACHE_DOES_NOT_MATCH" ), filePath );
                return false;
            }

            U64 checksum = TILE_CACHE_CHECKSUM_SEED;
            U64 consumed = 0u;
            for ( I32 i = 0; i < header._tileCount; ++i )
            {
                TileCacheTileRecord record{};
                if ( header._payloadBytes - consumed < sizeof( record ) ||
                     std::fread( &record, sizeof( record ), 1u, file.get() ) != 1u ||
                     record._dataSize < to_I32( sizeof( dtTileCacheLayerHeader ) ) ||
                     record._dataSize > MAX_TILE_DATA_BYTES ||
                     to_U64( record._dataSize ) > header._payloadBytes - consumed - sizeof( record ) )
                {
                    Console::warnfn( LOCALE_STR( "WARN_NAV_NAVIGATION_TILE_CACHE_HAS_CORRUPT_TILE" ), filePath );
                    return false;
                }

                TileDataPtr tileData( static_cast<U8*>(dtAlloc( to_size( record._dataSize ), DT_ALLOC_PERM )) );
                if ( !tileData || std::fread( tileData.get(), to_size( record._dataSize ), 1u, file.get() ) != 1u )
                {
                    Console::warnfn( LOCALE_STR( "WARN_NAV_NAVIGATION_TILE_CACHE_TRUNCATED_FULL_TILED" ), filePath );
                    return false;
                }

                checksum = UpdateTileCacheChecksum( checksum, &record, sizeof( record ) );
                checksum = UpdateTileCacheChecksum( checksum, tileData.get(), to_size( record._dataSize ) );
                consumed += sizeof( record ) + to_size( record._dataSize );

                const dtTileCacheLayerHeader* layerHeader = reinterpret_cast<const dtTileCacheLayerHeader*>(tileData.get());
                dtCompressedTileRef addedRef = 0u;
                if ( layerHeader->tx < 0 || layerHeader->tx >= header._tilesX ||
                     layerHeader->ty < 0 || layerHeader->ty >= header._tilesY ||
                     layerHeader->tlayer < 0 || layerHeader->tlayer >= MAX_TILE_LAYERS ||
                     dtStatusFailed( target->_cache->addTile( tileData.get(), record._dataSize, DT_COMPRESSEDTILE_FREE_DATA, &addedRef ) ) )
                {
                    Console::warnfn( LOCALE_STR( "WARN_NAV_NAVIGATION_TILE_CACHE_CONTAINS_INVALID_TILE" ), filePath );
                    return false;
                }
                tileData.release();
            }

            if ( consumed != header._payloadBytes || checksum != header._payloadChecksum )
            {
                Console::warnfn( LOCALE_STR( "WARN_NAV_NAVIGATION_TILE_CACHE_FAILED_ITS_CHECKSUM" ), filePath );
                return false;
            }
            return true;
        };

        std::unique_ptr<DivideTileCache> cache = Create( cacheConfig );
        if ( !readTiles( cache.get() ) )
        {
            cache.reset();
        }
        return cache;
    }
}  // namespace Divide::AI::Navigation
