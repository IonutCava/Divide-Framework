/*
   Copyright (c) 2018 DIVIDE-Studio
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
#ifndef DVD_TERRAIN_H_
#define DVD_TERRAIN_H_

#include "TileRing.h"
#include "TerrainDescriptor.h"
#include "TerrainFields.h"
#include "Geometry/Shapes/Headers/Object3D.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Environment/Terrain/Quadtree/Headers/Quadtree.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"

#include <iosfwd>

namespace Divide {

template <typename T>
T TER_COORD(T x, T y, T width) noexcept {
    return x + width * y;
}

class Texture;
class Vegetation;
class VegetationCensus;
class VertexBuffer;
class TerrainChunk;
class ShaderProgram;

FWD_DECLARE_MANAGED_CLASS(Quad3D);
FWD_DECLARE_MANAGED_CLASS(GPUBuffer);

namespace Attorney
{
    class TerrainChunk;
}

struct TessellationParams
{
    // EditorComponentField::_name is Str<32>; keep these under 32 characters.
    static constexpr std::string_view TESSELLATED_TRIANGLE_WIDTH_FIELD = "Tessellated Triangle Width";

    PROPERTY_RW(float2, WorldScale);
    PROPERTY_RW(float2, SnapGridSize);
    PROPERTY_R( F32, fineRingRadius, 0.f );
    PROPERTY_RW(U32, tessellatedTriangleWidth, 32u);

    static constexpr U8 VTX_PER_TILE_EDGE = 9; // overlap => -2
    static constexpr U8 PATCHES_PER_TILE_EDGE = VTX_PER_TILE_EDGE - 1;
    static constexpr U16 QUAD_LIST_INDEX_COUNT = (VTX_PER_TILE_EDGE - 1) * (VTX_PER_TILE_EDGE - 1) * 4;

    void fromDescriptor(const TerrainDescriptor& descriptor) noexcept;
};

/// Display and shadow passes tessellate the terrain from the displayed camera's eye, so shadow casters match the visible surface.
/// Other stages tessellate from their own camera.
[[nodiscard]] constexpr bool TerrainTessFromPlayerEye( const RenderStage stage ) noexcept
{
    return stage == RenderStage::DISPLAY || stage == RenderStage::SHADOW;
}

/// Name of the cached height vertices for a terrain. Must be unique per descriptor: projects may reuse the same raw filename
/// (e.g. "heightfield.raw") with different content, dimensions or altitude range.
[[nodiscard]] std::string TerrainHeightCacheName( std::string_view descriptorPath,
                                                  std::string_view heightfieldFile,
                                                  vec2<U16> dimensions,
                                                  float2 altitudeRange, U64 rawHash, bool flipHeight );
/// True for the cache names of one terrain folder, whatever its heights and altitude range
[[nodiscard]] bool SameTerrainHeightSource( std::string_view cacheName, std::string_view otherCacheName ) noexcept;

/// Where a coordinate in [0, 1] across the terrain falls between two neighbouring height samples of one axis
struct TerrainHeightSample
{
    /// The first of the two samples
    U32 _first = 0u;
    /// The second sample's share of the height, in [0, 1]
    F32 _blend = 0.f;
};
/// The samples the drawn surface blends at a coordinate. The shaders read the heights as a texture, whose samples lie at
/// the centres of its texels, so sample i lies at (i + 0.5) / sampleCount. Past the outer centres this holds the edge's
/// height, while the drawn surface falls towards the sampler's border, the lowest altitude.
[[nodiscard]] TerrainHeightSample TerrainHeightSampleAt( F32 coordinate, U32 sampleCount ) noexcept;

/// Source RAW sample for decoded-grid vertex (width, height). Reads the true edge; flipHeight maps rows without clamping.
[[nodiscard]] U32 TerrainDecodedRawSampleIndex( U32 width, U32 height, U32 terrainWidth, U32 terrainHeight, bool flipHeight ) noexcept;

/// Rows and columns this close to the edge of the decoded grid take their normal and tangent from the nearest computed one
constexpr U32 TERRAIN_NORMAL_SAMPLE_REACH = 2u;

/// Computes the normal and tangent of every vertex in the decoded-grid rows [firstRow, lastRow) from the vertices
/// TERRAIN_NORMAL_SAMPLE_REACH away. Rows and columns within that reach of the edge keep their values. Any row range
/// is valid, so a parallel loop can hand each partition its own rows.
void TerrainComputeNormalRows( std::span<VertexBuffer::Vertex> vertices, U32 terrainWidth, U32 terrainHeight, U32 firstRow, U32 lastRow ) noexcept;

/// Bytes read from a heightfield RAW and whether the file matched the expected size exactly.
/// Oversized files keep the leading expectedBytes and short files are zero-filled to expectedBytes for CPU consumers;
/// only exact-size files feed Jolt.
struct TerrainRawSampleLoad
{
    vector<U8> _bytes;
    bool _exactSize = false;
    bool _truncated = false;
};
[[nodiscard]] TerrainRawSampleLoad ReadTerrainRawSamples( std::istream& stream, I64 expectedBytes );

/// Result of one loader attempt to refresh collision height samples from a RAW file.
/// Always replaces the previous validity: a missing or failed open clears collision data.
struct TerrainCollisionRawUpdate
{
    vector<U8> _bytes;
    bool _collisionHeightDataValid = false;
    bool _hadTrailingBytes = false;
    bool _truncated = false;
};
/// Pass a successfully opened stream, or nullptr when the RAW file could not be opened.
[[nodiscard]] TerrainCollisionRawUpdate LoadTerrainCollisionRaw( std::istream* openedStream, I64 expectedBytes );

/// Regular-grid heightfield triangles (two per cell, row-major). Fewer than 2 vertices on either axis yields an empty list.
/// Grids above Config::Terrain::PARALLEL_TRIANGLE_VERTEX_THRESHOLD are generated in row partitions on 'pool' when it has at least
/// two running workers; the output is identical to the serial path. The calling thread must not hold locks that task work needs.
[[nodiscard]] vector<uint3> GenerateTerrainTriangles( U16 width, U16 height, TaskPool* pool );

/// The mean of tightly packed RGBA8 texels in linear light. The colours are stored as sRGB, the roughness in alpha is linear.
[[nodiscard]] FColour4 TerrainLayerAverage( std::span<const U8> rgba8 ) noexcept;

/// What an albedo map of this average is multiplied with to average wanted instead, up to Config::Terrain::MAX_GROUND_COLOUR_SCALE
[[nodiscard]] FColour3 GroundColourScale( const FColour3& average, const FColour3& wanted ) noexcept;

/// One texel of a terrain's ground colour map: the average of every splat layer, weighted by its blend map channel the way
/// terrainSplatting.frag weights the layers. blendWeights holds one colour per blend map; layerAverages holds the layers in
/// blend map channel order, four per blend map. Layers without an average count as black and no weight at all gives black.
/// The averages are linear, the texel is sRGB with linear roughness in alpha.
[[nodiscard]] UColour4 TerrainGroundColourTexel( std::span<const FColour4> blendWeights, std::span<const FColour4> layerAverages ) noexcept;

/// For textures that hold one value per texel across a terrain
[[nodiscard]] SamplerDescriptor TerrainFieldSampler() noexcept;

/// A colour the ground takes where a mask has coverage, fading in with distance from the viewer. The owner of the mask
/// decides what it stands for.
struct TerrainCoverageTint
{
    /// Coverage per texel from 0 to 255, row-major and laid over the terrain like its blend maps: _size * _size bytes
    std::span<const U8> _coverage;
    /// As the terrain's albedo maps store colour
    FColour3 _colour{ 0.f, 0.f, 0.f };
    const char* _label = nullptr; ///< What the editor calls the mask, from the language file
    /// How much of the colour the ground takes at full coverage, 0 to 1
    F32 _strength = 0.f;
    U16 _size = 0u;
};

/// Decoded terrain maps, kept while the terrain loads so every reader of a file shares one decode
struct TerrainMapImages;

[[nodiscard]] U8 TerrainDominantLayer( std::span<const FColour4> blendWeights, std::span<const string> channelMaterials ) noexcept;

[[nodiscard]] float2 TerrainMapCoordinates( float2 position, float2 centre, const vec2<U16>& size ) noexcept; // X and Z to 0..1

class TerrainLayerMap
{
  public:
    static constexpr U8 NO_LAYER = U8_MAX;

    TerrainLayerMap() = default;
    TerrainLayerMap( vector<U8>&& layers, U16 size ) noexcept;

    [[nodiscard]] U8 at( F32 u, F32 v ) const noexcept;

  private:
    vector<U8> _layers;
    U16 _size = 0u;
};

DEFINE_3D_OBJECT_TYPE(Terrain, SceneNodeType::TYPE_TERRAIN)
{
    friend class Attorney::TerrainChunk;

   public:
       enum class WireframeMode : U8
       {
           NONE = 0,
           EDGES,
           NORMALS,
           LODS,
           TESS_LEVELS,
           BLEND_MAP,
           COUNT
       };

       enum class TextureUsageType : U8
       {
           ALBEDO_ROUGHNESS = 0,
           NORMAL,
           DISPLACEMENT_AO,
           COUNT
       };

       struct Vert {
           float3 _position;
           float3 _normal;
           float3 _tangent;
       };

   public:
    explicit Terrain( const ResourceDescriptor<Terrain>& descriptor );
    bool unload() override;

    void toggleBoundingBoxes();

    [[nodiscard]] const vector<VertexBuffer::Vertex>& getVerts() const noexcept;
    [[nodiscard]] CollisionGeometry collisionGeometry() const override;
    [[nodiscard]] Vert      getVert(F32 x_clampf, F32 z_clampf, bool smooth) const;
    [[nodiscard]] Vert      getVertFromGlobal(F32 x, F32 z, bool smooth) const;
    /// The terrain's environment fields: its ground height at the centre of every texel of a grid
    /// Config::Terrain::ENVIRONMENT_FIELD_SIZE a side, and what BuildTerrainFields measures from those heights.
    /// A texel covers the same share of the terrain as getVert's coordinates. Built anew on every call, across the
    /// pool's workers when given one. The caller then must not hold a lock that those workers take.
    [[nodiscard]] TerrainFields environmentFields( const TerrainFieldSettings& settings, TaskPool* pool = nullptr ) const;
    [[nodiscard]] vec2<U16> getDimensions() const noexcept;
    [[nodiscard]] float2 getAltitudeRange() const noexcept;

    [[nodiscard]] const Quadtree& getQuadtree() const noexcept { return _terrainQuadtree; }

    void getVegetationStats(U32& maxGrassInstances, U32& maxTreeInstances) const;
    /// Where the terrain's vegetation stands, or null for a terrain without vegetation or before it is placed
    [[nodiscard]] std::shared_ptr<const VegetationCensus> vegetationCensus() const;

    [[nodiscard]] const vector<TerrainChunk*>& terrainChunks() const noexcept { return _terrainChunks; }
    [[nodiscard]] const TerrainDescriptor& descriptor() const noexcept { return _descriptor; }

    /// The splatted surface at low resolution, for anything that has to match the ground: rgb = albedo as the terrain shades
    /// it, a = roughness. Stretched over getBounds() in X and Z, first texel at the minimum corner. A second layer holds the same
    /// ground where the cover layer has fully taken over, when the terrain has one.
    /// Invalid when the bake failed. The terrain owns it; take a reference to keep it.
    [[nodiscard]] Handle<Texture> groundColourMap() const noexcept { return _groundColourMap; }

    /// Sets the terrain's coverage tint. Call while the terrain loads, before a node uses its material.
    /// Returns false, and leaves the ground untinted, when the mask cannot be used.
    [[nodiscard]] bool coverageTint( const TerrainCoverageTint& tint );
    /// Sets the share of the sky light, 0 to 255, that reaches the ground: size x size texels across the terrain.
    /// label is what the editor calls it, with static storage duration. Call while the terrain loads, before a node uses
    /// its material. Returns the map, which the terrain's material owns, or an invalid handle when it cannot be used.
    [[nodiscard]] Handle<Texture> skyOpenness( std::span<const U8> openness, U16 size, const char* label );
    /// For a material that reads skyOpenness's map from its roughness slot (skyOpenness.cmn, groundCover.cmn)
    void addSkyOpennessDefines( Material& material ) const;
    /// Viewer distances, across the ground, at which the coverage tint starts and at which it is complete.
    /// The tint stays off until this is called. Safe to call from any thread.
    void coverageTintFade( F32 startDistance, F32 endDistance ) noexcept;

    [[nodiscard]] U8 dominantLayer( F32 x, F32 z ) const noexcept; // index into layerNames(), needs layerLookup
    [[nodiscard]] std::span<const string> layerNames() const noexcept { return _layerNames; }

    void saveToXML(const XML::Node& pt) const override;
    void loadFromXML(const XML::Node& pt)  override;

   protected:
     [[nodiscard]] Vert getVert(F32 x_clampf, F32 z_clampf) const;
     [[nodiscard]] Vert getSmoothVert(F32 x_clampf, F32 z_clampf) const;

     bool load( PlatformContext& context ) override;
     void postBuild( PlatformContext& context );

     void buildDrawCommands(SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut) override;

     void prepareRender(SceneGraphNode* sgn,
                        RenderingComponent& rComp,
                        RenderPackage& pkg,
                        GFX::MemoryBarrierCommand& postDrawMemCmd,
                        RenderStagePass renderStagePass,
                        const CameraSnapshot& cameraSnapshot,
                        bool refreshData) override;

     void postLoad(SceneGraphNode* sgn) override;

     void onEditorChange(std::string_view field);

     [[nodiscard]] string ownResourceName( std::string_view use ) const; ///< Differs between terrains that share a name, as two loaded scenes can have
     /// The terrain's name, with the editor's reload count, so a reloaded terrain shares no resource with the one it replaces
     [[nodiscard]] string uniqueName() const;
     void createVegetation( PlatformContext& context, TerrainMapImages& maps );
     /// Works out where the ground decals of the terrain's descriptor lie. Call once every chunk is placed.
     void layGroundDecals( PlatformContext& context, TerrainMapImages& maps );
     /// Scales every slice of the albedo array to the colour its material has in the descriptor. Returns the averages the slices
     /// then have, or none when an albedo map cannot be read.
     [[nodiscard]] vector<FColour4> scaleGroundColours( U8 textureQuality );
     /// Bakes the ground colour map from the blend maps and the average of each albedo slice. Logs and leaves the map
     /// invalid on failure.
     void bakeGroundColourMap( PlatformContext& context,
                               TerrainMapImages& maps,
                               std::span<const string> blendMaps,
                               std::span<const string> channelMaterials,
                               std::span<const FColour4> sliceAverages );
     void bakeLayerMap( PlatformContext& context, TerrainMapImages& maps, std::span<const string> blendMaps );
     void addVegetationNodes( SceneGraphNode* sgn );

     void clearGeometryRejection(SceneGraphNode& node);
     void clearLoadedGeometryRejection();

     [[nodiscard]] bool loadResources( PlatformContext& context, TerrainMapImages& maps );

     PROPERTY_R(TessellationParams, tessParams);
     PROPERTY_R(GroundDecals, groundDecals); ///< Kept because every scene that shows the terrain takes a copy

   protected:
     friend class ResourceCache;
     bool postLoad() override;

   public:
    bool _collisionHeightDataValid = false;
    /// Differs between any two loads, so physics cooks the shape again when a node gets another terrain
    U64 _collisionHeightRevision = 0u;
    /// Content hash of the heightfield bytes loaded into `_physicsVerts` (placement caches bind to this snapshot)
    U64 _heightfieldContentHash = 0u;
    vector<VertexBuffer::Vertex> _physicsVerts;

   protected:
    // Non-owning. Set by load so the main-thread postLoad can reach nodes that already use this terrain.
    PlatformContext* _loadContext = nullptr;
    Quadtree _terrainQuadtree;
    vector<TerrainChunk*> _terrainChunks;
    GPUBuffer_uptr _terrainVBBuffer = nullptr;
    GPUBuffer_uptr _terrainIBBuffer = nullptr;
    std::array<GPUBuffer::Handle, 2> _bufferHandles;
    vector<TileRing> _tileRings;

    bool _initialSetupDone = false;

    SceneGraphNode* _vegetationGrassNode = nullptr;
    TerrainDescriptor _descriptor;
    // Indexed by WireframeMode
    std::array<Handle<ShaderProgram>, to_base(WireframeMode::COUNT)> _terrainColourShader;
    std::array<Handle<ShaderProgram>, to_base(WireframeMode::COUNT)> _terrainPrePassShader;

    /// Guards _vegetation and _savedVegetationSettings: the scene applies the node XML on the main thread while
    /// the vegetation is created on the asset loader.
    mutable Mutex _vegetationLock;
    Handle<Vegetation> _vegetation = INVALID_HANDLE<Vegetation>;
    Handle<Texture> _groundColourMap = INVALID_HANDLE<Texture>;
    /// rgb: the coverage tint's colour. a: its strength, 0 while no tint is set.
    FColour4 _coverageTint{ 0.f, 0.f, 0.f, 0.f };
    std::atomic<F32> _coverageTintStart{ F32_MAX };
    std::atomic<F32> _coverageTintEnd{ F32_MAX };
    /// Vegetation settings from the node XML, applied when the vegetation is created. See VegetationSavedSettings().
    XML::Document _savedVegetationSettings;
    vector<string> _layerNames;
    vector<FColour4> _sliceColourScale; ///< What the shader multiplies each slice of the albedo array with
    TerrainLayerMap _layerMap;
};

inline size_t GetHash( Terrain* terrain ) noexcept
{
    return GetHash( terrain->descriptor() );
}

namespace Attorney {
class TerrainChunk {
private:
    static void registerTerrainChunk(Terrain& terrain, Divide::TerrainChunk* const chunk)
    {
        terrain._terrainChunks.push_back(chunk);
    }

    friend class Divide::TerrainChunk;
};

}  // namespace Attorney
}  // namespace Divide

#endif //DVD_TERRAIN_H_
