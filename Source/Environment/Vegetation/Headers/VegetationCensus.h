// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VEGETATION_CENSUS_H_
#define DVD_VEGETATION_CENSUS_H_

#include "VegetationPlacement.h"

namespace Divide
{

/// Where a terrain's vegetation stands: how many trees of each mesh and grass clumps of each billboard layer were
/// placed in each cell of a coarse grid over the terrain. Taken once when placement ends, for smoke runs, validation
/// scenes and editor views: the placed instances themselves are released once they are on the GPU.
class VegetationCensus
{
  public:
    /// Cells along each side of the terrain
    static constexpr U16 SIZE = Config::Vegetation::CENSUS_SIZE;
    /// A count stops here: a cell that reads it holds at least this many
    static constexpr U16 CELL_LIMIT = U16_MAX;
    /// Every slot of a kind: every tree mesh or every billboard layer
    static constexpr U32 EVERY_SLOT = U32_MAX;

    VegetationCensus() = default;
    VegetationCensus( const U8 treeMeshes, const U8 grassLayers )
        : _trees( to_size( treeMeshes ) * SIZE * SIZE, U16_ZERO )
        , _grass( to_size( grassLayers ) * SIZE * SIZE, U16_ZERO )
        , _treeMeshes( treeMeshes )
        , _grassLayers( grassLayers )
    {
    }

    /// Counts one placed instance. slot is the tree's mesh or the clump's billboard layer and at is where it stands,
    /// as fractions of the terrain's width and length. An instance of a slot the census has no room for is not counted.
    void add( const VegetationPlacementKind kind, const U8 slot, const float2 at ) noexcept
    {
        if ( slot >= slotCount( kind ) )
        {
            return;
        }
        U16& cell = cells( kind )[cellIndex( slot, CellOf( at.x ), CellOf( at.y ) )];
        if ( cell < CELL_LIMIT )
        {
            ++cell;
        }
    }

    /// The instances of the selected slots (one bit each, lowest first) in the cells whose centres lie between min and
    /// max, both as fractions of the terrain's width and length
    [[nodiscard]] U32 count( const VegetationPlacementKind kind, const U32 slotMask, const float2 min, const float2 max ) const noexcept
    {
        const std::span<const U16> all = cells( kind );
        U32 total = 0u;
        for ( U8 slot = 0u; slot < slotCount( kind ); ++slot )
        {
            if ( slot < 32u && (slotMask & (1u << slot)) == 0u )
            {
                continue;
            }
            for ( U16 y = 0u; y < SIZE; ++y )
            {
                if ( !Between( CellCentre( y ), min.y, max.y ) )
                {
                    continue;
                }
                for ( U16 x = 0u; x < SIZE; ++x )
                {
                    if ( Between( CellCentre( x ), min.x, max.x ) )
                    {
                        total += all[cellIndex( slot, x, y )];
                    }
                }
            }
        }
        return total;
    }

    /// How many cells have their centres between min and max: the ground a count over the same bounds covers
    [[nodiscard]] static U32 cellCount( const float2 min, const float2 max ) noexcept
    {
        U32 columns = 0u;
        U32 rows = 0u;
        for ( U16 cell = 0u; cell < SIZE; ++cell )
        {
            columns += Between( CellCentre( cell ), min.x, max.x ) ? 1u : 0u;
            rows += Between( CellCentre( cell ), min.y, max.y ) ? 1u : 0u;
        }
        return columns * rows;
    }

    /// The instances of the selected slots over the whole terrain
    [[nodiscard]] U32 total( const VegetationPlacementKind kind, const U32 slotMask = EVERY_SLOT ) const noexcept
    {
        return count( kind, slotMask, float2{ 0.f, 0.f }, float2{ 1.f, 1.f } );
    }

    /// Tree meshes or billboard layers the census counts
    [[nodiscard]] U8 slotCount( const VegetationPlacementKind kind ) const noexcept
    {
        return kind == VegetationPlacementKind::TREES ? _treeMeshes : _grassLayers;
    }

  private:
    [[nodiscard]] static U16 CellOf( const F32 fraction ) noexcept
    {
        return to_U16( std::clamp( to_I32( std::floor( fraction * SIZE ) ), 0, SIZE - 1 ) );
    }
    [[nodiscard]] static F32 CellCentre( const U16 cell ) noexcept
    {
        return (to_F32( cell ) + 0.5f) / SIZE;
    }
    [[nodiscard]] static bool Between( const F32 value, const F32 min, const F32 max ) noexcept
    {
        return value >= min && value <= max;
    }
    [[nodiscard]] static size_t cellIndex( const U8 slot, const U16 x, const U16 y ) noexcept
    {
        return (to_size( slot ) * SIZE + y) * SIZE + x;
    }
    [[nodiscard]] std::span<U16> cells( const VegetationPlacementKind kind ) noexcept
    {
        return kind == VegetationPlacementKind::TREES ? std::span<U16>{ _trees } : std::span<U16>{ _grass };
    }
    [[nodiscard]] std::span<const U16> cells( const VegetationPlacementKind kind ) const noexcept
    {
        return kind == VegetationPlacementKind::TREES ? std::span<const U16>{ _trees } : std::span<const U16>{ _grass };
    }

    vector<U16> _trees;
    vector<U16> _grass;
    U8 _treeMeshes = 0u;
    U8 _grassLayers = 0u;
};

} // namespace Divide

#endif //DVD_VEGETATION_CENSUS_H_
