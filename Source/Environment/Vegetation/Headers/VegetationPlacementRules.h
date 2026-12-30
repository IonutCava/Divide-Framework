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
    /// Share of forest, in [0, 1], from the terrain's forest mask
    FOREST,
    /// Metres to the forest's edge: positive inside the forest and negative outside it
    EDGE,
    /// Share of the ground under the crowns of the placed trees, in [0, 1]
    CANOPY,
    /// Share of the ground painted as rock, in [0, 1], from the terrain's rock maps
    ROCK,
    COUNT
};

/// A set of placement fields, one bit each
using PlacementFieldMask = U16;
static_assert( to_base( PlacementField::COUNT ) <= 16u,
               "Every placement field needs its own bit in PlacementFieldMask" );
[[nodiscard]] constexpr PlacementFieldMask PlacementFieldBit( const PlacementField field ) noexcept
{
    return to_U16( 1u << to_base( field ) );
}
/// The fields a terrain measures from its heights
inline constexpr PlacementFieldMask TERRAIN_PLACEMENT_FIELDS = PlacementFieldBit( PlacementField::HEIGHT ) |
                                                               PlacementFieldBit( PlacementField::SLOPE ) |
                                                               PlacementFieldBit( PlacementField::HOLLOW ) |
                                                               PlacementFieldBit( PlacementField::WETNESS ) |
                                                               PlacementFieldBit( PlacementField::WATER );
/// The fields a terrain's forest mask gives
inline constexpr PlacementFieldMask FOREST_PLACEMENT_FIELDS = PlacementFieldBit( PlacementField::FOREST ) |
                                                              PlacementFieldBit( PlacementField::EDGE );

/// The name a terrain descriptor gives a field, or an empty view for COUNT
[[nodiscard]] std::string_view PlacementFieldName( PlacementField field ) noexcept;
/// The field a terrain descriptor names, or COUNT for a name no field has
[[nodiscard]] PlacementField PlacementFieldFromName( std::string_view name ) noexcept;

/// The grids rules read, by PlacementField, all of one size. A field the terrain does not have stays null, and a
/// response to it answers one.
using PlacementFieldGrids = std::array<const ScalarField*, to_base( PlacementField::COUNT )>;
/// The grids of the fields a terrain measures from its heights. The fields must outlive the grids.
[[nodiscard]] PlacementFieldGrids TerrainFieldGrids( const TerrainFields& fields ) noexcept;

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

/// Rules for single grass billboards and clutter cards one terrain can list. Each adds a suitability map.
constexpr U8 MAX_PLACEMENT_GRASS_SLOT_RULES = 12u;

/// A `<grassRule>`: where one grass billboard or clutter card does well. A billboard's answer weighs how often
/// clumps draw it against the terrain's other billboards, and a clutter card's answer scales its share.
struct GrassSlotRule
{
    PlacementResponses _habitat;
    /// The billboard or card, counted from zero in the order the descriptor names them
    U8 _slot = 0u;
    /// True for a clutter card, false for a grass billboard
    bool _clutter = false;

    [[nodiscard]] bool operator==( const GrassSlotRule& ) const = default;
};
using GrassSlotRules = fixed_vector<GrassSlotRule, MAX_PLACEMENT_GRASS_SLOT_RULES, false>;

/// What a terrain's `<placement>` element asks of its grass. Responses of one list multiply.
struct GrassPlacementRules
{
    static constexpr F32 MIN_SIZE = 0.1f;

    GrassSlotRules _slots;
    /// Share of the grass placements that grow, where the terrain's grass maps place any
    PlacementResponses _density;
    PlacementResponses _blades; ///< Share of the grass billboards that grow, on top of _density. Clutter cards do not answer to it.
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

/// The `<forest>` of a terrain's `<placement>`: a painted mask of where forest is wanted, an image beside the
/// descriptor laid over the terrain like its grass maps. The mask is a hint. The forest's edge is softened over
/// _blur metres, wanders about the painted one and opens into clearings, and trees thin out across it.
struct ForestSettings
{
    static constexpr F32 MAX_BLUR = 128.f;
    static constexpr F32 MAX_WOBBLE = 64.f;
    static constexpr F32 MAX_HABITAT_PUSH = 64.f;
    static constexpr F32 MIN_FEATURE_SIZE = 4.f;
    static constexpr F32 MAX_FEATURE_SIZE = 4096.f;

    string _file;
    /// Metres either side of the painted edge over which the forest fades
    F32 _blur = 12.f;
    /// Metres the edge wanders from the painted one. It never moves past the fade, so paint far from an edge holds.
    F32 _wobble = 0.f;
    /// Metres from one bend of the wandering edge to the next
    F32 _wobbleSize = 60.f;
    /// Share of the forest, in [0, 1], that opens at the heart of a clearing
    F32 _clearings = 0.f;
    /// Metres from one clearing or stretch of closed forest to the next
    F32 _clearingSize = 140.f;
    /// Metres the edge moves out where some tree mesh thrives and in where none can live. Like the wobble, and
    /// together with it, it never moves the edge past the fade.
    F32 _habitatPush = 0.f;
    /// RGBA bit mask of the channels that paint forest, read like an exclusion's
    U8 _channelMask = 7u;
    /// True when the descriptor names a mask
    bool _enabled = false;

    [[nodiscard]] bool operator==( const ForestSettings& ) const = default;
};

/// Rock maps one terrain can list
constexpr U8 MAX_PLACEMENT_ROCK_MAPS = 4u;

/// A `<rock>` of a terrain's `<placement>`: an image beside the descriptor, laid over the terrain like its grass maps,
/// some of whose channels paint bare ground. The channels its mask selects add up, as a terrain blend map's do, and so
/// do a terrain's rock maps. Unlike an exclusion, rock keeps nothing off the ground: rules answer to how much there is.
struct PlacementRockMap
{
    string _file;
    /// RGBA bit mask of the channels that paint rock, read like an exclusion's
    U8 _channelMask = 7u;

    [[nodiscard]] bool operator==( const PlacementRockMap& ) const = default;
};
using PlacementRockMaps = fixed_vector<PlacementRockMap, MAX_PLACEMENT_ROCK_MAPS, false>;

/// Tree mesh rules one terrain can list
constexpr U8 MAX_PLACEMENT_TREE_RULES = 32u;

/// What a tree mesh is to its terrain. Each layer stands on a lattice of its own. See Docs/Decisions/0040.
enum class TreeLayer : U8
{
    /// The forest: it reads the painted tree map and the forest's share, and its crowns shade the ground
    TREES = 0u,
    /// Whatever lies or grows between the trees: saplings, bushes, rocks and fallen wood. Its habitat alone decides
    /// where it stands, and it keeps clear of the trunks.
    UNDERGROWTH,
    COUNT
};

/// A `<treeRule>`: where one tree mesh does well, how large it grows there and how much room it needs. Responses of
/// one list multiply. No response can name the canopy, which the placed trees make.
struct TreePlacementRule
{
    static constexpr F32 MAX_CROWN_RADIUS = 32.f;
    static constexpr F32 MIN_SIZE = 0.1f;
    static constexpr F32 MIN_CLUMP_SIZE = 4.f;
    static constexpr F32 MAX_CLUMP_SIZE = 4096.f;
    static constexpr F32 MAX_SINK = 8.f;
    static constexpr F32 MAX_WATER_DEPTH = 8.f;

    /// Where the mesh grows. Until a rule lists one, the fixed slope limit decides.
    PlacementResponses _habitat;
    /// How large a tree grows, from _sizeMin to _sizeMax. Until a rule lists one, the painted tree map decides.
    /// Undergrowth draws any size between the two, and its responses only cap it.
    PlacementResponses _size;
    /// Radius in metres of the crown of a tree at its mesh's scale. A smaller tree's crown shrinks with it. At zero the
    /// mesh has no crown: its trees shade nothing and are spaced by their neighbours' crowns and the least distance
    /// between trunks alone. Undergrowth has a footprint instead: it spaces its layer in the same way and shades nothing.
    F32 _crownRadius = 0.f;
    /// The bounds of a tree's size, as multiples of its mesh's scale
    F32 _sizeMin = 0.75f;
    F32 _sizeMax = Config::Vegetation::TREE_MAX_SIZE;
    /// How strongly the mesh gathers in stands of its own, in [0, 1]: at zero it mixes evenly with the others
    F32 _clump = 0.f;
    /// Metres from one stand of the mesh to the next
    F32 _clumpSize = 60.f;
    /// How far undergrowth turns from upright towards the ground's normal, in [0, 1]
    F32 _align = 0.f;
    /// Metres undergrowth at its mesh's scale sinks into the ground. A smaller one sinks less.
    F32 _sink = 0.f;
    F32 _waterDepth = 0.f; ///< Metres of water undergrowth can stand in. At zero it keeps to dry ground.
    /// The tree mesh, counted from zero in the order the descriptor's slots name them
    U8 _mesh = 0u;
    TreeLayer _layer = TreeLayer::TREES;

    [[nodiscard]] bool operator==( const TreePlacementRule& ) const = default;
};
using TreePlacementRules = fixed_vector<TreePlacementRule, MAX_PLACEMENT_TREE_RULES, false>;

/// The `<trees>` or `<undergrowth>` of a terrain's `<placement>`: how close that layer can stand
struct TreeLayoutSettings
{
    static constexpr F32 MIN_CELL_SIZE = 1.f;
    static constexpr F32 MAX_CELL_SIZE = 64.f;
    static constexpr F32 MAX_SPACING = 2.f;

    /// Metres along each side of a cell of the tree lattice. Each cell offers one tree.
    F32 _cellSize = 6.f;
    /// The distance two trees keep, as a share of the sum of their crown radii: at one their crowns only touch
    F32 _spacing = 0.6f;
    F32 _leastDistance = Config::Vegetation::TREE_MIN_TRUNK_SPACING; ///< Metres two plants always keep

    [[nodiscard]] bool operator==( const TreeLayoutSettings& ) const = default;
};

/// A terrain descriptor's `<placement>` element: rules that place vegetation by the terrain's environment fields.
/// A terrain without the element places vegetation as it did before rules existed and keeps its placement caches.
struct VegetationPlacementRules
{
    /// True when the terrain's density responses decide which grass placements grow. They then stand in for the fixed
    /// slope limit, which holds for as long as the terrain lists none.
    [[nodiscard]] bool thinsGrass() const noexcept { return _enabled && !_grass._density.empty(); }
    /// True when the terrain thins its grass billboards apart from its clutter cards
    [[nodiscard]] bool thinsBlades() const noexcept { return _enabled && !_grass._blades.empty(); }
    /// True when the terrain's size responses decide how large grass grows. They then stand in for the fixed shrink
    /// with slope, which holds for as long as the terrain lists none.
    [[nodiscard]] bool sizesGrass() const noexcept { return _enabled && !_grass._size.empty(); }
    /// True when rules weigh the terrain's grass billboards or clutter cards against each other
    [[nodiscard]] bool weighsGrassSlots() const noexcept { return _enabled && !_grass._slots.empty(); }
    /// True when placing grass reads the terrain's suitability maps
    [[nodiscard]] bool readsGrassSuitability() const noexcept { return thinsGrass() || thinsBlades() || sizesGrass() || weighsGrassSlots(); }
    /// True when the terrain's forest mask decides which trees grow
    [[nodiscard]] bool thinsTrees() const noexcept { return _enabled && _forest._enabled; }
    /// True for ground at or below the declared water level, in the terrain's own heights. Nothing grows there.
    [[nodiscard]] bool submerges( const F32 groundHeight ) const noexcept { return waterDepth( groundHeight ) >= 0.f; }
    /// Metres of declared water over ground of this height: below zero on dry ground and on a terrain without water
    [[nodiscard]] F32 waterDepth( const F32 groundHeight ) const noexcept { return _enabled && _fields._hasWater ? _fields._waterLevel - groundHeight : F32_LOWEST; }
    /// The fields the grass rules' responses name
    [[nodiscard]] PlacementFieldMask grassFields() const noexcept;
    /// The fields the tree rules' responses name
    [[nodiscard]] PlacementFieldMask treeFields() const noexcept;
    /// True when a rule answers to the terrain's painted rock
    [[nodiscard]] bool readsRock() const noexcept;
    /// True when the tree rules decide what the grass rules read: the canopy, or a forest whose edge they move
    [[nodiscard]] bool grassFollowsTrees() const noexcept;
    /// True when a rule gives a tree mesh to the undergrowth
    [[nodiscard]] bool growsUndergrowth() const noexcept;
    /// The same rules without the undergrowth's, which decides nothing about the trees or the grass
    [[nodiscard]] VegetationPlacementRules withoutUndergrowth() const;
    /// The layer the rules give a tree mesh, counted from zero. A mesh without a rule is a tree.
    [[nodiscard]] TreeLayer layer( U32 mesh ) const noexcept;
    /// Metres the mesh sinks into the ground at its scale
    [[nodiscard]] F32 sink( U32 mesh ) const noexcept;
    /// The crown radius the rules give a tree mesh, counted from zero, or zero for undergrowth and a mesh without one
    [[nodiscard]] F32 crownRadius( U32 mesh ) const noexcept;

    GrassPlacementRules _grass{};
    PlacementExclusions _exclusions{};
    PlacementRockMaps _rocks{};
    ForestSettings _forest{};
    TerrainFieldSettings _fields{};
    TreePlacementRules _trees{};
    TreeLayoutSettings _treeLayout{};
    TreeLayoutSettings _undergrowthLayout{ ._cellSize = 4.f,
                                           ._spacing = 1.f,
                                           ._leastDistance = Config::Vegetation::UNDERGROWTH_MIN_SPACING };
    bool _enabled = false;

    [[nodiscard]] bool operator==( const VegetationPlacementRules& ) const = default;
};

/// Reads the `<placement>` child of a terrain descriptor's `<vegetation>` node:
///
///     <placement smoothing="12">
///         <water level="0" reach="40" rise="6"/>
///         <exclusion channelMask="7" threshold="0.5" trunkClearance="1.5" trees="true" grass="true">roads.png</exclusion>
///         <rock channelMask="4">blend.png</rock>
///         <forest channelMask="7" blur="12" wobble="8" wobbleSize="60" clearings="0.3" clearingSize="140" habitatPush="6">forest.png</forest>
///         <trees cellSize="6" spacing="0.6"/>
///         <undergrowth cellSize="4" spacing="1"/>
///         <treeRule mesh="1" crownRadius="6" clump="0.8" clumpSize="60" sizeMin="0.6" sizeMax="1.1">
///             <habitat field="slope" fullTo="14" zeroAbove="30"/>
///             <size field="edge" zeroBelow="-4" fullFrom="14"/>
///         </treeRule>
///         <treeRule mesh="2" layer="undergrowth" crownRadius="1" align="0.8" sink="0.2" waterDepth="0.3">
///             <habitat field="rock" zeroBelow="0.1" fullFrom="0.5"/>
///         </treeRule>
///         <grass sizeMin="0.5">
///             <density field="slope" fullTo="24" zeroAbove="38"/>
///             <density field="rock" fullTo="0.3" zeroAbove="0.8"/>
///             <blades field="canopy" fullTo="0.2" zeroAbove="0.8"/>
///             <size field="slope" zeroBelow=".." fullFrom=".." fullTo="14" zeroAbove="38" weight="0.6"/>
///         </grass>
///         <grassRule billboard="2"><habitat field="canopy" fullTo="0.2" zeroAbove="0.6"/></grassRule>
///         <grassRule clutter="5"><habitat field="canopy" zeroBelow="0.2" fullFrom="0.6"/></grassRule>
///     </placement>
///
/// smoothing, reach and rise are metres and level is a terrain height. Without `<water>` the terrain has no water.
/// Each `<exclusion>` names an image beside the descriptor, up to MAX_PLACEMENT_EXCLUSIONS of them. One without a
/// file, with a mask that selects no channel or that names neither trees nor grass is dropped. Each `<rock>` names an
/// image whose channels paint rock, up to MAX_PLACEMENT_ROCK_MAPS of them, and `<forest>` names the forest mask. Either
/// is dropped without a file or with such a mask. A `<treeRule>` names the Nth tree mesh the
/// descriptor names and a `<grassRule>` its Nth grass billboard or clutter card, all counted from one. A layer is
/// trees, the default, or undergrowth, the only one that reads align, sink and waterDepth. A rule
/// for no slot, for a slot that already has one, or a `<grassRule>` left without a response is dropped.
/// A response names a field (height, slope, hollow, wetness, water, forest, edge, canopy or rock) and the bounds of
/// PlacementResponse. forest and edge need a `<forest>`, rock a `<rock>` and canopy a `<treeRule>` of a tree with a crown radius:
/// a response to a field the terrain does not have is dropped, as is one from a tree, which cannot answer to canopy.
/// A side with one bound makes a step at it. Values out of range are clamped, bounds out of order are pulled into order, and a
/// response naming no known field, giving no bound or past MAX_PLACEMENT_RESPONSES is dropped. Attributes and
/// children nothing reads, such as misspelt ones, are ignored, as is every `<placement>`, `<water>`, `<forest>`,
/// `<trees>`, `<undergrowth>` or `<grass>` after the first. Each of these is logged against source, so a typing mistake never changes
/// the rules silently.
[[nodiscard]] VegetationPlacementRules ReadVegetationPlacementRules( const XML::Node& vegetationNode, std::string_view source );

/// Warns about every rule that names a tree mesh, grass billboard or clutter card past the counts the terrain has.
/// Such a rule does nothing.
void WarnAboutUnusedPlacementRules( const VegetationPlacementRules& rules, size_t treeMeshCount, size_t billboardCount, size_t clutterCount, std::string_view source );

/// Mixes into hash everything in the rules that decides where grass grows, how large and as what. Call only for
/// enabled rules. Where grassFollowsTrees(), they mix in the tree rules as well: the caller adds the trees' own identity.
[[nodiscard]] U64 HashGrassPlacementRules( const VegetationPlacementRules& rules, U64 hash ) noexcept;
/// Mixes into hash everything in the rules that decides where trees grow. Call only for enabled rules.
[[nodiscard]] U64 HashTreePlacementRules( const VegetationPlacementRules& rules, U64 hash ) noexcept;

/// Where a terrain's forest grows
struct ForestFields
{
    /// PlacementField::FOREST
    ScalarField _forest;
    /// PlacementField::EDGE
    ScalarField _edge;
};
/// Grows the forest a painted mask asks for. mask holds the painted share of forest, in [0, 1], at every texel of the
/// terrain's fields, with texels texelSize metres apart. habitat, of the same size, holds how well the best tree mesh
/// does at each texel for the settings' habitat push to read. Without one, or with an empty one, nothing pushes the
/// edge. The forest is all there where the paint is solid further than the settings' blur from its edge and absent
/// that far outside it, whatever the wobble and the push.
[[nodiscard]] ForestFields BuildForestFields( const ScalarField& mask, float2 texelSize, const ForestSettings& settings, const ScalarField* habitat = nullptr );

/// The crown of a placed tree, seen from above: its centre in metres from the terrain's first corner and its radius
struct TreeCrown
{
    float2 _position;
    F32 _radius = 0.f;
};
/// The share of each field texel under tree crowns: PlacementField::CANOPY. A crown covers fully out to two thirds of
/// its radius and thins to nothing at its rim. Crowns do not add up, so the order of the trees makes no difference.
[[nodiscard]] ScalarField BuildCanopyField( U16 width, U16 height, float2 texelSize, std::span<const TreeCrown> crowns );

/// A rule's suitability map: per texel of the fields' grids, width by height of them, the product of every
/// response's answer there
[[nodiscard]] ScalarField BuildSuitabilityMap( std::span<const PlacementResponse> responses, const PlacementFieldGrids& grids, U16 width, U16 height );

/// The rules of a terrain's tree meshes, one for each of meshCount and in mesh order. A mesh without a rule gets a
/// default one, and a mesh without a habitat the fixed slope limit as its only response.
[[nodiscard]] TreePlacementRules TreeRulesByMesh( const VegetationPlacementRules& rules, size_t meshCount );

/// What one tree mesh's rule asks at every texel of a terrain's fields
struct TreeMeshSuitability
{
    ScalarField _habitat;
    ScalarField _size;
};
/// One entry for each tree mesh, in mesh order
using TreeSuitability = vector<TreeMeshSuitability>;
[[nodiscard]] TreeSuitability BuildTreeSuitability( const TreePlacementRules& rulesByMesh, const PlacementFieldGrids& grids, U16 width, U16 height );
/// How well the best of the meshes with a density above zero does at every texel: what pushes a forest's edge.
/// Responses to a field grids does not have, as the forest's are before it is grown, answer one. Empty when no mesh
/// has a density above zero, because then no habitat speaks for or against the forest.
[[nodiscard]] ScalarField BuildBestHabitat( const TreePlacementRules& rulesByMesh, std::span<const F32> densities, const PlacementFieldGrids& grids, U16 width, U16 height );

/// What a terrain's rules read while its vegetation is placed, apart from the canopy
struct VegetationPlacementFields
{
    [[nodiscard]] PlacementFieldGrids grids() const noexcept;

    TreePlacementRules _treeRules;
    TerrainFields _terrain;
    /// PlacementField::ROCK. Empty on a terrain whose rules do not read it, and zero where no map paints rock
    ScalarField _rock;
    /// Empty on a terrain without a forest
    ForestFields _forest;
    TreeSuitability _trees;
};

/// The suitability map of one grass billboard or clutter card
struct GrassSlotSuitability
{
    ScalarField _map;
    U8 _slot = 0u;
    bool _clutter = false;
};

/// What the grass rules ask at every texel of a terrain's fields. A rule without responses asks for everything.
struct GrassSuitability
{
    ScalarField _density;
    ScalarField _blades;
    ScalarField _size;
    /// One map for each billboard and card with a rule
    vector<GrassSlotSuitability> _slots;
};
[[nodiscard]] GrassSuitability BuildGrassSuitability( const GrassPlacementRules& rules, const PlacementFieldGrids& grids, U16 width, U16 height );

} //namespace Divide

#endif //DVD_VEGETATION_PLACEMENT_RULES_H_
