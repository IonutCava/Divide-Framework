// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_VEGETATION_PLACEMENT_RULES_H_
#define DVD_VEGETATION_PLACEMENT_RULES_H_

#include "Environment/Terrain/Headers/TerrainFields.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{

/// An environment field a placement rule can respond to. See Docs/Decisions/0040.
enum class PlacementField : U8
{
    HEIGHT = 0u,
    SLOPE,
    HOLLOW,
    WETNESS,
    WATER,
    COUNT
};

/// The name a terrain descriptor gives a field, or an empty view for COUNT
[[nodiscard]] std::string_view PlacementFieldName( PlacementField field ) noexcept;
/// The field a terrain descriptor names, or COUNT for a name no field has
[[nodiscard]] PlacementField PlacementFieldFromName( std::string_view name ) noexcept;
/// The terrain field that holds a placement field's values
[[nodiscard]] constexpr TerrainField PlacementTerrainField( const PlacementField field ) noexcept
{
    constexpr std::array<TerrainField, to_base( PlacementField::COUNT )> TERRAIN_FIELDS
    {
        TerrainField::HEIGHT,
        TerrainField::SLOPE,
        TerrainField::HOLLOW,
        TerrainField::WETNESS,
        TerrainField::WATER
    };
    return TERRAIN_FIELDS[to_base( field )];
}

/// How well a slot does at one value of a field: nothing at or below _zeroBelow, rising evenly to its best at
/// _fullFrom, at its best until _fullTo and falling evenly to nothing at or above _zeroAbove. A side whose two bounds
/// are both left at their defaults is open: the slot does its best however far the field goes that way.
struct PlacementResponse
{
    F32 _zeroBelow = F32_LOWEST;
    F32 _fullFrom  = F32_LOWEST;
    F32 _fullTo    = F32_MAX;
    F32 _zeroAbove = F32_MAX;
    /// How much the response counts, in [0, 1]: at zero the field makes no difference
    F32 _weight = 1.f;
    PlacementField _field = PlacementField::HEIGHT;

    [[nodiscard]] bool operator==( const PlacementResponse& ) const = default;
};

/// A response's answer at a field value, in [0, 1]
[[nodiscard]] constexpr F32 EvaluatePlacementResponse( const PlacementResponse& response, const F32 value ) noexcept
{
    F32 rise = 1.f;
    if ( value <= response._zeroBelow )
    {
        rise = 0.f;
    }
    else if ( value < response._fullFrom )
    {
        rise = (value - response._zeroBelow) / (response._fullFrom - response._zeroBelow);
    }

    F32 fall = 1.f;
    if ( value >= response._zeroAbove )
    {
        fall = 0.f;
    }
    else if ( value > response._fullTo )
    {
        fall = (response._zeroAbove - value) / (response._zeroAbove - response._fullTo);
    }

    return 1.f - response._weight * (1.f - std::min( rise, fall ));
}

/// Responses one rule can list. Each one costs a field read per texel of the rule's suitability map.
constexpr U8 MAX_PLACEMENT_RESPONSES = 8u;
using PlacementResponses = fixed_vector<PlacementResponse, MAX_PLACEMENT_RESPONSES, false>;

/// What a terrain's `<placement>` element asks of its grass. Responses of one list multiply.
struct GrassPlacementRules
{
    static constexpr F32 MIN_SIZE = 0.1f;

    /// Share of the grass placements that grow, where the terrain's grass maps place any
    PlacementResponses _density;
    /// How large a clump grows, between _sizeMin of its scale and all of it
    PlacementResponses _size;
    /// The share of its scale a clump keeps where its size responses answer nothing
    F32 _sizeMin = 0.5f;

    [[nodiscard]] bool operator==( const GrassPlacementRules& ) const = default;
};

/// Exclusion sources one terrain can list. Every source adds an image read to every placement.
constexpr U8 MAX_PLACEMENT_EXCLUSIONS = 4u;

/// An `<exclusion>` of a terrain's `<placement>`: an image beside the descriptor, laid over the terrain like its grass
/// maps. Where the strongest of the channels its mask selects reaches the threshold, nothing of the kinds it names
/// grows, whatever the painted maps and the rules say. A terrain blend map serves as well as an authored mask.
struct PlacementExclusion
{
    static constexpr F32 MIN_THRESHOLD = 1.f / 255.f;
    static constexpr F32 MAX_TRUNK_CLEARANCE = 16.f;

    string _file;
    /// Share of a channel's range, in (0, 1], from which the ground counts as excluded
    F32 _threshold = 0.5f;
    /// Metres a tree's trunk keeps from excluded ground. Its crown may hang over that ground.
    F32 _trunkClearance = 1.5f;
    /// RGBA bit mask: 1 = red, 2 = green, 4 = blue, 8 = alpha. Alpha counts only when asked for: an image without
    /// an alpha channel reads as opaque everywhere, which would exclude the whole terrain.
    U8 _channelMask = 7u;
    bool _trees = true;
    bool _grass = true;

    [[nodiscard]] bool operator==( const PlacementExclusion& ) const = default;
};
using PlacementExclusions = fixed_vector<PlacementExclusion, MAX_PLACEMENT_EXCLUSIONS, false>;

/// A terrain descriptor's `<placement>` element: rules that place vegetation by the terrain's environment fields.
/// A terrain without the element places vegetation as it did before rules existed and keeps its placement caches.
struct VegetationPlacementRules
{
    /// True when the terrain's density responses decide which grass placements grow. They then stand in for the fixed
    /// slope limit, which holds for as long as the terrain lists none.
    [[nodiscard]] bool thinsGrass() const noexcept { return _enabled && !_grass._density.empty(); }
    /// True when the terrain's size responses decide how large grass grows. They then stand in for the fixed shrink
    /// with slope, which holds for as long as the terrain lists none.
    [[nodiscard]] bool sizesGrass() const noexcept { return _enabled && !_grass._size.empty(); }
    /// True when placing grass reads the terrain's suitability maps
    [[nodiscard]] bool readsGrassSuitability() const noexcept { return thinsGrass() || sizesGrass(); }
    /// True for ground at or below the declared water level, in the terrain's own heights. Nothing grows there.
    [[nodiscard]] bool submerges( const F32 groundHeight ) const noexcept { return _enabled && _fields._hasWater && groundHeight <= _fields._waterLevel; }

    GrassPlacementRules _grass{};
    PlacementExclusions _exclusions{};
    TerrainFieldSettings _fields{};
    bool _enabled = false;

    [[nodiscard]] bool operator==( const VegetationPlacementRules& ) const = default;
};

/// Reads the `<placement>` child of a terrain descriptor's `<vegetation>` node:
///
///     <placement smoothing="12">
///         <water level="0" reach="40" rise="6"/>
///         <exclusion channelMask="7" threshold="0.5" trunkClearance="1.5" trees="true" grass="true">roads.png</exclusion>
///         <grass sizeMin="0.5">
///             <density field="slope" fullTo="24" zeroAbove="38"/>
///             <size field="slope" zeroBelow=".." fullFrom=".." fullTo="14" zeroAbove="38" weight="0.6"/>
///         </grass>
///     </placement>
///
/// smoothing, reach and rise are metres and level is a terrain height. Without `<water>` the terrain has no water.
/// Each `<exclusion>` names an image beside the descriptor, up to MAX_PLACEMENT_EXCLUSIONS of them. One without a
/// file, with a mask that selects no channel or that names neither trees nor grass is dropped.
/// A response names a field (height, slope, hollow, wetness or water) and the bounds of PlacementResponse. A side
/// with one bound makes a step at it. Values out of range are clamped, bounds out of order are pulled into order,
/// and a response naming no known field, giving no bound or past MAX_PLACEMENT_RESPONSES is dropped. Attributes and
/// children nothing reads, such as misspelt ones, are ignored, as is every `<placement>`, `<water>` or `<grass>`
/// after the first. Each of these is logged against source, so a typing mistake never changes the rules silently.
[[nodiscard]] VegetationPlacementRules ReadVegetationPlacementRules( const XML::Node& vegetationNode, std::string_view source );

/// Mixes into hash everything in the rules that decides where grass grows and how large. Call only for enabled rules.
[[nodiscard]] U64 HashGrassPlacementRules( const VegetationPlacementRules& rules, U64 hash ) noexcept;
/// Mixes into hash everything in the rules that decides where trees grow. Call only for enabled rules.
[[nodiscard]] U64 HashTreePlacementRules( const VegetationPlacementRules& rules, U64 hash ) noexcept;

/// A rule's suitability map: per texel of the terrain's fields, the product of every response's answer there
[[nodiscard]] ScalarField BuildSuitabilityMap( std::span<const PlacementResponse> responses, const TerrainFields& fields );

/// What the grass rules ask at every texel of a terrain's fields. A rule without responses asks for everything.
struct GrassSuitability
{
    ScalarField _density;
    ScalarField _size;
};
[[nodiscard]] GrassSuitability BuildGrassSuitability( const GrassPlacementRules& rules, const TerrainFields& fields );

} //namespace Divide

#endif //DVD_VEGETATION_PLACEMENT_RULES_H_
