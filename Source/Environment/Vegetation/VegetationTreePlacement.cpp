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

std::optional<TreeGrowth> GrowUndergrowth( const TreePlacementRules& rules,
                                           const TreeSuitability& suitability,
                                           const std::span<const F32> densities,
                                           const TreeCandidate& candidate,
                                           const float2 uv,
                                           const F32 waterDepth ) noexcept
{
    DIVIDE_ASSERT( suitability.size() == rules.size() && densities.size() >= rules.size(), "Every tree mesh needs its rule, its maps and its density" );

    std::array<F32, MAX_PLACEMENT_TREE_RULES> weights{};
    F32 share = 0.f;
    for ( size_t mesh = 0u; mesh < rules.size(); ++mesh )
    {
        if ( densities[mesh] <= 0.f || waterDepth >= rules[mesh]._waterDepth )
        {
            continue;
        }
        const F32 habitat = std::clamp( suitability[mesh]._habitat.sample( uv ), 0.f, 1.f );
        weights[mesh] = habitat * std::min( densities[mesh] * TreeClumpWeight( rules[mesh], candidate._position ), 1.f );
        share += weights[mesh];
    }
    if ( candidate.random( Config::Vegetation::UNDERGROWTH_RULE_SALT ).unit() >= share )
    {
        return std::nullopt;
    }

    const size_t mesh = candidate.random( Config::Vegetation::TREE_SPECIES_RULE_SALT ).pick( { weights.data(), rules.size() } );
    if ( mesh == rules.size() )
    {
        return std::nullopt;
    }

    // Rocks and young plants come in every size the rule allows. The ground only caps it.
    const TreePlacementRule& rule = rules[mesh];
    const F32 allowed = std::clamp( suitability[mesh]._size.sample( uv ), 0.f, 1.f );
    TreeGrowth growth{};
    growth._mesh        = to_U32( mesh );
    growth._size        = Lerp( rule._sizeMin, rule._sizeMax, allowed * candidate.random( Config::Vegetation::TREE_SIZE_RULE_SALT ).unit() );
    growth._crownRadius = rule._crownRadius * growth._size;
    return growth;
}

std::array<F32, MAX_PLACEMENT_TREE_RULES> LayerDensities( const TreePlacementRules& rules, const std::span<const F32> densities, const TreeLayer layer ) noexcept
{
    DIVIDE_ASSERT( densities.size() >= rules.size(), "Every tree mesh needs its density" );

    std::array<F32, MAX_PLACEMENT_TREE_RULES> ofLayer{};
    for ( size_t mesh = 0u; mesh < rules.size(); ++mesh )
    {
        ofLayer[mesh] = rules[mesh]._layer == layer ? densities[mesh] : 0.f;
    }
    return ofLayer;
}

F32 UndergrowthTrunkDistance( const TreeLayoutSettings& layout, const F32 footprintRadius ) noexcept
{
    return layout._spacing * footprintRadius + Config::Vegetation::UNDERGROWTH_TRUNK_CLEARANCE;
}

bool UndergrowthMeetsTrunk( const std::span<const PlacedTree> trees, const F32 cellSize, const float2 position, const F32 distance ) noexcept
{
    const auto rowOf = [cellSize]( const F32 z ) noexcept { return to_I32( std::floor( z / cellSize ) ); };
    const auto row   = []( const PlacedTree& tree ) noexcept { return tree._candidate._cellZ; };
    const auto first = std::ranges::lower_bound( trees, rowOf( position.y - distance ), {}, row );
    const auto last  = std::ranges::upper_bound( first, trees.end(), rowOf( position.y + distance ), {}, row );
    return std::any_of( first, last, [position, distance]( const PlacedTree& tree )
    {
        const float2 offset = tree._candidate._position - position;
        return offset.x * offset.x + offset.y * offset.y < distance * distance;
    } );
}

quatf UndergrowthTilt( const float3& groundNormal, const F32 align ) noexcept
{
    const float3 up = Normalized( Lerp( WORLD_Y_AXIS, groundNormal, align ) );
    return RotationFromVToU( WORLD_Y_AXIS, up, WORLD_Z_NEG_AXIS );
}

F32 TreeSpacing( const TreeLayoutSettings& layout, const F32 crownRadiusA, const F32 crownRadiusB ) noexcept
{
    return std::max( layout._spacing * (crownRadiusA + crownRadiusB), layout._leastDistance );
}

F32 LargestCrownRadius( const TreePlacementRules& rules, const TreeLayer layer ) noexcept
{
    F32 largestCrown = 0.f;
    for ( const TreePlacementRule& rule : rules )
    {
        if ( rule._layer == layer )
        {
            largestCrown = std::max( largestCrown, rule._crownRadius * rule._sizeMax );
        }
    }
    return largestCrown;
}

F32 TreeSpacingReach( const TreePlacementRules& rules, const TreeLayoutSettings& layout, const TreeLayer layer ) noexcept
{
    const F32 largestCrown = LargestCrownRadius( rules, layer );
    return TreeSpacing( layout, largestCrown, largestCrown );
}

} //namespace Divide
