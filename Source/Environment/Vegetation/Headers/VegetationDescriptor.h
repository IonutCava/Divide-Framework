/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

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

#ifndef DVD_VEGETATION_DESCRIPTOR_H_
#define DVD_VEGETATION_DESCRIPTOR_H_

#include "Core/Resources/Headers/ResourceCache.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "VegetationPlacementRules.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{

class Terrain;
class Vegetation;

/// Vectors the tree culling shader reads the meshes' ranges from, four meshes to a vector
constexpr size_t TREE_RANGE_VECTORS = ( MAX_VEGETATION_TREE_MESHES + 3u ) / 4u;
static_assert( MAX_VEGETATION_TREE_MESHES <= MAX_PLACEMENT_TREE_RULES, "Every tree mesh can have a placement rule" );
static_assert( MAX_GRASS_BILLBOARD_LAYERS <= MAX_PLACEMENT_GRASS_SLOT_RULES, "Every grass billboard and clutter card can have a placement rule" );

struct GrassMapLayer
{
    std::shared_ptr<ImageTools::ImageData> _image;
    U8 _channelMask = 15u;
};

/// An exclusion source of a terrain's placement rules with its image read, as placement samples it
struct PlacementExclusionMap
{
    std::shared_ptr<ImageTools::ImageData> _image;
    F32 _threshold = 0.5f;
    F32 _trunkClearance = 0.f;
    U8 _channelMask = 7u;
    U8 _source = 0u; ///< Which of the descriptor's exclusions it is. One whose image cannot be read leaves a gap.
    bool _trees = true;
    bool _grass = true;
};

/// A rock map of a terrain's placement rules with its image read
struct PlacementRockImage
{
    std::shared_ptr<ImageTools::ImageData> _image;
    U8 _channelMask = 7u;
    U8 _source = 0u; ///< Which of the descriptor's rock maps it is. One whose image cannot be read leaves a gap.
};

/// The images a terrain's placement rules name, read for the vegetation to place by
struct VegetationPlacementMaps
{
    vector<PlacementExclusionMap> _exclusions;
    /// Empty when no rule answers to rock
    vector<PlacementRockImage> _rocks;
    /// The forest mask, or null for a terrain without a forest or whose mask could not be read
    std::shared_ptr<ImageTools::ImageData> _forestMask;
};

struct GrassPlacementSample
{
    UColour4 _colour{ 0u, 0u, 0u, 0u };
    U8 _channelMask = 15u;
};

/// A clutter card as the vegetation places and draws it
struct GrassClutterCard
{
    /// Fraction of the grass placements the card takes, at the heart of its patches when it has a patch size
    F32 _share = 0.f;
    F32 _scale = 1.f;
    /// How much of the wind sway and the view lean the card follows, in [0, 1]
    F32 _bend = 1.f;
    /// The card's height as a multiple of what its scale gives it. Its width follows the scale alone.
    F32 _heightScale = 1.f;
    /// Size in metres of the patches the card gathers in. Zero spreads it evenly.
    F32 _patchSize = 0.f;
    /// The card's layer in the billboard texture arrays
    U8 _layer = 0u;
    bool _liesFlat = false; ///< The card lies on the ground, takes none of the placement's lean and does not move (decision 0054)
};

/// Cell hashes in [0, 1], smoothly interpolated, with one feature per unit of p. The hashes are integers, so the noise
/// stays put at large world coordinates. Each salt gives a field of its own. Cached placements hold the result: bump
/// GRASS_CACHE_VERSION when the noise changes.
[[nodiscard]] inline F32 VegetationValueNoise( const float2 p, const U32 salt ) noexcept
{
    const auto hashCell = [salt]( const I32 x, const I32 z ) noexcept
    {
        // Cells west and south of the origin wrap around on purpose: the hash only needs distinct bits per cell
        const U32 hx = (static_cast<U32>( x ) + salt * 7919u) * 1597334673u;
        const U32 hz = static_cast<U32>( z ) * 3812015801u;
        return to_F32( ((hx ^ hz) * 1597334673u) >> 8u ) / 16777215.f;
    };

    const F32 cellX = std::floor( p.x );
    const F32 cellZ = std::floor( p.y );
    const F32 fx = p.x - cellX;
    const F32 fz = p.y - cellZ;
    const F32 ux = fx * fx * (3.f - 2.f * fx);
    const F32 uz = fz * fz * (3.f - 2.f * fz);
    const I32 x = to_I32( cellX );
    const I32 z = to_I32( cellZ );
    return Lerp( Lerp( hashCell( x, z ), hashCell( x + 1, z ), ux ),
                 Lerp( hashCell( x, z + 1 ), hashCell( x + 1, z + 1 ), ux ),
                 uz );
}

/// How much of its share a clutter card keeps at a world position, in [0, 1]: one at the heart of a patch and zero
/// between patches, with one patch or gap per patchSize metres. Cards differ in where their patches fall. A patch
/// size of zero keeps the whole share everywhere.
[[nodiscard]] inline F32 GrassClutterPatchDensity( const float2 positionXZ, const F32 patchSize, const size_t cardIndex ) noexcept
{
    if ( patchSize <= 0.f )
    {
        return 1.f;
    }

    const F32 noise = VegetationValueNoise( positionXZ / patchSize, to_U32( cardIndex ) );
    // The upper part of the noise becomes patches, so most of the ground between them stays plain grass.
    // Cached placements hold the result: bump GRASS_CACHE_VERSION when these bounds change.
    constexpr F32 PATCH_EDGE = 0.6f;
    constexpr F32 PATCH_CORE = 0.85f;
    const F32 t = std::clamp( (noise - PATCH_EDGE) / (PATCH_CORE - PATCH_EDGE), 0.f, 1.f );
    return t * t * (3.f - 2.f * t);
}

/// The clutter card a placement goes to, or shares.size() when it stays grass. The cards take consecutive slices of
/// [0, 1) as wide as their shares and roll, a uniform draw from that range, picks the slice.
[[nodiscard]] inline size_t GrassClutterPick( const std::span<const F32> shares, const F32 roll ) noexcept
{
    F32 sliceEnd = 0.f;
    for ( size_t i = 0u; i < shares.size(); ++i )
    {
        sliceEnd += std::max( shares[i], 0.f );
        if ( roll < sliceEnd )
        {
            return i;
        }
    }
    return shares.size();
}

/// The billboard layer a grass clump draws. The clutter cards follow the grass billboards in the texture arrays, so a
/// terrain that names fewer grass billboards than a clump can roll keeps the clump on its last grass billboard.
[[nodiscard]] inline U8 GrassBillboardLayer( const U8 rolledLayer, const std::span<const GrassClutterCard> cards ) noexcept
{
    if ( cards.empty() || cards.front()._layer == 0u )
    {
        return rolledLayer;
    }
    return std::min( rolledLayer, to_U8( cards.front()._layer - 1u ) );
}

/// The sheen of every billboard layer, by its layer in the billboard texture arrays
using GrassLayerSheens = std::array<GrassLayerSheen, MAX_GRASS_BILLBOARD_LAYERS>;

/// True when any layer has a sheen. The grass shaders compile the sheen out otherwise.
[[nodiscard]] inline bool GrassSheenEnabled( const GrassLayerSheens& sheens ) noexcept
{
    return std::ranges::any_of( sheens, []( const GrassLayerSheen& sheen ) noexcept { return sheen._strength > 0.f; } );
}

/// The sheen of every billboard layer as grass.glsl reads it: x = strength, y = roughness, z = tint.
using GrassLayerSheenData = std::array<float4, MAX_GRASS_BILLBOARD_LAYERS>;
[[nodiscard]] inline GrassLayerSheenData BuildGrassLayerSheenData( const GrassLayerSheens& sheens ) noexcept
{
    GrassLayerSheenData data{};
    for ( size_t i = 0u; i < sheens.size(); ++i )
    {
        data[i].set( sheens[i]._strength, sheens[i]._roughness, sheens[i]._tint, 0.f );
    }
    return data;
}

/// How much of the wind sway and the view lean each billboard layer follows, four layers per vector with a layer at
/// [layer / 4][layer % 4]. Grass billboards follow all of it and each clutter card follows its own bend.
using GrassLayerBends = std::array<float4, GRASS_BILLBOARD_LAYER_VECTORS>;
[[nodiscard]] inline GrassLayerBends BuildGrassLayerBends( const std::span<const GrassClutterCard> cards ) noexcept
{
    GrassLayerBends bends{};
    for ( float4& layerBend : bends )
    {
        layerBend.set( 1.f );
    }
    for ( const GrassClutterCard& card : cards )
    {
        DIVIDE_ASSERT( card._layer < MAX_GRASS_BILLBOARD_LAYERS );
        bends[card._layer / 4u][card._layer % 4u] = card._bend;
    }
    return bends;
}

/// The height of each billboard layer's cards as a multiple of what the clump's scale gives them, packed like
/// GrassLayerBends. The clump's scale still sets the width, so a height scale below one draws lower, wider grass.
/// Grass billboards hold the first layers, with their height scales given by layer, and each clutter card brings its own.
using GrassLayerHeights = std::array<float4, GRASS_BILLBOARD_LAYER_VECTORS>;
[[nodiscard]] inline GrassLayerHeights BuildGrassLayerHeights( const float4& billboardHeightScales, const std::span<const GrassClutterCard> cards ) noexcept
{
    GrassLayerHeights heights{};
    for ( float4& layerHeight : heights )
    {
        layerHeight.set( 1.f );
    }
    heights[0] = billboardHeightScales;
    for ( const GrassClutterCard& card : cards )
    {
        DIVIDE_ASSERT( card._layer < MAX_GRASS_BILLBOARD_LAYERS );
        heights[card._layer / 4u][card._layer % 4u] = card._heightScale;
    }
    return heights;
}

/// The tallest any upright layer's cards stand as a multiple of their clump's scale, and never less than one: what the
/// grass's bounds must grow by to hold cards drawn taller than their scale. Layers in flatLayers lie down, so their
/// height scale is a length along the ground and does not count.
[[nodiscard]] inline F32 GrassLayerHeightReach( const GrassLayerHeights& heights, const U32 flatLayers = 0u ) noexcept
{
    F32 reach = 1.f;
    for ( U8 layer = 0u; layer < MAX_GRASS_BILLBOARD_LAYERS; ++layer )
    {
        if ( (flatLayers & (1u << layer)) == 0u )
        {
            reach = std::max( reach, heights[layer / 4u][layer % 4u] );
        }
    }
    return reach;
}

static_assert( MAX_GRASS_BILLBOARD_LAYERS <= 32u, "The flat layers are a 32-bit mask" );
/// The billboard layers whose clutter cards lie flat, one bit per layer. The grass shaders read it as GRASS_FLAT_LAYERS.
[[nodiscard]] inline U32 GrassFlatLayerMask( const std::span<const GrassClutterCard> cards ) noexcept
{
    U32 mask = 0u;
    for ( const GrassClutterCard& card : cards )
    {
        if ( card._liesFlat )
        {
            DIVIDE_ASSERT( card._layer < MAX_GRASS_BILLBOARD_LAYERS );
            mask |= 1u << card._layer;
        }
    }
    return mask;
}

/// How far the corners of the flat cards reach from their clump's root, as a multiple of the clump's scale, or zero when
/// no card lies flat. A flat card is centred on its root, so half its width is one and half its length is half its
/// height scale.
[[nodiscard]] inline F32 GrassFlatCardReach( const std::span<const GrassClutterCard> cards ) noexcept
{
    F32 reach = 0.f;
    for ( const GrassClutterCard& card : cards )
    {
        if ( card._liesFlat )
        {
            reach = std::max( reach, std::hypot( 1.f, 0.5f * card._heightScale ) );
        }
    }
    return reach;
}

struct GrassCameraPushSettings
{
    void saveToXML( const XML::Node& pt ) const;
    void loadFromXML( const XML::Node& pt );

    static constexpr F32 MIN_RADIUS = 0.05f;
    static constexpr F32 MIN_HEIGHT = 0.5f;
    static constexpr F32 MAX_BEND_ANGLE = 85.f;
    static constexpr F32 MIN_SPRING_FREQUENCY = 1.f;
    static constexpr F32 MAX_SPRING_FREQUENCY = 3.5f;
    static constexpr F32 MIN_SPRING_DAMPING = 0.15f;
    static constexpr F32 MAX_SPRING_DAMPING = 0.9f;

    /// Horizontal distance from the camera, in metres, at which grass still bends.
    F32 _radius = 1.75f;
    /// How far the blade tips lean over next to the camera, in degrees from upright.
    F32 _bendAngle = 70.0f;
    /// Camera height above the blade root, in metres, at which the bend fades to zero.
    F32 _height = 4.0f;
    /// Oscillations per second of a released blade.
    F32 _springFrequency = 2.0f;
    /// Damping ratio of a released blade. Low values wobble for longer.
    F32 _springDamping = 0.35f;
    bool _enabled = true;
};

/// How grass meets the ground. The foot of every card fades into the ground's colour, and where grass thins out with
/// distance the ground takes the grass's colour instead.
struct GrassGroundBlendSettings
{
    static constexpr F32 MIN_ROOT_HEIGHT = 0.01f;

    /// The colour the ground takes where grass grows but is too far away to be drawn, as the terrain's albedo maps store colour
    FColour3 _tintColour{ 0.13f, 0.21f, 0.04f };
    /// Share of a card's height, from its root, that fades into the ground
    F32 _rootHeight = 0.22f;
    /// How much of the ground's colour and roughness the root takes, 0 to 1
    F32 _rootStrength = 0.9f;
    /// How much the blades around a root shade it, 0 to 1
    F32 _rootOcclusion = 0.3f;
    F32 _footLift = 0.f; ///< How far a small clump's picture moves up its card, as a share of the depth it is buried, 0 to 1. At 1 the blades' uneven feet show.
    /// How much of the tint colour the ground takes at full coverage, 0 to 1
    F32 _tintStrength = 0.8f;
    /// The tint fades in between these fractions of the grass draw distance, and the roots' fade lets go over the same band
    F32 _tintStart = 0.35f;
    F32 _tintEnd = 0.95f;
};

/// Where grass clumps stand and how they differ from one another, per terrain. The defaults keep every clump on its
/// pattern point, at the scale of its billboard and upright on the ground. Config::Vegetation holds the bounds.
struct GrassPlacementSettings
{
    F32 _jitter = 0.f; ///< Furthest a clump moves from its pattern point along each ground axis, in metres
    F32 _patchSize = 8.f; ///< Size in metres of the patches of taller grass
    F32 _patchVariation = 0.f; ///< How much taller than its billboard's scale a patch grows, as a share of that scale
    F32 _clumpVariation = 0.f; ///< How much a clump differs from its patch, as a share of its scale
    F32 _leanDegrees = 0.f; ///< Furthest a clump leans off the ground's normal, in degrees, each in a direction of its own
    F32 _density = 1.f; ///< How many pattern points the grass gets for each one of the default pattern, over the same ground
    F32 _upright = 0.f; ///< How far blades on steep ground turn from the ground's normal towards straight up, in [0, 1]. Only drawing reads it, so it names no placement cache.
    F32 _tuft = 0.f; ///< How far clumps on steep ground draw together into narrow tufts that fan out from their feet, in [0, 1]. Only drawing reads it.
};

/// Reads the `<grassPlacement>` child of a terrain descriptor's `<vegetation>` node. Absent values keep their defaults
/// and values out of range are clamped and logged against source.
[[nodiscard]] GrassPlacementSettings ReadGrassPlacement( const XML::Node& vegetationNode, std::string_view source );

/// Reads the `placementSeed` attribute of a terrain descriptor's `<vegetation>` node: the whole number, up to
/// Config::Vegetation::MAX_PLACEMENT_SEED, that picks the terrain's layout of grass and trees. Zero when absent.
[[nodiscard]] U32 ReadVegetationPlacementSeed( const XML::Node& vegetationNode, std::string_view source );

/// Reads the `<groundBlend>` child of a terrain descriptor's `<vegetation>` node. Absent values keep their defaults and
/// values out of range are clamped and logged against source.
[[nodiscard]] GrassGroundBlendSettings ReadGrassGroundBlend( const XML::Node& vegetationNode, std::string_view source );

/// Reads the `<grassWind>` child of a terrain descriptor's `<vegetation>` node. Absent values keep their defaults and
/// values out of range are clamped and logged against source.
[[nodiscard]] GrassWindSettings ReadGrassWind( const XML::Node& vegetationNode, std::string_view source );
/// Reads the `<treeWind>` child of a terrain descriptor's `<vegetation>` node, like ReadGrassWind.
[[nodiscard]] TreeWindSettings ReadTreeWind( const XML::Node& vegetationNode, std::string_view source );
/// Reads the `ground` and `moss` attributes of a `<treeMeshN>` node. Values out of range are clamped and logged against source.
[[nodiscard]] TreeSurfaceSettings ReadTreeSurface( const XML::Node& treeMeshNode, std::string_view source );
/// Reads the `<treeMoss tile=".." surface="..">colour map</treeMoss>` child of a `<vegetation>` node
[[nodiscard]] TreeMossSettings ReadTreeMoss( const XML::Node& vegetationNode, std::string_view source );

/// The vegetation settings in a terrain node's saved XML. The terrain reads its XML before its vegetation exists,
/// so it keeps these until the vegetation is created.
[[nodiscard]] XML::Document VegetationSavedSettings( const XML::Node& nodeXML );

template<>
struct PropertyDescriptor<Vegetation>
{
    /// The terrain's placement rules. While they are off, vegetation is placed as it was before rules existed.
    VegetationPlacementRules placementRules{};
    fixed_vector<GrassMapLayer, MAX_GRASS_MAP_LAYERS, false> grassMaps;
    std::shared_ptr<ImageTools::ImageData> treeMap;
    vector<Str<256>> treeMeshes;
    vector<U8> treeMeshNumbers; ///< Per tree mesh, the number of its `<treeMeshN>`, counted from zero
    Str<256> name = "";
    string billboardTextureArray = "";
    string billboardNormalArray = ""; ///< Per-layer tangent-space normal maps for the billboard cards, or empty
    string billboardORMArray = ""; ///< Per-layer occlusion (R), roughness (G) and metalness (B) maps, or empty
    std::array<float3, MAX_VEGETATION_TREE_MESHES> treeRotations;
    std::array<float2, MAX_VEGETATION_TREE_MESHES> trunkDimensions{}; // radius and height at scale 1, zero for no collision
    std::array<F32, MAX_VEGETATION_TREE_MESHES> treeScales = create_array<MAX_VEGETATION_TREE_MESHES>( 1.f );
    std::array<F32, MAX_VEGETATION_TREE_MESHES> treeDensities = create_array<MAX_VEGETATION_TREE_MESHES>( 1.f );
    std::array<F32, MAX_VEGETATION_TREE_MESHES> treeDrawDistances{}; ///< Metres from the viewer past which a mesh is not drawn. Zero draws it as far as the scene draws trees.
    std::array<bool, MAX_VEGETATION_TREE_MESHES> treeSways = create_array<MAX_VEGETATION_TREE_MESHES>( true ); ///< False for a mesh the wind does not move. Undergrowth without wind is a solid, such as a rock: it has no crown to light.
    std::array<TreeSurfaceSettings, MAX_VEGETATION_TREE_MESHES> treeSurfaces{};
    TreeMossSettings treeMoss{};
    float4 grassScales = VECTOR4_UNIT; ///< Scale of the grass billboard each of the first billboard layers draws, by layer
    float4 grassLeans = VECTOR4_UNIT; ///< Share of the placement's lean each layer's grass billboard takes, in [0, 1], by layer
    float4 grassHeightScales = VECTOR4_UNIT; ///< Height of each layer's grass billboard cards as a multiple of what its scale gives them, by layer
    GrassLayerSheens grassSheen{};
    fixed_vector<GrassClutterCard, MAX_GRASS_CLUTTER_CARDS, false> grassClutter;
    GrassCameraPushSettings grassCameraPush{};
    GrassGroundBlendSettings grassGroundBlend{};
    GrassPlacementSettings grassPlacement{};
    GrassWindSettings grassWind{};
    TreeWindSettings treeWind{};
    Terrain* parentTerrain = nullptr;
    U32 chunkSize = 0u;
    U32 placementSeed = 0u; ///< Picks the layout of grass and trees. The same seed lays a terrain out the same way on every run.

    [[nodiscard]] bool hasTrunkCollision() const noexcept
    {
        return std::ranges::any_of( trunkDimensions, []( const float2 dimensions ) { return dimensions.x > 0.f; } );
    }
};

using VegetationDescriptor = PropertyDescriptor<Vegetation>;

/// Per channel, the strongest value across every sample whose mask selects that channel.
[[nodiscard]] inline UColour4 GrassPlacementColour( const std::span<const GrassPlacementSample> samples ) noexcept
{
    UColour4 colour{ 0u, 0u, 0u, 0u };
    for ( const GrassPlacementSample& sample : samples )
    {
        for ( U8 channel = 0u; channel < 4u; ++channel )
        {
            if ( (sample._channelMask & (1u << channel)) != 0u )
            {
                colour[channel] = std::max( colour[channel], sample._colour[channel] );
            }
        }
    }
    return colour;
}

/// True where placement grows grass: a channel that its layer's mask selects is set at all.
[[nodiscard]] inline bool GrassPlacementCovers( const std::span<const GrassPlacementSample> samples ) noexcept
{
    const UColour4 colour = GrassPlacementColour( samples );
    return (colour.r | colour.g | colour.b | colour.a) != 0u;
}

/// Where the grass maps place grass, for a terrain's coverage tint: per texel, the share of its placement samples that
/// grow grass, from 0 to 255. Row-major, size * size texels laid over the terrain like the grass maps.
[[nodiscard]] vector<U8> BakeGrassCoverage( std::span<const GrassMapLayer> grassMaps, U16 size );

template<>
inline size_t GetHash( const VegetationDescriptor& descriptor ) noexcept;

size_t GetHash( Terrain* terrain ) noexcept;

} //namespace Divide

#endif //DVD_VEGETATION_DESCRIPTOR_H_

#include "VegetationDescriptor.inl"
