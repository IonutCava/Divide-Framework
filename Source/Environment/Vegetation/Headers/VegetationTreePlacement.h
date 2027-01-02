// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VEGETATION_TREE_PLACEMENT_H_
#define DVD_VEGETATION_TREE_PLACEMENT_H_

#include "VegetationPlacement.h"

namespace Divide
{

/// The tree one cell of a terrain's tree lattice offers, before anything is asked of the ground: where it would
/// stand, its rank and its random draws. It follows from the terrain's seed and the cell alone, so every chunk that
/// looks at a cell sees the same candidate.
struct TreeCandidate
{
    U64 _priority = 0u;   ///< The candidate's rank: where two are too close, the higher one stands
    U64 _columnSeed = 0u; ///< Seeds the streams of the rules, as a chunk's placement seed does for grass, with _cellZ as the point
    float2 _position;
    I32 _cellX = 0;
    I32 _cellZ = 0;

    /// The candidate's draws for one purpose, apart from its other draws
    [[nodiscard]] VegetationPlacementRandom random( const U64 salt ) const noexcept
    {
        return VegetationPointRandom( _columnSeed ^ salt, static_cast<U32>( _cellZ ) );
    }
    /// True when this candidate keeps its place and other yields. Never true both ways, even for equal priorities.
    [[nodiscard]] bool outranks( const TreeCandidate& other ) const noexcept
    {
        return std::tie( _priority, _cellZ, _cellX ) > std::tie( other._priority, other._cellZ, other._cellX );
    }
};
[[nodiscard]] TreeCandidate TreeLatticeCandidate( U32 terrainSeed, I32 cellX, I32 cellZ, F32 cellSize ) noexcept;

/// The most trees a square region sideLength metres across can hold: one for each lattice cell it can touch
[[nodiscard]] U32 TreeLatticeCapacity( F32 sideLength, F32 cellSize ) noexcept;

/// The tree that grows at a candidate
struct TreeGrowth
{
    F32 _size = 1.f;        ///< Multiple of the mesh's scale
    F32 _crownRadius = 0.f; ///< Radius in metres of the crown at that size
    U32 _mesh = 0u;
};

/// What a candidate finds where it would stand
struct TreeSite
{
    float2 _uv;             ///< The position as fractions of the terrain's width and length
    F32 _forestShare = 1.f; ///< Share of forest, one on a terrain without a forest mask
    F32 _paintedSize = 1.f; ///< The size the painted tree map asks for, as a multiple of the mesh's scale
};

/// Multiplies a mesh's weight at a position by its clumping: a power of two that swings with a slow noise of the
/// mesh's own. Without clumping the weight stays as it is.
[[nodiscard]] F32 TreeClumpWeight( const TreePlacementRule& rule, float2 positionXZ ) noexcept;

/// Decides whether a tree grows at a candidate that stands on ground open to trees, and if so which mesh and how
/// large. rules and suitability hold one entry for each mesh, in mesh order, and densities each mesh's share of the
/// mix. Where every mesh finds the ground poor, fewer candidates grow.
[[nodiscard]] std::optional<TreeGrowth> GrowTree( const TreePlacementRules& rules,
                                                  const TreeSuitability& suitability,
                                                  std::span<const F32> densities,
                                                  const TreeCandidate& candidate,
                                                  const TreeSite& site ) noexcept;

/// Decides what undergrowth a candidate of the undergrowth lattice grows at uv, a position as fractions of the
/// terrain's width and length. A mesh's density is the share of cells it takes on its best ground, which its habitat
/// thins and its clumping gathers. The shares of a cell add up, and past one they mix. Takes the same rules, maps and
/// densities as GrowTree, with a density of zero for every mesh of the other layer. Under waterDepth metres of water, at
/// least zero for covered ground, only meshes whose rule reaches deeper grow.
[[nodiscard]] std::optional<TreeGrowth> GrowUndergrowth( const TreePlacementRules& rules,
                                                         const TreeSuitability& suitability,
                                                         std::span<const F32> densities,
                                                         const TreeCandidate& candidate,
                                                         float2 uv,
                                                         F32 waterDepth = F32_LOWEST ) noexcept;

/// The distance in metres two trees keep: the layout's share of the sum of their crown radii, and never less than its
/// least distance, so meshes without a crown radius do not grow into each other
[[nodiscard]] F32 TreeSpacing( const TreeLayoutSettings& layout, F32 crownRadiusA, F32 crownRadiusB ) noexcept;
/// Radius in metres of the largest crown, or footprint, a layer's rules allow
[[nodiscard]] F32 LargestCrownRadius( const TreePlacementRules& rules, TreeLayer layer ) noexcept;
/// The furthest apart, in metres, that two trees of one layer of a terrain can be and still not both stand
[[nodiscard]] F32 TreeSpacingReach( const TreePlacementRules& rules, const TreeLayoutSettings& layout, TreeLayer layer = TreeLayer::TREES ) noexcept;

struct PlacedTree
{
    TreeCandidate _candidate;
    TreeGrowth _growth;
};

/// What each of a terrain's tree meshes counts for in one layer: its density, or zero for a mesh of another layer. rules
/// and densities hold one entry for each mesh, in mesh order.
[[nodiscard]] std::array<F32, MAX_PLACEMENT_TREE_RULES> LayerDensities( const TreePlacementRules& rules, std::span<const F32> densities, TreeLayer layer ) noexcept;

/// Metres undergrowth keeps from the middle of a trunk: the layout's share of its footprint and the ground a trunk needs
[[nodiscard]] F32 UndergrowthTrunkDistance( const TreeLayoutSettings& layout, F32 footprintRadius ) noexcept;
/// True when one of trees' trunks stands closer to position than distance metres. The trees come by row of their
/// lattice, as PlaceTrees returns them, and cellSize is that lattice's.
[[nodiscard]] bool UndergrowthMeetsTrunk( std::span<const PlacedTree> trees, F32 cellSize, float2 position, F32 distance ) noexcept;

/// The turn from upright that lays undergrowth against ground of this normal: none of it at an align of zero, all of
/// it at one
[[nodiscard]] quatf UndergrowthTilt( const float3& groundNormal, F32 align ) noexcept;

/// Places the trees of the region from regionMin up to, but not including, regionMax. growAt( candidate ) gives the
/// tree that would grow at a candidate, if any, whatever stands around it. It must answer from the candidate alone and
/// is asked about candidates up to reach, the terrain's TreeSpacingReach, outside the region as well: a tree
/// stands only where no higher-ranked candidate that would grow stands closer than the spacing of the two crowns.
/// Regions that share a border therefore agree about every tree near it and place the same trees as one region over
/// both. The trees come by lattice row, then column.
template<typename GrowAt>
[[nodiscard]] vector<PlacedTree> PlaceTrees( const TreeLayoutSettings& layout,
                                             const U32 terrainSeed,
                                             const F32 reach,
                                             const float2 regionMin,
                                             const float2 regionMax,
                                             GrowAt&& growAt )
{
    const auto cellOf = [cellSize = layout._cellSize]( const F32 metres ) noexcept
    {
        return to_I32( std::floor( metres / cellSize ) );
    };
    const auto within = []( const float2 position, const float2 min, const float2 max ) noexcept
    {
        return position.x >= min.x && position.x < max.x && position.y >= min.y && position.y < max.y;
    };

    const float2 halo{ reach, reach };
    const I32 firstX = cellOf( regionMin.x - reach );
    const I32 firstZ = cellOf( regionMin.y - reach );
    const I32 lastX  = cellOf( regionMax.x + reach );
    const I32 lastZ  = cellOf( regionMax.y + reach );
    const size_t columns = to_size( lastX - firstX + 1 );

    struct Cell
    {
        PlacedTree _tree;
        bool _grows = false;
    };
    vector<Cell> cells( columns * to_size( lastZ - firstZ + 1 ) );
    const auto cellAt = [&cells, columns, firstX, firstZ]( const I32 x, const I32 z ) -> Cell&
    {
        return cells[to_size( z - firstZ ) * columns + to_size( x - firstX )];
    };

    for ( I32 z = firstZ; z <= lastZ; ++z )
    {
        for ( I32 x = firstX; x <= lastX; ++x )
        {
            const TreeCandidate candidate = TreeLatticeCandidate( terrainSeed, x, z, layout._cellSize );
            if ( !within( candidate._position, regionMin - halo, regionMax + halo ) )
            {
                continue;
            }
            if ( const std::optional<TreeGrowth> growth = growAt( candidate ) )
            {
                cellAt( x, z ) = Cell{ ._tree = { ._candidate = candidate, ._growth = *growth }, ._grows = true };
            }
        }
    }

    const auto yields = [&]( const PlacedTree& tree )
    {
        const float2 position = tree._candidate._position;
        for ( I32 z = std::max( cellOf( position.y - reach ), firstZ ); z <= std::min( cellOf( position.y + reach ), lastZ ); ++z )
        {
            for ( I32 x = std::max( cellOf( position.x - reach ), firstX ); x <= std::min( cellOf( position.x + reach ), lastX ); ++x )
            {
                const Cell& other = cellAt( x, z );
                if ( !other._grows || !other._tree._candidate.outranks( tree._candidate ) )
                {
                    continue;
                }
                const F32 spacing = TreeSpacing( layout, tree._growth._crownRadius, other._tree._growth._crownRadius );
                const float2 offset = other._tree._candidate._position - position;
                if ( offset.x * offset.x + offset.y * offset.y < spacing * spacing )
                {
                    return true;
                }
            }
        }
        return false;
    };

    vector<PlacedTree> trees;
    for ( const Cell& cell : cells )
    {
        if ( cell._grows && within( cell._tree._candidate._position, regionMin, regionMax ) && !yields( cell._tree ) )
        {
            trees.push_back( cell._tree );
        }
    }
    return trees;
}

/// Places every layer of the region from regionMin up to, but not including, regionMax: its trees, then the undergrowth
/// between them. growTreeAt and growUndergrowthAt answer for a candidate of their layer's lattice as PlaceTrees asks.
/// Undergrowth that would touch a trunk does not grow, whichever side of the region's border the trunk stands on, so
/// regions that share a border agree about it too. rules holds one entry for each mesh.
template<typename GrowTreeAt, typename GrowUndergrowthAt>
[[nodiscard]] vector<PlacedTree> PlaceTreeLayers( const TreePlacementRules& rules,
                                                  const TreeLayoutSettings& treeLayout,
                                                  const TreeLayoutSettings& undergrowthLayout,
                                                  const U32 terrainSeed,
                                                  const float2 regionMin,
                                                  const float2 regionMax,
                                                  GrowTreeAt&& growTreeAt,
                                                  GrowUndergrowthAt&& growUndergrowthAt )
{
    const bool undergrowth = std::ranges::any_of( rules, []( const TreePlacementRule& rule ) { return rule._layer == TreeLayer::UNDERGROWTH; } );
    const F32 undergrowthReach = undergrowth ? TreeSpacingReach( rules, undergrowthLayout, TreeLayer::UNDERGROWTH ) : 0.f;
    // The furthest trunk a candidate of the undergrowth asked about can touch
    const F32 trunkHalo = undergrowth ? undergrowthReach + UndergrowthTrunkDistance( undergrowthLayout, LargestCrownRadius( rules, TreeLayer::UNDERGROWTH ) ) : 0.f;
    const float2 halo{ trunkHalo, trunkHalo };

    vector<PlacedTree> trees = PlaceTrees( treeLayout,                            //layout
                                           terrainSeed,                           //terrainSeed
                                           TreeSpacingReach( rules, treeLayout ), //reach
                                           regionMin - halo,                      //regionMin
                                           regionMax + halo,                      //regionMax
                                           growTreeAt );                          //growAt
    if ( !undergrowth )
    {
        return trees;
    }

    const auto growBetween = [&trees, &treeLayout, &undergrowthLayout, &growUndergrowthAt]( const TreeCandidate& candidate ) -> std::optional<TreeGrowth>
    {
        const std::optional<TreeGrowth> growth = growUndergrowthAt( candidate );
        if ( !growth )
        {
            return std::nullopt;
        }
        const F32 distance = UndergrowthTrunkDistance( undergrowthLayout, growth->_crownRadius );
        return UndergrowthMeetsTrunk( trees, treeLayout._cellSize, candidate._position, distance ) ? std::nullopt : growth;
    };
    const vector<PlacedTree> between = PlaceTrees( undergrowthLayout,                                          //layout
                                                   terrainSeed ^ Config::Vegetation::UNDERGROWTH_LATTICE_SALT, //terrainSeed
                                                   undergrowthReach,                                           //reach
                                                   regionMin,                                                  //regionMin
                                                   regionMax,                                                  //regionMax
                                                   growBetween );                                              //growAt
    // Trees of the halo belong to the regions around this one
    erase_if( trees, [regionMin, regionMax]( const PlacedTree& tree )
    {
        const float2 position = tree._candidate._position;
        return position.x < regionMin.x || position.x >= regionMax.x || position.y < regionMin.y || position.y >= regionMax.y;
    } );
    trees.insert( trees.end(), between.begin(), between.end() );
    return trees;
}

} //namespace Divide

#endif //DVD_VEGETATION_TREE_PLACEMENT_H_
