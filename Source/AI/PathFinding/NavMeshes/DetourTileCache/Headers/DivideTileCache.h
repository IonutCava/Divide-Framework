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

#pragma once
#ifndef DVD_NAV_TILE_CACHE_H_
#define DVD_NAV_TILE_CACHE_H_

#include "AI/PathFinding/NavMeshes/Headers/NavMeshDefines.h"

#include <recastnavigation/DetourTileCache.h>
#include <recastnavigation/DetourTileCacheBuilder.h>

namespace Divide::AI::Navigation
{
    class NavModelData;

    constexpr I32 TILE_CACHE_MAGIC = 'T' << 24 | 'C' << 16 | 'N' << 8 | 'M';
    constexpr I32 TILE_CACHE_VERSION = 4;
    /// Extra cells added to the agent radius to form the overlap around each tile.
    constexpr I32 TILE_BORDER_PADDING = 3;
    constexpr I32 MAX_TILE_LAYERS = 32;
    constexpr I32 MIN_TILE_SIZE = 16;
    constexpr I32 MAX_TILE_SIZE = 128;
    /// Tile slots reserved per grid cell; Detour's 32 bit polygon references limit tile + polygon bits to 22.
    constexpr I32 EXPECTED_LAYERS_PER_TILE = 4;
    constexpr I32 DETOUR_TILE_PLUS_POLY_BITS = 22;
    constexpr I32 MIN_POLY_BITS = 9;
    constexpr I32 MAX_TILE_DATA_BYTES = 64 * 1024 * 1024;
    constexpr U64 TILE_CACHE_CHECKSUM_SEED = 14695981039346656037ULL;

    /// Polygon flags assigned to a Detour polygon from its Recast area id (SamplePolyAreas + 1).
    [[nodiscard]] U16 PolyFlagsForArea( U8 area ) noexcept;
    /// Removes the ground in the model's blocked volumes, then the ground within walkableRadius cells of any edge.
    [[nodiscard]] bool ErodeWalkableArea( rcContext& ctx,
                                          const NavModelData& data,
                                          I32 walkableRadius,
                                          rcCompactHeightfield& heightfieldInOut );

    struct TileGridInfo
    {
        F32 _origin[3]{};
        F32 _maxBound[3]{};
        F32 _cellSize = 0.f;
        F32 _cellHeight = 0.f;
        I32 _tileSize = 0;
        I32 _borderSize = 0;
        I32 _tilesX = 0;
        I32 _tilesY = 0;

        [[nodiscard]] F32 tileWorldSize() const noexcept { return _cellSize * to_F32( _tileSize ); }
        [[nodiscard]] I32 tileCount() const noexcept { return _tilesX * _tilesY; }
    };

    /// Inclusive range of tile coordinates.
    struct TileRange
    {
        I32 _minX = 0;
        I32 _minY = 0;
        I32 _maxX = -1;
        I32 _maxY = -1;

        [[nodiscard]] bool empty() const noexcept { return _maxX < _minX || _maxY < _minY; }
        [[nodiscard]] I32 tileCount() const noexcept { return empty() ? 0 : (_maxX - _minX + 1) * (_maxY - _minY + 1); }
        [[nodiscard]] bool contains( const I32 x, const I32 y ) const noexcept
        {
            return x >= _minX && x <= _maxX && y >= _minY && y <= _maxY;
        }
    };

    /// Builds the tile grid covering [bmin, bmax]. Returns false if the parameters can't form a valid grid.
    [[nodiscard]] bool CalcTileGrid( const F32* bmin, const F32* bmax, F32 cellSize, F32 cellHeight, I32 tileSize, I32 borderSize, TileGridInfo& gridOut ) noexcept;
    /// Tile and polygon slot budget for the Detour mesh covering the grid. Returns false if the grid is too large.
    [[nodiscard]] bool CalcNavMeshTileBudget( const TileGridInfo& grid, I32& maxTilesOut, I32& maxPolysPerTileOut ) noexcept;
    /// Tiles whose border-expanded rasterization bounds overlap the world space AABB, clipped to the grid.
    /// Returns false if the AABB is invalid or no tile is affected.
    [[nodiscard]] bool CalcAffectedTileRange( const TileGridInfo& grid, const F32* boundsMin, const F32* boundsMax, TileRange& rangeOut ) noexcept;
    /// True if the geometry bounds fit inside the grid the tiles were built for.
    [[nodiscard]] bool GridContainsBounds( const TileGridInfo& grid, const F32* boundsMin, const F32* boundsMax ) noexcept;

    [[nodiscard]] U64 UpdateTileCacheChecksum( U64 checksum, const void* data, size_t size ) noexcept;

    struct TileCacheFileHeader
    {
        I32 _magic = 0;
        I32 _version = 0;
        U64 _configHash = 0u;
        U64 _geometryHash = 0u;
        F32 _origin[3]{};
        F32 _maxBound[3]{};
        F32 _cellSize = 0.f;
        F32 _cellHeight = 0.f;
        I32 _tileSize = 0;
        I32 _borderSize = 0;
        I32 _tilesX = 0;
        I32 _tilesY = 0;
        I32 _maxTiles = 0;
        I32 _tileCount = 0;
        I32 _reserved0 = 0;
        I32 _reserved1 = 0;
        U64 _payloadBytes = 0u;
        U64 _payloadChecksum = 0u;
    };

    struct TileCacheTileRecord
    {
        I32 _dataSize = 0;
        I32 _reserved = 0;
    };

    static_assert( std::is_trivially_copyable_v<TileCacheFileHeader> && sizeof( TileCacheFileHeader ) % 8u == 0u );
    static_assert( std::is_trivially_copyable_v<TileCacheTileRecord> && sizeof( TileCacheTileRecord ) % 8u == 0u );

    enum class TileCacheHeaderStatus : U8
    {
        VALID = 0,
        BAD_MAGIC,
        BAD_VERSION,
        CONFIG_MISMATCH,
        GEOMETRY_MISMATCH,
        INVALID_GRID,
        INVALID_TILE_COUNT,
        SIZE_MISMATCH,
        COUNT
    };

    [[nodiscard]] const char* TileCacheHeaderStatusName( TileCacheHeaderStatus status ) noexcept;
    /// Validates a sidecar header against the expected hashes and the size of the file that contains it.
    [[nodiscard]] TileCacheHeaderStatus ValidateTileCacheHeader( const TileCacheFileHeader& header, U64 configHash, U64 geometryHash, U64 fileSize ) noexcept;

    struct TileDataDeleter
    {
        void operator()( U8* data ) const noexcept { dtFree( data ); }
    };
    using TileDataPtr = std::unique_ptr<U8, TileDataDeleter>;

    struct StagedTileLayer
    {
        TileDataPtr _data;
        I32 _size = 0;
    };

    struct StagedTile
    {
        I32 _tx = 0;
        I32 _ty = 0;
        vector<StagedTileLayer> _layers;
    };

    /// Compressed layers produced by DivideTileCache::stageTiles, not yet visible to the tile cache or navigation mesh.
    using StagedTiles = vector<StagedTile>;

    enum class TileCommitResult : U8
    {
        COMMITTED,
        /// Refused before any tile changed; the cache and the navigation mesh are as they were
        REJECTED,
        /// Failed after replacing tiles; the cache and the navigation mesh need a full rebuild
        PARTIAL
    };

    using NavMeshPtr = std::unique_ptr<dtNavMesh, decltype( &dtFreeNavMesh )>;

    /// Owns a Detour tile cache: compressed heightfield layers for each tile of a navigation mesh grid.
    /// Not thread safe: use from one thread at a time.
    class DivideTileCache final
    {
      public:
        ~DivideTileCache();
        DivideTileCache( const DivideTileCache& ) = delete;
        DivideTileCache& operator=( const DivideTileCache& ) = delete;

        /// @param config Recast settings with bmin / bmax set to the geometry bounds the grid should cover.
        [[nodiscard]] static std::unique_ptr<DivideTileCache> Create( const rcConfig& config );
        /// Reads and fully validates a sidecar written by save(). Returns null on any mismatch or corruption.
        /// @param filePath Sidecar to read.
        /// @param config Recast settings with bmin and bmax taken from the file.
        /// @param configHash Expected hash of the bake settings.
        /// @param geometryHash Expected hash of the source geometry.
        [[nodiscard]] static std::unique_ptr<DivideTileCache> Load( const char* filePath, const rcConfig& config, U64 configHash, U64 geometryHash );

        [[nodiscard]] bool save( const char* filePath, U64 configHash, U64 geometryHash ) const;

        [[nodiscard]] const TileGridInfo& grid() const noexcept { return _grid; }
        [[nodiscard]] I32 compressedTileCount() const noexcept;

        [[nodiscard]] NavMeshPtr createNavMesh() const;
        [[nodiscard]] bool matchesNavMesh( const dtNavMeshParams& params ) const noexcept;

        /// Rasterizes the tiles in range into compressed layers. Does not modify the cache.
        /// Returns false on failure or cancellation, releasing everything it staged.
        [[nodiscard]] bool stageTiles( const NavModelData& data, const TileRange& range, rcContext& ctx, const std::atomic_bool* cancel, StagedTiles& stagedOut );
        /// Replaces the cached layers for the staged tiles and rebuilds their Detour tiles, removing Detour
        /// layers that no longer exist. The optional lock is held for one tile at a time, never across a wait.
        [[nodiscard]] TileCommitResult commitTiles( StagedTiles& staged, dtNavMesh& navMesh, Mutex* navMeshLock );
        /// Rebuilds every Detour tile from the cached layers.
        [[nodiscard]] bool buildAllNavMeshTiles( dtNavMesh& navMesh, const std::atomic_bool* cancel );

      private:
        DivideTileCache() = default;
        [[nodiscard]] bool init( const rcConfig& config );
        [[nodiscard]] bool buildTileLayers( const NavModelData& data, const U32* triangles, size_t triangleCount, I32 tx, I32 ty, rcContext& ctx, StagedTile& tileOut );

      private:
        rcConfig _config{};
        TileGridInfo _grid{};
        I32 _maxTiles = 0;
        I32 _maxPolysPerTile = 0;
        vector<I32> _scratchTriangles;
        vector<U8> _scratchAreas;
        std::unique_ptr<dtTileCacheAlloc> _allocator;
        std::unique_ptr<dtTileCacheCompressor> _compressor;
        std::unique_ptr<dtTileCacheMeshProcess> _meshProcess;
        // Declared last so it is destroyed before the objects it points to.
        std::unique_ptr<dtTileCache, decltype( &dtFreeTileCache )> _cache{ nullptr, &dtFreeTileCache };
    };
}  // namespace Divide::AI::Navigation

#endif //DVD_NAV_TILE_CACHE_H_
