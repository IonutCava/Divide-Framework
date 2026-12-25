// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VEGETATION_PLACEMENT_H_
#define DVD_VEGETATION_PLACEMENT_H_

#include "VegetationDescriptor.h"

namespace Divide
{

/// What a placement stream lays out. Grass and trees never share draws.
enum class VegetationPlacementKind : U8
{
    GRASS = 0u,
    TREES = 1u
};

/// The random draws of one placement stream: SplitMix64 over integer state. Every draw is exact integer arithmetic and
/// unit() maps 24 of its bits exactly to an F32, so every compiler and standard library gives the same draws. The
/// standard distributions do not: their output is implementation defined.
class VegetationPlacementRandom
{
  public:
    explicit constexpr VegetationPlacementRandom( const U64 state ) noexcept
        : _state( state )
    {
    }

    [[nodiscard]] constexpr U64 next() noexcept
    {
        _state += 0x9E3779B97F4A7C15ull;
        U64 bits = _state;
        bits = (bits ^ (bits >> 30u)) * 0xBF58476D1CE4E5B9ull;
        bits = (bits ^ (bits >> 27u)) * 0x94D049BB133111EBull;
        return bits ^ (bits >> 31u);
    }

    /// A draw in [0, 1)
    [[nodiscard]] constexpr F32 unit() noexcept
    {
        return to_F32( next() >> 40u ) * (1.f / 16777216.f);
    }

    /// A draw in [-1, 1)
    [[nodiscard]] constexpr F32 signedUnit() noexcept
    {
        return 2.f * unit() - 1.f;
    }

    /// A draw in [0, count). Zero when count is zero.
    [[nodiscard]] constexpr U32 below( const U32 count ) noexcept
    {
        return to_U32( ((next() >> 32u) * count) >> 32u );
    }

    /// The index of a weight, drawn in proportion to the weights. Weights below zero count as zero. Without a positive
    /// weight the pick is weights.size().
    [[nodiscard]] constexpr size_t pick( const std::span<const F32> weights ) noexcept
    {
        F32 total = 0.f;
        for ( const F32 weight : weights )
        {
            total += std::max( weight, 0.f );
        }

        const F32 roll = unit() * total;
        F32 sliceEnd = 0.f;
        size_t lastPositive = weights.size();
        for ( size_t i = 0u; i < weights.size(); ++i )
        {
            if ( weights[i] <= 0.f )
            {
                continue;
            }
            sliceEnd += weights[i];
            if ( roll < sliceEnd )
            {
                return i;
            }
            lastPositive = i;
        }
        // Rounding can leave the roll level with the last slice's end
        return lastPositive;
    }

  private:
    U64 _state;
};

/// The stream that lays out one kind of vegetation in one terrain chunk. The same terrain seed, chunk and kind give the
/// same stream on every run and platform. The placements built from it are the same on every run of one build only:
/// the pattern's points, the terrain samples and the clumps' leans go through floating-point square roots and
/// trigonometry, which may round differently under another compiler or maths library. Placement caches are per build.
[[nodiscard]] constexpr U64 VegetationPlacementSeed( const U32 terrainSeed, const U32 chunkID, const VegetationPlacementKind kind ) noexcept
{
    VegetationPlacementRandom mixer( (to_U64( terrainSeed ) << 32u) | chunkID );
    return mixer.next() ^ (to_U64( to_base( kind ) ) * 0xD1342543DE82EF95ull);
}

/// The draws of one point of a chunk's placement pattern. A point keeps its draws whether or not its neighbours grow
/// anything, so editing a density map leaves the rest of the chunk as it was.
[[nodiscard]] constexpr VegetationPlacementRandom VegetationPointRandom( const U64 placementSeed, const U32 pointIndex ) noexcept
{
    return VegetationPlacementRandom( placementSeed ^ ((to_U64( pointIndex ) + 1u) * 0xD1342543DE82EF95ull) );
}

/// The points of a chunk's grass placement pattern, in [-chunkSize, chunkSize] on both axes and in a fixed order: by Y,
/// then by X. density is how many points the pattern holds for each one it holds at a density of one, over the same
/// ground. A density of one is the pattern every terrain had before the setting existed.
[[nodiscard]] vector<float2> GrassPlacementPattern( U32 chunkSize, F32 density );
/// The points of a chunk's tree placement pattern, laid out and ordered like the grass pattern's
[[nodiscard]] vector<float2> TreePlacementPattern( U32 chunkSize );

/// The largest multiple of a billboard's or card's scale that placement gives a clump
[[nodiscard]] constexpr F32 GrassPlacementMaxScale( const GrassPlacementSettings& settings ) noexcept
{
    return Config::Vegetation::GRASS_MAX_DENSITY_SCALE * (1.f + settings._patchVariation) * (1.f + settings._clumpVariation);
}

/// A pattern point moved by the settings' jitter. A move that would leave the chunk folds back in at its edge, so the
/// clump stays inside the bounds its chunk culls by and the chunk's edge gathers no row of clumps.
[[nodiscard]] inline float2 GrassPlacementJitter( VegetationPlacementRandom& randomInOut,
                                                  const GrassPlacementSettings& settings,
                                                  const float2 point,
                                                  const float2 chunkMin,
                                                  const float2 chunkMax ) noexcept
{
    // Both draws are taken even without jitter, so the clump's later draws do not depend on the setting
    const float2 offset{ randomInOut.signedUnit() * settings._jitter, randomInOut.signedUnit() * settings._jitter };
    const auto fold = []( const F32 value, const F32 minValue, const F32 maxValue ) noexcept
    {
        const F32 folded = value < minValue ? 2.f * minValue - value : (value > maxValue ? 2.f * maxValue - value : value);
        return std::clamp( folded, minValue, maxValue );
    };
    return float2{ fold( point.x + offset.x, chunkMin.x, chunkMax.x ), fold( point.y + offset.y, chunkMin.y, chunkMax.y ) };
}

/// How tall the grass grows at a world position, as a multiple of a clump's scale: patches of taller grass one
/// settings._patchSize across, with finer patches inside them. Nothing grows shorter than its billboard's scale, because
/// seen from eye height a meadow bares its ground quickly as it shortens.
[[nodiscard]] inline F32 GrassPatchScale( const float2 positionXZ, const GrassPlacementSettings& settings ) noexcept
{
    if ( settings._patchVariation <= 0.f )
    {
        return 1.f;
    }

    const F32 noise = 0.65f * VegetationValueNoise( positionXZ / settings._patchSize, Config::Vegetation::GRASS_PATCH_SALT ) +
                      0.35f * VegetationValueNoise( positionXZ / (settings._patchSize * Config::Vegetation::GRASS_PATCH_DETAIL_SIZE), Config::Vegetation::GRASS_PATCH_DETAIL_SALT );
    // Summed octaves gather around one half. Stretching them lets patches reach the whole range.
    const F32 height = std::clamp( (noise - 0.5f) * 3.f, 0.f, 1.f );
    return 1.f + settings._patchVariation * height;
}

/// How often a clump draws each grass billboard, by the density-map channel that grows it: a channel favours the
/// billboard of its own number and mixes in the others.
inline constexpr std::array<std::array<F32, MAX_GRASS_BILLBOARDS>, 4u> GRASS_BILLBOARD_WEIGHTS
{ {
    { 5.f, 2.f, 2.f, 1.f },
    { 1.f, 5.f, 2.f, 2.f },
    { 2.f, 1.f, 5.f, 2.f },
    { 2.f, 2.f, 1.f, 5.f }
} };

/// What stands at a placement point
struct GrassClump
{
    /// The clump's size as a multiple of its unit cards, before the terrain's slope thins it
    F32 _scale = 1.f;
    /// Share of the placement's lean the clump takes, in [0, 1]
    F32 _leanShare = 1.f;
    /// The clump's layer in the billboard texture arrays
    U8 _layer = 0u;
    bool _isClutter = false;
};

/// How much the terrain's rules for single grass billboards and clutter cards make of each at one point, in [0, 1].
/// A billboard or card without a rule counts in full.
struct GrassSlotWeights
{
    constexpr GrassSlotWeights() noexcept
    {
        _billboards.fill( 1.f );
        _clutter.fill( 1.f );
    }

    /// By the order the descriptor names the grass billboards in
    std::array<F32, MAX_GRASS_BILLBOARDS> _billboards{};
    /// By the order the descriptor names the clutter cards in
    std::array<F32, MAX_GRASS_CLUTTER_CARDS> _clutter{};
};

/// Reads the weights of every billboard and card with a rule at uv over the terrain
[[nodiscard]] inline GrassSlotWeights SampleGrassSlotWeights( const GrassSuitability& suitability, const float2 uv ) noexcept
{
    GrassSlotWeights weights{};
    for ( const GrassSlotSuitability& slot : suitability._slots )
    {
        const std::span<F32> slots = slot._clutter ? std::span<F32>{ weights._clutter } : std::span<F32>{ weights._billboards };
        if ( slot._slot < slots.size() )
        {
            slots[slot._slot] = std::clamp( slot._map.sample( uv ), 0.f, 1.f );
        }
    }
    return weights;
}

/// Picks what grows at a placement point: a clutter card or a grass billboard, and how large. mapChannel is the
/// density-map channel that grows the clump and mapValue that channel's value there. The clump takes the scale of the
/// billboard or card it draws, which the density map, its patch and its own variation then stretch. weights scale
/// each clutter card's share and weigh the grass billboards against each other: where they leave no billboard any
/// weight, the channel's own mix stands.
[[nodiscard]] inline GrassClump ChooseGrassClump( VegetationPlacementRandom& randomInOut,
                                                  const VegetationDescriptor& descriptor,
                                                  const float2 positionXZ,
                                                  const U8 mapChannel,
                                                  const U8 mapValue,
                                                  const GrassSlotWeights& weights = {} ) noexcept
{
    const std::span<const GrassClutterCard> cards{ descriptor.grassClutter.data(), descriptor.grassClutter.size() };

    // A clutter card stands in for the grass clump, so clutter adds no instances
    std::array<F32, MAX_GRASS_CLUTTER_CARDS> shares{};
    for ( size_t i = 0u; i < cards.size(); ++i )
    {
        shares[i] = cards[i]._share * GrassClutterPatchDensity( positionXZ, cards[i]._patchSize, i ) * weights._clutter[i];
    }
    std::array<F32, MAX_GRASS_BILLBOARDS> billboardWeights = GRASS_BILLBOARD_WEIGHTS[mapChannel];
    F32 weighed = 0.f;
    for ( size_t i = 0u; i < billboardWeights.size(); ++i )
    {
        billboardWeights[i] *= weights._billboards[i];
        weighed += billboardWeights[i];
    }
    // Every draw is taken whatever the clump turns out to be, so a setting never shifts the draws that follow it
    const size_t clutterIndex = GrassClutterPick( { shares.data(), cards.size() }, randomInOut.unit() );
    const size_t rolledLayer = randomInOut.pick( weighed > 0.f ? billboardWeights : GRASS_BILLBOARD_WEIGHTS[mapChannel] );
    const F32 clumpVariation = 1.f + descriptor.grassPlacement._clumpVariation * randomInOut.signedUnit();

    GrassClump clump{};
    F32 layerScale = 1.f;
    if ( clutterIndex < cards.size() )
    {
        clump._layer = cards[clutterIndex]._layer;
        clump._isClutter = true;
        layerScale = cards[clutterIndex]._scale;
        // A flat card lies on the ground, so it follows the ground's normal without leaning off it
        if ( cards[clutterIndex]._liesFlat )
        {
            clump._leanShare = 0.f;
        }
    }
    else
    {
        clump._layer = GrassBillboardLayer( to_U8( rolledLayer ), cards );
        layerScale = descriptor.grassScales[clump._layer];
        clump._leanShare = descriptor.grassLeans[clump._layer];
    }

    const F32 densityScale = std::clamp( (to_F32( mapValue ) + 1.f) / 256.f,
                                         Config::Vegetation::GRASS_MIN_DENSITY_SCALE,
                                         Config::Vegetation::GRASS_MAX_DENSITY_SCALE );
    clump._scale = layerScale * densityScale * GrassPatchScale( positionXZ, descriptor.grassPlacement ) * clumpVariation;
    return clump;
}

/// The strongest of the channels an RGBA bit mask selects
[[nodiscard]] inline U8 StrongestChannel( const UColour4& colour, const U8 channelMask ) noexcept
{
    U8 strongest = 0u;
    for ( U8 channel = 0u; channel < 4u; ++channel )
    {
        if ( (channelMask & (1u << channel)) != 0u )
        {
            strongest = std::max( strongest, colour[channel] );
        }
    }
    return strongest;
}

/// The share of the ground that the channels an RGBA bit mask selects paint, in [0, 1]. Each channel is a layer's share of
/// the ground, so they add up.
[[nodiscard]] inline F32 PaintedShare( const UColour4& colour, const U8 channelMask ) noexcept
{
    U32 painted = 0u;
    for ( U8 channel = 0u; channel < 4u; ++channel )
    {
        if ( (channelMask & (1u << channel)) != 0u )
        {
            painted += colour[channel];
        }
    }
    return std::min( to_F32( painted ) / 255.f, 1.f );
}

/// True where an exclusion source excludes: the strongest channel its mask selects reaches threshold, a share of the
/// channel's range
[[nodiscard]] inline bool ExclusionCovers( const UColour4& colour, const U8 channelMask, const F32 threshold ) noexcept
{
    return to_F32( StrongestChannel( colour, channelMask ) ) >= threshold * 255.f;
}

/// True when position stands on a texel that excludedAt( x, y ) names, or closer than clearance metres to one. The
/// texels form a grid gridWidth by gridHeight laid over ground terrainSize metres across, and position is in metres
/// from that ground's first corner. A texel is as close as its nearest point, so a clearance of zero asks about the
/// texel under position and nothing else.
template<typename ExcludedAt>
[[nodiscard]] bool ExcludedWithin( const U16 gridWidth,
                                   const U16 gridHeight,
                                   const float2 terrainSize,
                                   const float2 position,
                                   const F32 clearance,
                                   ExcludedAt&& excludedAt )
{
    if ( gridWidth == 0u || gridHeight == 0u || terrainSize.x <= 0.f || terrainSize.y <= 0.f )
    {
        return false;
    }

    const float2 texelSize{ terrainSize.x / gridWidth, terrainSize.y / gridHeight };
    const auto texelAt = []( const F32 metres, const F32 texel, const U16 count ) noexcept
    {
        return std::clamp( to_I32( std::floor( metres / texel ) ), 0, count - 1 );
    };
    const I32 underX = texelAt( position.x, texelSize.x, gridWidth );
    const I32 underY = texelAt( position.y, texelSize.y, gridHeight );
    const I32 firstX = texelAt( position.x - clearance, texelSize.x, gridWidth );
    const I32 lastX  = texelAt( position.x + clearance, texelSize.x, gridWidth );
    const I32 firstY = texelAt( position.y - clearance, texelSize.y, gridHeight );
    const I32 lastY  = texelAt( position.y + clearance, texelSize.y, gridHeight );
    for ( I32 y = firstY; y <= lastY; ++y )
    {
        const F32 offsetY = position.y - std::clamp( position.y, to_F32( y ) * texelSize.y, to_F32( y + 1 ) * texelSize.y );
        for ( I32 x = firstX; x <= lastX; ++x )
        {
            const F32 offsetX = position.x - std::clamp( position.x, to_F32( x ) * texelSize.x, to_F32( x + 1 ) * texelSize.x );
            const bool under = x == underX && y == underY;
            if ( (under || offsetX * offsetX + offsetY * offsetY < clearance * clearance) && excludedAt( to_U16( x ), to_U16( y ) ) )
            {
                return true;
            }
        }
    }
    return false;
}

/// True when a point of a chunk's tree placement pattern keeps its tree where forestShare of the ground is forest:
/// all of them in whole forest, none outside it and that share across its edge. The roll comes from a stream of the
/// forest's own, so it never moves the draws that lay the tree out and never depends on the point's neighbours.
[[nodiscard]] inline bool TreeGrowsInForest( const F32 forestShare, const U64 placementSeed, const U32 pointIndex ) noexcept
{
    return VegetationPointRandom( placementSeed ^ Config::Vegetation::FOREST_RULE_SALT, pointIndex ).unit() < forestShare;
}

/// What a terrain's grass rules decide for one point of a chunk's placement pattern
struct GrassRuleResult
{
    /// The clump's size as a share of the size it has without rules
    F32 _sizeScale = 1.f;
    /// Whether the point keeps its clump
    bool _grows = true;
    /// Whether a clump drawn as a grass billboard stays. A clutter card stays either way.
    bool _growsBlades = true;
};

/// Applies a terrain's grass rules to one point of a chunk's placement pattern, standing at uv over the terrain.
/// The point keeps its clump when its roll falls under the density there, so the density is the share of points
/// that grow and raising it only ever adds clumps. The roll comes from a stream of the rules' own: a rule never
/// moves the draws that lay the clump out, and a point's roll never depends on its neighbours.
[[nodiscard]] inline GrassRuleResult ApplyGrassRules( const GrassPlacementRules& rules,
                                                      const GrassSuitability& suitability,
                                                      const U64 placementSeed,
                                                      const U32 pointIndex,
                                                      const float2 uv ) noexcept
{
    VegetationPlacementRandom ruleRandom = VegetationPointRandom( placementSeed ^ Config::Vegetation::GRASS_RULE_SALT, pointIndex );

    GrassRuleResult result{};
    result._grows     = ruleRandom.unit() < suitability._density.sample( uv );
    if ( !rules._blades.empty() )
    {
        result._growsBlades = ruleRandom.unit() < suitability._blades.sample( uv );
    }
    result._sizeScale = Lerp( rules._sizeMin, 1.f, std::clamp( suitability._size.sample( uv ), 0.f, 1.f ) );
    return result;
}

/// The direction a clump grows in: the ground's normal, leant in a direction of its own by up to leanShare of the
/// settings' lean.
[[nodiscard]] inline float3 GrassClumpUp( VegetationPlacementRandom& randomInOut,
                                          const GrassPlacementSettings& settings,
                                          const F32 leanShare,
                                          const float3& groundNormal ) noexcept
{
    // The square root spreads the leans evenly over the cap of directions instead of gathering them at its centre
    const Angle::RADIANS_F lean = Angle::to_RADIANS( Angle::DEGREES_F( settings._leanDegrees * leanShare * std::sqrt( randomInOut.unit() ) ) );
    const F32 heading = randomInOut.unit() * M_PI_MUL_2_f;
    if ( lean.value <= 0.f )
    {
        return groundNormal;
    }
    return Normalized( groundNormal + float3{ std::cos( heading ), 0.f, std::sin( heading ) } * std::tan( lean.value ) );
}

} //namespace Divide

#endif //DVD_VEGETATION_PLACEMENT_H_
