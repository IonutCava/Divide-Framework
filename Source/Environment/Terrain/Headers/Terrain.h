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

class Vegetation;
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

       enum class ParallaxMode : U8
       {
           NONE = 0,
           NORMAL,
           OCCLUSION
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
    [[nodiscard]] bool hasCollisionHeightData() const noexcept { return _collisionHeightDataValid; }
    /// Advances whenever loadResources finishes. Physics checks it to recook on an in-place height reload, which
    /// nothing triggers yet: loadResources only runs from load(), before any terrain body exists.
    [[nodiscard]] U64 collisionHeightRevision() const noexcept { return _collisionHeightRevision; }
    [[nodiscard]] Vert      getVert(F32 x_clampf, F32 z_clampf, bool smooth) const;
    [[nodiscard]] Vert      getVertFromGlobal(F32 x, F32 z, bool smooth) const;
    [[nodiscard]] vec2<U16> getDimensions() const noexcept;
    [[nodiscard]] float2 getAltitudeRange() const noexcept;

    [[nodiscard]] const Quadtree& getQuadtree() const noexcept { return _terrainQuadtree; }

    void getVegetationStats(U32& maxGrassInstances, U32& maxTreeInstances) const;

    [[nodiscard]] const vector<TerrainChunk*>& terrainChunks() const noexcept { return _terrainChunks; }
    [[nodiscard]] const TerrainDescriptor& descriptor() const noexcept { return _descriptor; }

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

     void createVegetation( PlatformContext& context );
     void bakeLayerMap( PlatformContext& context, std::span<const string> blendMaps );
     void addVegetationNodes( SceneGraphNode* sgn );

     void clearGeometryRejection(SceneGraphNode& node);
     void clearLoadedGeometryRejection();

     [[nodiscard]] bool loadResources( PlatformContext& context );

     PROPERTY_R(TessellationParams, tessParams);

   protected:
     friend class ResourceCache;
     bool postLoad() override;

   public:
    bool _collisionHeightDataValid = false;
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
    /// Vegetation settings from the node XML, applied when the vegetation is created. See VegetationSavedSettings().
    XML::Document _savedVegetationSettings;
    vector<string> _layerNames;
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
