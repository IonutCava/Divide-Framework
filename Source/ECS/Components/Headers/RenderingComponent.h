/*
Copyright (c) 2018-2026 DIVIDE-Studio
Copyright (c) 2009-2026 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_RENDERING_COMPONENT_H_
#define DVD_RENDERING_COMPONENT_H_

#include "SGNComponent.h"
#include "Graphs/Headers/SceneNodeFwd.h"
#include "Graphs/Headers/SceneNodeRenderState.h"

#include "Core/Headers/PoolHandle.h"
#include "Geometry/Material/Headers/MaterialEnums.h"
#include "Platform/Video/Headers/NodeDrawCommands.h"
#include "Platform/Video/Headers/RenderPackageTable.h"
#include "Platform/Video/Headers/RenderStagePass.h"
#include "Rendering/RenderPass/Headers/NodeBufferedData.h"
#include "Rendering/RenderPass/Headers/ViewAttachment.h"
#include "Platform/Video/Headers/Pipeline.h"
#include "Platform/Video/Headers/IMPrimitiveDescriptors.h"

namespace Divide {
struct NodeMaterialData;

class Sky;
class SubMesh;
class Material;
class PlanarReflector;
class GFXDevice;
struct PlanarTargetDemand;
class RenderBin;
class RenderPass;
class WaterPlane;
class RenderQueue;
class SceneGraphNode;
class ParticleEmitter;
class RenderPassExecutor;
class UniformDataSnapshots;
class SceneEnvironmentProbePool;
class EnvironmentProbeComponent;

struct RenderBinItem;

enum class NodeUsageContext : U8;

using EnvironmentProbeList = vector<EnvironmentProbeComponent*>;

TYPEDEF_SMART_POINTERS_FOR_TYPE(Material);

namespace Attorney
{
    class RenderingCompRenderPass;
    class RenderingCompGFXDevice;
    class RenderingCompRenderBin;
    class RenderingCompRenderPassExecutor;
    class RenderingComponentSGN;
    class RenderingCompOITTestAccess;
    class RenderingCompPlanarTestAccess;
}

/// Returns the nearest ancestor for which renders() is true, or nullptr if there is none or this frame's walk already passed through here.
/// Every node on the way is stamped with the frame, so siblings share one walk however many frames pass between simulation ticks.
template<typename Node, typename GetParent, typename GetFrameStamp, typename Renders>
[[nodiscard]] Node* ClaimPostRenderAncestor( Node* ancestor, const U64 frame, const GetParent& getParent, const GetFrameStamp& getFrameStamp, const Renders& renders )
{
    for ( ; ancestor != nullptr; ancestor = getParent( *ancestor ) )
    {
        U64& stamp = getFrameStamp( *ancestor );
        if ( stamp == frame )
        {
            return nullptr;
        }
        stamp = frame;
        if ( renders( *ancestor ) )
        {
            return ancestor;
        }
    }

    return nullptr;
}

struct RenderParams
{
    GenericDrawCommand _cmd;
    Pipeline _pipeline;
};

struct RenderCbkParams
{
    explicit RenderCbkParams(GFXDevice& context,
                             const SceneGraphNode* sgn,
                             const RenderTargetID& renderTarget,
                             const RenderTargetID& oitTarget,
                             const RenderTargetID& hizTarget,
                             const ReflectorType reflectType,
                             const RefractorType refractType,
                             const U16 passIndex,
                             Camera* camera) noexcept
        : _context(context)
        , _sgn(sgn)
        , _renderTarget(renderTarget)
        , _oitTarget(oitTarget)
        , _hizTarget(hizTarget)
        , _camera(camera)
        , _passIndex(passIndex)
        , _reflectType(reflectType)
        , _refractType(refractType)
    {
    }

    GFXDevice& _context;
    const SceneGraphNode* _sgn{ nullptr };
    const RenderTargetID& _renderTarget;
    const RenderTargetID& _oitTarget;
    const RenderTargetID& _hizTarget;

    Camera* _camera{ nullptr };
    U16 _passIndex{ 0u };

    const ReflectorType _reflectType{ReflectorType::COUNT};
    const RefractorType _refractType{RefractorType::COUNT};
};

using RenderCallback = DELEGATE<bool, RenderCbkParams&, GFX::CommandBuffer&, GFX::MemoryBarrierCommand&>;

using DrawCommandContainer = vector<IndirectIndexedDrawCommand>;

/// Visits the nearest matching node on every branch below the given one. tryVisit returns false for nodes to look below,
/// such as the transform nodes an imported model has between its root and its submeshes.
template<typename Node, typename ForEachChild, typename TryVisit>
void VisitNearestDescendants(const Node& node, const ForEachChild& forEachChild, const TryVisit& tryVisit)
{
    forEachChild(node, [&](Node& child)
    {
        if (!tryVisit(child))
        {
            VisitNearestDescendants(child, forEachChild, tryVisit);
        }
    });
}

BEGIN_COMPONENT(Rendering, ComponentType::RENDERING)
    friend class Attorney::RenderingCompRenderPass;
    friend class Attorney::RenderingCompGFXDevice;
    friend class Attorney::RenderingCompRenderBin;
    friend class Attorney::RenderingCompRenderPassExecutor;
    friend class Attorney::RenderingComponentSGN;
    friend class Attorney::RenderingCompOITTestAccess;
    friend class Attorney::RenderingCompPlanarTestAccess;

   public:
       static constexpr U8 MAX_LOD_LEVEL = 4u;

       static constexpr U8 MAX_LOD_COUNTER_GROUPS = 4u;
       static constexpr U8 NO_LOD_COUNTER_GROUP = U8_MAX;

       /// Display-stage nodes per drawn LoD level, summed over the frames since the last ConsumeDisplayLoDCounts():
       /// every node, and the nodes of each registered counter group.
       struct DisplayLoDCounts
       {
           using LevelCounts = std::array<U32, MAX_LOD_LEVEL>;
           LevelCounts _nodes{};
           std::array<LevelCounts, MAX_LOD_COUNTER_GROUPS> _groups{};
       };

       enum class RenderOptions : U16
       {
           RENDER_GEOMETRY = toBit(1),
           RENDER_WIREFRAME = toBit(2),
           RENDER_SKELETON = toBit(3),
           RENDER_SELECTION = toBit(4),
           RENDER_AXIS = toBit(5),
           CAST_SHADOWS = toBit(6),
           RECEIVE_SHADOWS = toBit(7),
           IS_VISIBLE = toBit(8)
       };

   public:
    explicit RenderingComponent(SceneGraphNode* parentSGN, PlatformContext& context);
    ~RenderingComponent() override;

    [[nodiscard]] bool renderOptionEnabled(RenderOptions option) const noexcept;
                  void toggleRenderOption(RenderOptions option, bool state, bool recursive = true);
    /// For a new node that is not saved, so no file can give it its own values
                  void copyParentRenderOptions();

                         void             setMinRenderRange(F32 minRange)                        noexcept;
                         void             setMaxRenderRange(F32 maxRange)                        noexcept;
                  inline void             setRenderRange(const F32 minRange, const F32 maxRange) noexcept { setMinRenderRange(minRange); setMaxRenderRange(maxRange); }
    [[nodiscard]] inline float2        renderRange()                                    const noexcept { return _renderRange; }

    [[nodiscard]] inline bool lodLocked(const RenderStage stage)   const noexcept { return _lodLockLevels[to_base(stage)].first; }
                  inline void lockLoD(const U8 level)                             { _lodLockLevels.fill({ true, level }); }
                  inline void unlockLoD()                                         { _lodLockLevels.fill({ false, U8_ZERO }); }
                  inline void lockLoD(const RenderStage stage, U8 level) noexcept { _lodLockLevels[to_base(stage)] = { true, level }; }
                  inline void unlockLoD(const RenderStage stage)         noexcept { _lodLockLevels[to_base(stage)] = { false, U8_ZERO }; }
    [[nodiscard]]          U8 getLoDLevel(RenderStage renderStage) const noexcept;
    [[nodiscard]]          U8 getLoDLevel(const F32 distSQtoCenter, RenderStage renderStage, vec4<U16> lodThresholds);
    /// The LoD level the display stage last drew: the selected level, clamped to the mesh's own levels. With several players, the last view prepared wins.
    [[nodiscard]] inline   U8 displayLoDLevel() const noexcept { return _displayLoDLevel.load(std::memory_order_relaxed); }
    /// Levels past a mesh's last one repeat its index range, so they draw the first level with that range.
    [[nodiscard]] static   U8 DrawnLoDLevel(std::span<const std::pair<size_t, size_t>> lodIndexOffsets, U8 lodLevel) noexcept;
    /// Counting is off by default: it adds shared atomic increments to every display node's preparation.
                  static   void CountDisplayLoDs(bool state) noexcept;
    [[nodiscard]] static   bool CountingDisplayLoDs() noexcept;
    /// A new id for each display view, so a node admitted by several of its passes counts once.
    [[nodiscard]] static   U32 NextDisplayLoDView() noexcept;
    [[nodiscard]] static   DisplayLoDCounts ConsumeDisplayLoDCounts() noexcept;
    /// Registers a named group of nodes whose drawn LoD levels are counted apart, or returns the existing group of
    /// that name. Returns NO_LOD_COUNTER_GROUP once MAX_LOD_COUNTER_GROUPS groups exist.
    [[nodiscard]] static   U8 RegisterLoDCounterGroup(std::string_view name);
    [[nodiscard]] static   U8 LoDCounterGroupCount() noexcept;
    [[nodiscard]] static   std::string_view LoDCounterGroupName(U8 group) noexcept;
                  inline   void lodCounterGroup(const U8 group) noexcept { _lodCounterGroup = group; }
    /// Render packages allocated by every live RenderingComponent.
    [[nodiscard]] static   U32 RenderPackageCount() noexcept;
    [[nodiscard]] static   size_t RenderPackageBytes() noexcept;

                         void setIndexBufferElementOffset(size_t indexOffset) noexcept;
                         void setLoDIndexOffset(U8 lodIndex, size_t indexOffset, size_t indexCount) noexcept;

    void getMaterialData(NodeMaterialData& dataOut) const;
    [[nodiscard]] float3 getEmissive() const;
    void setEmissiveOverride(const float3& colour) noexcept;
    void rebuildMaterial();

                         void             instantiateMaterial(Handle<Material> material);
    [[nodiscard]] inline Handle<Material> getMaterialInstance() const noexcept { return _materialInstance; }
    /// Storage-buffer instances use baseInstance for node identity, not vertex-attribute offsets.
    /// Change this binding only outside render preparation; shaders must use a draw-local instance index.
    void setInstanceShaderBuffer(ShaderBuffer* buffer, U32 dataIndex) noexcept;
    void setPreparationOwner(RenderingComponent* owner) noexcept { _preparationOwner = owner; }
    /// Optional GPU-written instance count (one U32 at 'element' in 'buffer'). Indirect draws clamp their instance count to it after preparation.
    void setInstanceCountSource(ShaderBuffer* buffer, U32 element) noexcept { _instanceCountSource = buffer; _instanceCountElement = element; }

    [[nodiscard]] inline const NodeDrawCommands& drawCommands() const noexcept { return _drawCommands; }

    /// An empty callback stops the node from drawing that view, unless its material makes it a mirror
    void setReflectionCallback(const RenderCallback& cbk);
    void setRefractionCallback(const RenderCallback& cbk);

    /// Loaded components, visible or not, that can ask for a planar reflection or refraction. Any thread.
    [[nodiscard]] static PlanarTargetDemand GetPlanarTargetDemand() noexcept;
    /// Makes them all forget their planar textures. Main thread, while nothing prepares draws.
    static void DropPlanarTextures();

    [[nodiscard]] bool canDraw(const RenderStagePass& renderStagePass);
    [[nodiscard]] bool shaderPending(const RenderStagePass& renderStagePass) const;
    [[nodiscard]] bool drawState(RenderStagePass stagePass, bool defaultState = true) const;
    [[nodiscard]] bool drawStateForAllSubPasses(RenderStagePass stagePass, bool defaultState = true) const;
    [[nodiscard]] std::optional<bool> drawStateOverride(RenderStagePass stagePass) const;
    void setDrawStateOverride(RenderStagePass stagePass, bool state);
    void clearDrawStateOverride(RenderStagePass stagePass);
    [[nodiscard]] bool worldAOContributor() const;
    [[nodiscard]] bool hasTransparency() const;

    /// Applies to this node and, with recursive, to every renderable node that is below it now. Call it again once a model has
    /// loaded or gained children. Parents of the topmost attached node must be the scene root or attached themselves.
    void setViewAttachment( const ViewAttachment& attachment, bool recursive = true );
    [[nodiscard]] const ViewAttachment& viewAttachment() const noexcept { return _viewAttachment; }

    /// Leaves the node out of this player's own view, or out of none with ViewAttachment::NO_PLAYER. Other players, shadows and
    /// reflections still show it. Recursive like setViewAttachment.
    void setHiddenFromPlayer( PlayerIndex player, bool recursive = true );
    [[nodiscard]] PlayerIndex hiddenFromPlayer() const noexcept { return _hiddenFromPlayer; }

    void drawDebugAxis();
    void drawSelectionGizmo();
    void drawSkeleton();
    
    PROPERTY_R(bool, showAxis, false);
    PROPERTY_RW(bool, primitiveRestartRequired, false);
    PROPERTY_RW(bool, occlusionCull, true);
    PROPERTY_RW(F32, dataFlag, 1.0f);
    PROPERTY_R_IW(bool, isInstanced, false);
    PROPERTY_R_IW(bool, rebuildDrawCommands, false);

  protected:
    static void ConfigureOITBlendStates(RTBlendStates& states);

    /// Calls back with the nearest renderable node on every branch below the given one
    static void ForEachChildRenderable(const SceneGraphNode& node, const DELEGATE<void, RenderingComponent&>& callback);

    /// Call this before the edit: undo and redo only touch the nodes that a recursive change to newState would change
    [[nodiscard]] EditorComponentField::UndoSetter makeRenderOptionUndoSetter(RenderOptions option, bool newState);

    /// Child nodes that are saved load their own value, the others follow this node
    void loadRenderOption(RenderOptions option, bool state);

                  void           getCommandBuffer(RenderPackage* const pkg, UniformDataSnapshots& uniformSnapshots, GFX::CommandBuffer& bufferInOut, const Pipeline* pipelineOverride = nullptr);
    [[nodiscard]] RenderPackage& getDrawPackage(const RenderStagePass& renderStagePass);
    [[nodiscard]] U8             getLoDLevelInternal(const F32 distSQtoCenter, RenderStage renderStage, vec4<U16> lodThresholds);

    void onRenderOptionChanged(RenderOptions option, bool state);
    void clearDrawPackages(const RenderStage stage, const RenderPassType pass);
    void clearDrawPackages();
    void updateReflectRefractDescriptors(bool reflectState, bool refractState);

    [[nodiscard]] bool hasDrawCommands() const noexcept;
                  void retrieveDrawCommands(const RenderStagePass& stagePass, const U32 cmdOffset, DrawCommandContainer& cmdsInOut);

    /// Called after the parent node was rendered
    void postRender(const SceneRenderState& sceneRenderState,
                    const RenderStagePass& renderStagePass,
                    GFX::CommandBuffer& bufferInOut);

    bool prepareDrawPackage(const CameraSnapshot& cameraSnapshot,
                            const SceneRenderState& sceneRenderState,
                            const RenderStagePass& renderStagePass,
                            GFX::MemoryBarrierCommand& postDrawMemCmd,
                            bool refreshData);
    /// Called when a display pass admits the node to its queue while counting: culling passes nodes that no pass draws.
    void countDisplayLoD(U32 displayView) noexcept;
    RenderPackage& prepareDependency(const CameraSnapshot& cameraSnapshot,
                                     const RenderStagePass& renderStagePass,
                                     GFX::MemoryBarrierCommand& postDrawMemCmd);

    // Returns true when the reflection callback rendered a new planar or cube reflection into the material
    [[nodiscard]] bool updateReflection(ReflectorType reflectorType,
                                        U16 reflectionIndex,
                                        bool inBudget,
                                        Camera* camera,
                                        GFX::CommandBuffer& bufferInOut,
                                        GFX::MemoryBarrierCommand& memCmdInOut);

    [[nodiscard]] bool updateRefraction(RefractorType refractorType,
                                        U16 refractionIndex,
                                        bool inBudget,
                                        Camera* camera,
                                        GFX::CommandBuffer& bufferInOut,
                                        GFX::MemoryBarrierCommand& memCmdInOut);

    /// Mirrors the view about the node's local +Y face. Returns false when the camera is behind it.
    [[nodiscard]] bool renderPlanarReflection( const RenderCbkParams& params,
                                               GFX::CommandBuffer& bufferInOut,
                                               GFX::MemoryBarrierCommand& memCmdInOut );

    void updateNearestProbes(const float3& position);
    /// Redraws cached shadows and world ambient occlusion around this node
    void invalidateSceneLighting() const;
 
    void onParentUsageChanged(NodeUsageContext context) const;
    void OnData(const ECS::CustomEvent& data) override;

   private:
    [[nodiscard]] bool isMirror() const;
    void updateViewUse();
    void updatePlanarUser(bool reflects, bool refracts);
    void dropPlanarTextures(bool reflection, bool refraction);

   protected:
    GFXDevice& _gfxContext;
    const SceneNodeType _nodeType;

    Handle<Material> _materialInstance{ INVALID_HANDLE<Material> };
    // Material clones are cached by name and can be shared by several nodes.
    std::optional<float3> _emissiveOverride;
    ShaderBuffer* _instanceShaderBuffer{ nullptr };
    RenderingComponent* _preparationOwner{ nullptr };
    ShaderBuffer* _instanceCountSource{ nullptr };
    U32 _instanceCountElement{ 0u };
    ViewAttachment _viewAttachment{};
    PlayerIndex _hiddenFromPlayer = ViewAttachment::NO_PLAYER;
    RenderCallback _reflectionCallback{};
    RenderCallback _refractionCallback{};
    std::unique_ptr<PlanarReflector> _mirrorPass;

    IM::LineDescriptor _axisGizmoLinesDescriptor;
    IM::LineDescriptor _skeletonLinesDescriptor;
    IM::OBBDescriptor _selectionGizmoDescriptor;

    SharedMutex _renderPackagesLock;

    NodeDrawCommands _drawCommands;
    std::pair<Handle<Texture>, SamplerDescriptor> _reflectionPlanar{INVALID_HANDLE<Texture>, {}};
    std::pair<Handle<Texture>, SamplerDescriptor> _refractionPlanar{INVALID_HANDLE<Texture>, {}};
    std::pair<Handle<Texture>, SamplerDescriptor> _reflectionCube{ INVALID_HANDLE<Texture>, {} };
    std::pair<Handle<Texture>, SamplerDescriptor> _refractionCube{ INVALID_HANDLE<Texture>, {} };

    std::atomic_size_t _indexBufferOffsetCount{0u}; ///< Number of indices to skip in the batched index buffer
    std::array<std::pair<size_t, size_t>, MAX_LOD_LEVEL> _lodIndexOffsets{};
    std::array<U8, to_base(RenderStage::COUNT)> _lodLevels{};
    std::array<std::pair<bool, U8>, to_base(RenderStage::COUNT)> _lodLockLevels{};
    RenderPackageTable _renderPackages;

    NodeIndirectionData _indirectionData{};
    NodePreparationState _preparationState{};

    float2 _renderRange;

    U32 _indirectionBufferEntry{ NodeIndirectionData::INVALID_IDX };
    U32 _drawnSnapCount{ 0u }; //< TransformComponent::Values::_snapCount of the pose that was drawn last
    std::atomic<U32> _renderMask{ 0u };
    std::atomic<U32> _lodCountedView{ 0u };
    float3 _reflectionProbePosition{ VECTOR3_ZERO };


    std::atomic<U8> _displayLoDLevel{ 0u };
    U8 _lodCounterGroup{ NO_LOD_COUNTER_GROUP };
    bool _selectionGizmoDirty{ true };
    bool _planarReflector{ false };
    bool _planarRefractor{ false };
    NodeViews _listedViews{ NodeViews::NONE };
    std::atomic<bool> _updateReflection{ false }; ///< Written with _renderPackagesLock held
    std::atomic<bool> _updateRefraction{ false }; ///< Written with _renderPackagesLock held
    U32 _materialUpdateMask{ to_base(MaterialUpdateResult::OK) };
    U64 _materialCoverageRevision{0u};
    U64 _nodeCoverageRevision{0u};
    SceneNodeRenderState _drawStateOverrides{};
    bool _worldAOParticipant{false};
    U64 _worldAOPolicyRevision{U64_MAX};

END_COMPONENT(Rendering);

namespace Attorney
{

class RenderingCompRenderPass
{
     /// Returning true or false controls our reflection/refraction budget only. 
     /// Return true if we executed an external render pass (e.g. water planar reflection)
     /// Return false for no or non-expensive updates (e.g. selected the nearest probe)
    [[nodiscard]] static bool updateReflection(RenderingComponent& renderable,
                                               const ReflectorType reflectorType,
                                               const U16 reflectionIndex,
                                               const bool inBudget,
                                               Camera* camera,
                                               GFX::CommandBuffer& bufferInOut,
                                               GFX::MemoryBarrierCommand& memCmdInOut)
    {
        return renderable.updateReflection(reflectorType, reflectionIndex, inBudget, camera, bufferInOut, memCmdInOut);
    }

    /// Return true if we executed an external render pass (e.g. water planar refraction)
    /// Return false for no or non-expensive updates (e.g. selected the nearest probe)
    [[nodiscard]] static bool updateRefraction(RenderingComponent& renderable,
                                               const RefractorType refractorType,
                                               const U16 refractionIndex,
                                               const bool inBudget,
                                               Camera* camera,
                                               GFX::CommandBuffer& bufferInOut,
                                               GFX::MemoryBarrierCommand& memCmdInOut)
    {
        return renderable.updateRefraction(refractorType, refractionIndex, inBudget, camera, bufferInOut, memCmdInOut);
    }

    [[nodiscard]] static bool prepareDrawPackage(RenderingComponent& renderable,
                                                 const CameraSnapshot& cameraSnapshot,
                                                 const SceneRenderState& sceneRenderState,
                                                 RenderStagePass renderStagePass,
                                                 GFX::MemoryBarrierCommand& postDrawMemCmd,
                                                 const bool refreshData)
    {
        return renderable.prepareDrawPackage(cameraSnapshot, sceneRenderState, renderStagePass, postDrawMemCmd, refreshData);
    }

    static void countDisplayLoD(RenderingComponent& renderable, const U32 displayView) noexcept
    {
        renderable.countDisplayLoD(displayView);
    }

    [[nodiscard]] static bool hasDrawCommands(RenderingComponent& renderable) noexcept
    {
        return renderable.hasDrawCommands();
    }

    [[nodiscard]] static RenderingComponent* preparationOwner(const RenderingComponent& renderable) noexcept
    {
        return renderable._preparationOwner;
    }

    [[nodiscard]] static std::pair<ShaderBuffer*, U32> instanceCountSource(const RenderingComponent& renderable) noexcept
    {
        return { renderable._instanceCountSource, renderable._instanceCountElement };
    }

    [[nodiscard]] static RenderPackage& prepareDependency(RenderingComponent& owner,
                                                          const CameraSnapshot& cameraSnapshot,
                                                          const RenderStagePass& renderStagePass,
                                                          GFX::MemoryBarrierCommand& postDrawMemCmd)
    {
        return owner.prepareDependency(cameraSnapshot, renderStagePass, postDrawMemCmd);
    }

    static void retrieveDrawCommands(RenderingComponent& renderable, const RenderStagePass stagePass, const U32 cmdOffset, DrawCommandContainer& cmdsInOut)
    {
        renderable.retrieveDrawCommands(stagePass, cmdOffset, cmdsInOut);
    }

    friend class Divide::RenderPass;
    friend class Divide::RenderQueue;
    friend class Divide::RenderPassExecutor;
};

class RenderingCompRenderBin
{
    static void postRender(RenderingComponent* renderable,
                           const SceneRenderState& sceneRenderState,
                           const RenderStagePass renderStagePass,
                           GFX::CommandBuffer& bufferInOut)
    {
        renderable->postRender(sceneRenderState, renderStagePass, bufferInOut);
    }

    [[nodiscard]] static RenderPackage& getDrawPackage(RenderingComponent* renderable, const RenderStagePass renderStagePass)
    {
        return renderable->getDrawPackage(renderStagePass);
    }

    [[nodiscard]] static std::array<PoolHandle, 2u> getGeometrySortKey(RenderingComponent* renderable)
    {
        const std::span<const GenericDrawCommand> commands = renderable->_drawCommands.commands();
        if (!commands.empty())
        {
            const GenericDrawCommand& command = commands.front();
            if (command._sourceBuffers != nullptr && command._sourceBuffersCount == 2u)
            {
                return { command._sourceBuffers[0], command._sourceBuffers[1] };
            }
        }

        return {};
    }

    friend class Divide::RenderBin;
    friend struct Divide::RenderBinItem;
};

class RenderingCompRenderPassExecutor
{

    [[nodiscard]] static bool claimNodePreparation( RenderingComponent* const renderable, const U8 dataType, const U64 epoch ) noexcept
    {
        return renderable->_preparationState.claim( dataType, epoch );
    }

    /// False if the node jumped since it was last drawn, or was never drawn. Only for the worker that claimed the node
    [[nodiscard]] static bool continuesDrawnPose( RenderingComponent* const renderable, const U32 snapCount ) noexcept
    {
        return std::exchange( renderable->_drawnSnapCount, snapCount ) == snapCount;
    }

    static void setIndirectionBufferEntry(RenderingComponent* renderable, const U32 indirectionBufferEntry) noexcept
    {
        renderable->_indirectionBufferEntry = indirectionBufferEntry;
    }

    [[nodiscard]] static U32 getIndirectionBufferEntry(RenderingComponent* const renderable) noexcept
    {
        return renderable->_indirectionBufferEntry;
    }

    [[nodiscard]] static const NodeIndirectionData& getIndirectionNodeData(RenderingComponent* const renderable) noexcept
    {
        return renderable->_indirectionData;
    }

    static void setTransformIDX(RenderingComponent* const renderable, const U32 transformIDX) noexcept
    {
        renderable->_indirectionData._transformIDX = transformIDX;
    }

    static void setMaterialIDX(RenderingComponent* const renderable, const U32 materialIDX) noexcept
    {
        renderable->_indirectionData._materialIDX = materialIDX;
    }

    static void setReflectionProbePosition(RenderingComponent* const renderable, const float3& position) noexcept
    {
        renderable->_reflectionProbePosition = position;
    }

    static void getCommandBuffer(RenderingComponent* renderable, RenderPackage* const pkg, UniformDataSnapshots& uniformSnapshots, GFX::CommandBuffer& bufferInOut, const Pipeline* pipelineOverride = nullptr)
    {
        renderable->getCommandBuffer(pkg, uniformSnapshots, bufferInOut, pipelineOverride);
    }

    [[nodiscard]] static RenderPackage& getDrawPackage(RenderingComponent* renderable, const RenderStagePass& stagePass)
    {
        return renderable->getDrawPackage(stagePass);
    }

    friend class Divide::RenderPassExecutor;
};

class RenderingComponentSGN
{
    static void onParentUsageChanged(const RenderingComponent& comp, const NodeUsageContext context)
    {
        comp.onParentUsageChanged(context);
    }

    friend class Divide::SceneGraphNode;
};
}  // namespace Attorney
}  // namespace Divide

#endif //DVD_RENDERING_COMPONENT_H_
