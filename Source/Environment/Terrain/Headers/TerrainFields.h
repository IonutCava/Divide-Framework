// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TERRAIN_FIELDS_H_
#define DVD_TERRAIN_FIELDS_H_

#include "Core/Math/Headers/ScalarField.h"

namespace Divide
{

class TaskPool;

/// The environment fields a terrain derives from its heights. See Docs/Decisions/0040.
enum class TerrainField : U8
{
    /// Metres above the water level, or above the terrain's lowest point when it has no water
    HEIGHT = 0u,
    /// Degrees from level, 0 to 90
    SLOPE,
    /// -1 on a ridge to +1 in a hollow: how far the ground lies below its surroundings, per metre of distance to them
    HOLLOW,
    /// 0 dry to 1 wet: the stronger of how close the water is and how deep a broad hollow the ground lies in
    WETNESS,
    /// Metres across the ground to the nearest water, zero under it
    WATER,
    COUNT
};

/// How a terrain measures its environment fields. Distances are in metres.
struct TerrainFieldSettings
{
    static constexpr F32 MIN_SMOOTHING = 0.5f;
    static constexpr F32 MAX_SMOOTHING = 256.f;
    static constexpr F32 MIN_WATER_FADE = 0.01f;

    /// Distance over which slope and hollow are measured. Ground features smaller than this do not show in them.
    F32 _smoothing = 12.f;
    /// Height of the water surface, in the terrain's own heights. Read only with _hasWater.
    F32 _waterLevel = 0.f;
    /// Distance from the shoreline at which the water no longer wets the ground
    F32 _waterReach = 40.f;
    /// Height above the water level at which the water no longer wets the ground
    F32 _waterRise = 6.f;
    /// False for a terrain without water: nothing is near water and only hollows are wet
    bool _hasWater = false;

    [[nodiscard]] bool operator==( const TerrainFieldSettings& ) const = default;
};

struct TerrainFields
{
    [[nodiscard]] const ScalarField& operator[]( const TerrainField field ) const noexcept { return _fields[to_base( field )]; }
    [[nodiscard]] ScalarField& operator[]( const TerrainField field ) noexcept { return _fields[to_base( field )]; }

    [[nodiscard]] bool operator==( const TerrainFields& ) const = default;

    std::array<ScalarField, to_base( TerrainField::COUNT )> _fields;
};

/// Calls rows( firstRow, endRow ) until every row of [0, rowCount) is covered once, and returns when all of them ran:
/// in one call on the calling thread without a pool, otherwise in bands shared between the pool's workers and the
/// caller. With a pool, rows must be safe to run for different bands at once.
void ForEachFieldRow( TaskPool* pool, U16 rowCount, const DELEGATE<void, U32, U32>& rows );

/// The heights a terrain's fields are measured from: heightAt( u, v ) at the centre of every texel of a grid size
/// texels a side laid over the unit square, so texel (x, y) holds heightAt( (x + 0.5) / size, (y + 0.5) / size ) and
/// ScalarField::sample reads that height back at the same coordinates. With a pool, heightAt runs on several
/// threads at once.
template<typename HeightAt>
[[nodiscard]] ScalarField SampleTerrainHeights( const U16 size, HeightAt&& heightAt, TaskPool* pool = nullptr )
{
    ScalarField heights( size, size );
    ForEachFieldRow( pool, size, [&heights, &heightAt, size]( const U32 firstRow, const U32 endRow )
    {
        for ( U32 y = firstRow; y < endRow; ++y )
        {
            for ( U16 x = 0u; x < size; ++x )
            {
                heights.at( x, to_U16( y ) ) = heightAt( (x + 0.5f) / size, (y + 0.5f) / size );
            }
        }
    } );
    return heights;
}

/// Measures every terrain field from the ground's height at each texel centre, in metres, with texels texelSize metres
/// apart along each axis. Hollows are measured against a ring of ground around each texel. Where that ring would
/// reach past the grid there is no ground to measure against, so the hollow, and the broad hollow wetness reads,
/// fade to level towards the grid's border and are level on it. The result follows from heights, texelSize and
/// settings alone: a pool only shares the work out.
[[nodiscard]] TerrainFields BuildTerrainFields( const ScalarField& heights, float2 texelSize, const TerrainFieldSettings& settings, TaskPool* pool = nullptr );

} //namespace Divide

#endif //DVD_TERRAIN_FIELDS_H_
