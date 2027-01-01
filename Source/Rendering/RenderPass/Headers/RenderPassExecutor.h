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

#pragma once
#ifndef DVD_RENDER_PASS_EXECUTOR_H_
#define DVD_RENDER_PASS_EXECUTOR_H_

#include "NodeBufferedData.h"
#include "RenderPass.h"
#include "RenderBin.h"
#include "RenderQueue.h"
#include "Core/Headers/RingBuffer.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Platform/Video/Headers/RenderPackage.h"
#include "Platform/Video/Headers/UniformDataSnapshots.h"
#include "Rendering/RenderPass/Headers/RenderPassCuller.h"
#include "Rendering/Lighting/Headers/LightUploadState.h"

namespace Divide {
struct PerPassData;
struct RenderStagePass;
struct RenderPassParams;

class RenderTarget;
class ShaderProgram;
class RenderPassManager;
class RenderingComponent;

namespace Animation {
    class SkinPaletteTable;
}

namespace GFX {
    class CommandBuffer;
}

FWD_DECLARE_MANAGED_CLASS(RenderQueue);
FWD_DECLARE_MANAGED_CLASS(ShaderBuffer);

class RenderPassExecutor
{
public:
    static constexpr size_t INVALID_MAT_HASH = SIZE_MAX;
    static constexpr size_t INVALID_TEX_HASH = SIZE_MAX;

    struct BufferUpdateRange
    {
        U32 _firstIDX{ U32_MAX };
        U32 _lastIDX{ 0u };

        U32 range() const noexcept;
        void reset() noexcept;
        void alignStart( size_t elementSize, size_t alignment ) noexcept;

        bool operator==(const BufferUpdateRange&) const = default;
    };

    [[nodiscard]] static BufferUpdateRange TakeBufferUpdateRange( BufferUpdateRange& pending,
                                                                  std::span<BufferUpdateRange> slots,
                                                                  size_t slotIndex ) noexcept;
    [[nodiscard]] static U16 BufferQueueLengthForPlayers( U8 playerCount ) noexcept;

    class IndirectCommandBufferTracker
    {
    public:
        static constexpr U16 QUEUE_LENGTH = Config::MAX_FRAMES_IN_FLIGHT + U16_ONE;

        IndirectCommandBufferTracker() = default;
        explicit IndirectCommandBufferTracker( const U32 initialPassCapacity ) noexcept
            : _passCapacity( initialPassCapacity )
        {
        }

        /// Entries each pass can record into its slice of a regular page. A pass that needs more uses an overflow page.
        /// The capacity only changes in beginFrame(), so every pass of a frame sees the same value.
        [[nodiscard]] U32 passCapacity() const noexcept { return _passCapacity; }

        /// `extraRecordCount` returns the entries appended after the commands (instance count patch records) once `record` has run,
        /// so the page decision covers everything that is written at the pass offset.
        template<typename RecordCommands, typename ExtraRecordCount>
        [[nodiscard]] static U32 CollectCommands( const U32 passCapacity,
                                                  const U16 passIndex,
                                                  DrawCommandContainer& commands,
                                                  RecordCommands&& record,
                                                  ExtraRecordCount&& extraRecordCount )
        {
            commands.clear();
            const U32 regularOffset = passCapacity * passIndex;
            record( regularOffset );
            if ( commands.size() + extraRecordCount() <= passCapacity )
            {
                return regularOffset;
            }

            const size_t count = commands.size();
            commands.clear();
            record( 0u );
            if ( commands.size() != count )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Indirect commands changed during preparation" );
            }
            return 0u;
        }

        [[nodiscard]] static bool TryOverflowCapacity( const U32 commandCount,
                                                       const size_t alignment,
                                                       const size_t maxBytes,
                                                       U32& capacityOut ) noexcept
        {
            if ( commandCount == 0u || alignment == 0u )
            {
                return false;
            }

            size_t common = alignment;
            size_t divisor = sizeof( IndirectIndexedDrawCommand );
            while ( divisor != 0u )
            {
                const size_t remainder = common % divisor;
                common = divisor;
                divisor = remainder;
            }

            const size_t elementAlignment = alignment / common;
            const size_t remainder = to_size( commandCount ) % elementAlignment;
            const size_t padding = remainder == 0u ? 0u : elementAlignment - remainder;
            if ( padding > to_size( U32_MAX ) - commandCount )
            {
                return false;
            }
            const size_t capacity = to_size( commandCount ) + padding;
            if ( capacity > maxBytes / sizeof( IndirectIndexedDrawCommand ) )
            {
                return false;
            }
            capacityOut = to_U32( capacity );
            return true;
        }

        struct Allocation
        {
            size_t _pageIndex;
            U16 _queueIndex;
            bool _overflow;
        };

        /// Applies the pass capacity growth requested by earlier frames. Returns true when the capacity changed, which
        /// means the regular pages sized for the old capacity must be replaced before they are used again.
        /// `maxPassCapacity` caps the growth (the device's storage buffer size limit); demand beyond it keeps using overflow pages.
        [[nodiscard]] bool beginFrame( const U32 maxPassCapacity = U32_MAX ) noexcept
        {
            _passUses.fill( 0u );
            _overflowUses = 0u;
            _slots.incQueue();
            _frameStarted = true;

            if ( _demandedCapacity <= _passCapacity )
            {
                return false;
            }

            const U32 grown = std::min( to_U32( HighWaterCapacity( _passCapacity, _demandedCapacity ) ), std::max( maxPassCapacity, _passCapacity ) );
            if ( grown == _passCapacity )
            {
                return false;
            }
            _passCapacity = grown;
            return true;
        }

        [[nodiscard]] Allocation acquire( const U16 passIndex, const U32 commandCount ) noexcept
        {
            if ( !_frameStarted || passIndex >= _passUses.size() )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Invalid indirect command pass or missing frame preparation" );
            }
            const bool overflow = commandCount > _passCapacity;
            if ( overflow )
            {
                _demandedCapacity = std::max( _demandedCapacity, commandCount );
            }
            return { overflow ? _overflowUses++ : _passUses[passIndex]++, _slots.queueIndex(), overflow };
        }

    private:
        RingBuffer _slots{ QUEUE_LENGTH };
        U32 _passCapacity = Config::NodeCapacity::INITIAL_NODE_CAPACITY;
        U32 _demandedCapacity = 0u;
        std::array<size_t, U8_MAX + 1u> _passUses{};
        size_t _overflowUses = 0u;
        bool _frameStarted = false;
    };

    struct MaterialLookupInfo
    {
        // Remove materials that haven't been indexed in this amount of frames to make space for new ones
        static constexpr size_t MAX_FRAME_LIFETIME = 6u;

        size_t _hash{ INVALID_MAT_HASH };
        size_t _framesSinceLastUsed{ MAX_FRAME_LIFETIME };
    };

    template<typename DataContainer, typename FreeListContainer>
    struct PerNodeData
    {
        DataContainer _gpuData{};

        SharedMutex _freeListLock;
        FreeListContainer _freeList{};
    };

    /// One slot per live RenderingComponent. The free list is the source of truth for how many slots exist and only changes under
    /// `_freeListLock`. `_gpuData` is what render workers write into, so it only grows in PrepareGPUBuffers, before any worker of the frame
    /// starts. A slot handed out after that point is not backed by `_gpuData` until the next PrepareGPUBuffers.
    using BufferTransformData = PerNodeData<vector<NodeTransformData>, vector<bool>>;

    struct BufferIndirectionData : PerNodeData<vector<NodeIndirectionData>, vector<bool>>
    {
        /// (indirection slot, transform slot) links of slots that `_gpuData` did not back yet when they were created. Guarded by `_freeListLock`
        vector<std::pair<U32, U32>> _pendingTransformLinks{};
    };

    using BufferMaterialData = PerNodeData<fixed_vector<NodeMaterialData, Config::MAX_CONCURRENT_MATERIALS, false>,
                                           fixed_vector<MaterialLookupInfo, Config::MAX_CONCURRENT_MATERIALS, false>>;

    /// The GPU-side copy of Material::ExtensionPool(), grown on demand
    struct BufferMaterialExtensionData
    {
        vector<float4> _gpuData;
    };

    static constexpr U64 EMPTY_PACKED_UPDATE_RANGE = (to_U64( U32_MAX ) << 32u);

    template<typename DataContainer>
    struct ExecutorBuffer
    {
        DataContainer _data;

        std::atomic<U64> _pendingUpdateRange{ EMPTY_PACKED_UPDATE_RANGE };
        std::array<BufferUpdateRange, (Config::MAX_FRAMES_IN_FLIGHT + 1u) * Config::MAX_LOCAL_PLAYER_COUNT> _slotUpdateRanges{};

        ShaderBuffer_uptr _gpuBuffer{ nullptr };
    };

public:
    enum class OITCompositionVariant : U8
    {
        COLOUR,
        COLOUR_MSAA,
        COLOUR_NORMALS,
        COLOUR_NORMALS_MSAA,
        COUNT
    };

    using OITCompositionShaders = std::array<Handle<ShaderProgram>, to_base( OITCompositionVariant::COUNT )>;

    [[nodiscard]] static constexpr OITCompositionVariant SelectOITCompositionVariant( const bool writeNormals, const bool useMSAA ) noexcept
    {
        if ( writeNormals )
        {
            return useMSAA ? OITCompositionVariant::COLOUR_NORMALS_MSAA : OITCompositionVariant::COLOUR_NORMALS;
        }
        return useMSAA ? OITCompositionVariant::COLOUR_MSAA : OITCompositionVariant::COLOUR;
    }

    /// OIT accumulation draws mark every sample they cover. Depth-only targets ignore the stencil state.
    static constexpr void ConfigureOITCoverageMark( RenderStateBlock& state ) noexcept
    {
        state._stencilEnabled = true;
        state._stencilFunc = ComparisonFunction::ALWAYS;
        state._stencilRef = Config::Stencil::OIT_COVERAGE_BIT;
        state._stencilWriteMask = Config::Stencil::OIT_COVERAGE_BIT;
        state._stencilFailOp = StencilOperation::KEEP;
        state._stencilZFailOp = StencilOperation::KEEP;
        state._stencilPassOp = StencilOperation::REPLACE;
    }

    /// The OIT composite runs only on marked samples. Unmarked samples have full revealage, so the shader would discard them anyway.
    static constexpr void ConfigureOITCompositeStencilTest( RenderStateBlock& state ) noexcept
    {
        state._stencilEnabled = true;
        state._stencilFunc = ComparisonFunction::EQUAL;
        state._stencilRef = Config::Stencil::OIT_COVERAGE_BIT;
        state._stencilMask = Config::Stencil::OIT_COVERAGE_BIT;
        state._stencilWriteMask = 0u;
        state._stencilFailOp = StencilOperation::KEEP;
        state._stencilZFailOp = StencilOperation::KEEP;
        state._stencilPassOp = StencilOperation::KEEP;
    }

    [[nodiscard]] static constexpr U32 HighlightChannelBits( const U8 channel ) noexcept
    {
        return to_U32( channel ) << Config::Stencil::HIGHLIGHT_CHANNEL_SHIFT;
    }

    static constexpr void ConfigureHighlightMark( RenderStateBlock& state, const U8 channel ) noexcept
    {
        state._colourWrite = P32_FLAGS_FALSE;
        state._depthTestEnabled = false;
        state._depthWriteEnabled = false;
        state._stencilEnabled = true;
        state._stencilFunc = ComparisonFunction::GEQUAL;
        state._stencilRef = HighlightChannelBits( channel );
        state._stencilMask = Config::Stencil::HIGHLIGHT_CHANNEL_MASK;
        state._stencilWriteMask = Config::Stencil::HIGHLIGHT_CHANNEL_MASK | Config::Stencil::OIT_COVERAGE_BIT;
        state._stencilFailOp = StencilOperation::KEEP;
        state._stencilZFailOp = StencilOperation::KEEP;
        state._stencilPassOp = StencilOperation::REPLACE;
    }

    static constexpr void ConfigureHighlightOutline( RenderStateBlock& state, const U8 channel ) noexcept
    {
        ConfigureHighlightMark( state, channel );
        state._stencilFunc = ComparisonFunction::GREATER;
        state._stencilRef = HighlightChannelBits( channel ) | Config::Stencil::OIT_COVERAGE_BIT;
    }

    static constexpr void ConfigureHighlightFill( RenderStateBlock& state, const U8 channel ) noexcept
    {
        state._depthTestEnabled = false;
        state._depthWriteEnabled = false;
        state._stencilEnabled = true;
        state._stencilFunc = ComparisonFunction::EQUAL;
        state._stencilRef = HighlightChannelBits( channel ) | Config::Stencil::OIT_COVERAGE_BIT;
        state._stencilMask = Config::Stencil::HIGHLIGHT_CHANNEL_MASK | Config::Stencil::OIT_COVERAGE_BIT;
        state._stencilWriteMask = 0u;
        state._stencilFailOp = StencilOperation::KEEP;
        state._stencilZFailOp = StencilOperation::KEEP;
        state._stencilPassOp = StencilOperation::KEEP;
    }

    [[nodiscard]] static constexpr bool UsesScreenSpaceReflections( const RenderStage stage, const bool enabled ) noexcept
    {
        return stage == RenderStage::DISPLAY && enabled;
    }

    template<typename Owner, typename Package, typename Callback>
    static void VisitPreparationOwners( vector<std::pair<Owner*, Package*>>& owners, Callback&& callback )
    {
        std::sort( owners.begin(), owners.end(), []( const auto& lhs, const auto& rhs )
        {
            return std::less<Owner*>{}( lhs.first, rhs.first );
        } );
        for ( size_t i = 0u; i < owners.size(); )
        {
            Owner* owner = owners[i].first;
            Package* prepared = nullptr;
            do
            {
                if ( owners[i].second != nullptr )
                {
                    prepared = owners[i].second;
                }
                ++i;
            }
            while ( i < owners.size() && owners[i].first == owner );
            callback( *owner, prepared );
        }
    }

    /// Visits the highlighted nodes in bins that the pass skips. Outlines draw them with that pass's packages.
    template<typename Callback>
    static void VisitHighlightOnlyNodes( const VisibleNodeList<>& nodes, const RenderStagePass stagePass, Callback&& callback )
    {
        const RenderQueue::PopulateQueueParams drawnBins = RenderQueue::PopulateQueueParams::DrawnBins( stagePass );
        for ( size_t i = 0u; i < nodes.size(); ++i )
        {
            const VisibleNode& node = nodes.node( i );
            if ( node._highlightChannel != Config::Stencil::NO_HIGHLIGHT_CHANNEL && !drawnBins.includes( node._binType ) )
            {
                callback( node );
            }
        }
    }

    explicit RenderPassExecutor(RenderPassManager& parent, GFXDevice& context, RenderStage stage, U8 lane = 0u, U8 laneCount = 1u);

    void doCustomPass(PlayerIndex idx, Camera* camera, RenderPassParams params, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut);
    void doCustomPass(PlayerIndex idx, const CameraSnapshot& camera, const Frustum& frustum, RenderPassParams params,
                      LightDataBinding lightData, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut,
                      bool independentView = true);
    [[nodiscard]] RenderPass::PassData passData() noexcept
    {
        return { &_lastCommandCount, &_lastNodeCount, &_uniforms };
    }
    static void PostInit(GFXDevice& context,
                         const OITCompositionShaders& OITShaders,
                         Handle<ShaderProgram> ResolveGBufferShaderMS,
                         Handle<ShaderProgram> HighlightFillShader);

    static void ResizeGPUBuffers(GFXDevice& context, size_t indirectionCount, size_t transformCount, size_t materialCount, U16 ringLength);
    static void FlushBuffersToGPU(GFX::MemoryBarrierCommand& memCmdInOut);
    static void PrepareGPUBuffers(GFXDevice& context, U8 playerCount);
    /// Uploads this frame's skin palettes. Call it once per frame, before any render worker of the frame starts.
    static void PrepareSkinPalettes(GFXDevice& context);
    /// Filled between beginFrame and PrepareSkinPalettes, then read only until the next frame
    [[nodiscard]] static Animation::SkinPaletteTable& SkinPalettes() noexcept { return s_skinPalettes; }
    /// This frame's palettes on the GPU. Never null.
    [[nodiscard]] static ShaderBuffer* SkinPaletteBuffer() noexcept { return s_skinPaletteBuffer.get(); }
    void prepareCommandBuffers(PlayerIndex index);
    static void OnStartup(GFXDevice& gfx);
    static void OnShutdown(GFXDevice& gfx);

private:
    struct ParseResult
    {
        bool _updateBuffer{false};
        bool _updateIndirection{false};
    };

    struct PreparedNodeData
    {
        size_t _visibleNodeCount;
        ShaderBuffer* _commandBuffer;
    };

    // Returns false if we skipped the pre-pass step
    void prePass(const RenderPassParams& params,
                 const CameraSnapshot& cameraSnapshot,
                 GFX::CommandBuffer& bufferInOut,
                 GFX::MemoryBarrierCommand& memCmdInOut);

    void occlusionPass(ShaderBuffer& commandBuffer,
                       const CameraSnapshot& cameraSnapshot,
                       size_t visibleNodeCount,
                       const RenderTargetID& sourceDepthBuffer,
                       const RenderTargetID& targetHiZBuffer,
                       GFX::CommandBuffer& bufferInOut);

    void mainPass(const RenderPassParams& params,
                  const CameraSnapshot& cameraSnapshot,
                  RenderTarget& target,
                  bool prePassExecuted,
                  bool hasHiZ,
                  GFX::CommandBuffer& bufferInOut,
                  GFX::MemoryBarrierCommand& memCmdInOut);

    /// Adds alpha-tested geometry to the opaque pre-pass depth, so that its colour pass shades only what is visible.
    void alphaTestedDepthPass(const RenderPassParams& params,
                              const CameraSnapshot& cameraSnapshot,
                              GFX::CommandBuffer& bufferInOut,
                              GFX::MemoryBarrierCommand& memCmdInOut);

    /// Draws alpha-tested geometry before the opaque main pass. It writes velocity for the display stage, and its own depth
    /// for stages without an alpha-tested depth pass.
    void alphaTestedPass(const RenderPassParams& params,
                         const CameraSnapshot& cameraSnapshot,
                         RenderTarget& target,
                         bool prePassExecuted,
                         bool hasHiZ,
                         GFX::CommandBuffer& bufferInOut,
                         GFX::MemoryBarrierCommand& memCmdInOut);

    void bindColourPassResources(const RenderPassParams& params,
                                 RenderTarget& target,
                                 bool prePassExecuted,
                                 bool hasHiZ,
                                 GFX::CommandBuffer& bufferInOut) const;

    void transparencyPass(const RenderPassParams& params,
                          const CameraSnapshot& cameraSnapshot,
                          GFX::CommandBuffer& bufferInOut,
                          GFX::MemoryBarrierCommand& memCmdInOut );

    void woitPass(const RenderPassParams& params,
                  const CameraSnapshot& cameraSnapshot,
                  GFX::CommandBuffer& bufferInOut,
                  GFX::MemoryBarrierCommand& memCmdInOut );

    void highlightPass(const RenderPassParams& params,
                       const CameraSnapshot& cameraSnapshot,
                       const RenderTarget& target,
                       GFX::CommandBuffer& bufferInOut,
                       GFX::MemoryBarrierCommand& memCmdInOut);

    void prepareRenderQueues(const RenderPassParams& params,
                             const CameraSnapshot& cameraSnapshot,
                             RenderBinContent content,
                             RenderingOrder renderOrder,
                             GFX::CommandBuffer& bufferInOut,
                             GFX::MemoryBarrierCommand& memCmdInOut);

    ParseResult processVisibleNodeTransform(RenderingComponent* rComp, D64 interpolationFactor, U32& transformIDXOut);
    [[nodiscard]] static bool NodeNeedsUpdate( RenderingComponent* rComp, U8 dataType );
    [[nodiscard]] static bool HasBackedPerNodeSlots( RenderingComponent* rComp );

    // Returns true on a cache hit
    ParseResult processVisibleNodeMaterial( RenderingComponent* rComp, U32& materialIDXOut, U32& indirectionIDXOut );

    PreparedNodeData buildDrawCommands(PlayerIndex index,
                                       const RenderPassParams& params,
                                       bool doPrePass,
                                       bool doOITPass,
                                       bool drawTranslucents,
                                       GFX::CommandBuffer& bufferInOut,
                                       GFX::MemoryBarrierCommand& memCmdInOut);

    PreparedNodeData prepareNodeData(PlayerIndex index,
                                     const RenderPassParams& params,
                                     const CameraSnapshot& cameraSnapshot,
                                     bool hasInvalidNodes,
                                     const bool doPrePass,
                                     const bool doOITPass,
                                     const bool drawTranslucents,
                                     GFX::CommandBuffer& bufferInOut,
                                     GFX::MemoryBarrierCommand& memCmdInOut);

    [[nodiscard]] U32 renderQueueSize() const;

    void resolveMainScreenTarget(const RenderPassParams& params, GFX::CommandBuffer& bufferInOut) const;

    [[nodiscard]] bool validateNodesForStagePass(RenderStagePass stagePass, bool* pendingShaderOut);
    void parseTransformRange(RenderBin::SortedQueue& queue, U32 start, U32 end, const PlayerIndex index, D64 interpolationFactor);
    void parseMaterialRange(RenderBin::SortedQueue& queue, U32 start, U32 end);
    [[nodiscard]] ShaderBuffer_uptr createCommandBuffer(PlayerIndex index, size_t pageIndex, U32 overflowCapacity = 0u) const;
    /// Largest per-pass capacity whose regular page still fits a storage buffer on this device
    [[nodiscard]] U32 maxPassCapacity() const;
    /// Appends instance-count patch records after the draw commands. Returns the total number of entries to upload.
    [[nodiscard]] U32 appendInstanceCountRecords(U32 cmdCount);
    /// Clamps the current pass's draw instance counts to the GPU-written counts of their sources.
    void patchInstanceCounts(ShaderBuffer& commandBuffer, GFX::CommandBuffer& bufferInOut);

private:
    friend class RenderingComponent;
    static void OnRenderingComponentCreation(RenderingComponent* rComp);
    static void OnRenderingComponentDestruction(RenderingComponent* rComp);

private:
    RenderPassManager& _parent;
    GFXDevice& _context;
    const RenderStage _stage;
    const U8 _lane;
    const U8 _laneCount;

    bool _lightsUploaded = false;
    U32 _lastCommandCount = 0u;
    U32 _lastNodeCount = 0u;
    U32 _displayLoDView = 0u;
    UniformData _uniforms;

    RenderQueue_uptr _renderQueue{nullptr};
    LightDataBinding _lightDataBinding{};
    const CameraSnapshot* _viewCamera{ nullptr }; // Set only while drawing a local player's own view
    UniformDataSnapshots _occlusionSnapshots;
    /// Recorded draws read these copies of their packages' uniforms, which later player passes prepare again
    UniformDataSnapshots _drawSnapshots;
    RenderBin::SortedQueues _sortedQueues{};
    DrawCommandContainer _drawCommands{};
    RenderQueuePackages _renderQueuePackages{};
    vector<std::pair<RenderingComponent*, RenderPackage*>> _preparationOwners{};
    vector<RenderPackage*> _preparedPackages{};
    vector<BufferLocks> _partitionBufferLocks{};
    BufferLocks _computeBatchRanges{};

    struct HighlightDraw
    {
        RenderingComponent* _rComp{ nullptr };
        RenderPackage* _pkg{ nullptr };
        const Pipeline* _markPipeline{ nullptr };
        const Pipeline* _outlinePipeline{ nullptr };
        bool _usesMainPassTargets{ false };
    };
    vector<HighlightDraw> _highlightDraws{};

    struct InstanceCountPatch
    {
        ShaderBuffer* _source{ nullptr };
        U32 _commandIndex{ 0u };
        U32 _element{ 0u };
    };
    struct InstanceCountPatchRange
    {
        ShaderBuffer* _source{ nullptr };
        U32 _recordOffset{ 0u };
        U32 _recordCount{ 0u };
    };
    vector<InstanceCountPatch> _instanceCountPatches{};
    vector<InstanceCountPatchRange> _instanceCountPatchRanges{};

    struct PlayerCommandBuffers
    {
        IndirectCommandBufferTracker _tracker;
        vector<ShaderBuffer_uptr> _pages;
        vector<ShaderBuffer_uptr> _overflowPages;
    };
    std::array<PlayerCommandBuffers, Config::MAX_LOCAL_PLAYER_COUNT> _commandBuffers;

    static ExecutorBuffer<BufferMaterialData>    s_materialBuffer;
    static ExecutorBuffer<BufferTransformData>   s_transformBuffer;
    static ExecutorBuffer<BufferIndirectionData> s_indirectionBuffer;
    static ExecutorBuffer<BufferMaterialExtensionData> s_materialExtensionBuffer;
    static std::atomic<size_t>                   s_materialUsedSlotBound;
    static Animation::SkinPaletteTable           s_skinPalettes;
    static ShaderBuffer_uptr                     s_skinPaletteBuffer;
    /// Protects this frame's palettes until the draws of every view that reads them have finished
    static BufferLock                            s_skinPaletteLock;

    VisibleNodeList<> _visibleNodesCache;

    static void SyncMaterialExtensionBuffer(GFXDevice& context, U16 ringLength);

    static bool s_globalDataInit;

    static std::array<Pipeline*, to_base( OITCompositionVariant::COUNT )> s_OITCompositionPipelines;
    static Pipeline* s_ResolveGBufferPipeline;
    static std::array<Pipeline*, Config::Stencil::HIGHLIGHT_CHANNEL_COUNT> s_HighlightFillPipelines;
};

FWD_DECLARE_MANAGED_CLASS(RenderPassExecutor);

} //namespace Divide

#endif //DVD_RENDER_PASS_EXECUTOR_H_
