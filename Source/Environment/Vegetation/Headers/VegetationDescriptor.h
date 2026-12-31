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
#include "Utility/Headers/Localization.h"

namespace Divide
{

class Terrain;
class Vegetation;

constexpr size_t MAX_VEGETATION_TREE_MESHES = 4u;

struct GrassMapLayer
{
    std::shared_ptr<ImageTools::ImageData> _image;
    U8 _channelMask = 15u;
};

struct GrassPlacementSample
{
    UColour4 _colour{ 0u, 0u, 0u, 0u };
    U8 _channelMask = 15u;
};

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

/// The vegetation settings in a terrain node's saved XML. The terrain reads its XML before its vegetation exists,
/// so it keeps these until the vegetation is created.
[[nodiscard]] XML::Document VegetationSavedSettings( const XML::Node& nodeXML );

template<>
struct PropertyDescriptor<Vegetation>
{
    fixed_vector<GrassMapLayer, MAX_GRASS_MAP_LAYERS, false> grassMaps;
    std::shared_ptr<ImageTools::ImageData> treeMap;
    vector<Str<256>> treeMeshes;
    Str<256> name = "";
    string billboardTextureArray = "";
    string billboardNormalArray = ""; ///< Per-layer tangent-space normal maps for the billboard cards, or empty
    string billboardORMArray = ""; ///< Per-layer occlusion (R), roughness (G) and metalness (B) maps, or empty
    std::array<float3, MAX_VEGETATION_TREE_MESHES> treeRotations;
    float4 grassScales = VECTOR4_UNIT;
    GrassCameraPushSettings grassCameraPush{};
    float4 treeScales = VECTOR4_UNIT;
    float4 treeDensities = VECTOR4_UNIT;
    std::array<float2, MAX_VEGETATION_TREE_MESHES> trunkDimensions{}; // radius and height at scale 1, zero for no collision
    [[nodiscard]] bool hasTrunkCollision() const noexcept
    {
        return std::ranges::any_of( trunkDimensions, []( const float2 dimensions ) { return dimensions.x > 0.f; } );
    }
    Terrain* parentTerrain = nullptr;
    U32 chunkSize = 0u;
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

template<>
inline size_t GetHash( const VegetationDescriptor& descriptor ) noexcept;

size_t GetHash( Terrain* terrain ) noexcept;

} //namespace Divide

#endif //DVD_VEGETATION_DESCRIPTOR_H_

#include "VegetationDescriptor.inl"
