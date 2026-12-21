// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/VegetationTreePlacement.h"

namespace Divide
{

TreeCandidate TreeLatticeCandidate( const U32 terrainSeed, const I32 cellX, const I32 cellZ, const F32 cellSize ) noexcept
{
    TreeCandidate candidate{};
    candidate._cellX = cellX;
    candidate._cellZ = cellZ;
    // Cells below zero wrap around on purpose: a stream only needs distinct bits per cell
    candidate._columnSeed = VegetationPlacementSeed( terrainSeed, static_cast<U32>( cellX ), VegetationPlacementKind::TREES );

    VegetationPlacementRandom random = candidate.random( Config::Vegetation::TREE_LATTICE_SALT );
    const F32 shareX = random.unit() * Config::Vegetation::TREE_JITTER_SHARE;
    const F32 shareZ = random.unit() * Config::Vegetation::TREE_JITTER_SHARE;
    candidate._position.set( (to_F32( cellX ) + shareX) * cellSize, (to_F32( cellZ ) + shareZ) * cellSize );
    candidate._priority = random.next();
    return candidate;
}

U32 TreeLatticeCapacity( const F32 sideLength, const F32 cellSize ) noexcept
{
    return SQUARED( to_U32( std::ceil( sideLength / cellSize ) ) + 1u );
}

F32 TreeClumpWeight( const TreePlacementRule& rule, const float2 positionXZ ) noexcept
{
    if ( rule._clump <= 0.f )
    {
        return 1.f;
    }
    const F32 noise = VegetationValueNoise( positionXZ / rule._clumpSize, Config::Vegetation::TREE_CLUMP_SALT + rule._mesh );
    return std::exp2( rule._clump * Config::Vegetation::TREE_CLUMP_OCTAVES * (2.f * noise - 1.f) );
}

std::optional<TreeGrowth> GrowTree( const TreePlacementRules& rules,
                                    const TreeSuitability& suitability,
                                    const std::span<const F32> densities,
                                    const TreeCandidate& candidate,
                                    const TreeSite& site ) noexcept
{
    DIVIDE_ASSERT( suitability.size() == rules.size() && densities.size() >= rules.size(), "Every tree mesh needs its rule, its maps and its density" );

    std::array<F32, MAX_PLACEMENT_TREE_RULES> weights{};
    F32 bestHabitat = 0.f;
    for ( size_t mesh = 0u; mesh < rules.size(); ++mesh )
    {
        if ( densities[mesh] <= 0.f )
        {
            continue;
        }
        const F32 habitat = std::clamp( suitability[mesh]._habitat.sample( site._uv ), 0.f, 1.f );
        bestHabitat   = std::max( bestHabitat, habitat );
        weights[mesh] = densities[mesh] * habitat * TreeClumpWeight( rules[mesh], candidate._position );
    }
    if ( !TreeGrowsInForest( site._forestShare * bestHabitat, candidate._columnSeed, static_cast<U32>( candidate._cellZ ) ) )
    {
        return std::nullopt;
    }

    const size_t mesh = candidate.random( Config::Vegetation::TREE_SPECIES_RULE_SALT ).pick( { weights.data(), rules.size() } );
    if ( mesh == rules.size() )
    {
        return std::nullopt;
    }

    const TreePlacementRule& rule = rules[mesh];
    TreeGrowth growth{};
    growth._mesh = to_U32( mesh );
    growth._size = site._paintedSize;
    if ( !rule._size.empty() )
    {
        // Trees differ on the same ground: each stops short of what the ground allows by a share of its own
        const F32 vigour = 1.f - Config::Vegetation::TREE_SIZE_VARIATION * candidate.random( Config::Vegetation::TREE_SIZE_RULE_SALT ).unit();
        growth._size = Lerp( rule._sizeMin, rule._sizeMax, std::clamp( suitability[mesh]._size.sample( site._uv ), 0.f, 1.f ) * vigour );
    }
    growth._size        = std::clamp( growth._size, rule._sizeMin, rule._sizeMax );
    growth._crownRadius = rule._crownRadius * growth._size;
    return growth;
}

F32 TreeSpacing( const TreeLayoutSettings& layout, const F32 crownRadiusA, const F32 crownRadiusB ) noexcept
{
    return std::max( layout._spacing * (crownRadiusA + crownRadiusB), Config::Vegetation::TREE_MIN_TRUNK_SPACING );
}

F32 TreeSpacingReach( const TreePlacementRules& rules, const TreeLayoutSettings& layout ) noexcept
{
    F32 largestCrown = 0.f;
    for ( const TreePlacementRule& rule : rules )
    {
        largestCrown = std::max( largestCrown, rule._crownRadius * rule._sizeMax );
    }
    return TreeSpacing( layout, largestCrown, largestCrown );
}

} //namespace Divide
