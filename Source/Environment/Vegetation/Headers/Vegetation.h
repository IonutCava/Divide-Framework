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

#ifndef DVD_VEGETATION_H_
#define DVD_VEGETATION_H_

#include "PlantFoot.h"
#include "VegetationCensus.h"
#include "VegetationDescriptor.h"

#include "Utility/Headers/ImageTools.h"
#include "Graphs/Headers/SceneNode.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Physics/Headers/ManualCollider.h"
#include "Platform/Video/Headers/RenderStagePass.h"
#include "Rendering/Camera/Headers/CameraTrail.h"

namespace eastl
{
template <>
struct hash<Divide::vec2<Divide::F32>>
{
    size_t operator()( const Divide::vec2<Divide::F32>& a ) const
    {
        size_t h = 17;
        Divide::Util::Hash_combine( h, a.x, a.y );
        return h;
    }
};
} //namespace eastl

namespace Divide {

namespace GFX {
    class CommandBuffer;
};

class Mesh;
class Texture;
class Terrain;
class Pipeline;
class GFXDevice;
class SceneState;
class RenderTarget;
class TerrainChunk;
class ShaderProgram;
class SceneGraphNode;
class PlatformContext;
enum class RenderStage : U8;

FWD_DECLARE_MANAGED_CLASS(VertexBuffer);
FWD_DECLARE_MANAGED_CLASS(ShaderBuffer);

struct VegetationData
{
    float4 _positionAndScale;
    float4 _orientationQuat;
    // x - grass layer/tree species (source) or tree wind flag (draw),
    // y - grass chunk ID (source) or packed LoD/tint (draw)/tree cull radius,
    // z - tree water test height (source)/visibility/fade, w - grass camera distance (draw)/tree height
    // The fraction of x is the shade of the crowns over undergrowth, or around a tree. Rocks and logs hold minus the
    // height of the ground in w.
    float4 _data = { 1.0f, 1.0f, 1.0f, 0.0f };
};

struct WaterBodyData;
class RigidBodyComponent;

[[nodiscard]] std::optional<ManualCollider> BuildTrunkCollider( const VegetationData& placement, float2 dimensions ) noexcept;
/// Index of the collider whose surface is closest to the point, empty without colliders
[[nodiscard]] std::optional<size_t> NearestTrunk( std::span<const ManualCollider> trunks, const float3& point ) noexcept;
/// Gives the body every trunk that does not stand in water. The body only changes when that set of trunks does.
void UpdateTrunkColliders( RigidBodyComponent& body, std::span<const ManualCollider> trunks,
                           std::span<const WaterBodyData> waterBodies );

/// Every chunk's grass shares one pair of buffers and its trees another, with the chunks packed end to end: each starts
/// at the first multiple of elementAlignment past the instances placed in the chunks before it. Returns each chunk's
/// first element, in the order of placedCounts, then the elements the buffers need, a multiple of elementAlignment too.
[[nodiscard]] vector<U32> PackVegetationChunks( std::span<const U32> placedCounts, U32 elementAlignment );
/// The fewest instances that start a chunk at a multiple of offsetAlignment bytes
[[nodiscard]] U32 VegetationChunkAlignment( size_t offsetAlignment ) noexcept;
/// Drops evenly spread instances until no more than share of them, between zero and one, is left
void ThinVegetation( vector<VegetationData>& instances, D64 share );

[[nodiscard]] inline BufferRange<> VegetationBufferRange( const U32 chunkBase, const U32 instanceCount ) noexcept
{
    return { to_size( chunkBase ) * sizeof( VegetationData ), to_size( instanceCount ) * sizeof( VegetationData ) };
}

[[nodiscard]] inline F32 VegetationTreeCullRadius( const BoundingBox& bounds ) noexcept
{
    const float3 furthest
    {
        std::max( std::abs( bounds._min.x ), std::abs( bounds._max.x ) ),
        std::max( std::abs( bounds._min.y ), std::abs( bounds._max.y ) ),
        std::max( std::abs( bounds._min.z ), std::abs( bounds._max.z ) )
    };
    return furthest.length();
}

/// Height of a tree mesh's top above its root once the model rotation stands it upright. tree.glsl bends the wind sway
/// over this height, which never exceeds VegetationTreeCullRadius().
[[nodiscard]] inline F32 VegetationTreeHeight( const BoundingBox& bounds, const quatf& modelRotation ) noexcept
{
    F32 height = 0.f;
    for ( const float3& corner : bounds.getPoints() )
    {
        height = std::max( height, (modelRotation * corner).y );
    }
    return height;
}

/// Smallest tree height the shaders are given, as a fraction of the cull radius.
constexpr F32 MIN_VEGETATION_TREE_HEIGHT_RATIO = 1e-3f;

/// Height tree.glsl is given for a tree mesh. The shader divides by it, so a mesh with nothing above its root, which is
/// broken content, gets a sliver of its cull radius instead and still draws.
[[nodiscard]] inline F32 VegetationTreeShaderHeight( const F32 height, const F32 cullRadius ) noexcept
{
    return std::max( height, cullRadius * MIN_VEGETATION_TREE_HEIGHT_RATIO );
}

/// Orientation of a placed tree: the mesh's authored rotation, then a spin about world up. Trees stand upright whatever
/// the slope under them, so none of their vertices rises above VegetationTreeHeight(). Undergrowth can tilt on top of this.
[[nodiscard]] inline quatf VegetationTreeOrientation( const quatf& modelRotation, const Angle::RADIANS_F spin ) noexcept
{
    return quatf( WORLD_Y_AXIS, spin ) * modelRotation;
}

/// No vertex of a blade bent by common/vegetationCameraPush.cmn moves further than this fraction of its distance from
/// the root: the centreline and the sideways offset each move at most 2 * sin(turn / 2) of their length, and their
/// lengths add up to at most sqrt(2) times that distance. Keep in sync with grassCameraPushFactor() in that file.
[[nodiscard]] inline F32 VegetationGrassCameraPushFactor( const F32 bendAngleDegrees ) noexcept
{
    const F32 turn = Angle::to_RADIANS( Angle::DEGREES_F{ std::max( bendAngleDegrees, 0.f ) } ).value;
    return 2.f * std::numbers::sqrt2_v<F32> * std::sin( 0.5f * turn );
}

/// Weights that make the camera trail drive each grass blade like a damped spring: the spring's impulse response at
/// every sample's age, faded out over the trail's length and normalised so a camera at rest gives the plain push.
inline void VegetationGrassCameraPushWeights( const CameraTrail& trail,
                                              const F32 springFrequency,
                                              const F32 springDamping,
                                              std::array<F32, CameraTrail::SAMPLE_COUNT>& weightsOut ) noexcept
{
    const F32 window = Time::MicrosecondsToSeconds<F32, U64>( CameraTrail::SAMPLE_INTERVAL_US * CameraTrail::SAMPLE_COUNT );
    const F32 angularFrequency = to_F32( M_PI_MUL_2 ) * springFrequency;
    const F32 decay = springDamping * angularFrequency;
    const F32 dampedFrequency = angularFrequency * std::sqrt( std::max( 1.f - SQUARED( springDamping ), 0.f ) );

    F32 sum = 0.f;
    for ( U8 i = 0u; i < CameraTrail::SAMPLE_COUNT; ++i )
    {
        const F32 age = trail.ageSeconds( i );
        const F32 fade = age < window ? SQUARED( 1.f - SQUARED( age / window ) ) : 0.f;
        weightsOut[i] = fade * std::exp( -decay * age ) * std::sin( dampedFrequency * age );
        sum += weightsOut[i];
    }

    if ( sum > EPSILON_F32 )
    {
        for ( F32& weight : weightsOut )
        {
            weight /= sum;
        }
    }
    else
    {
        weightsOut.fill( 0.f );
        weightsOut[0] = 1.f;
    }
}

/// Sphere around the camera trail that holds every grass root the trail can bend: xyz is its centre and w its radius.
[[nodiscard]] inline float4 VegetationGrassCameraPushBounds( const CameraTrail& trail, const F32 pushRadius ) noexcept
{
    float3 minEye = trail._eyes[0];
    float3 maxEye = trail._eyes[0];
    for ( const float3& eye : trail._eyes )
    {
        minEye = Min( minEye, eye );
        maxEye = Max( maxEye, eye );
    }
    return float4{ (minEye + maxEye) * 0.5f, (maxEye - minEye).length() * 0.5f + std::max( pushRadius, 0.f ) };
}

/// How far the wind and the view lean move a grass vertex, as a fraction of its distance from the root:
/// GRASS_BEND_REACH of the wind's largest turn plus GRASS_VIEW_LEAN_TURN (common/vegetationWind.cmn), as the cull
/// shader pads for it. windMaxTurn is GrassWindMaxTurn of the grass wind tuning.
[[nodiscard]] inline F32 VegetationGrassSwayFactor( const F32 windX, const F32 windZ, const F32 windMaxTurn ) noexcept
{
    constexpr F32 viewLeanTurn = 1.f;
    const F32 turn = windMaxTurn * std::hypot( windX, windZ ) + viewLeanTurn;
    return 2.f * std::numbers::sqrt2_v<F32> * std::sin( 0.5f * std::min( turn, std::numbers::pi_v<F32> ) );
}

/// Names a terrain's cached grass placements: it changes with every setting that moves, picks or sizes a clump, the
/// terrain's placement rules among them while they are on, and with nothing else. Settings that only change how a placed clump is drawn (its sheen, bend or height scale) keep it,
/// so tuning them regenerates no cache.
[[nodiscard]] U64 VegetationGrassPlacementHash( const VegetationDescriptor& descriptor );

/// Mixes the exclusion maps that were read into the key of a terrain's cached placements: their pixels and which of the
/// descriptor's exclusions each one is. Without any map the hash stays as it is.
[[nodiscard]] U64 HashPlacementExclusionMaps( std::span<const PlacementExclusionMap> maps, U64 hash );
/// The same for the rock maps that were read
[[nodiscard]] U64 HashPlacementRockMaps( std::span<const PlacementRockImage> maps, U64 hash );

/// Whether grass placed by these rules may read and write its placement caches. Grass that answers to the canopy is
/// what its cache says only when the trees it grew under were placed, so a run without them keeps what it places to
/// itself.
[[nodiscard]] bool VegetationGrassCachesUsable( const VegetationPlacementRules& rules, bool treesPlaced ) noexcept;

/// How much further blades that stand upright on a slope can reach from their root than ones that follow its normal,
/// whatever the slope: a card's foot and its height then meet at an angle of as little as zero instead of a right one.
/// grassUprightReach (common/grassSlope.cmn) gives the reach on one slope.
[[nodiscard]] inline constexpr F32 VegetationGrassUprightFactor( const F32 upright ) noexcept
{
    return upright > 0.f ? std::numbers::sqrt2_v<F32> : 1.f;
}

/// Reach of a grass instance from its origin: the blades bent by the wind, the view lean and the camera push
/// (grass.glsl), and the sphere the cull shader tests half a blade above the origin.
[[nodiscard]] inline F32 VegetationGrassReach( const float4& grassExtents,
                                               const F32 scale,
                                               const F32 windX,
                                               const F32 windZ,
                                               const F32 windMaxTurn,
                                               const F32 cameraPushFactor = 0.f ) noexcept
{
    const F32 absScale = std::abs( scale );
    const F32 blade = grassExtents.w * absScale + 0.25f * std::max( 1.f, std::abs( absScale - 1.f ) );
    // The bends' reach is concave in their turn, so padding for the sway and the push one after the other covers both together
    return ((blade + 0.5f * grassExtents.y * absScale) * (1.f + VegetationGrassSwayFactor( windX, windZ, windMaxTurn )) + 0.5f) * (1.f + std::max( cameraPushFactor, 0.f ));
}

/// Reach of a tree instance from its origin, as the cull shader tests it: the mesh plus the wind's padding.
/// windPadding is TreeWindPadding of the tree wind tuning.
[[nodiscard]] inline F32 VegetationTreeReach( const F32 cullRadius, const F32 scale, const F32 windX, const F32 windZ, const F32 windPadding ) noexcept
{
    return cullRadius * std::abs( scale ) * (1.f + windPadding * std::hypot( windX, windZ ));
}

/// Instance origins and the largest instance scale: enough to bound the instances for any per-instance reach.
struct VegetationInstanceBounds
{
    BoundingBox _origins{ float3{ F32_MAX }, float3{ -F32_MAX } };
    F32 _maxScale = 0.f;

    void add( const VegetationData& instance ) noexcept
    {
        _origins.add( instance._positionAndScale.xyz );
        _maxScale = std::max( _maxScale, std::abs( instance._positionAndScale.w ) );
    }

    [[nodiscard]] bool empty() const noexcept { return _maxScale <= 0.f; }

    [[nodiscard]] BoundingBox padded( const F32 reach ) const noexcept
    {
        const float3 padding{ reach };
        return BoundingBox{ _origins._min - padding, _origins._max + padding };
    }
};

struct VegetationChunkDrawState
{
    U32 _grassInstanceCount{ 0u };
    U32 _treeInstanceCount{ 0u };

    [[nodiscard]] constexpr bool hasInstances() const noexcept
    {
        return _grassInstanceCount > 0u || _treeInstanceCount > 0u;
    }

    [[nodiscard]] constexpr F32 requiredRenderRange( const F32 grassRange, const F32 treeRange ) const noexcept
    {
        return _treeInstanceCount > 0u ? std::max( grassRange, treeRange ) : grassRange;
    }
};

struct VegetationTreeRange
{
    VegetationInstanceBounds _bounds{};
    SceneGraphNode* _parentNode = nullptr;
    U32 _offset = 0u;
    U32 _count = 0u;
    F32 _cullRadius = 0.f;
    F32 _height = 0.f;
};

struct VegetationWindState
{
    U64 _frame = U64_MAX;
    float3 _wind{};
    bool _animated = false;

    /// True when cached tree shadows must be redrawn: the wind or the animation switch changed, or trees are swaying.
    /// wind is the scene's direction (x, y) and speed (z). Trees sway whenever the direction has a length, at any speed:
    /// the speed only moves the gusts (SceneWind.h).
    [[nodiscard]] bool update(const U64 frame, const U64 deltaTimeUS, const float3& wind, const bool animated) noexcept
    {
        if (_frame == frame)
        {
            return false;
        }
        _frame = frame;
        // Wind changes only matter while trees sway; switching the animation back on redraws anyway.
        const bool changed = _animated != animated || (animated && _wind != wind);
        _wind = wind;
        _animated = animated;
        return changed || (animated && deltaTimeUS > 0u && (wind.x != 0.f || wind.y != 0.f));
    }
};

/// Trees sway only where their shadows are refreshed every frame: colour/pre-passes, spot and point shadows
/// and CSM cascades up to windMaxCascade. Farther cascades and World AO use the rest pose so they remain cacheable.
[[nodiscard]] constexpr bool TreeWindAnimatedInPass( const RenderStagePass& stagePass, const U8 windMaxCascade ) noexcept
{
    if ( ShadowMap::IsWorldAOPass( stagePass ) )
    {
        return false;
    }

    if ( stagePass._stage != RenderStage::SHADOW ||
         stagePass._variant != static_cast<RenderStagePass::VariantType>(ShadowType::CSM) )
    {
        return true;
    }

    return ShadowMap::IsCSMCascadeWithin( stagePass, windMaxCascade );
}

/// Directional shadow layers the wind must refresh every frame: cascades that both draw trees and animate them.
[[nodiscard]] constexpr U32 TreeWindCascadeMask( const U8 windMaxCascade, const U8 treeShadowMaxCascade ) noexcept
{
    const U32 lastCascade = std::min( std::min( windMaxCascade, treeShadowMaxCascade ), to_U8( 30u ) );
    return (U32{ 1u } << (lastCascade + 1u)) - 1u;
}

/// Far CSM cascades where canopy detail is sub-texel skip vegetation trees when their cascade index exceeds maxCascade.
[[nodiscard]] constexpr bool TreeShadowEnabledForPass( const RenderStagePass& stagePass, const U8 maxCascade ) noexcept
{
    if ( stagePass._stage != RenderStage::SHADOW ||
         stagePass._variant != static_cast<RenderStagePass::VariantType>(ShadowType::CSM) )
    {
        return true;
    }

    return to_base( stagePass._pass ) <= maxCascade;
}

/// Effective viewer-relative tree visibility distance for a render stage pass.
/// Returns 0 when trees are suppressed in the pass (e.g. far CSM cascade beyond csmMaxCascade).
/// A distance cap of 0 means no extra limit beyond sceneTreeDistance.
[[nodiscard]] constexpr F32 VegetationEffectiveTreeDistance( const RenderStagePass& stagePass,
                                                             const F32 sceneTreeDistance,
                                                             const F32 csmTreeDistance,
                                                             const U8 csmMaxCascade,
                                                             const F32 reflectionTreeDistance ) noexcept
{
    if ( sceneTreeDistance <= 0.f )
    {
        return 0.f;
    }

    if ( ShadowMap::IsWorldAOPass( stagePass ) )
    {
        return sceneTreeDistance;
    }

    if ( stagePass._stage == RenderStage::SHADOW &&
         stagePass._variant == static_cast<RenderStagePass::VariantType>(ShadowType::CSM) )
    {
        if ( !TreeShadowEnabledForPass( stagePass, csmMaxCascade ) )
        {
            return 0.f;
        }
        return csmTreeDistance > 0.f ? std::min( sceneTreeDistance, csmTreeDistance ) : sceneTreeDistance;
    }

    const bool isPlanarReflection = stagePass._stage == RenderStage::REFLECTION &&
                                    stagePass._variant != static_cast<RenderStagePass::VariantType>(ReflectorType::CUBE);
    if ( isPlanarReflection || stagePass._stage == RenderStage::REFRACTION )
    {
        return reflectionTreeDistance > 0.f ? std::min( sceneTreeDistance, reflectionTreeDistance ) : sceneTreeDistance;
    }

    return sceneTreeDistance;
}

/// The distance one tree mesh is drawn to where trees are drawn to treeDistance: its own, if it has one that is nearer
[[nodiscard]] constexpr F32 VegetationTreeMeshDistance( const F32 treeDistance, const F32 meshDistance ) noexcept
{
    return meshDistance > 0.f ? std::min( treeDistance, meshDistance ) : treeDistance;
}
/// The same in a render stage pass. World AO keeps what it drew after the viewer has moved, so there every mesh reaches
/// as far as the trees.
[[nodiscard]] constexpr F32 VegetationTreeMeshDistance( const RenderStagePass& stagePass, const F32 treeDistance, const F32 meshDistance ) noexcept
{
    return ShadowMap::IsWorldAOPass( stagePass ) ? treeDistance : VegetationTreeMeshDistance( treeDistance, meshDistance );
}

/// Effective viewer-relative grass visibility distance for a render stage pass.
/// Grass never casts shadows; planar reflection/refraction passes can cap distance via reflectionGrassDistance (0 = uncapped).
[[nodiscard]] constexpr F32 VegetationEffectiveGrassDistance( const RenderStagePass& stagePass,
                                                              const F32 sceneGrassDistance,
                                                              const F32 reflectionGrassDistance ) noexcept
{
    if ( sceneGrassDistance <= 0.f || stagePass._stage == RenderStage::SHADOW )
    {
        return 0.f;
    }

    const bool isPlanarReflection = stagePass._stage == RenderStage::REFLECTION &&
                                    stagePass._variant != static_cast<RenderStagePass::VariantType>(ReflectorType::CUBE);
    if ( isPlanarReflection || stagePass._stage == RenderStage::REFRACTION )
    {
        return reflectionGrassDistance > 0.f ? std::min( sceneGrassDistance, reflectionGrassDistance ) : sceneGrassDistance;
    }

    return sceneGrassDistance;
}

/// Instance distance culling and LoD follow the viewer, as node range culling does: every stage uses the main
/// view's eye (the active player camera, or the editor camera while the editor renders the scene). Shadow passes
/// would otherwise range trees around the light's camera. The editor node preview is its own viewer.
[[nodiscard]] constexpr const float3& VegetationRangeEye( const RenderStage stage, const float3& passEye, const float3& mainViewEye ) noexcept
{
    return stage == RenderStage::NODE_PREVIEW ? passEye : mainViewEye;
}

class VegetationInstance;

[[nodiscard]] U8 VegetationDecalLayerMask( bool isTransparent, std::optional<U8> authoredMask ) noexcept;

/// Generates grass and trees on the terrain.
DEFINE_NODE_TYPE(Vegetation, SceneNodeType::TYPE_VEGETATION)
{
   public:
    explicit Vegetation( const ResourceDescriptor<Vegetation>& descriptor );
    ~Vegetation() override;

    using SceneNode::postLoad;
    void buildDrawCommands(SceneGraphNode* sgn, GenericDrawCommandContainer& cmdsOut) override;

    bool load( PlatformContext & context ) override;
    bool unload() override;
    [[nodiscard]] bool boundsInWorldSpace() const noexcept override { return true; }
    [[nodiscard]] U8 dirtyFlushMask() const noexcept override;
    void flushSceneData( SceneGraphNode* sgn, SceneState& sceneState ) override;

    void finalizeInstance(SceneGraphNode* sgn, const SceneState& sceneState);
    /// Mesh name of the tree whose trunk is closest to a world point, empty for a chunk without trunks
    [[nodiscard]] std::string_view treeMeshAt( U32 chunkID, const float3& point );

    void saveSettingsToXML( const XML::Node& pt ) const;
    void loadSettingsFromXML( const XML::Node& pt );

    /// Takes the images the terrain's placement rules name and measures what the rules read, unless every chunk of the
    /// terrain has placement caches to load instead. Call once the terrain's heights and chunks exist and before any
    /// chunk is placed. Shares the work across the high-priority pool.
    void preparePlacement( PlatformContext& context, VegetationPlacementMaps maps );
    /// Measures what the terrain's grass rules read, unless every chunk has a grass cache to load instead. Call once
    /// every chunk's trees are placed, since the canopy comes from them, and before any chunk's grass is, so the
    /// chunks do not queue behind the first of them to need it.
    void prepareGrassPlacement( PlatformContext& context );
    /// Frees the rules' images and what was measured to answer the rules. Call once no chunk is being placed.
    void releasePlacementFields();
    /// Counts what the chunks placed, cell by cell over the terrain. Call once every chunk's trees and grass are
    /// placed and before any chunk's node loads, which releases the placed instances.
    void takeCensus();
    /// Where the placed trees and undergrowth stand. Call when takeCensus can be called.
    [[nodiscard]] vector<PlantFoot> plantFeet();
    /// Hands the shade of the placed trees' crowns to the terrain, the grass and the undergrowth
    void shadeGround();
    /// Where the terrain's vegetation stands as takeCensus counted it, or null before that
    [[nodiscard]] std::shared_ptr<const VegetationCensus> census();
    /// Creates the grass and tree buffers at the size of what the chunks placed. Call once every chunk's grass is
    /// placed and before any chunk's node loads.
    void allocateInstanceBuffers( PlatformContext& context );


  protected:
    void postLoad(SceneGraphNode* sgn) override;

    void prepareRender(SceneGraphNode* sgn,
                       RenderingComponent& rComp,
                       RenderPackage& pkg,
                       GFX::MemoryBarrierCommand& postDrawMemCmd,
                       RenderStagePass renderStagePass,
                       const CameraSnapshot& cameraSnapshot,
                       bool refreshData) override;

    void sceneUpdate(U64 deltaTimeUS,
                     SceneGraphNode* sgn,
                     SceneState& sceneState) override;
   private:
    void uploadVegetationData(vector<Byte>& grassDataOut, vector<Byte> treeDataOut);
    void prepareDraw(SceneGraphNode* sgn, VegetationInstance& instance);
    /// Sets the chunk's node bounds from its instances, padded for the strongest wind and camera push seen so far.
    void updateChunkBounds(SceneGraphNode* sgn, VegetationInstance& instance, F32 windX, F32 windZ, F32 cameraPushFactor) const;
    [[nodiscard]] Handle<Material> treeMaterialFor( Handle<Material> source, const TreeSurfaceSettings& surface );
    void loadMossMaps( std::atomic_uint& loadTasks );
    /// Lets a solid surface take on the ground it stands on and grow moss (groundedSurface.frag)
    void groundTreeMaterial( Material& material, const TreeSurfaceSettings& surface ) const;
    [[nodiscard]] VegetationInstance* findInstance(U32 chunkID);
    /// The chunk's first element in the grass buffers
    [[nodiscard]] U32 grassChunkBase( U32 chunkID ) const;
    /// The chunk's first element in the tree buffers
    [[nodiscard]] U32 treeChunkBase( U32 chunkID ) const;
    /// True when every chunk of the terrain has a placement cache file of the kind asked for that this run may use
    [[nodiscard]] bool everyChunkCached( const Configuration& config, bool trees ) const;
    /// What the terrain's placement rules read, as preparePlacement measured it. When it measured nothing because
    /// every chunk had a cache, and a chunk then finds its cache unusable, the first such chunk measures it while the
    /// others wait.
    [[nodiscard]] std::shared_ptr<const VegetationPlacementFields> placementFields();
    /// What the terrain's placement rules ask of its grass, as prepareGrassPlacement measured it, or measured by the
    /// first chunk to need it as the placement fields are
    [[nodiscard]] std::shared_ptr<const GrassSuitability> grassSuitability();
    /// Measures the terrain, grows its forest from the mask when it has one and answers the tree rules, on the pool
    /// when given one
    [[nodiscard]] std::shared_ptr<const VegetationPlacementFields> measurePlacementFields( TaskPool* pool ) const;
    /// The cover of the crowns of every chunk's placed trees
    [[nodiscard]] ScalarField measureCanopy();
    /// Each chunk's first element in the buffers of kind, then their total. Thins the plants out if a buffer cannot hold them.
    [[nodiscard]] vector<U32> packInstances( VegetationPlacementKind kind );
    /// Builds the grass suitability from the fields the grass rules name
    [[nodiscard]] std::shared_ptr<const GrassSuitability> measureGrassSuitability( const VegetationPlacementFields& fields );
    void applyWindAnimation();

   protected:
    friend class VegetationInstance;

    void registerInstance( U32 chunkID, VegetationInstance* instance);
    void unregisterInstance(U32 chunkID);

    vector<Str<256>> _treeMeshNames;

    SharedMutex _instanceLock;
    vector<std::pair<U32, VegetationInstance*>> _instances;

  private:
    const VegetationDescriptor _descriptor;

    /// Hash of the placement source files, computed by the first chunk that needs it
    std::once_flag _placementSourceHashOnce;
    U64 _placementSourceHash = 0u;

    /// The images of the terrain's placement rules, between preparePlacement and releasePlacementFields. Chunks only
    /// read them.
    VegetationPlacementMaps _placementMaps;
    /// Guards _placementFields, _grassSuitability and _census. Held while a chunk builds either of the first two,
    /// during load only.
    Mutex _placementFieldsLock;
    /// Empty until preparePlacement or a chunk needs it and again after releasePlacementFields
    std::shared_ptr<const VegetationPlacementFields> _placementFields;
    /// Empty until prepareGrassPlacement or a chunk needs it and again after releasePlacementFields
    std::shared_ptr<const GrassSuitability> _grassSuitability;
    std::shared_ptr<const VegetationCensus> _census; ///< Null until takeCensus

    VegetationWindState _windShadowState;
    /// Editor-controlled. Disabling it compiles wind out of the vegetation shaders and keeps every shadow static.
    bool _windAnimation = true;
    /// Whether any grass layer has sheen. Decides both the shader define and the uniform that goes with it.
    bool _grassSheenEnabled = false;
    U32 _grassFlatLayers = 0u; ///< The billboard layers whose clutter cards lie flat, one bit per layer. Decides the GRASS_FLAT_LAYERS shader define.
    /// Editor-controlled. Disabling it sends a zero bend angle to the grass shader.
    GrassCameraPushSettings _cameraPush{};
    /// State currently applied to the vegetation materials. Written on the main thread by applyWindAnimation.
    std::atomic_bool _appliedWindAnimation{ true };
    /// One bit per tree species whose mesh has already been reported as having no height above its root.
    std::atomic<U32> _flatTreeMeshesReported{ 0u };
    F32 _windBoundsPadding = 0.f;
    float4 _grassExtents = VECTOR4_UNIT;
    GrassLayerBends _grassLayerBend{};
    GrassLayerHeights _grassLayerHeight{};
    GrassLayerSheenData _grassLayerSheen{};
    Mutex _sceneUpdateLock;
    Mutex _geometryLock;
    Mutex _treeMaterialLock;

    F32 _grassDistance = -1.0f;
    F32 _treeDistance = -1.0f;
    F32 _instanceBoundsPadding = 0.f;
    U32 _maxGrassInstances = 0u;
    U32 _maxTreeInstances = 0u;

    Pipeline* _cullPipelineGrass = nullptr;
    Pipeline* _cullPipelineTrees = nullptr;
    Pipeline* _occlusionPipelineGrass = nullptr;
    Pipeline* _occlusionPipelineTrees = nullptr;

    std::array<U16, 3> _lodPartitions;
    VertexBuffer_uptr _buffer;
    ShaderBuffer_uptr _treeData;
    /// Per chunk and species, visible tree instances compacted by the cull shader (draws read this).
    ShaderBuffer_uptr _treeDrawData;
    /// One visible-instance count per chunk and species (MAX_VEGETATION_TREE_MESHES per chunk).
    ShaderBuffer_uptr _treeVisibleCounts;
    ShaderBuffer_uptr _grassData;
    ShaderBuffer_uptr _grassDrawData;
    ShaderBuffer_uptr _grassVisibleCounts;
    vector<Handle<Mesh>> _treeMeshes;
    struct TreeMaterial
    {
        Handle<Material>    _source  = INVALID_HANDLE<Material>;
        Handle<Material>    _variant = INVALID_HANDLE<Material>;
        TreeSurfaceSettings _surface{};
    };
    vector<TreeMaterial> _treeMaterials;

    /// The placement pattern every chunk shares, in a fixed order: a point's index picks its random draws
    vector<float2> _grassPositions;
    /// Empty on a terrain with placement rules, whose trees stand on the tree lattice
    vector<float2> _treePositions;
    /// Each chunk's first element in the grass buffers, by chunk ID, then their total. Written by
    /// allocateInstanceBuffers and only read afterwards.
    vector<U32> _grassChunkBases;
    vector<U32> _treeChunkBases; ///< The same for the tree buffers

    Handle<ShaderProgram> _cullShaderGrass = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _cullShaderTrees = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _occlusionShaderGrass = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _occlusionShaderTrees = INVALID_HANDLE<ShaderProgram>;
    Handle<Material> _vegetationMaterial = INVALID_HANDLE<Material>;
    Handle<Texture> _mossMaps = INVALID_HANDLE<Texture>;
    Handle<Texture> _skyOpennessMap = INVALID_HANDLE<Texture>; ///< Shared with the terrain
};

FWD_DECLARE_MANAGED_CLASS(Vegetation);

class VegetationInstance : public PlatformContextComponent
{
public:
    explicit VegetationInstance( PlatformContext& context, Handle<Vegetation> parent, TerrainChunk* chunk );
    ~VegetationInstance();

    /// Places the chunk's trees. Every chunk's trees stand before any chunk's grass is placed.
    void placeTrees();
    /// Places the chunk's grass
    void placeGrass();

    [[nodiscard]] bool hasTrunkColliders() const noexcept { return !_trunkColliders.empty(); }

private:
    vector<VegetationData> computeTransforms( bool treeData );
    /// Places the chunk's trees by the terrain's placement rules
    [[nodiscard]] vector<VegetationData> growTreesByRules() const;
    void buildTrunkColliders();

protected:
    friend class Vegetation;

    std::array<VegetationTreeRange, MAX_VEGETATION_TREE_MESHES> _treeRanges{};
    vector<VegetationData> _grassCandidates;
    vector<VegetationData> _treeCandidates;
    vector<ManualCollider> _trunkColliders; ///< Every trunk, also those under water
    vector<U8> _trunkMeshes; ///< Tree mesh of each trunk collider
    VegetationInstanceBounds _grassBounds{};
    VegetationChunkDrawState _drawState;
    /// Largest absolute wind components the chunk's node bounds are padded for. Negative until they are first set.
    float2 _boundsWind{ -1.f, -1.f };
    /// Camera push factor the chunk's node bounds are padded for. Negative until they are first set.
    F32 _boundsCameraPushFactor = -1.f;
    bool _initialized = false;

private:
    const Handle<Vegetation> _parent = INVALID_HANDLE<Vegetation>;
    const TerrainChunk* _chunk = nullptr;
};

FWD_DECLARE_MANAGED_CLASS( VegetationInstance );

}  // namespace Divide

#endif //DVD_VEGETATION_H_
