/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_TERRAIN_DESCRIPTOR_H_
#define DVD_TERRAIN_DESCRIPTOR_H_

#include "Utility/Headers/XMLParser.h"
#include "Core/Resources/Headers/Resource.h"
#include "Environment/Terrain/Headers/GroundDecals.h"
#include "Environment/Vegetation/Headers/VegetationPlacementRules.h"
#include "Environment/Vegetation/Headers/VegetationSurface.h"
#include "Environment/Vegetation/Headers/VegetationWind.h"

namespace Divide {

class Terrain;

/// Every grass map adds a sample per placement candidate, so the number of layers is capped.
constexpr U8 MAX_GRASS_MAP_LAYERS = 8u;

struct GrassMapEntry
{
    string _file;
    /// RGBA bit mask: 1=red, 2=green, 4=blue, 8=alpha. Only the selected channels place grass.
    U8 _channelMask{ 15u };
};

/// Grass billboards a terrain descriptor can name. Placement mixes them by the dominant grass map channel.
constexpr U8 MAX_GRASS_BILLBOARDS = 4u;
/// Every clutter card adds a layer to each billboard texture array, so the number of cards is capped.
constexpr U8 MAX_GRASS_CLUTTER_CARDS = 8u;
/// Layers of a billboard texture array: the grass billboards first, then the clutter cards.
constexpr U8 MAX_GRASS_BILLBOARD_LAYERS = MAX_GRASS_BILLBOARDS + MAX_GRASS_CLUTTER_CARDS;
/// Vectors that hold one value per billboard layer, four layers to a vector
constexpr U8 GRASS_BILLBOARD_LAYER_VECTORS = (MAX_GRASS_BILLBOARD_LAYERS + 3u) / 4u;

/// A soft highlight a billboard layer adds where the sun grazes its blades. A layer has none until it sets a strength.
struct GrassLayerSheen
{
    static constexpr F32 MIN_ROUGHNESS = 0.3f;

    F32 _strength{ 0.f }; ///< Share of the grazing sunlight the sheen returns, in [0, 1]. Zero turns the sheen off.
    F32 _roughness{ 0.6f }; ///< Width of the highlight, in [MIN_ROUGHNESS, 1]. A rougher sheen reaches further from the grazing angles.
    F32 _tint{ 0.5f }; ///< How far the sheen takes the blade's own colour instead of the light's, in [0, 1]
};

/// A sparse card, such as flowers or weeds, that stands in for a share of the grass placements
struct GrassClutterEntry
{
    static constexpr F32 MIN_SCALE = 0.05f;
    static constexpr F32 MAX_SCALE = 4.f;
    static constexpr F32 MIN_PATCH_SIZE = 0.5f; ///< Unless zero

    string _albedo;
    string _normal;
    string _orm;
    GrassLayerSheen _sheen{};
    /// Fraction of the grass placements this card takes, in [0, 1]. Where cards meet and pass one together, later ones give way.
    F32 _share{ 0.f };
    F32 _scale{ 1.f };
    /// How much of the wind sway and the view lean the card follows, in [0, 1]. Stiff plants use less than grass.
    F32 _bend{ 1.f };
    F32 _heightScale{ 1.f }; ///< The card's height as a multiple of what its scale gives it. Its width follows the scale alone.
    /// Size in metres of the patches the card gathers in. Zero spreads it evenly.
    F32 _patchSize{ 0.f };
    bool _liesFlat{ false }; ///< The card lies on the ground instead of standing up: as wide as it stands, as long as it stands tall (decision 0054)
};

/// Large patches of drier, lusher, darker and lighter ground, which the grass on it follows. Off by default.
struct GroundVariationSettings
{
    using LayerShares = std::array<float4, Config::Terrain::MAX_BLEND_MAPS>;

    /// Per blend map, the share of the dry and lush colours each of its four channels' layers takes, in [0, 1]
    LayerShares _layerDryness = create_array<Config::Terrain::MAX_BLEND_MAPS>( float4{ 1.f, 1.f, 1.f, 1.f } );
    /// Per blend map, the share of the brightness changes each of its four channels' layers takes, in [0, 1]
    LayerShares _layerBrightness = create_array<Config::Terrain::MAX_BLEND_MAPS>( float4{ 1.f, 1.f, 1.f, 1.f } );
    F32 _patchSize{ 60.f }; ///< Size in metres of the largest patches
    F32 _dryness{ 0.f }; ///< How far patches turn towards dry or lush colours, in [0, 1]
    F32 _brightness{ 0.f }; ///< How much lighter or darker patches get, as a share of the ground's brightness, in [0, 1]

    /// The value of dvd_groundVariation (groundVariation.cmn)
    [[nodiscard]] float4 shaderValue() const noexcept { return float4{ 1.f / _patchSize, _dryness, _brightness, 0.f }; }
};

/// The average colour a ground material has on every terrain, whatever the average of its albedo map
struct GroundMaterialColour
{
    string _material;
    FColour3 _average{ 1.f, 1.f, 1.f }; ///< Linear, in [0, 1]
};

struct TerrainLayerRelief
{
    F32 _depth{ Config::Terrain::DEFAULT_RELIEF_DEPTH }; // Share of the base detail tile
    F32 _bottom{ 0.f };                                  // Heights at or below this reach the full depth
    F32 _top{ 1.f };                                     // Heights at or above this lie on the surface

    bool operator==( const TerrainLayerRelief& ) const = default;
};

/// Ground that replaces the painted layers where little sky light arrives, such as leaves and soil under trees. It appears
/// once something sets the terrain's sky openness (Terrain::skyOpenness).
struct TerrainCoverLayer
{
    std::array<float4, Config::Terrain::MAX_BLEND_MAPS> _layerShares = create_array<Config::Terrain::MAX_BLEND_MAPS>( float4{ 1.f, 1.f, 1.f, 1.f } ); ///< How much each blend map channel's layer gives way
    string _material; ///< No layer when empty
    TerrainLayerRelief _relief{};
    float2 _tileFactors{ 1.f, 1.f };
    float2 _openness{ 0.9f, 0.65f }; ///< Shares of the open sky's light at which the layer starts to show and has taken over
    float2 _variation{ 1.f, 1.f };   ///< Shares of the ground variation's dryness and brightness it takes
};

template<>
struct PropertyDescriptor<Terrain>
{
    using LayerDataEntry = std::array<float2, 4>;
    using LayerData = std::array<LayerDataEntry, Config::Terrain::MAX_BLEND_MAPS>;
    using LayerReliefs = std::array<std::array<TerrainLayerRelief, 4>, Config::Terrain::MAX_BLEND_MAPS>;
    using GrassMaps = fixed_vector<GrassMapEntry, MAX_GRASS_MAP_LAYERS, false>;
    using GrassClutter = fixed_vector<GrassClutterEntry, MAX_GRASS_CLUTTER_CARDS, false>;
    using GrassBillboardSheen = std::array<GrassLayerSheen, MAX_GRASS_BILLBOARDS>;

    hashMap<U64, string> _variables{};
    hashMap<U64, F32>    _variablesf{};
    GrassMaps            _grassMaps{};
    GrassClutter         _grassClutter{};
    vector<GroundMaterialColour> _materialColours{};
    /// The descriptor's `<placement>` element, or rules that are off without one
    VegetationPlacementRules _vegetationPlacement{};
    GroundDecalRules     _groundDecals{};
    GrassWindSettings    _grassWind{};
    TreeWindSettings     _treeWind{};
    std::array<TreeSurfaceSettings, MAX_VEGETATION_TREE_MESHES> _treeSurfaces{};
    TreeMossSettings     _treeMoss{};
    TerrainCoverLayer    _coverLayer{};
    LayerReliefs         _layerReliefs{};
    LayerData            _layerDataEntries{};
    GroundVariationSettings _groundVariation{};
    /// The sheen of grassBillboard1 to grassBillboard4, whether or not the descriptor names them
    GrassBillboardSheen  _grassSheen{};
    std::array<U8, 16>   _ringTileCount = {};
    string               _name;
    float2            _altitudeRange{0.f, 1.f};
    vec2<U16>            _dimensions{ U16_ONE, U16_ONE };
    F32                  _startWidth{0.25f};
    U32                  _revision{0u}; ///< Counts the editor's reloads, so a changed terrain can load next to the one it replaces
    U8                   _ringCount{4u};
    U8                   _textureLayers{1u};
    bool                 _active{false};
    bool                 _layerLookup{false}; // <alphaMaps layerLookup="true">, needed by Terrain::dominantLayer()
    bool                 _hasVegetation{false};
};

using TerrainDescriptor = PropertyDescriptor<Terrain>;

template<>
inline size_t GetHash( const TerrainDescriptor& descriptor ) noexcept;

void Init( TerrainDescriptor& descriptor, std::string_view name );

[[nodiscard]] bool LoadFromXML( TerrainDescriptor& descriptor, const XML::Node& pt, std::string_view name );
/// The resource of a terrain node, from the node's XML and its terrain folder. Empty if a terrain can't be made from them
[[nodiscard]] std::optional<ResourceDescriptor<Terrain>> TerrainResourceDescriptor( const XML::Node& pt, std::string_view nodeName, U32 revision );
/// Reads every `<grassMap channelMask="..">file</grassMap>` child of the `<vegetation>` node, in order. Needs 1 to MAX_GRASS_MAP_LAYERS entries.
[[nodiscard]] bool ParseGrassMaps( const XML::Node& vegetationNode, TerrainDescriptor::GrassMaps& mapsOut, std::string_view terrainDescriptorName );
/// Reads the `sheen`, `sheenRoughness` and `sheenTint` attributes of a grass billboard or clutter card. Missing ones keep
/// their defaults, so a layer without a `sheen` has none. Out-of-range tuning is clamped.
[[nodiscard]] GrassLayerSheen ReadGrassLayerSheen( const XML::Node& layerNode, std::string_view terrainDescriptorName );
/// Reads every `<grassClutter>` child of the `<vegetation>` node, in order. Out-of-range tuning is clamped, an unreadable
/// flat keeps the card upright, and shares may sum to more than one. Fails on a card without an image and on more than
/// MAX_GRASS_CLUTTER_CARDS cards.
[[nodiscard]] bool ParseGrassClutter( const XML::Node& vegetationNode, TerrainDescriptor::GrassClutter& clutterOut, std::string_view terrainDescriptorName );
              void SaveToXML( const TerrainDescriptor& descriptor, const XML::Node& pt);

/// The comma-separated texture lists of the grass billboards and, after them, the clutter cards
struct GrassBillboardLists
{
    string _albedo;
    string _normals; ///< Empty unless every billboard and card names a normal map, so its layers match the albedo list's
    string _orm; ///< Empty unless every billboard and card names a packed occlusion, roughness and metalness map
    std::array<GrassLayerSheen, MAX_GRASS_BILLBOARD_LAYERS> _sheen{}; ///< The sheen of each layer the lists hold
    /// Scale of the grass billboard each layer draws. The lists skip the billboards a descriptor leaves unnamed, so a
    /// layer's number is not its billboard's: every per-billboard setting is gathered by layer here. Layers past the
    /// last billboard repeat it, because that is the billboard a clump rolled past the end draws.
    float4 _scales{ 1.f };
    float4 _leans{ 1.f }; ///< Share of the placement's lean each layer's grass billboard takes, gathered like the scales
    float4 _heightScales{ 1.f }; ///< Height scale of each layer's grass billboard, gathered like the scales
    U8 _clutterFirstLayer{ 0u }; ///< Layer of the first clutter card: the number of grass billboards the descriptor names
    U8 _clutterCount{ 0u }; ///< How many clutter cards the lists hold: none when the descriptor names no grass billboard
};
/// Reads the `heightScale` attribute of a `<grassBillboardN>` or `<grassClutter>` node: its cards' height as a multiple of
/// what the clump's scale gives them. One when absent or unreadable, and clamped to Config::Vegetation's bounds.
[[nodiscard]] F32 ReadGrassHeightScale( const XML::Node& layerNode, std::string_view source );
/// Grass billboards always stand upright (decision 0054): warns that a `flat` attribute on one is ignored
void WarnIfGrassBillboardLiesFlat( const XML::Node& billboardNode, std::string_view terrainDescriptorName );
/// Reads a terrain descriptor's `<groundVariation>` element and the `dryness` and `brightness` shares of its `<tileFactor>`
/// elements.
/// Absent values keep their defaults and values out of range are clamped and logged against source.
[[nodiscard]] GroundVariationSettings ReadGroundVariation( const XML::Node& descTree, std::string_view source );
/// Reads the `<material>` elements of a `<groundColours>` element. Logs those without a name or a usable colour against source
/// and leaves them out.
[[nodiscard]] vector<GroundMaterialColour> ReadGroundMaterialColours( const XML::Node& groundColours, std::string_view source );
/// Logs once for a surface map that only some billboards or cards name
[[nodiscard]] GrassBillboardLists BuildGrassBillboardLists( const TerrainDescriptor& descriptor );
/// The number, counted from zero, of each `<treeMeshN>` that names a mesh
[[nodiscard]] vector<U8> TreeMeshNumbers( const TerrainDescriptor& descriptor );

void AddVariable( TerrainDescriptor& descriptor, std::string_view name, std::string_view value );
[[nodiscard]] string GetVariable( const TerrainDescriptor& descriptor, std::string_view name );

void AddVariableF( TerrainDescriptor& descriptor, std::string_view name, F32 value );
[[nodiscard]] F32    GetVariableF( const TerrainDescriptor& descriptor, std::string_view name );

[[nodiscard]] U32    MaxNodesPerStage( const TerrainDescriptor& descriptor ) noexcept;
[[nodiscard]] U8     TileRingCount( const TerrainDescriptor& descriptor, const U8 index ) noexcept;
[[nodiscard]] string BuildTerrainTileFactorArrayHeader( U8 layerCount );
/// GLSL: the depth, bottom and top of every channel in the first layerCount materials.
[[nodiscard]] string BuildTerrainLayerReliefLookup( const TerrainDescriptor::LayerReliefs& reliefs, U8 layerCount );
/// Reads the `<coverLayer>` element of `<alphaMaps>` and the `cover` shares of its `<tileFactor>` elements
[[nodiscard]] TerrainCoverLayer ReadTerrainCoverLayer( const XML::Node& alphaMaps, std::string_view descriptorPath );

/// Reads the relief attributes of a `<tileFactor>` element. Its depth is a share of the layer's own tile, so it follows the tile factors.
[[nodiscard]] TerrainLayerRelief ReadTerrainLayerRelief( const XML::Node& layerData, float2 tileFactors, std::string_view descriptorPath );

[[nodiscard]] vector<string> TerrainChannelMaterials( const TerrainDescriptor& descriptor ); // Four per blend map, empty without a material
/// The ground material of every texture array slice, each listed once
[[nodiscard]] vector<string> TerrainSliceMaterials( const TerrainDescriptor& descriptor );
/// GLSL: the slice of every blend map channel, and weights that hide the channels without a material
[[nodiscard]] string BuildTerrainChannelLookup( const TerrainDescriptor& descriptor );

/// Finite, ordered endpoints whose difference also fits in F32. Equal endpoints are flat terrain and stay valid.
[[nodiscard]] bool TerrainAltitudeRangeIsValid( float2 altitudeRange ) noexcept;

/// Defaults min/max only when the attribute is absent. Present but unconvertible values fail and log descriptorPath.
[[nodiscard]] bool ReadTerrainAltitudeRange( const XML::Node& descTree, float2& rangeOut, std::string_view descriptorPath );

}  // namespace Divide

#endif //DVD_TERRAIN_DESCRIPTOR_H_

#include "TerrainDescriptor.inl"
