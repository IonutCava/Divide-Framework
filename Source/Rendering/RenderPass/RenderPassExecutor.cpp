// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/RenderPassExecutor.h"
#include "Rendering/RenderPass/Headers/PassFeatures.h"
#include "Core/Memory/Headers/AllocationTracker.h"
#include "Headers/RenderQueue.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Configuration.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"

#include "Graphs/Headers/SceneNode.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "Geometry/Material/Headers/Material.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Managers/Headers/ProjectManager.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RTAttachment.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Headers/GenericDrawCommand.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Shaders/Headers/WarmupRevealGate.h"
#include "Platform/Video/Headers/RenderStateBlock.h"

#include "Rendering/Headers/Renderer.h"
#include "Rendering/Headers/SkinnedVertexPool.h"
#include "Rendering/Lighting/Headers/ShadowCasterBounds.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "Scenes/Headers/SceneState.h"
#include "Scenes/Headers/Scene.h"

#include "ECS/Components/Headers/AnimationComponent.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/SelectionComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Utility/Headers/Localization.h"


namespace Divide
{
    namespace
    {
        [[nodiscard]] bool DrawsDepthFirst( const RenderingComponent& rComp, const RenderStage stage )
        {
            const Handle<Material> material = rComp.getMaterialInstance();
            return material != INVALID_HANDLE<Material> && Get( material )->hasAlphaTestedDepthPass( stage );
        }

        [[nodiscard]] bool SkipsPrePass( const RenderingComponent& rComp, const RenderBinType binType, const RenderStagePass stagePass )
        {
            // Only the bin it applies to needs its material
            return binType == RenderBinType::ALPHA_TESTED &&
                   RenderQueue::PopulateQueueParams::SkipsPrePass( stagePass, binType, DrawsDepthFirst( rComp, stagePass._stage ) );
        }

        // Use to partition parallel jobs
        constexpr U32 g_nodesPerPrepareDrawPartition = 64u;
        U64 g_nodePreparationEpoch = 0u;

        const std::array<float4, Config::Stencil::HIGHLIGHT_CHANNEL_COUNT> HIGHLIGHT_COLOURS
        {
            float4{ 0.f,   0.f,   0.f,   0.f }, // None
            float4{ 0.f,   0.17f, 1.f,   1.f }, // Team 1: blue
            float4{ 1.f,   0.06f, 0.f,   1.f }, // Team 2: vermilion
            float4{ 1.f,   0.65f, 0.f,   1.f }, // Team 3: yellow
            float4{ 0.75f, 0.1f,  0.6f,  1.f }, // Team 4: purple
            float4{ 0.f,   0.7f,  1.f,   1.f }, // Team 5: cyan
            float4{ 1.f,   1.f,   1.f,   1.f }, // Hovered: white
            float4{ 0.f,   1.f,   0.f,   1.f }  // Selected: green
        };

        constexpr I32 OUTLINE_WIDTH = Config::Stencil::HIGHLIGHT_OUTLINE_WIDTH;
        constexpr I32 OUTLINE_DIAGONAL = (OUTLINE_WIDTH + 1) / 2;
        const std::array<int2, 8> OUTLINE_OFFSETS
        {
            int2{  OUTLINE_WIDTH,     0 },
            int2{ -OUTLINE_WIDTH,     0 },
            int2{  0,                 OUTLINE_WIDTH },
            int2{  0,                -OUTLINE_WIDTH },
            int2{  OUTLINE_DIAGONAL,  OUTLINE_DIAGONAL },
            int2{ -OUTLINE_DIAGONAL,  OUTLINE_DIAGONAL },
            int2{  OUTLINE_DIAGONAL, -OUTLINE_DIAGONAL },
            int2{ -OUTLINE_DIAGONAL, -OUTLINE_DIAGONAL }
        };

        [[nodiscard]] bool SupportsOutline( const SceneGraphNode& node )
        {
            const SceneNodeType type = node.getNode().type();
            return (IsPrimitive( type ) || type == SceneNodeType::TYPE_SUBMESH || type == SceneNodeType::TYPE_WATER) &&
                   !node.hasFlag( SceneGraphNode::Flags::VEGETATION_TREE );
        }

        [[nodiscard]] constexpr bool DrawsHighlights( const RenderStage stage, const bool doPrePass ) noexcept
        {
            return stage == RenderStage::DISPLAY && doPrePass;
        }

        template<typename DataContainer>
        using ExecutorBuffer = RenderPassExecutor::ExecutorBuffer<DataContainer>;

        [[nodiscard]] constexpr U64 PackUpdateRange( const U32 firstIdx, const U32 lastIdx ) noexcept
        {
            return (to_U64( firstIdx ) << 32u) | to_U64( lastIdx );
        }

        [[nodiscard]] constexpr RenderPassExecutor::BufferUpdateRange UnpackUpdateRange( const U64 packed ) noexcept
        {
            return { to_U32( packed >> 32u ), to_U32( packed & 0xFFFFFFFFu ) };
        }

        void UpdateBufferRange( std::atomic<U64>& packedRange, const U32 minIdx, const U32 maxIdx ) noexcept
        {
            U64 current = packedRange.load( std::memory_order_relaxed );
            while ( true )
            {
                const U32 curFirst = to_U32( current >> 32u );
                const U32 curLast = to_U32( current & 0xFFFFFFFFu );
                const U32 nextFirst = std::min( curFirst, minIdx );
                const U32 nextLast = std::max( curLast, maxIdx );
                if ( nextFirst == curFirst && nextLast == curLast )
                {
                    return;
                }

                const U64 desired = PackUpdateRange( nextFirst, nextLast );
                if ( packedRange.compare_exchange_weak( current, desired, std::memory_order_acq_rel, std::memory_order_relaxed ) )
                {
                    return;
                }
            }
        }

        /// What the vertex shader reads from: the skinned vertices as a negative number, or else the palette (nodeDataDefinition.cmn)
        [[nodiscard]] F32 SkinningSource( const U32 paletteOffset, const U32 skinnedVertexBase ) noexcept
        {
            return skinnedVertexBase != Animation::SkinnedVertexCache::INVALID_BASE ? -1.f - to_F32( skinnedVertexBase )
                                                                                    : to_F32( paletteOffset );
        }

        void UpdateBufferRange( std::atomic<U64>& packedRange, const U32 idx ) noexcept
        {
            UpdateBufferRange( packedRange, idx, idx );
        }

        template<typename DataContainer>
        void WriteToGPUBuffer( ExecutorBuffer<DataContainer>& executorBuffer, GFX::MemoryBarrierCommand& memCmdInOut )
        {
            PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

            RenderPassExecutor::BufferUpdateRange pending = UnpackUpdateRange(
                executorBuffer._pendingUpdateRange.exchange( RenderPassExecutor::EMPTY_PACKED_UPDATE_RANGE, std::memory_order_acq_rel ) );
            const size_t slotCount = executorBuffer._gpuBuffer->queueLength();
            RenderPassExecutor::BufferUpdateRange uploadRange = RenderPassExecutor::TakeBufferUpdateRange(
                pending,
                std::span{ executorBuffer._slotUpdateRanges }.first( slotCount ),
                executorBuffer._gpuBuffer->queueIndex() );

            if ( uploadRange.range() > 0u )
            {
                uploadRange.alignStart( executorBuffer._gpuBuffer->getPrimitiveSize(),
                                        executorBuffer._gpuBuffer->alignmentRequirement() );

                bufferPtr data = &executorBuffer._data._gpuData[uploadRange._firstIDX];
                memCmdInOut._bufferLocks.push_back( executorBuffer._gpuBuffer->writeData( { uploadRange._firstIDX, uploadRange.range() }, data ) );
            }
        }

        template<typename DataContainer>
        void MarkFullBufferUpload( ExecutorBuffer<DataContainer>& executorBuffer ) noexcept
        {
            std::ranges::fill( executorBuffer._slotUpdateRanges, RenderPassExecutor::BufferUpdateRange{} );
            const U64 fullRange = executorBuffer._data._gpuData.empty()
                ? RenderPassExecutor::EMPTY_PACKED_UPDATE_RANGE
                : PackUpdateRange( 0u, to_U32( executorBuffer._data._gpuData.size() - 1u ) );
            executorBuffer._pendingUpdateRange.store( fullRange, std::memory_order_release );
        }

        [[nodiscard]] size_t LoadMaterialHash( RenderPassExecutor::MaterialLookupInfo& material ) noexcept
        {
            static_assert( alignof( RenderPassExecutor::MaterialLookupInfo ) >= std::atomic_ref<size_t>::required_alignment );
            static_assert( offsetof( RenderPassExecutor::MaterialLookupInfo, _hash ) %
                           std::atomic_ref<size_t>::required_alignment == 0u );
            return std::atomic_ref<size_t>{ material._hash }.load( std::memory_order_acquire );
        }

        void StoreMaterialHash( RenderPassExecutor::MaterialLookupInfo& material, const size_t hash ) noexcept
        {
            std::atomic_ref<size_t>{ material._hash }.store( hash, std::memory_order_release );
        }

        void MarkMaterialUsed( RenderPassExecutor::MaterialLookupInfo& material ) noexcept
        {
            static_assert( alignof( RenderPassExecutor::MaterialLookupInfo ) >= std::atomic_ref<size_t>::required_alignment );
            static_assert( offsetof( RenderPassExecutor::MaterialLookupInfo, _framesSinceLastUsed ) %
                           std::atomic_ref<size_t>::required_alignment == 0u );
            auto ref = std::atomic_ref<size_t>{ material._framesSinceLastUsed };
            if ( ref.load( std::memory_order_relaxed ) != 0u )
            {
                ref.store( 0u, std::memory_order_relaxed );
            }
        }

        struct ClaimedSlot
        {
            U32 _index;
            /// False when `_gpuData` does not hold the slot yet. Only PrepareGPUBuffers grows it.
            bool _backed;
        };

        /// Takes the first free slot of a per-node table, or adds slots when none is free. Added slots come from the high-water growth policy,
        /// so creating components one by one only extends the free list now and then. `onClaimed` runs under the free list lock.
        template<typename DataContainer, typename OnClaimed>
        [[nodiscard]] ClaimedSlot ClaimSlot( ExecutorBuffer<DataContainer>& executorBuffer, OnClaimed&& onClaimed )
        {
            auto& data = executorBuffer._data;
            LockGuard<SharedMutex> w_lock( data._freeListLock );

            size_t slot = 0u;
            while ( slot < data._freeList.size() && !data._freeList[slot] )
            {
                ++slot;
            }
            if ( slot == data._freeList.size() )
            {
                data._freeList.resize( HighWaterCapacity( slot, slot + 1u ), true );
            }
            data._freeList[slot] = false;

            const ClaimedSlot claimed{ to_U32( slot ), slot < data._gpuData.size() };
            onClaimed( claimed );
            return claimed;
        }

        /// Frame start only, before any render worker of the frame runs: backs every slot the free list holds with `_gpuData`.
        /// Returns true when the slot count changed, which means the GPU buffer needs resizing.
        template<typename DataContainer, typename OnGrown>
        [[nodiscard]] bool BackSlots( ExecutorBuffer<DataContainer>& executorBuffer, OnGrown&& onGrown )
        {
            auto& data = executorBuffer._data;
            LockGuard<SharedMutex> w_lock( data._freeListLock );

            if ( data._freeList.size() <= data._gpuData.size() )
            {
                return false;
            }

            data._gpuData.resize( data._freeList.size() );
            onGrown();
            return true;
        }

        template<typename DataContainer>
        void Reset(ExecutorBuffer<DataContainer>& executorBuffer)
        {
            executorBuffer._gpuBuffer.reset();
            {
                LockGuard<SharedMutex> w_lock(executorBuffer._data._freeListLock);
                executorBuffer._data._freeList.clear();
                executorBuffer._data._gpuData.clear();
            }
            executorBuffer._pendingUpdateRange.store( RenderPassExecutor::EMPTY_PACKED_UPDATE_RANGE, std::memory_order_release );
            std::ranges::fill( executorBuffer._slotUpdateRanges, RenderPassExecutor::BufferUpdateRange{} );
        }

        [[nodiscard]] bool HasRenderArea( const RenderPassParams& params ) noexcept
        {
            return params._renderArea.z > 0 && params._renderArea.w > 0;
        }

        [[nodiscard]] Rect<I32> PassArea( const RenderPassParams& params, const RenderTarget& target ) noexcept
        {
            return HasRenderArea( params ) ? params._renderArea : Rect<I32>{ 0, 0, target.getWidth(), target.getHeight() };
        }

        void EnqueueRenderArea( const RenderPassParams& params, GFX::CommandBuffer& bufferInOut )
        {
            if ( HasRenderArea( params ) )
            {
                GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut )->_viewport = params._renderArea;
            }
        }
    }

    bool RenderPassExecutor::s_globalDataInit = false;

    ExecutorBuffer<RenderPassExecutor::BufferMaterialData>    RenderPassExecutor::s_materialBuffer;
    ExecutorBuffer<RenderPassExecutor::BufferTransformData>   RenderPassExecutor::s_transformBuffer;
    ExecutorBuffer<RenderPassExecutor::BufferIndirectionData> RenderPassExecutor::s_indirectionBuffer;
    ExecutorBuffer<RenderPassExecutor::BufferMaterialExtensionData> RenderPassExecutor::s_materialExtensionBuffer;
    std::atomic<size_t>                                       RenderPassExecutor::s_materialUsedSlotBound{ 0u };
    Animation::SkinPaletteTable                               RenderPassExecutor::s_skinPalettes;
    ShaderBuffer_uptr                                         RenderPassExecutor::s_skinPaletteBuffer;
    BufferLock                                                RenderPassExecutor::s_skinPaletteLock;
    
    std::array<Pipeline*, to_base( RenderPassExecutor::OITCompositionVariant::COUNT )> RenderPassExecutor::s_OITCompositionPipelines{};
    Pipeline* RenderPassExecutor::s_ResolveGBufferPipeline = nullptr;
    std::array<Pipeline*, Config::Stencil::HIGHLIGHT_CHANNEL_COUNT> RenderPassExecutor::s_HighlightFillPipelines{};


    [[nodiscard]] U32 RenderPassExecutor::BufferUpdateRange::range() const noexcept
    {
        return _lastIDX >= _firstIDX ? _lastIDX - _firstIDX + 1u : 0u;
    }

    void RenderPassExecutor::BufferUpdateRange::reset() noexcept
    {
        _firstIDX = U32_MAX;
        _lastIDX = 0u;
    }

    void RenderPassExecutor::BufferUpdateRange::alignStart( const size_t elementSize, const size_t alignment ) noexcept
    {
        if ( !DIVIDE_ASSERT( alignment > 0u && range() > 0u, "Invalid per-node buffer alignment or range" ) )
        {
            return;
        }
        while ( (to_size( _firstIDX ) * elementSize) % alignment != 0u )
        {
            --_firstIDX;
        }
    }

    RenderPassExecutor::BufferUpdateRange RenderPassExecutor::TakeBufferUpdateRange( BufferUpdateRange& pending,
                                                                                    const std::span<BufferUpdateRange> slots,
                                                                                    const size_t slotIndex ) noexcept
    {
        DIVIDE_ASSERT( slotIndex < slots.size() );
        if ( pending.range() > 0u )
        {
            for ( BufferUpdateRange& slot : slots )
            {
                slot._firstIDX = std::min( slot._firstIDX, pending._firstIDX );
                slot._lastIDX = std::max( slot._lastIDX, pending._lastIDX );
            }
            pending.reset();
        }

        BufferUpdateRange result = slots[slotIndex];
        slots[slotIndex].reset();
        return result;
    }

    U16 RenderPassExecutor::BufferQueueLengthForPlayers( const U8 playerCount ) noexcept
    {
        DIVIDE_ASSERT( playerCount <= Config::MAX_LOCAL_PLAYER_COUNT );
        return to_U16( (Config::MAX_FRAMES_IN_FLIGHT + 1u) * std::max( playerCount, U8_ONE ) );
    }

    RenderPassExecutor::RenderPassExecutor( RenderPassManager& parent, GFXDevice& context, const RenderStage stage, const U8 lane, const U8 laneCount )
        : _parent( parent )
        , _context( context )
        , _stage( stage )
        , _lane( lane )
        , _laneCount( laneCount )
        , _occlusionSnapshots( TotalPassCountForStage( stage ) * Config::MAX_LOCAL_PLAYER_COUNT )
        , _drawSnapshots( TotalPassCountForStage( stage ) * Config::MAX_LOCAL_PLAYER_COUNT )
    {
        if ( laneCount == 0u || lane >= laneCount )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Invalid render executor lane" );
        }
        _renderQueue = std::make_unique<RenderQueue>( parent.parent(), stage );
    }

    ShaderBuffer_uptr RenderPassExecutor::createCommandBuffer( const PlayerIndex index, const size_t pageIndex, const U32 overflowCapacity ) const
    {
        ShaderBufferDescriptor bufferDescriptor = {};
        bufferDescriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
        bufferDescriptor._usageType = BufferUsageType::COMMAND_BUFFER;
        const U32 passCount = (TotalPassCountForStage( _stage ) + _laneCount - 1u) / _laneCount;
        bufferDescriptor._elementCount = overflowCapacity > 0u ? overflowCapacity : _commandBuffers[index]._tracker.passCapacity() * passCount;
        bufferDescriptor._elementSize = sizeof( IndirectIndexedDrawCommand );
        bufferDescriptor._ringBufferLength = IndirectCommandBufferTracker::QUEUE_LENGTH;
        if ( overflowCapacity > 0u )
        {
            Util::StringFormatTo( bufferDescriptor._name, "CMD_DATA_{}_PLAYER_{}_OVERFLOW_{}",
                                  TypeUtil::RenderStageToString( _stage ), index, pageIndex );
        }
        else if ( index == 0u && pageIndex == 0u )
        {
            Util::StringFormatTo( bufferDescriptor._name, "CMD_DATA_{}", TypeUtil::RenderStageToString( _stage ) );
        }
        else
        {
            Util::StringFormatTo( bufferDescriptor._name, "CMD_DATA_{}_PLAYER_{}_PAGE_{}",
                                  TypeUtil::RenderStageToString( _stage ), index, pageIndex );
        }
        if ( _laneCount > 1u )
        {
            bufferDescriptor._name.append( Util::StringFormat( "_LANE_{}", _lane ).c_str() );
        }
        ShaderBuffer_uptr buffer = _context.newShaderBuffer( bufferDescriptor );
        if ( buffer == nullptr )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Failed to create indirect command buffer" );
        }
        return buffer;
    }

    U32 RenderPassExecutor::maxPassCapacity() const
    {
        const U32 passCount = std::max( (TotalPassCountForStage( _stage ) + _laneCount - 1u) / _laneCount, 1u );
        const DeviceInformation& deviceInfo = GFXDevice::GetDeviceInformation();
        const size_t maxCommands = deviceInfo._maxSizeBytesSSBO / sizeof( IndirectIndexedDrawCommand );
        const size_t perPass = std::min( maxCommands, to_size( U32_MAX ) ) / passCount;

        // Each pass starts at a multiple of the pass capacity, so the capacity must keep every pass offset aligned.
        size_t common = std::max( deviceInfo._offsetAlignmentBytesSSBO, size_t{ 1u } );
        size_t divisor = sizeof( IndirectIndexedDrawCommand );
        while ( divisor != 0u )
        {
            const size_t remainder = common % divisor;
            common = divisor;
            divisor = remainder;
        }
        const size_t elementAlignment = std::max( deviceInfo._offsetAlignmentBytesSSBO, size_t{ 1u } ) / common;
        return to_U32( perPass - perPass % elementAlignment );
    }

    void RenderPassExecutor::prepareCommandBuffers( const PlayerIndex index )
    {
        _lightDataBinding = {};
        if ( index >= _commandBuffers.size() )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Invalid indirect command buffer player" );
        }
        PlayerCommandBuffers& buffers = _commandBuffers[index];
        if ( buffers._tracker.beginFrame( maxPassCapacity() ) )
        {
            // Regular pages are sized for the old pass capacity. The old buffers go through the usual deferred deletion.
            buffers._pages.clear();
            Console::printfn( LOCALE_STR( "LOG_RENDER_RENDERPASSEXECUTOR_INDIRECT_COMMAND_CAPACITY_PER_PASS" ),
                              TypeUtil::RenderStageToString( _stage ), buffers._tracker.passCapacity() );
        }
    }

    void RenderPassExecutor::OnStartup( GFXDevice& gfx )
    {
        constexpr size_t initialSlotCount = Config::NodeCapacity::INITIAL_NODE_CAPACITY;
        s_indirectionBuffer._data._gpuData.resize(initialSlotCount);
        s_indirectionBuffer._data._freeList.resize(initialSlotCount, true);
        s_transformBuffer._data._gpuData.resize(initialSlotCount);
        s_transformBuffer._data._freeList.resize(initialSlotCount, true);
        s_materialBuffer._data._gpuData.resize(Config::MAX_CONCURRENT_MATERIALS);
        s_materialBuffer._data._freeList.resize(Config::MAX_CONCURRENT_MATERIALS);
        s_materialUsedSlotBound.store( 0u, std::memory_order_release );
        ResizeGPUBuffers(gfx, initialSlotCount, initialSlotCount, Config::MAX_CONCURRENT_MATERIALS,
                         BufferQueueLengthForPlayers( 1u ));
        PrepareSkinPalettes( gfx );
    }

    void RenderPassExecutor::OnShutdown( [[maybe_unused]] GFXDevice& gfx )
    {
        s_globalDataInit = false;
        s_OITCompositionPipelines.fill( nullptr );
        s_ResolveGBufferPipeline = nullptr;
        s_HighlightFillPipelines.fill( nullptr );
        s_materialUsedSlotBound.store( 0u, std::memory_order_release );
        Reset(s_materialBuffer);
        Reset(s_transformBuffer);
        Reset(s_indirectionBuffer);
        s_indirectionBuffer._data._pendingTransformLinks.clear();
        s_materialExtensionBuffer._gpuBuffer.reset();
        s_materialExtensionBuffer._data._gpuData.clear();
        s_materialExtensionBuffer._pendingUpdateRange.store( EMPTY_PACKED_UPDATE_RANGE, std::memory_order_release );
        std::ranges::fill( s_materialExtensionBuffer._slotUpdateRanges, BufferUpdateRange{} );
        s_skinPaletteBuffer.reset();
        s_skinPalettes = {};
        s_skinPaletteLock = {};

        Material::OnShutdown();
    }

    void RenderPassExecutor::PrepareGPUBuffers(GFXDevice& context, const U8 playerCount)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);

        if ( g_nodePreparationEpoch == U64_MAX )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Node preparation epoch exhausted" );
        }
        ++g_nodePreparationEpoch;

        // No render worker of this frame has started yet, so the per-node tables can reallocate here.
        const bool transformSlotsGrew = BackSlots( s_transformBuffer, [] {} );
        const bool indirectionSlotsGrew = BackSlots( s_indirectionBuffer, []
        {
            auto& data = s_indirectionBuffer._data;
            for ( const auto& [indirectionIDX, transformIDX] : data._pendingTransformLinks )
            {
                data._gpuData[indirectionIDX]._transformIDX = transformIDX;
            }
            data._pendingTransformLinks.clear();
        } );

        const U16 requiredRingLength = BufferQueueLengthForPlayers( playerCount );
        const U16 ringLength = std::max( requiredRingLength, s_indirectionBuffer._gpuBuffer->queueLength() );
        if (transformSlotsGrew || indirectionSlotsGrew || ringLength != s_indirectionBuffer._gpuBuffer->queueLength())
        {
            const size_t indirectionCount = s_indirectionBuffer._data._gpuData.size();
            const size_t transformCount = s_transformBuffer._data._gpuData.size();
            const size_t materialCount = s_materialBuffer._data._gpuData.size();

            if ( transformSlotsGrew || indirectionSlotsGrew )
            {
                Console::printfn( LOCALE_STR( "LOG_RENDER_RENDERPASSEXECUTOR_PER_NODE_SLOTS_GREW_TRANSFORM" ), transformCount, indirectionCount );
            }
            ResizeGPUBuffers(context, indirectionCount, transformCount, materialCount, ringLength);
        }
        SyncMaterialExtensionBuffer( context, ringLength );

        s_materialBuffer._gpuBuffer->incQueue();
        s_materialExtensionBuffer._gpuBuffer->incQueue();
        s_transformBuffer._gpuBuffer->incQueue();
        s_indirectionBuffer._gpuBuffer->incQueue();
    }

    void RenderPassExecutor::PrepareSkinPalettes( GFXDevice& context )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const std::span<const float4> palettes = s_skinPalettes.data();

        const size_t demand   = palettes.size();
        const size_t current  = s_skinPaletteBuffer != nullptr ? s_skinPaletteBuffer->getPrimitiveCount() : 0u;
        // Draws bind the buffer even when nothing is animated, so there is always one
        const size_t capacity = HighWaterCapacity( current, std::max( demand, size_t{ 1u } ) );
        if ( capacity != current )
        {
            ShaderBufferDescriptor bufferDescriptor = {};
            bufferDescriptor._updateFrequency = BufferUpdateFrequency::OFTEN;
            bufferDescriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
            // All local players draw from the same slot, because poses are written once per frame and not once per view
            bufferDescriptor._ringBufferLength = Config::MAX_FRAMES_IN_FLIGHT + 1u;
            bufferDescriptor._elementCount = to_U32( capacity );
            bufferDescriptor._elementSize = sizeof( float4 );
            bufferDescriptor._name = "SKIN_PALETTES";
            s_skinPaletteBuffer = context.newShaderBuffer( bufferDescriptor );
        }

        s_skinPaletteLock = {};
        if ( demand > 0u )
        {
            s_skinPaletteBuffer->incQueue();
            // Written before any draw that reads the slot is issued. writeData takes a mutable pointer but only reads from it.
            s_skinPaletteLock = s_skinPaletteBuffer->writeData( { 0u, demand }, const_cast<float4*>( palettes.data() ) );
        }
    }

    void RenderPassExecutor::SyncMaterialExtensionBuffer( GFXDevice& context, const U16 ringLength )
    {
        // Small enough to cost nothing when no material has an extension block; grows by powers of two
        constexpr size_t MIN_CAPACITY = 64u;

        auto& mirror = s_materialExtensionBuffer._data._gpuData;
        U32 firstChanged = 0u, lastChanged = 0u;
        const bool changed = Material::ExtensionPool().sync( mirror, firstChanged, lastChanged );

        ShaderBuffer* gpuBuffer = s_materialExtensionBuffer._gpuBuffer.get();
        if ( gpuBuffer == nullptr || gpuBuffer->getPrimitiveCount() < mirror.size() || gpuBuffer->queueLength() != ringLength )
        {
            mirror.resize( std::max( { MIN_CAPACITY, to_size( nextPOW2( to_U32( mirror.size() ) ) ), to_size( gpuBuffer != nullptr ? gpuBuffer->getPrimitiveCount() : 0u ) } ) );

            ShaderBufferDescriptor bufferDescriptor = {};
            bufferDescriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
            bufferDescriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
            bufferDescriptor._ringBufferLength = ringLength;
            bufferDescriptor._elementCount = to_U32( mirror.size() );
            bufferDescriptor._elementSize = sizeof( float4 );
            bufferDescriptor._name = "NODE_MATERIAL_EXTENSIONS";
            bufferDescriptor._initialData = { mirror.data(), mirror.size() * sizeof( float4 ) };

            s_materialExtensionBuffer._gpuBuffer = context.newShaderBuffer( bufferDescriptor );
            MarkFullBufferUpload( s_materialExtensionBuffer );
        }
        else if ( changed )
        {
            UpdateBufferRange( s_materialExtensionBuffer._pendingUpdateRange, firstChanged, lastChanged );
        }
    }

    void RenderPassExecutor::FlushBuffersToGPU(GFX::MemoryBarrierCommand& memCmdInOut)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);

        {
            PROFILE_SCOPE("buildDrawCommands - update material buffer", Profiler::Category::Graphics);
            WriteToGPUBuffer(s_materialBuffer, memCmdInOut);
        }
        {
            PROFILE_SCOPE("buildDrawCommands - update material extension buffer", Profiler::Category::Graphics);
            WriteToGPUBuffer(s_materialExtensionBuffer, memCmdInOut);
        }
        {
            PROFILE_SCOPE("buildDrawCommands - update transform buffer", Profiler::Category::Graphics);
            WriteToGPUBuffer(s_transformBuffer, memCmdInOut);
        }
        {
            PROFILE_SCOPE("buildDrawCommands - update indirection buffer", Profiler::Category::Graphics);
            WriteToGPUBuffer(s_indirectionBuffer, memCmdInOut);
        }
        if ( s_skinPaletteLock._buffer != nullptr )
        {
            // Every view draws from the same poses, so each one has to keep them from being overwritten
            memCmdInOut._bufferLocks.push_back( s_skinPaletteLock );
        }
        {
            PROFILE_SCOPE("Increment Lifetime", Profiler::Category::Scene);
            // Evict expired material slots here (single-threaded after all workers join) so
            // populated slots stay immutable during parallel parseMaterialRange lookups.
            size_t highestUsedSlot = 0u;
            size_t activeSlotCount = 0u;
            auto& freeList = s_materialBuffer._data._freeList;
            const size_t bound = s_materialUsedSlotBound.load( std::memory_order_relaxed );
            for ( size_t idx = 0u; idx < bound; ++idx )
            {
                auto& it = freeList[idx];
                if ( it._hash != INVALID_MAT_HASH )
                {
                    if ( ++it._framesSinceLastUsed >= MaterialLookupInfo::MAX_FRAME_LIFETIME )
                    {
                        it._hash = INVALID_MAT_HASH;
                    }
                    else
                    {
                        highestUsedSlot = idx + 1u;
                        ++activeSlotCount;
                    }
                }
            }
            if ( activeSlotCount > Config::MAX_CONCURRENT_MATERIALS / 2u )
            {
                // Under high material churn (e.g. per-frame scripted emissive overrides), drop entries
                // not used this frame so stale animated variants do not exhaust MAX_CONCURRENT_MATERIALS.
                size_t trimmedHighestSlot = 0u;
                for ( size_t idx = 0u; idx < highestUsedSlot; ++idx )
                {
                    auto& it = freeList[idx];
                    if ( it._hash != INVALID_MAT_HASH )
                    {
                        if ( it._framesSinceLastUsed > 1u )
                        {
                            it._hash = INVALID_MAT_HASH;
                        }
                        else
                        {
                            trimmedHighestSlot = idx + 1u;
                        }
                    }
                }
                highestUsedSlot = trimmedHighestSlot;
            }
            s_materialUsedSlotBound.store( highestUsedSlot, std::memory_order_release );
        }
    }

    void RenderPassExecutor::ResizeGPUBuffers(GFXDevice& context, const size_t indirectionCount, const size_t transformCount, const size_t materialCount, const U16 ringLength)
    {
        ShaderBufferDescriptor bufferDescriptor = {};
        bufferDescriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
        bufferDescriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
        bufferDescriptor._ringBufferLength = ringLength;

        if (s_materialBuffer._gpuBuffer == nullptr || s_materialBuffer._gpuBuffer->getPrimitiveCount() != to_U32(materialCount) ||
            s_materialBuffer._gpuBuffer->queueLength() != ringLength)
        {
            bufferDescriptor._elementCount = to_U32(materialCount);
            bufferDescriptor._elementSize = sizeof(NodeMaterialData);
            bufferDescriptor._name = "NODE_MATERIAL_DATA";
            if (!s_materialBuffer._data._gpuData.empty())
            {
                bufferDescriptor._initialData = { s_materialBuffer._data._gpuData.data(), s_materialBuffer._data._gpuData.size() * sizeof(NodeMaterialData) };
            }

            s_materialBuffer._gpuBuffer = context.newShaderBuffer(bufferDescriptor);
            MarkFullBufferUpload( s_materialBuffer );
        }
        if (s_transformBuffer._gpuBuffer == nullptr || s_transformBuffer._gpuBuffer->getPrimitiveCount() != to_U32(transformCount) ||
            s_transformBuffer._gpuBuffer->queueLength() != ringLength)
        {
            bufferDescriptor._elementCount = to_U32(transformCount);
            bufferDescriptor._elementSize = sizeof(NodeTransformData);
            bufferDescriptor._name = "NODE_TRANSFORM_DATA";
            if (!s_transformBuffer._data._gpuData.empty())
            {
                bufferDescriptor._initialData = { s_transformBuffer._data._gpuData.data(), s_transformBuffer._data._gpuData.size() * sizeof(NodeTransformData) };
            }

            s_transformBuffer._gpuBuffer = context.newShaderBuffer(bufferDescriptor);
            MarkFullBufferUpload( s_transformBuffer );
        }
        if (s_indirectionBuffer._gpuBuffer == nullptr || s_indirectionBuffer._gpuBuffer->getPrimitiveCount() != to_U32(indirectionCount) ||
            s_indirectionBuffer._gpuBuffer->queueLength() != ringLength)
        {
            bufferDescriptor._elementCount = to_U32(indirectionCount);
            bufferDescriptor._elementSize = sizeof(NodeIndirectionData);
            bufferDescriptor._name = "NODE_INDIRECTION_DATA";
            if (!s_indirectionBuffer._data._gpuData.empty())
            {
                bufferDescriptor._initialData = { s_indirectionBuffer._data._gpuData.data(), s_indirectionBuffer._data._gpuData.size() * sizeof(NodeIndirectionData) };
            }
            s_indirectionBuffer._gpuBuffer = context.newShaderBuffer(bufferDescriptor);
            MarkFullBufferUpload( s_indirectionBuffer );
        }
    }

    void RenderPassExecutor::PostInit( GFXDevice& context,
                                       const OITCompositionShaders& OITShaders,
                                       const Handle<ShaderProgram> ResolveGBufferShaderMS,
                                       const Handle<ShaderProgram> HighlightFillShader )
    {
        if ( !s_globalDataInit )
        {
            s_globalDataInit = true;

            PipelineDescriptor pipelineDescriptor;
            pipelineDescriptor._stateBlock._cullMode = CullMode::NONE;
            pipelineDescriptor._stateBlock._depthTestEnabled = false;
            pipelineDescriptor._stateBlock._depthWriteEnabled = false;
            pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
            pipelineDescriptor._shaderProgramHandle = ResolveGBufferShaderMS;
            s_ResolveGBufferPipeline = context.newPipeline( pipelineDescriptor );

            for ( U8 channel = Config::Stencil::NO_HIGHLIGHT_CHANNEL + 1u; channel < Config::Stencil::HIGHLIGHT_CHANNEL_COUNT; ++channel )
            {
                PipelineDescriptor fillDescriptor = pipelineDescriptor;
                fillDescriptor._shaderProgramHandle = HighlightFillShader;
                ConfigureHighlightFill( fillDescriptor._stateBlock, channel );
                s_HighlightFillPipelines[channel] = context.newPipeline( fillDescriptor );
            }

            ConfigureOITCompositeStencilTest( pipelineDescriptor._stateBlock );

            BlendingSettings& state0 = pipelineDescriptor._blendStates._settings[to_U8( GFXDevice::ScreenTargets::ALBEDO )];
            state0.enabled( true );
            state0.blendOp( BlendOperation::ADD );
            state0.blendSrc( BlendProperty::INV_SRC_ALPHA );
            state0.blendDest( BlendProperty::ONE );
            state0.blendOpAlpha( BlendOperation::ADD );
            state0.blendSrcAlpha( BlendProperty::ZERO );
            state0.blendDestAlpha( BlendProperty::ONE );

            BlendingSettings& normalState = pipelineDescriptor._blendStates._settings[to_U8( GFXDevice::ScreenTargets::NORMALS )];
            normalState.blendOp( BlendOperation::ADD );
            normalState.blendSrc( BlendProperty::SRC_ALPHA );
            normalState.blendDest( BlendProperty::INV_SRC_ALPHA );
            normalState.blendOpAlpha( BlendOperation::ADD );
            normalState.blendSrcAlpha( BlendProperty::ZERO );
            normalState.blendDestAlpha( BlendProperty::ONE );

            for ( const bool writeNormals : { false, true } )
            {
                normalState.enabled( writeNormals );
                for ( const bool useMSAA : { false, true } )
                {
                    const auto variant = SelectOITCompositionVariant( writeNormals, useMSAA );
                    pipelineDescriptor._shaderProgramHandle = OITShaders[to_base( variant )];
                    s_OITCompositionPipelines[to_base( variant )] = context.newPipeline( pipelineDescriptor );
                }
            }
        }
    }

    bool RenderPassExecutor::NodeNeedsUpdate( RenderingComponent* const rComp, const U8 dataType )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );
        return Attorney::RenderingCompRenderPassExecutor::claimNodePreparation( rComp, dataType, g_nodePreparationEpoch );
    }

    bool RenderPassExecutor::HasBackedPerNodeSlots( RenderingComponent* rComp )
    {
        // The two tables are backed one after the other in PrepareGPUBuffers, so a component created in between can own a backed
        // slot in one table and an unbacked one in the other. Both must be backed before it may be drawn.
        const SceneGraphNode* const node = rComp->parentSGN();
        if ( node->HasComponents( ComponentType::ANIMATION ) )
        {
            const AnimationComponent* const animation = node->get<AnimationComponent>();
            if ( animation->animator() != nullptr && animation->skinPaletteOffset() == Animation::SkinPaletteTable::INVALID_OFFSET )
            {
                // Animated after this frame's palettes were written
                return false;
            }
        }
        return Attorney::RenderingCompRenderPassExecutor::getIndirectionBufferEntry( rComp ) < s_indirectionBuffer._data._gpuData.size() &&
               Attorney::RenderingCompRenderPassExecutor::getIndirectionNodeData( rComp )._transformIDX < s_transformBuffer._data._gpuData.size();
    }

    RenderPassExecutor::ParseResult RenderPassExecutor::processVisibleNodeTransform(RenderingComponent* rComp, const D64 interpolationFactor, U32& transformIDXOut)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        ParseResult ret{};

        if ( !NodeNeedsUpdate( rComp, TRANSFORM_IDX ) )
        {
            return ret;
        }

        transformIDXOut = Attorney::RenderingCompRenderPassExecutor::getIndirectionNodeData(rComp)._transformIDX;

        PROFILE_SCOPE( "Buffer idx update", Profiler::Category::Scene );
        DIVIDE_ASSERT(transformIDXOut != NodeIndirectionData::INVALID_IDX);
        if ( transformIDXOut >= s_transformBuffer._data._gpuData.size() )
        {
            // Created after this frame's PrepareGPUBuffers: it is backed, and drawn with valid data, from the next frame
            transformIDXOut = 0u;
            return ret;
        }

        // Should be thread safe at this point
        NodeTransformData& transformOut = s_transformBuffer._data._gpuData[transformIDXOut];

        const SceneGraphNode* node = rComp->parentSGN();

        const TransformData lastDrawn = transformOut._transform;

        if ( COMPARE(interpolationFactor, 1.))
        {
            const TransformValues& transformIn    = node->get<TransformComponent>()->world()._values;
            transformOut._transform._position.xyz = transformIn._translation;
            transformOut._transform._scale.xyz    = transformIn._scale;
            transformOut._transform._rotation     = transformIn._orientation._elements;
        }
        else if ( COMPARE(interpolationFactor, 0.))
        {
            const TransformValues& transformInPrev = node->get<TransformComponent>()->world()._previousValues;
            transformOut._transform._position.xyz  = transformInPrev._translation;
            transformOut._transform._scale.xyz     = transformInPrev._scale;
            transformOut._transform._rotation      = transformInPrev._orientation._elements;
        }
        else
        {
            auto tComp = node->get<TransformComponent>();
            const TransformValues& transformInCrt  = tComp->world()._values;
            const TransformValues& transformInPrev = tComp->world()._previousValues;

            const TransformValues interpolatedValues = Lerp(transformInPrev, transformInCrt, to_F32(interpolationFactor));
            transformOut._transform._position.xyz    = interpolatedValues._translation;
            transformOut._transform._scale.xyz       = interpolatedValues._scale;
            transformOut._transform._rotation        = interpolatedValues._orientation._elements;
        }

        transformOut._boundingSphere = node->get<BoundsComponent>()->getBoundingSphere()._sphere;
        transformOut._transform._position.w = 0.f;

        const ViewAttachment& attachment = rComp->viewAttachment();
        const bool attachedToView = attachment.attached() && _viewCamera != nullptr;
        if ( attachedToView )
        {
            const TransformValues viewSpace
            {
                ._orientation = quatf{ transformOut._transform._rotation },
                ._translation = transformOut._transform._position.xyz,
                ._scale = transformOut._transform._scale.xyz
            };
            const TransformValues placed = PlaceInView( viewSpace, *_viewCamera, attachment );
            transformOut._transform._position.xyz = placed._translation;
            transformOut._transform._position.w   = ProjectionScale( *_viewCamera, attachment );
            transformOut._transform._scale.xyz    = placed._scale;
            transformOut._transform._rotation     = placed._orientation._elements;
            transformOut._boundingSphere.xyz      = _viewCamera->_eye;
        }

        const U32 snapCount = node->get<TransformComponent>()->world()._snapCount;
        DrawnTransformHistory& history = Attorney::RenderingCompRenderPassExecutor::getDrawnTransform( rComp );
        transformOut._prevTransform = history.advance( lastDrawn, transformOut._transform, snapCount );

        transformOut._data = VECTOR4_ZERO;

        if ( node->HasComponents( ComponentType::ANIMATION ) )
        {
            AnimationComponent* const animComp = node->get<AnimationComponent>();
            if ( animComp->animator() != nullptr )
            {
                transformOut._data.x = SkinningSource( animComp->skinPaletteOffset(), animComp->skinnedVertexBase() );
                transformOut._data.y = SkinningSource( animComp->previousSkinPaletteOffset(), animComp->previousSkinnedVertexBase() );
                // Only one worker prepares a node, and the pool reads this after all of them have finished
                animComp->lastDrawnFrame( GFXDevice::FrameCount() );
            }
        }

        transformOut._data.z = rComp->displayLoDLevel();

        const bool skipOcclusion = SupportsOutline( *node ) &&
                                   SelectionComponent::ActiveHighlightChannel( *node ) != Config::Stencil::NO_HIGHLIGHT_CHANNEL;

        // One prepass channel is shared by all local lights. Respect variant and per-light/face exclusions.
        const bool castsLocalShadows = !attachedToView &&
                                       rComp->drawStateForAllSubPasses( ShadowMap::LocalCasterPass( ShadowType::CUBEMAP ) ) &&
                                       rComp->drawStateForAllSubPasses( ShadowMap::LocalCasterPass( ShadowType::SINGLE ) );
        transformOut._data.w = to_F32
        (
            Util::PACK_UNORM4x8
            (
                to_U8( rComp->occlusionCull() && !attachedToView && !skipOcclusion ? 1u : 0u ),
                0u,
                castsLocalShadows ? 1u : 0u,
                0u
            )
        );

        ret._updateBuffer = true;
        return ret;
    }

    RenderPassExecutor::ParseResult RenderPassExecutor::processVisibleNodeMaterial( RenderingComponent* rComp, U32& materialIDXOut, U32& indirectionIDXOut)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        ParseResult ret{};
        indirectionIDXOut = Attorney::RenderingCompRenderPassExecutor::getIndirectionBufferEntry(rComp);

        if ( !NodeNeedsUpdate( rComp, MATERIAL_IDX ) )
        {
            return ret;
        }
        if ( indirectionIDXOut >= s_indirectionBuffer._data._gpuData.size() )
        {
            // Created after this frame's PrepareGPUBuffers: it is backed, and drawn with valid data, from the next frame
            return ret;
        }
        const NodeIndirectionData& nodeData = Attorney::RenderingCompRenderPassExecutor::getIndirectionNodeData( rComp );
        U32 materialIDX = nodeData._materialIDX;
        ret._updateIndirection = s_indirectionBuffer._data._gpuData[indirectionIDXOut].setInstanceDataOffset( nodeData._instanceDataOffset );

        NodeMaterialData tempData{};
        // Get the colour matrix (base colour, metallic, etc)
        if ( rComp->viewAttachment().attached() && _viewCamera != nullptr )
        {
            Attorney::RenderingCompRenderPassExecutor::setReflectionProbePosition( rComp, _viewCamera->_eye );
        }
        rComp->getMaterialData( tempData );

        // Match materials (lock-free fast path over fixed-capacity material table)
        const size_t materialHash = HashMaterialData( tempData );
        auto& infoContainer = s_materialBuffer._data._freeList;

        {
            PROFILE_SCOPE( "processVisibleNode - try match material", Profiler::Category::Scene );

            // Usually, the material doesn't change, so check that first
            if ( materialIDX < infoContainer.size() &&
                 LoadMaterialHash( infoContainer[materialIDX] ) == materialHash ) [[likely]]
            {
                MarkMaterialUsed( infoContainer[materialIDX] );
                materialIDXOut = materialIDX;
                return ret;
            }

            // Otherwise, scan only up to the published high-water mark
            const size_t usedBound = s_materialUsedSlotBound.load( std::memory_order_acquire );
            for ( size_t idx = 0u; idx < usedBound; ++idx )
            {
                auto& entry = infoContainer[idx];
                if ( LoadMaterialHash( entry ) == materialHash )
                {
                    MarkMaterialUsed( entry );
                    materialIDX = to_U32( idx );
                    Attorney::RenderingCompRenderPassExecutor::setMaterialIDX( rComp, materialIDX );
                    materialIDXOut = materialIDX;

                    ret._updateIndirection = true;
                    s_indirectionBuffer._data._gpuData[indirectionIDXOut]._materialIDX = materialIDX;
                    return ret;
                }
            }
        }

        // If we fail, acquire the write lock once to insert into a free slot
        PROFILE_SCOPE( "processVisibleNode - process unmatched material", Profiler::Category::Scene );

        LockGuard<SharedMutex> w_lock( s_materialBuffer._data._freeListLock );
        materialIDX = NodeIndirectionData::INVALID_IDX;

        const size_t usedBound = s_materialUsedSlotBound.load( std::memory_order_relaxed );
        // No match found (cache miss) so check again under the lock in case another worker just inserted it
        for ( size_t idx = 0u; idx < usedBound; ++idx )
        {
            auto& entry = infoContainer[idx];
            if ( entry._hash == materialHash )
            {
                MarkMaterialUsed( entry );
                materialIDX = to_U32( idx );
                break;
            }
        }

        // Cache miss
        if ( materialIDX == NodeIndirectionData::INVALID_IDX )
        {
            for ( size_t idx = 0u; idx < infoContainer.size(); ++idx )
            {
                auto& entry = infoContainer[idx];
                if ( entry._hash == INVALID_MAT_HASH )
                {
                    materialIDX = to_U32( idx );
                    // Populate GPU data and lifetime before publishing the hash with release semantics.
                    s_materialBuffer._data._gpuData[materialIDX] = tempData;
                    MarkMaterialUsed( entry );
                    StoreMaterialHash( entry, materialHash );
                    if ( idx + 1u > usedBound )
                    {
                        s_materialUsedSlotBound.store( idx + 1u, std::memory_order_release );
                    }
                    break;
                }
            }

            if ( materialIDX == NodeIndirectionData::INVALID_IDX ) [[unlikely]]
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "MAX_CONCURRENT_MATERIALS exceeded!" );
            }

            ret._updateBuffer = true;
        }

        Attorney::RenderingCompRenderPassExecutor::setMaterialIDX( rComp, materialIDX );

        ret._updateIndirection = true;
        s_indirectionBuffer._data._gpuData[indirectionIDXOut]._materialIDX = materialIDX;

        materialIDXOut = materialIDX;

        return ret;
    }

    void RenderPassExecutor::parseTransformRange(RenderBin::SortedQueue& queue, U32 start, U32 end, [[maybe_unused]] const PlayerIndex index, const D64 interpolationFactor)
    {
        U32 minTransform = U32_MAX, maxTransform = 0u;

        for (U32 i = start; i < end; ++i)
        {
            U32 transformIDXOut = 0u;
            ParseResult ret = processVisibleNodeTransform( queue[i], interpolationFactor, transformIDXOut );
            DIVIDE_ASSERT(!ret._updateIndirection);

            if (transformIDXOut < minTransform)
            {
                minTransform = transformIDXOut;
            }
            if (transformIDXOut > maxTransform)
            {
                maxTransform = transformIDXOut;
            }
        }

        if ( minTransform <= maxTransform)
        {
            UpdateBufferRange(s_transformBuffer._pendingUpdateRange, minTransform, maxTransform);
        }
    }

    void RenderPassExecutor::parseMaterialRange( RenderBin::SortedQueue& queue, const U32 start, const U32 end )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        U32 minMaterial = U32_MAX, maxMaterial = 0u;
        U32 minIndirection = U32_MAX, maxIndirection = 0u;

        for ( U32 i = start; i < end; ++i )
        {
            U32 materialIDXOut = 0u, indirectionIDXOut = 0u;
            const ParseResult ret = processVisibleNodeMaterial( queue[i], materialIDXOut, indirectionIDXOut);
            if (ret._updateBuffer)
            {
                if (materialIDXOut < minMaterial)
                {
                    minMaterial = materialIDXOut;
                }
                if (materialIDXOut > maxMaterial)
                {
                    maxMaterial = materialIDXOut;
                }
            }
            if (ret._updateIndirection)
            {
                if (indirectionIDXOut < minIndirection )
                {
                    minIndirection = indirectionIDXOut;
                }
                if (indirectionIDXOut > maxIndirection )
                {
                    maxIndirection = indirectionIDXOut;
                }
            }
        }

        if (minMaterial <= maxMaterial)
        {
            UpdateBufferRange( s_materialBuffer._pendingUpdateRange, minMaterial, maxMaterial );
        }

        if (minIndirection <= maxIndirection)
        {
            UpdateBufferRange( s_indirectionBuffer._pendingUpdateRange, minIndirection, maxIndirection );
        }
    }

    [[nodiscard]] constexpr size_t MIN_NODE_COUNT( const size_t N, const size_t L) noexcept
    {
        return N == 0u ? L : N;
    }

    RenderPassExecutor::PreparedNodeData RenderPassExecutor::buildDrawCommands( const PlayerIndex index,
                                                                                const RenderPassParams& params,
                                                                                const bool doPrePass,
                                                                                const bool doOITPass,
                                                                                const bool drawTranslucents,
                                                                                GFX::CommandBuffer& bufferInOut,
                                                                                GFX::MemoryBarrierCommand& memCmdInOut )
    {
        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::DRAW_COMMANDS };
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        constexpr bool doMainPass = true;

        RenderPass::PassData passData = this->passData();

        for ( RenderBin::SortedQueue& sQueue : _sortedQueues )
        {
            sQueue.resize( 0 );
        }

        const size_t queueTotalSize = _renderQueue->getSortedQueues( {}, _sortedQueues );

        //Erase nodes with no draw commands
        for ( RenderBin::SortedQueue& queue : _sortedQueues )
        {
            erase_if( queue,
                      []( RenderingComponent* item ) noexcept
                      {
                          return !Attorney::RenderingCompRenderPass::hasDrawCommands( *item );
                      } );
        }


        const D64 interpFactor = GFXDevice::FrameInterpolationFactor();

        {
            PROFILE_SCOPE( "buildDrawCommands - process nodes: Transforms and materials", Profiler::Category::Scene );

            TaskPool& pool = _context.context().taskPool( TaskPoolType::RENDERER );
            U32& nodeCount = *passData._lastNodeCount;
            nodeCount = 0u;
            for ( RenderBin::SortedQueue& queue : _sortedQueues )
            {
                const ParallelForDescriptor descriptor
                {
                    ._iterCount = to_U32( queue.size() ),
                    ._partitionSize = Config::NODE_DATA_PARTITION_SIZE,
                    ._priority = TaskPriority::DONT_CARE
                };

                Parallel_For( pool, descriptor, [this, index, interpFactor, &queue]( const U32 start, const U32 end )
                {
                    parseTransformRange( queue, start, end, index, interpFactor );
                    parseMaterialRange( queue, start, end );
                } );

                nodeCount += descriptor._iterCount;
            }
        }

        RenderStagePass stagePass = params._stagePass;
        const U16 passIndex = IndexForStage( stagePass );
        if ( passIndex >= TotalPassCountForStage( _stage ) || passIndex % _laneCount != _lane )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Indirect command pass index exceeds its stage buffer" );
        }
        const U16 stageIndex = passIndex / _laneCount;
        const auto retrieveNodeCommands = [&]( RenderingComponent& rComp, const U32 startOffset )
        {
            const size_t firstCommand = _drawCommands.size();
            Attorney::RenderingCompRenderPass::retrieveDrawCommands( rComp, stagePass, startOffset, _drawCommands );
            const auto [countSource, countElement] = Attorney::RenderingCompRenderPass::instanceCountSource( rComp );
            if ( countSource != nullptr )
            {
                for ( size_t i = firstCommand; i < _drawCommands.size(); ++i )
                {
                    _instanceCountPatches.push_back( { countSource, to_U32( i ), countElement } );
                }
            }
        };
        const auto retrieveCommands = [&]( const U32 startOffset )
        {
            const RenderQueue::PopulateQueueParams drawnBins = RenderQueue::PopulateQueueParams::DrawnBins( stagePass );
            for ( U8 binIndex = 0u; binIndex < to_base( RenderBinType::COUNT ); ++binIndex )
            {
                if ( !drawnBins.includes( static_cast<RenderBinType>( binIndex ) ) )
                {
                    continue;
                }

                for ( RenderingComponent* rComp : _sortedQueues[binIndex] )
                {
                    retrieveNodeCommands( *rComp, startOffset );
                }
            }
        };

        const auto retrieveAllCommands = [&]( const U32 startOffset )
        {
            const RenderPassType prevType = stagePass._passType;
            _instanceCountPatches.clear();
            if ( doPrePass )
            {
                PROFILE_SCOPE( "buildDrawCommands - retrieve draw commands: PRE_PASS", Profiler::Category::Scene );
                stagePass._passType = RenderPassType::PRE_PASS;
                retrieveCommands( startOffset );
            }
            if ( doMainPass )
            {
                PROFILE_SCOPE( "buildDrawCommands - retrieve draw commands: MAIN_PASS", Profiler::Category::Scene );
                stagePass._passType = RenderPassType::MAIN_PASS;
                retrieveCommands( startOffset );
                if ( DrawsHighlights( _stage, doPrePass ) )
                {
                    VisitHighlightOnlyNodes( _visibleNodesCache, stagePass, [&]( const VisibleNode& node )
                    {
                        retrieveNodeCommands( *node._node->get<RenderingComponent>(), startOffset );
                    } );
                }
            }
            if ( doOITPass )
            {
                PROFILE_SCOPE( "buildDrawCommands - retrieve draw commands: OIT_PASS", Profiler::Category::Scene );
                stagePass._passType = RenderPassType::OIT_PASS;
                retrieveCommands( startOffset );
            }
            else if ( drawTranslucents )
            {
                PROFILE_SCOPE( "buildDrawCommands - retrieve draw commands: TRANSPARENCY_PASS", Profiler::Category::Scene );
                stagePass._passType = RenderPassType::TRANSPARENCY_PASS;
                retrieveCommands( startOffset );
            }
            stagePass._passType = prevType;
        };
        PlayerCommandBuffers& commandBuffers = _commandBuffers[index];
        const U32 passCapacity = commandBuffers._tracker.passCapacity();
        const U32 startOffset = IndirectCommandBufferTracker::CollectCommands( passCapacity, stageIndex, _drawCommands, retrieveAllCommands,
                                                                               [this] { return _instanceCountPatches.size(); } );

        const U32 cmdCount = to_U32( _drawCommands.size() );
        *passData._lastCommandCount = cmdCount;
        const U32 totalCount = appendInstanceCountRecords( cmdCount );

        const IndirectCommandBufferTracker::Allocation allocation = commandBuffers._tracker.acquire( stageIndex, totalCount );
        vector<ShaderBuffer_uptr>& pages = allocation._overflow ? commandBuffers._overflowPages : commandBuffers._pages;
        U32 overflowCapacity = 0u;
        if ( allocation._overflow )
        {
            const auto& deviceInfo = GFXDevice::GetDeviceInformation();
            if ( !IndirectCommandBufferTracker::TryOverflowCapacity( totalCount,
                                                                     deviceInfo._offsetAlignmentBytesSSBO,
                                                                     deviceInfo._maxSizeBytesSSBO,
                                                                     overflowCapacity ) )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "Indirect command list cannot fit an aligned storage buffer on this device" );
            }
        }
        if ( allocation._pageIndex == pages.size() )
        {
            pages.push_back( createCommandBuffer( index, allocation._pageIndex, overflowCapacity ) );
        }
        else if ( allocation._overflow && pages[allocation._pageIndex]->getPrimitiveCount() < overflowCapacity )
        {
            pages[allocation._pageIndex] = createCommandBuffer( index, allocation._pageIndex, overflowCapacity );
        }
        ShaderBuffer* const cmdBuffer = pages[allocation._pageIndex].get();
        const U32 bindingCount = allocation._overflow ? totalCount : passCapacity;

        if ( cmdCount > 0u )
        {
            PROFILE_SCOPE( "buildDrawCommands - update command buffer", Profiler::Category::Graphics );
            memCmdInOut._bufferLocks.push_back( cmdBuffer->writeBytes(
                { to_size( startOffset ) * sizeof( IndirectIndexedDrawCommand ),
                  to_size( totalCount ) * sizeof( IndirectIndexedDrawCommand ) },
                _drawCommands.data(), allocation._queueIndex ) );
        }

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerBatchSlot::CMD_BUFFER, ShaderStageVisibility::NONE ); //Indirect draw arguments only
            SetIndirectBuffer( binding._data, cmdBuffer, { startOffset, bindingCount } );
            binding._data._buffer._queueReadIndex = allocation._queueIndex;
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerBatchSlot::GPU_COMMANDS, ShaderStageVisibility::COMPUTE );
            Set( binding._data, cmdBuffer, { startOffset, bindingCount } );
            binding._data._buffer._queueReadIndex = allocation._queueIndex;
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerBatchSlot::NODE_TRANSFORM_DATA, ShaderStageVisibility::ALL );
            Set(binding._data, s_transformBuffer._gpuBuffer.get(), { 0u, s_transformBuffer._data._gpuData.size() });
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerBatchSlot::NODE_INDIRECTION_DATA, ShaderStageVisibility::ALL );
            Set( binding._data, s_indirectionBuffer._gpuBuffer.get(), { 0u, s_indirectionBuffer._data._gpuData.size() });
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerBatchSlot::NODE_MATERIAL_DATA, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, s_materialBuffer._gpuBuffer.get(), { 0u, s_materialBuffer._data._gpuData.size() });
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerBatchSlot::NODE_MATERIAL_EXTENSIONS, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, s_materialExtensionBuffer._gpuBuffer.get(), { 0u, s_materialExtensionBuffer._data._gpuData.size() });
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerBatchSlot::SKIN_PALETTES, ShaderStageVisibility::COMPUTE_AND_GEOMETRY );
            Set( binding._data, s_skinPaletteBuffer.get() );
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerBatchSlot::SKINNED_VERTICES, ShaderStageVisibility::COMPUTE_AND_GEOMETRY );
            Set( binding._data, _parent.skinnedVertices().buffer() );
        }

        return { queueTotalSize, cmdBuffer };
    }

    U32 RenderPassExecutor::appendInstanceCountRecords( const U32 cmdCount )
    {
        _instanceCountPatchRanges.clear();
        if ( _instanceCountPatches.empty() )
        {
            return cmdCount;
        }

        std::sort( _instanceCountPatches.begin(), _instanceCountPatches.end(), []( const InstanceCountPatch& lhs, const InstanceCountPatch& rhs )
        {
            return std::less<ShaderBuffer*>{}( lhs._source, rhs._source );
        } );

        for ( const InstanceCountPatch& patch : _instanceCountPatches )
        {
            if ( _instanceCountPatchRanges.empty() || _instanceCountPatchRanges.back()._source != patch._source )
            {
                _instanceCountPatchRanges.push_back( { patch._source, to_U32( _drawCommands.size() ), 0u } );
            }
            ++_instanceCountPatchRanges.back()._recordCount;

            IndirectIndexedDrawCommand& record = _drawCommands.emplace_back();
            record.indexCount = patch._commandIndex;
            record.instanceCount = patch._element;
            record.firstIndex = 0u;
            record.baseVertex = 0u;
            record.baseInstance = 0u;
        }
        _instanceCountPatches.clear();

        return to_U32( _drawCommands.size() );
    }

    void RenderPassExecutor::patchInstanceCounts( ShaderBuffer& commandBuffer, GFX::CommandBuffer& bufferInOut )
    {
        if ( _instanceCountPatchRanges.empty() )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        auto beforePatch = GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut );
        beforePatch->_bufferLocks.emplace_back( BufferLock
        {
            ._range = { 0u, U32_MAX },
            ._type = BufferSyncUsage::GPU_READ_TO_GPU_WRITE,
            ._buffer = commandBuffer.getBufferImpl()
        } );
        beforePatch->_bufferLocks.emplace_back( BufferLock
        {
            ._range = { 0u, U32_MAX },
            ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_WRITE,
            ._buffer = commandBuffer.getBufferImpl()
        } );

        for ( const InstanceCountPatchRange& range : _instanceCountPatchRanges )
        {
            _context.patchInstanceCounts( range._source, range._recordOffset, range._recordCount, bufferInOut );
        }

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
        {
            ._range = { 0u, U32_MAX },
            ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_READ,
            ._buffer = commandBuffer.getBufferImpl()
        } );
    }
    RenderPassExecutor::PreparedNodeData RenderPassExecutor::prepareNodeData( const PlayerIndex index,
                                                                              const RenderPassParams& params,
                                                                              const CameraSnapshot& cameraSnapshot,
                                                                              const bool hasInvalidNodes,
                                                                              const bool doPrePass,
                                                                              const bool doOITPass,
                                                                              const bool drawTranslucents,
                                                                              GFX::CommandBuffer& bufferInOut,
                                                                              GFX::MemoryBarrierCommand& memCmdInOut )
    {
        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::NODE_PREPARATION };
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( hasInvalidNodes )
        {
            _visibleNodesCache.removeIf( []( const VisibleNode& node )
            {
                return !node._materialReady;
            } );
        }

        RenderStagePass stagePass = params._stagePass;
        const bool drawsHighlights = DrawsHighlights( _stage, doPrePass );
        const SceneRenderState& sceneRenderState = _parent.parent().projectManager()->activeProject()->getActiveScene()->state()->renderState();
        {
            std::atomic_bool pendingShader{ false };

            _renderQueue->clear();

            const U32 iterCount = to_U32( _visibleNodesCache.size() );
            // Any visible node can land in any bin, so the visible node count bounds every bin
            _renderQueue->reserveForAppend( iterCount );
            const U32 partitionSize = std::min( g_nodesPerPrepareDrawPartition, std::max( iterCount, 1u ) );
            const U32 partitionCount = iterCount == 0u ? 0u : (iterCount + partitionSize - 1u) / partitionSize;
            if ( _partitionBufferLocks.size() < partitionCount )
            {
                _partitionBufferLocks.resize( partitionCount );
            }
            for ( U32 p = 0u; p < partitionCount; ++p )
            {
                _partitionBufferLocks[p].clear();
            }

            const auto cbk = [&]( const U32 start, const U32 end )
            {
                GFX::MemoryBarrierCommand postDrawMemCmd{};
                for ( U32 i = start; i < end; ++i )
                {
                    VisibleNode& node = _visibleNodesCache.node( i );
                    RenderingComponent* rComp = node._node->get<RenderingComponent>();
                    if ( !HasBackedPerNodeSlots( rComp ) )
                    {
                        // Created after this frame's PrepareGPUBuffers: it joins no queue until the next frame
                        continue;
                    }
                    if ( node.prepareDraw( [&]
                         {
                             return Attorney::RenderingCompRenderPass::prepareDrawPackage( *rComp, cameraSnapshot, sceneRenderState, stagePass, postDrawMemCmd, true );
                         } ) )
                    {
                        node._binType = RenderQueue::getBinForNode( node._node, rComp->getMaterialInstance(), stagePass._stage );
                        if ( drawsHighlights && SupportsOutline( *node._node ) )
                        {
                            node._highlightChannel = SelectionComponent::ActiveHighlightChannel( *node._node );
                        }
                        _renderQueue->addNodeToQueue( node._node,               //sgn
                                                      stagePass,                //stagePass
                                                      node._distanceToCameraSq, //minDistToCameraSq
                                                      RenderBinType::COUNT,     //targetBinType
                                                      node._binType );          //nodeBinType
                    }
                    else if ( params._pendingShaderOut != nullptr &&
                              rComp->renderOptionEnabled( RenderingComponent::RenderOptions::IS_VISIBLE ) &&
                              rComp->shaderPending( stagePass ) )
                    {
                        pendingShader.store( true, std::memory_order_relaxed );
                    }
                }

                if ( !postDrawMemCmd._bufferLocks.empty() )
                {
                    const U32 partitionIdx = start / partitionSize;
                    DIVIDE_ASSERT( partitionIdx < partitionCount );
                    _partitionBufferLocks[partitionIdx].insert( _partitionBufferLocks[partitionIdx].cend(),
                                                                postDrawMemCmd._bufferLocks.cbegin(),
                                                                postDrawMemCmd._bufferLocks.cend() );
                }
            };

            const ParallelForDescriptor descriptor
            {
                ._iterCount = iterCount,
                ._partitionSize = g_nodesPerPrepareDrawPartition,
                ._priority = TaskPriority::DONT_CARE
            };

            Parallel_For( _parent.parent().platformContext().taskPool( TaskPoolType::RENDERER ), descriptor, cbk );

            for ( U32 p = 0u; p < partitionCount; ++p )
            {
                const BufferLocks& locks = _partitionBufferLocks[p];
                if ( !locks.empty() )
                {
                    memCmdInOut._bufferLocks.insert( memCmdInOut._bufferLocks.cend(), locks.cbegin(), locks.cend() );
                }
            }

            _visibleNodesCache.removeIf( []( const VisibleNode& node )
            {
                return !node._drawPrepared;
            } );

            if ( params._pendingShaderOut != nullptr && pendingShader.load( std::memory_order_relaxed ) )
            {
                *params._pendingShaderOut = true;
            }

            _renderQueue->sort( stagePass );
        }

        _renderQueuePackages.clear();

        _renderQueue->populateRenderQueues( RenderQueue::PopulateQueueParams::AllBins( stagePass ), _renderQueuePackages );

        const PreparedNodeData prepared = buildDrawCommands( index,            //index
                                                             params,           //params
                                                             doPrePass,        //doPrePass
                                                             doOITPass,        //doOITPass
                                                             drawTranslucents, //drawTranslucents
                                                             bufferInOut,      //bufferInOut
                                                             memCmdInOut );    //memCmdInOut
        _preparationOwners.clear();
        _preparedPackages.clear();
        for ( const auto& [rComp, pkg] : _renderQueuePackages )
        {
            RenderingComponent* owner = Attorney::RenderingCompRenderPass::preparationOwner( *rComp );
            if ( owner == nullptr )
            {
                _preparedPackages.push_back( pkg );
            }
            else
            {
                _preparationOwners.emplace_back( owner, owner == rComp ? pkg : nullptr );
            }
        }
        VisitPreparationOwners( _preparationOwners, [&]( RenderingComponent& owner, RenderPackage* prepared )
        {
            if ( prepared == nullptr )
            {
                prepared = &Attorney::RenderingCompRenderPass::prepareDependency( owner, cameraSnapshot, stagePass, memCmdInOut );
            }
            _preparedPackages.push_back( prepared );
        } );
        AppendPreparationCommands( { _preparedPackages.data(), _preparedPackages.size() }, bufferInOut, _computeBatchRanges );
        patchInstanceCounts( *prepared._commandBuffer, bufferInOut );

        return prepared;
    }

    void RenderPassExecutor::prepareRenderQueues( const RenderPassParams& params,
                                                  const CameraSnapshot& cameraSnapshot,
                                                  const RenderBinContent content,
                                                  const RenderingOrder renderOrder,
                                                  GFX::CommandBuffer& bufferInOut,
                                                  GFX::MemoryBarrierCommand& memCmdInOut )
    {
        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::NODE_PREPARATION };
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        RenderStagePass stagePass = params._stagePass;
        const RenderBinType targetBin = content == RenderBinContent::TRANSLUCENT  ? RenderBinType::TRANSLUCENT
                                      : content == RenderBinContent::ALPHA_TESTED ? RenderBinType::ALPHA_TESTED
                                                                                  : RenderBinType::COUNT;
        const SceneRenderState& sceneRenderState = _parent.parent().projectManager()->activeProject()->getActiveScene()->state()->renderState();

        _renderQueue->clear( targetBin );

        const U32 nodeCount = to_U32( _visibleNodesCache.size() );
        const RenderQueue::PopulateQueueParams queueParams = RenderQueue::PopulateQueueParams::ForPass( stagePass, content );
        DIVIDE_ASSERT( ( queueParams._binMask & ~RenderQueue::PopulateQueueParams::DrawnBins( stagePass )._binMask ) == 0u,
                       "A pass draws render bins that have no draw commands for it" );
        _renderQueue->reserveForAppend( nodeCount, targetBin == RenderBinType::COUNT ? queueParams._binMask
                                                                                      : RenderQueue::PopulateQueueParams::BinBit( targetBin ) );

        const U32 partitionSize = std::min( g_nodesPerPrepareDrawPartition, std::max( nodeCount, 1u ) );
        const U32 partitionCount = nodeCount == 0u ? 0u : (nodeCount + partitionSize - 1u) / partitionSize;
        if ( _partitionBufferLocks.size() < partitionCount )
        {
            _partitionBufferLocks.resize( partitionCount );
        }
        for ( U32 p = 0u; p < partitionCount; ++p )
        {
            _partitionBufferLocks[p].clear();
        }

        const bool countDisplayLoDs = _stage == RenderStage::DISPLAY && RenderingComponent::CountingDisplayLoDs();
        const auto cbk = [&]( const U32 start, const U32 end )
        {
            GFX::MemoryBarrierCommand postDrawMemCmd{};
            for ( U32 i = start; i < end; ++i )
            {
                const VisibleNode& node = _visibleNodesCache.node( i );
                SceneGraphNode* sgn = node._node;
                RenderingComponent* rComp = sgn->get<RenderingComponent>();
                if ( !HasBackedPerNodeSlots( rComp ) )
                {
                    continue;
                }
                const RenderBinType binType = node._binType;
                DIVIDE_ASSERT( binType != RenderBinType::COUNT );
                if ( !queueParams.includes( binType ) || SkipsPrePass( *rComp, binType, stagePass ) )
                {
                    continue;
                }
                if ( rComp->drawState( stagePass ) )
                {
                    if ( Attorney::RenderingCompRenderPass::prepareDrawPackage( *rComp, cameraSnapshot, sceneRenderState, stagePass, postDrawMemCmd, false ) )
                    {
                        if ( countDisplayLoDs ) [[unlikely]]
                        {
                            Attorney::RenderingCompRenderPass::countDisplayLoD( *rComp, _displayLoDView );
                        }
                        _renderQueue->addNodeToQueue( sgn, stagePass, node._distanceToCameraSq, targetBin, binType );
                    }
                }
            }

            if ( !postDrawMemCmd._bufferLocks.empty() )
            {
                const U32 partitionIdx = start / partitionSize;
                DIVIDE_ASSERT( partitionIdx < partitionCount );
                _partitionBufferLocks[partitionIdx].insert( _partitionBufferLocks[partitionIdx].cend(),
                                                            postDrawMemCmd._bufferLocks.cbegin(),
                                                            postDrawMemCmd._bufferLocks.cend() );
            }
        };

        PROFILE_SCOPE( "prepareRenderQueues - parallel gather", Profiler::Category::Scene );
        const ParallelForDescriptor descriptor
        {
            ._iterCount = nodeCount,
            ._partitionSize = g_nodesPerPrepareDrawPartition,
            ._priority = TaskPriority::DONT_CARE
        };
        Parallel_For( _parent.parent().platformContext().taskPool( TaskPoolType::RENDERER ), descriptor, cbk );

        for ( U32 p = 0u; p < partitionCount; ++p )
        {
            const BufferLocks& locks = _partitionBufferLocks[p];
            if ( !locks.empty() )
            {
                memCmdInOut._bufferLocks.insert( memCmdInOut._bufferLocks.cend(), locks.cbegin(), locks.cend() );
            }
        }

        // Sort all bins
        _renderQueue->sort( stagePass, targetBin, renderOrder );

        _renderQueuePackages.clear();

        _renderQueue->populateRenderQueues( queueParams, _renderQueuePackages );


        Handle<ShaderProgram> timedShader = INVALID_HANDLE<ShaderProgram>;
        const bool alphaTested = content == RenderBinContent::ALPHA_TESTED;
        const bool timeShaders = ( stagePass._passType == RenderPassType::OIT_PASS || alphaTested ) && _context.queryGPUScopeTimings();
        bool shaderScopeOpen = false;
        for ( const auto& [rComp, pkg] : _renderQueuePackages )
        {
            if ( timeShaders )
            {
                const Handle<ShaderProgram> shader = pkg->pipelineCmd()._pipeline->descriptor()._shaderProgramHandle;
                if ( !shaderScopeOpen || shader != timedShader )
                {
                    if ( shaderScopeOpen )
                    {
                        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
                    }
                    auto scope = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut );
                    Util::StringFormatTo( scope->_scopeName, "{} Shader {}", alphaTested ? "Alpha Tested" : "OIT", Get( shader )->resourceName() );
                    timedShader = shader;
                    shaderScopeOpen = true;
                }
            }
            Attorney::RenderingCompRenderPassExecutor::getCommandBuffer( rComp, pkg, _drawSnapshots, bufferInOut );
        }
        if ( shaderScopeOpen )
        {
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }

        if ( params._stagePass._passType != RenderPassType::PRE_PASS )
        {
            auto cmd = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut );
            Util::StringFormatTo( cmd->_scopeName, "Post Render pass for stage [ {} ]", TypeUtil::RenderStageToString( stagePass._stage ), to_U32( stagePass._stage ) );

            _renderQueue->postRender( Attorney::ProjectManagerRenderPass::renderState( _parent.parent().projectManager().get() ),
                                      queueParams,
                                      bufferInOut );

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }
    }

    void RenderPassExecutor::prePass( const RenderPassParams& params, const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        DIVIDE_ASSERT( params._stagePass._passType == RenderPassType::PRE_PASS );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = " - PrePass";


        GFX::BeginRenderPassCommand renderPassCmd{};
        renderPassCmd._name = "DO_PRE_PASS";
        renderPassCmd._target = params._target;
        renderPassCmd._descriptor = params._targetDescriptorPrePass;
        renderPassCmd._clearDescriptor = params._clearDescriptorPrePass;

        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut, renderPassCmd );
        EnqueueRenderArea( params, bufferInOut );

        prepareRenderQueues( params, cameraSnapshot, RenderBinContent::OPAQUE, RenderingOrder::COUNT, bufferInOut, memCmdInOut );
        GFX::EnqueueCommand( bufferInOut, GFX::EndRenderPassCommand{} );

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void RenderPassExecutor::occlusionPass( ShaderBuffer& commandBuffer,
                                            const CameraSnapshot& cameraSnapshot,
                                            [[maybe_unused]] const size_t visibleNodeCount,
                                            const RenderTargetID& sourceDepthBuffer,
                                            const RenderTargetID& targetHiZBuffer,
                                            GFX::CommandBuffer& bufferInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "HiZ Construct & Cull";

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
        {
            ._range = {0u, U32_MAX },
            ._type = BufferSyncUsage::GPU_READ_TO_GPU_WRITE,
            ._buffer = commandBuffer.getBufferImpl()
        });

        // Update HiZ Target
        const auto [hizTexture, hizSampler] = _context.constructHIZ( sourceDepthBuffer, targetHiZBuffer, bufferInOut );
        {
            auto bindHiZ = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            Set( AddBinding( *bindHiZ, PerDrawSlot::TEX_0, ShaderStageVisibility::COMPUTE )._data, hizTexture, hizSampler );
            AppendOcclusionCommands( { _preparedPackages.data(), _preparedPackages.size() }, bufferInOut, _computeBatchRanges );
        }
        // Run occlusion culling CS
        RenderPass::PassData passData = this->passData();
        _occlusionSnapshots.record( GFXDevice::FrameCount(), *passData._uniforms, [&]( UniformData& uniforms )
        {
            passData._uniforms = &uniforms;
            _context.occlusionCull( passData,
                                   hizTexture,
                                   hizSampler,
                                   cameraSnapshot,
                                   _stage == RenderStage::DISPLAY,
                                   bufferInOut );
        } );
        // Occlusion recompaction of GPU-driven instance lists happened in AppendOcclusionCommands.
        patchInstanceCounts( commandBuffer, bufferInOut );

        GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_bufferLocks.emplace_back( BufferLock
        {
            ._range = {0u, U32_MAX },
            ._type = BufferSyncUsage::GPU_WRITE_TO_GPU_READ,
            ._buffer = commandBuffer.getBufferImpl()
        });

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void RenderPassExecutor::mainPass( const RenderPassParams& params, const CameraSnapshot& cameraSnapshot, RenderTarget& target, const bool prePassExecuted, const bool hasHiZ, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        DIVIDE_ASSERT( params._stagePass._passType == RenderPassType::MAIN_PASS );

        auto mainScope = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut );
        if ( IsShadowPass( params._stagePass ) )
        {
            Util::StringFormatTo( mainScope->_scopeName, "MainPass V{} L{} P{}",
                                 to_base( params._stagePass._variant ), params._stagePass._index,
                                 to_base( params._stagePass._pass ) );
        }
        else
        {
            mainScope->_scopeName = " - MainPass";
        }

        if ( params._target != INVALID_RENDER_TARGET_ID ) [[likely]]
        {

            GFX::BeginRenderPassCommand renderPassCmd{};
            renderPassCmd._name = "DO_MAIN_PASS";
            renderPassCmd._target = params._target;
            renderPassCmd._descriptor = params._targetDescriptorMainPass;
            renderPassCmd._clearDescriptor = params._clearDescriptorMainPass;

            GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut, renderPassCmd );
            EnqueueRenderArea( params, bufferInOut );

            bindColourPassResources( params, target, prePassExecuted, hasHiZ, bufferInOut );

            prepareRenderQueues( params, cameraSnapshot, RenderBinContent::OPAQUE, RenderingOrder::COUNT, bufferInOut, memCmdInOut );
            GFX::EnqueueCommand( bufferInOut, GFX::EndRenderPassCommand{} );
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void RenderPassExecutor::bindColourPassResources( const RenderPassParams& params, RenderTarget& target, const bool prePassExecuted, const bool hasHiZ, GFX::CommandBuffer& bufferInOut ) const
    {
        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        PostFX& postFX = _context.getRenderer().postFX();
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::SSR_SAMPLE, ShaderStageVisibility::FRAGMENT );
            const bool useSSR = UsesScreenSpaceReflections(
                params._stagePass._stage, postFX.getFilterState( FilterType::FILTER_SS_REFLECTIONS ) );
            const RTAttachment* ssrDataAtt = _context.renderTargetPool().getRenderTarget( RenderTargetNames::SSR_RESULT )->getAttachment( RTAttachmentType::COLOUR );
            Set( binding._data, postFX.getFilterBatch().ssrTexture( useSSR ), ssrDataAtt->_descriptor._sampler );
        }
        if ( params._stagePass._stage == RenderStage::DISPLAY )
        {
            // Sample the resolved single-sample normals under MSAA so opaque MainPass stays per-pixel rather than per-sample.
            RTAttachment* normalsAtt = params._target == RenderTargetNames::SCREEN
                ? _context.displayNormalsAttachment()
                : target.getAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::NORMALS );

            DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::SCENE_NORMALS, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, normalsAtt->texture(), normalsAtt->_descriptor._sampler );

            if ( params._target == RenderTargetNames::SCREEN && params._useMSAA )
            {
                // Opaque fragments on an edge read the sample they cover. The resolved value blends every surface in the pixel.
                RTAttachment* samplesAtt = target.getAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::NORMALS );
                DescriptorSetBinding& samplesBinding = AddBinding( *cmd, PerPassSlot::SCENE_NORMALS_MS, ShaderStageVisibility::FRAGMENT );
                Set( samplesBinding._data, samplesAtt->texture(), samplesAtt->_descriptor._sampler );
            }
        }
        if ( hasHiZ )
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::DEPTH, ShaderStageVisibility::FRAGMENT );
            const RenderTarget* hizTarget = _context.renderTargetPool().getRenderTarget( params._targetHIZ );
            RTAttachment* hizAtt = hizTarget->getAttachment( RTAttachmentType::COLOUR );
            Set( binding._data, hizAtt->texture(), hizAtt->_descriptor._sampler );
        }
        else if ( prePassExecuted )
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerPassSlot::DEPTH, ShaderStageVisibility::FRAGMENT );
            RTAttachment* depthAtt = target.getAttachment( RTAttachmentType::DEPTH );
            Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
        }
    }

    void RenderPassExecutor::alphaTestedDepthPass( const RenderPassParams& params, const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        DIVIDE_ASSERT( params._stagePass._passType == RenderPassType::PRE_PASS && HasAlphaTestedDepthPass( params._stagePass._stage ) );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = " - Alpha Tested Depth Pass";

        GFX::BeginRenderPassCommand renderPassCmd{};
        renderPassCmd._name = "DO_ALPHA_TESTED_DEPTH_PASS";
        renderPassCmd._target = params._target;
        // Depth only. Resolved again, so that later readers see the cutout geometry
        renderPassCmd._descriptor._autoResolveMSAA = true;
        renderPassCmd._descriptor._keepMSAADataAfterResolve = true;
        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut, renderPassCmd );
        EnqueueRenderArea( params, bufferInOut );

        prepareRenderQueues( params, cameraSnapshot, RenderBinContent::ALPHA_TESTED, RenderingOrder::COUNT, bufferInOut, memCmdInOut );
        GFX::EnqueueCommand( bufferInOut, GFX::EndRenderPassCommand{} );

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void RenderPassExecutor::alphaTestedPass( const RenderPassParams& params, const CameraSnapshot& cameraSnapshot, RenderTarget& target, const bool prePassExecuted, const bool hasHiZ, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        DIVIDE_ASSERT( params._stagePass._passType == RenderPassType::MAIN_PASS && !IsShadowPass( params._stagePass ) );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = " - Alpha Tested Pass";

        // Only the display stage has a velocity target. The pre-pass wrote it for everything else.
        const bool writeVelocity = params._stagePass._stage == RenderStage::DISPLAY;

        GFX::BeginRenderPassCommand renderPassCmd{};
        renderPassCmd._name = "DO_ALPHA_TESTED_PASS";
        renderPassCmd._target = params._target;
        renderPassCmd._descriptor = params._targetDescriptorMainPass;
        if ( writeVelocity )
        {
            renderPassCmd._descriptor._drawMask[to_base( GFXDevice::ScreenTargets::VELOCITY )] = true;
        }
        // This is the first colour pass, so it applies the main pass colour clears. Depth comes from the pre-pass.
        for ( U8 i = 0u; i < to_base( RTColourAttachmentSlot::COUNT ); ++i )
        {
            renderPassCmd._clearDescriptor[i] = params._clearDescriptorMainPass[i];
        }
        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut, renderPassCmd );
        EnqueueRenderArea( params, bufferInOut );

        bindColourPassResources( params, target, prePassExecuted, hasHiZ, bufferInOut );

        prepareRenderQueues( params, cameraSnapshot, RenderBinContent::ALPHA_TESTED, RenderingOrder::COUNT, bufferInOut, memCmdInOut );
        GFX::EnqueueCommand( bufferInOut, GFX::EndRenderPassCommand{} );

        if ( writeVelocity && params._useMSAA )
        {
            // The pre-pass already resolved velocity and depth. Resolve both again so post effects see alpha-tested geometry.
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Alpha Tested Velocity Resolve";
            GFX::BeginRenderPassCommand resolveCmd{};
            resolveCmd._name = "RESOLVE_ALPHA_TESTED_VELOCITY";
            resolveCmd._target = params._target;
            resolveCmd._descriptor._drawMask[to_base( GFXDevice::ScreenTargets::VELOCITY )] = true;
            resolveCmd._descriptor._autoResolveMSAA = true;
            resolveCmd._descriptor._keepMSAADataAfterResolve = true;
            GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut, resolveCmd );
            GFX::EnqueueCommand( bufferInOut, GFX::EndRenderPassCommand{} );
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void RenderPassExecutor::woitPass( const RenderPassParams& params, const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        DIVIDE_ASSERT( params._stagePass._passType == RenderPassType::OIT_PASS );

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = " - W-OIT Pass";

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "OIT Accumulation";
        // Step1: Draw translucent items into the accumulation and revealage buffers
        GFX::BeginRenderPassCommand* beginRenderPassOitCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
        beginRenderPassOitCmd->_name = "OIT PASS 1";
        beginRenderPassOitCmd->_target = params._targetOIT;
        beginRenderPassOitCmd->_clearDescriptor[to_base( GFXDevice::ScreenTargets::ACCUMULATION )] = { VECTOR4_ZERO, true };
        beginRenderPassOitCmd->_clearDescriptor[to_base( GFXDevice::ScreenTargets::NORMALS )]      = { float4( 0.f, 0.f, 0.f, 1.f ), true };
        beginRenderPassOitCmd->_clearDescriptor[to_base( GFXDevice::ScreenTargets::MODULATE )]     = { VECTOR4_ZERO, false };
        beginRenderPassOitCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::ACCUMULATION )] = true;
        beginRenderPassOitCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::NORMALS )]  = true;
        beginRenderPassOitCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::MODULATE )]  = true;
        beginRenderPassOitCmd->_descriptor._autoResolveMSAA = params._targetDescriptorMainPass._autoResolveMSAA;
        beginRenderPassOitCmd->_descriptor._keepMSAADataAfterResolve = params._targetDescriptorMainPass._keepMSAADataAfterResolve;
        EnqueueRenderArea( params, bufferInOut );

        prepareRenderQueues( params, cameraSnapshot, RenderBinContent::TRANSLUCENT, RenderingOrder::COUNT, bufferInOut, memCmdInOut );
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut )->_transitionMask[to_base( GFXDevice::ScreenTargets::MODULATE )] = false;
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

        RenderTarget* oitRT = _context.renderTargetPool().getRenderTarget( params._targetOIT );
        const auto& accumAtt = oitRT->getAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ACCUMULATION );
        const auto& normalsAtt = oitRT->getAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::NORMALS );
        const RenderTarget* target = _context.renderTargetPool().getRenderTarget( params._target );
        const bool writeNormals = target->hasAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::NORMALS );

        // Step2: Composition pass
        // Don't clear depth & colours and do not write to the depth buffer
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "OIT Composition";
        GFX::BeginRenderPassCommand* beginRenderPassCompCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut);
        beginRenderPassCompCmd->_name = "OIT PASS 2";
        beginRenderPassCompCmd->_target = params._target;
        beginRenderPassCompCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::ALBEDO )] = true;
        beginRenderPassCompCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::VELOCITY )] = false;
        beginRenderPassCompCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::NORMALS )] = writeNormals;
        beginRenderPassCompCmd->_descriptor._autoResolveMSAA = params._targetDescriptorMainPass._autoResolveMSAA;
        beginRenderPassCompCmd->_descriptor._keepMSAADataAfterResolve = params._targetDescriptorMainPass._keepMSAADataAfterResolve;
        EnqueueRenderArea( params, bufferInOut );

        GFX::EnqueueCommand<GFX::SetCameraCommand>( bufferInOut )->_cameraSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->snapshot();
        const auto variant = SelectOITCompositionVariant( writeNormals, params._useMSAA );
        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = s_OITCompositionPipelines[to_base( variant )];
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, accumAtt->texture(), accumAtt->_descriptor._sampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, normalsAtt->texture(), normalsAtt->_descriptor._sampler );
            }
        }
        GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void RenderPassExecutor::transparencyPass( const RenderPassParams& params, const CameraSnapshot& cameraSnapshot, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        DIVIDE_ASSERT( params._stagePass._passType == RenderPassType::TRANSPARENCY_PASS );

        //Grab all transparent geometry
        GFX::BeginRenderPassCommand beginRenderPassTransparentCmd{};
        beginRenderPassTransparentCmd._name = "DO_TRANSPARENCY_PASS";
        beginRenderPassTransparentCmd._target = params._target;
        beginRenderPassTransparentCmd._descriptor = params._targetDescriptorMainPass;

        GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut, beginRenderPassTransparentCmd );
        EnqueueRenderArea( params, bufferInOut );
        prepareRenderQueues( params, cameraSnapshot, RenderBinContent::TRANSLUCENT, RenderingOrder::BACK_TO_FRONT, bufferInOut, memCmdInOut );
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
    }

    void RenderPassExecutor::highlightPass( const RenderPassParams& params,
                                            const CameraSnapshot& cameraSnapshot,
                                            const RenderTarget& target,
                                            GFX::CommandBuffer& bufferInOut,
                                            GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const SceneRenderState& sceneRenderState = _parent.parent().projectManager()->activeProject()->getActiveScene()->state()->renderState();

        std::array<bool, Config::Stencil::HIGHLIGHT_CHANNEL_COUNT> channelUsed{};
        std::array<bool, 2> targetsUsed{};
        _highlightDraws.clear();
        for ( size_t i = 0u; i < _visibleNodesCache.size(); ++i )
        {
            const VisibleNode& node = _visibleNodesCache.node( i );
            const U8 channel = node._highlightChannel;
            if ( channel == Config::Stencil::NO_HIGHLIGHT_CHANNEL )
            {
                continue;
            }
            RenderingComponent* rComp = node._node->get<RenderingComponent>();
            if ( !HasBackedPerNodeSlots( rComp ) )
            {
                continue;
            }

            // Only the opaque bins and depth-first cutouts prepare pre-pass packages.
            // The main pass of those cutouts would fill their holes.
            const bool isOpaque = node._binType != RenderBinType::ALPHA_TESTED && node._binType != RenderBinType::TRANSLUCENT;
            const bool drawsDepthFirst = node._binType == RenderBinType::ALPHA_TESTED && DrawsDepthFirst( *rComp, params._stagePass._stage );
            RenderStagePass stagePass = params._stagePass;
            stagePass._passType = RenderPassType::PRE_PASS;
            if ( ( !isOpaque && !drawsDepthFirst ) || !rComp->drawState( stagePass ) )
            {
                stagePass._passType = RenderPassType::MAIN_PASS;
            }
            if ( rComp->drawState( stagePass ) &&
                 Attorney::RenderingCompRenderPass::prepareDrawPackage( *rComp,           //renderable
                                                                        cameraSnapshot,   //cameraSnapshot
                                                                        sceneRenderState, //sceneRenderState
                                                                        stagePass,        //renderStagePass
                                                                        memCmdInOut,      //postDrawMemCmd
                                                                        false ) )         //refreshData
            {
                HighlightDraw& draw = _highlightDraws.emplace_back();
                draw._usesMainPassTargets = drawsDepthFirst || stagePass._passType == RenderPassType::MAIN_PASS;
                draw._rComp = rComp;
                draw._pkg   = &Attorney::RenderingCompRenderPassExecutor::getDrawPackage( rComp, stagePass );

                PipelineDescriptor descriptor = draw._pkg->pipelineCmd()._pipeline->descriptor();
                descriptor._blendStates = {};
                if ( !isOpaque )
                {
                    descriptor._stateBlock._cullMode = CullMode::NONE;
                }
                ConfigureHighlightMark( descriptor._stateBlock, channel );
                draw._markPipeline = _context.newPipeline( descriptor );
                ConfigureHighlightOutline( descriptor._stateBlock, channel );
                draw._outlinePipeline = _context.newPipeline( descriptor );
                channelUsed[channel] = true;
                targetsUsed[draw._usesMainPassTargets ? 1u : 0u] = true;
            }
        }

        if ( _highlightDraws.empty() )
        {
            return;
        }

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Highlight Outlines";

        // OIT composition leaves its own camera bound
        GFX::EnqueueCommand<GFX::SetCameraCommand>( bufferInOut )->_cameraSnapshot = cameraSnapshot;

        const Rect<I32> viewport = PassArea( params, target );
        for ( const bool usesMainPassTargets : { false, true } )
        {
            if ( !targetsUsed[usesMainPassTargets ? 1u : 0u] )
            {
                continue;
            }

            // Vulkan wants an attachment for every shader output, even with colour writes off
            GFX::BeginRenderPassCommand* maskPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            maskPassCmd->_name = usesMainPassTargets ? "HIGHLIGHT_MASK_MAIN" : "HIGHLIGHT_MASK_PRE_PASS";
            maskPassCmd->_target = params._target;
            maskPassCmd->_descriptor = params._targetDescriptorMainPass;
            maskPassCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::ALBEDO )] = usesMainPassTargets;
            maskPassCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::VELOCITY )] = true;
            maskPassCmd->_descriptor._drawMask[to_base( GFXDevice::ScreenTargets::NORMALS )] = !usesMainPassTargets;
            EnqueueRenderArea( params, bufferInOut );

            for ( const HighlightDraw& draw : _highlightDraws )
            {
                if ( draw._usesMainPassTargets == usesMainPassTargets )
                {
                    Attorney::RenderingCompRenderPassExecutor::getCommandBuffer( draw._rComp, draw._pkg, _drawSnapshots, bufferInOut, draw._markPipeline );
                }
            }

            GFX::EnqueueCommand<GFX::PushViewportCommand>( bufferInOut )->_viewport = viewport;
            // Every viewport change uploads the camera block again, so draw all nodes per shift
            for ( const int2& offset : OUTLINE_OFFSETS )
            {
                Rect<I32> shifted = viewport;
                shifted.offsetX += offset.x;
                shifted.offsetY += offset.y;
                GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut )->_viewport = shifted;
                for ( const HighlightDraw& draw : _highlightDraws )
                {
                    if ( draw._usesMainPassTargets == usesMainPassTargets )
                    {
                        Attorney::RenderingCompRenderPassExecutor::getCommandBuffer( draw._rComp, draw._pkg, _drawSnapshots, bufferInOut, draw._outlinePipeline );
                    }
                }
            }
            GFX::EnqueueCommand<GFX::PopViewportCommand>( bufferInOut );
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        }

        GFX::BeginRenderPassCommand* fillPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
        fillPassCmd->_name = "HIGHLIGHT_FILL";
        fillPassCmd->_target = params._target;
        fillPassCmd->_descriptor = params._targetDescriptorMainPass;
        EnqueueRenderArea( params, bufferInOut );
        for ( U8 channel = 0u; channel < Config::Stencil::HIGHLIGHT_CHANNEL_COUNT; ++channel )
        {
            if ( channelUsed[channel] )
            {
                GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = s_HighlightFillPipelines[channel];
                GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData.data[0]._vec[0] = HIGHLIGHT_COLOURS[channel];
                GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
            }
        }

        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void RenderPassExecutor::resolveMainScreenTarget( const RenderPassParams& params, GFX::CommandBuffer& bufferInOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        // If we rendered to the multisampled screen target, we can now copy the colour to our regular buffer as we are done with it at this point
        if ( params._target == RenderTargetNames::SCREEN && params._useMSAA )
        {
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = " - Resolve Screen Targets";

            GFX::BeginRenderPassCommand* beginRenderPassCommand = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            beginRenderPassCommand->_target = RenderTargetNames::NORMALS_RESOLVED;
            beginRenderPassCommand->_clearDescriptor[0u] = { VECTOR4_ZERO, true };
            beginRenderPassCommand->_descriptor._drawMask[0u] = true;
            beginRenderPassCommand->_name = "RESOLVE_MAIN_GBUFFER";

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = s_ResolveGBufferPipeline;

            const RenderTarget* MSSource = _context.renderTargetPool().getRenderTarget( params._target );
            RTAttachment* normalsAtt = MSSource->getAttachment( RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::NORMALS );

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, normalsAtt->texture(), normalsAtt->_descriptor._sampler );

            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );

            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }
    }

    bool RenderPassExecutor::validateNodesForStagePass( const RenderStagePass stagePass, bool* const pendingShaderOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        bool ret = false;
        const I32 nodeCount = to_I32( _visibleNodesCache.size() );
        for ( I32 i = nodeCount - 1; i >= 0; i-- )
        {
            VisibleNode& node = _visibleNodesCache.node( i );
            if ( node._node != nullptr && stagePass._passType != RenderPassType::MAIN_PASS )
            {
                const RenderingComponent* rComp = node._node->get<RenderingComponent>();
                if ( rComp != nullptr )
                {
                    const RenderBinType binType = RenderQueue::getBinForNode( node._node, rComp->getMaterialInstance(), stagePass._stage );
                    DIVIDE_ASSERT( binType != RenderBinType::COUNT );
                    if ( !RenderQueue::PopulateQueueParams::RequiresMaterialForPreparation(
                             stagePass, binType, rComp->drawState( stagePass ) && !SkipsPrePass( *rComp, binType, stagePass ) ) )
                    {
                        continue;
                    }
                }
            }

            if ( !node.checkMaterialReadiness( [&]
                 {
                     return node._node != nullptr &&
                            Attorney::SceneGraphNodeRenderPassManager::canDraw( node._node, stagePass );
                 } ) )
            {
                ret = true;
                if ( pendingShaderOut != nullptr && !*pendingShaderOut && node._node != nullptr )
                {
                    const RenderingComponent* rComp = node._node->get<RenderingComponent>();
                    if ( rComp != nullptr && rComp->renderOptionEnabled( RenderingComponent::RenderOptions::IS_VISIBLE ) )
                    {
                        if ( rComp->shaderPending( stagePass ) )
                        {
                            *pendingShaderOut = true;
                        }
                    }
                }
            }
        }
        return ret;
    }

    void RenderPassExecutor::doCustomPass( const PlayerIndex playerIdx, Camera* camera, RenderPassParams params, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        (void)camera->updateLookAt();
        const CameraSnapshot& camSnapshot = camera->snapshot();
        if ( params._refreshLightData )
        {
            _lightDataBinding = Attorney::ProjectManagerRenderPass::prepareLightData( _parent.parent().projectManager().get(), params._stagePass, camSnapshot, memCmdInOut );
        }
        else
        {
            _lightDataBinding = {};
        }
        doCustomPass( playerIdx, camSnapshot, camera->getFrustum(), params, _lightDataBinding, bufferInOut, memCmdInOut, false );
    }

    void RenderPassExecutor::doCustomPass( const PlayerIndex playerIdx, const CameraSnapshot& camSnapshot, const Frustum& frustum,
                                          RenderPassParams params, const LightDataBinding lightData,
                                          GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut,
                                          const bool independentView )
    {
        const Memory::ScopedAllocationTag allocationTag{ Memory::AllocationPhase::VIEW_RECORDING };
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );
        DIVIDE_ASSERT( params._stagePass._stage == _stage );
        DIVIDE_ASSERT( !HasRenderArea( params ) || _stage == RenderStage::REFLECTION, "SampleScreenTexture needs a viewport that covers the target" );
        _lightDataBinding = lightData;
        const CameraSnapshot& activeCameraSnapshot =
            _parent.parent().projectManager()->activeProject()->getActiveScene()->displayCamera()->snapshot();

        const bool ownView = params._eyePlayer != ViewAttachment::NO_PLAYER && _stage == RenderStage::DISPLAY;
        _viewCamera = ownView ? &camSnapshot : nullptr;
        SCOPE_EXIT
        {
            _viewCamera = nullptr;
        };

        GFX::BeginDebugScopeCommand* beginDebugScopeCmd = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut );
        if ( params._passName.empty() )
        {
            Util::StringFormatTo( beginDebugScopeCmd->_scopeName, "Custom pass ( {} )", TypeUtil::RenderStageToString( _stage ) );
        }
        else
        {
            Util::StringFormatTo( beginDebugScopeCmd->_scopeName, "Custom pass ( {} - {} )", TypeUtil::RenderStageToString( _stage ), params._passName );
        }

        

        RenderTarget* target = _context.renderTargetPool().getRenderTarget( params._target );

        _visibleNodesCache.reset();
        if ( params._singleNodeRenderGUID == 0 ) [[unlikely]]
        {
            // Render nothing!
            NOP();
        }
        else if ( params._singleNodeRenderGUID == -1 ) [[likely]]
        {
            const Memory::ScopedAllocationTag visibilityTag{ Memory::AllocationPhase::VISIBILITY };
            // Cull the scene and grab the visible nodes
            I64 ignoreGUID = params._sourceNode == nullptr ? -1 : params._sourceNode->getGUID();

            NodeCullParams cullParams = {};
            Attorney::ProjectManagerRenderPass::initDefaultCullValues( _parent.parent().projectManager().get(), _stage, cullParams );

            cullParams._clippingPlanes = params._clippingPlanes;
            cullParams._stagePass = params._stagePass;
            cullParams._stagePass._passType = RenderPassType::COUNT;
            cullParams._minExtents = params._minExtents;
            cullParams._ignoredGUIDS = { &ignoreGUID, 1 };
            cullParams._cameraEyePos = camSnapshot._eye;
            cullParams._rangeCameraEyePos = _stage == RenderStage::NODE_PREVIEW ? camSnapshot._eye : activeCameraSnapshot._eye;
            cullParams._frustum = &frustum;
            cullParams._maxLoD = params._maxLoD;
            cullParams._viewPlayer = ownView ? params._eyePlayer : ViewAttachment::NO_PLAYER;
            cullParams._eyePlayer = params._eyePlayer;

            U16 cullFlags = params._cullFlags;
            if ( _stage == RenderStage::REFLECTION )
            {
                const auto& reflection = _context.context().config().rendering.reflection;
                if ( !reflection.includeGrass )
                {
                    cullFlags |= to_base( CullOptions::CULL_REFLECTION_GRASS );
                }
                if ( !reflection.includeTrees )
                {
                    cullFlags |= to_base( CullOptions::CULL_REFLECTION_TREES );
                }
                const auto  activeScene     = _parent.parent().projectManager()->activeProject()->getActiveScene();
                const auto& sceneReflection = activeScene->state()->renderState().reflectionSettings();
                const auto  reflector       = static_cast<ReflectorType>( params._stagePass._variant );
                if ( !sceneReflection.includeDynamicObjects( reflection.includeDynamicObjects, reflector ) )
                {
                    cullFlags |= to_base( CullOptions::CULL_REFLECTION_DYNAMIC_OBJECTS );
                }
            }
            if ( !( params._drawMask & to_U8( 1 << to_base( RenderPassParams::Flags::DRAW_DYNAMIC_NODES ) ) ) )
            {
                cullFlags |= to_base( CullOptions::CULL_DYNAMIC_NODES );
            }
            if ( !(params._drawMask & to_U8( 1 << to_base( RenderPassParams::Flags::DRAW_STATIC_NODES ) ) ) )
            {
                cullFlags |= to_base( CullOptions::CULL_STATIC_NODES );
            }
            Attorney::ProjectManagerRenderPass::cullScene( _parent.parent().projectManager().get(), cullParams, cullFlags, _visibleNodesCache );
        }
        else
        {
            const Memory::ScopedAllocationTag visibilityTag{ Memory::AllocationPhase::VISIBILITY };
            Attorney::ProjectManagerRenderPass::FindNode( _parent.parent().projectManager().get(), //mgr
                                                          camSnapshot._eye,                        //cameraEye
                                                          params._singleNodeRenderGUID,            //nodeGUID
                                                          params._singleNodeRoot,                  //detachedRoot
                                                          params._singleNodeIncludeSky,            //includeSky
                                                          _visibleNodesCache );                    //nodesOut
        }

        const bool drawTranslucents = (params._drawMask & to_U8( 1 << to_base( RenderPassParams::Flags::DRAW_TRANSLUCENT_NODES))) && _stage != RenderStage::SHADOW;

        constexpr bool doMainPass = true;
        // PrePass requires a depth buffer
        const bool doPrePass = _stage != RenderStage::SHADOW &&
                               params._target != INVALID_RENDER_TARGET_ID &&
                               target->usesAttachment( RTAttachmentType::DEPTH );
        const bool doOITPass = drawTranslucents && params._targetOIT != INVALID_RENDER_TARGET_ID;
        const bool doOcclusionPass = doPrePass && params._targetHIZ != INVALID_RENDER_TARGET_ID;

        // While the reveal gate holds, the backend may skip draws whose pipeline is still being built, so a caller that
        // caches this pass must treat it as incomplete. The gate also needs to hear about nodes that wait for a shader.
        Warmup::RevealGate& revealGate             = Warmup::GetRevealGate();
        const bool          revealGateArmed        = revealGate.armed();
        bool* const         callerPendingShaderOut = params._pendingShaderOut;
        bool                pendingShaderForGate   = false;
        if ( revealGateArmed )
        {
            params._pendingShaderOut = &pendingShaderForGate;
        }

        bool hasInvalidNodes = false;
        {
            PROFILE_SCOPE( "doCustomPass: Validate draw", Profiler::Category::Scene );
            const Memory::ScopedAllocationTag visibilityTag{ Memory::AllocationPhase::VISIBILITY };
            if ( doPrePass )
            {
                params._stagePass._passType = RenderPassType::PRE_PASS;
                hasInvalidNodes = validateNodesForStagePass( params._stagePass, params._pendingShaderOut ) || hasInvalidNodes;
            }
            if ( doMainPass )
            {
                params._stagePass._passType = RenderPassType::MAIN_PASS;
                hasInvalidNodes = validateNodesForStagePass( params._stagePass, params._pendingShaderOut ) || hasInvalidNodes;
            }
            if ( doOITPass )
            {
                params._stagePass._passType = RenderPassType::OIT_PASS;
                hasInvalidNodes = validateNodesForStagePass( params._stagePass, params._pendingShaderOut ) || hasInvalidNodes;
            }
            else if ( drawTranslucents )
            {
                params._stagePass._passType = RenderPassType::TRANSPARENCY_PASS;
                hasInvalidNodes = validateNodesForStagePass( params._stagePass, params._pendingShaderOut ) || hasInvalidNodes;
            }
        }

        if ( params._shadowBoundsFeedback != nullptr )
        {
            // Trees still draw into the cascade; their chunk-sized boxes only stay out of its fit, where they
            // would widen the cascade and change its size whenever a chunk enters or leaves it.
            for ( size_t i = 0u; i < _visibleNodesCache.size(); ++i )
            {
                const VisibleNode& node = _visibleNodesCache.node( i );
                if ( node._node == nullptr || !node._materialReady ||
                     node._node->getNode().type() != SceneNodeType::TYPE_SUBMESH ||
                     node._node->hasFlag( SceneGraphNode::Flags::VEGETATION_TREE ) )
                {
                    continue;
                }
                params._shadowBoundsFeedback->add( node._node->get<BoundsComponent>()->getBoundingBox() );
            }
        }

        // Tell the Rendering API to draw from our desired PoV
        GFX::SetCameraCommand* camCmd = GFX::EnqueueCommand<GFX::SetCameraCommand>( bufferInOut );
        camCmd->_cameraSnapshot = camSnapshot;

        GFX::EnqueueCommand<GFX::SetClipPlanesCommand>( bufferInOut )->_clippingPlanes =  params._clippingPlanes;

        // We prepare all nodes for the MAIN_PASS rendering. PRE_PASS and OIT_PASS are support passes only. Their order and sorting are less important.
        params._stagePass._passType = RenderPassType::MAIN_PASS;
        if ( _stage == RenderStage::DISPLAY )
        {
            _displayLoDView = RenderingComponent::NextDisplayLoDView();
        }
        const PreparedNodeData prepared = prepareNodeData( playerIdx,        //index
                                                           params,           //params
                                                           camSnapshot,      //cameraSnapshot
                                                           hasInvalidNodes,  //hasInvalidNodes
                                                           doPrePass,        //doPrePass
                                                           doOITPass,        //doOITPass
                                                           drawTranslucents, //drawTranslucents
                                                           bufferInOut,      //bufferInOut
                                                           memCmdInOut );    //memCmdInOut
        if ( params._dynamicNodesOut != nullptr )
        {
            // Only the nodes that draw are left in the list.
            for ( size_t i = 0u; i < _visibleNodesCache.size(); ++i )
            {
                const SceneGraphNode* node = _visibleNodesCache.node( i )._node;
                if ( node != nullptr && node->usageContext() != NodeUsageContext::NODE_STATIC )
                {
                    *params._dynamicNodesOut = true;
                    break;
                }
            }
        }

        // The bins now hold every prepared node, so empty bins mean their passes would draw nothing.
        const RenderQueue& preparedQueue = *_renderQueue;
        const bool hasAlphaTestedNodes = !preparedQueue.getBin( RenderBinType::ALPHA_TESTED ).empty();
        const bool hasTranslucentNodes = !preparedQueue.getBin( RenderBinType::TRANSLUCENT ).empty();

#   pragma region LIGHT_PASS
        // Display normals and roughness consume the same clustered decal lists as forward shading.
        if ( FeaturesForStage( _stage )._sceneLighting )
        {
            _context.getRenderer().prepareLighting( _stage,                      //stage
                                                    PassArea( params, *target ), //viewport
                                                    camSnapshot,                 //cameraSnapshot
                                                    _lightDataBinding,           //lightData
                                                    bufferInOut,                 //bufferInOut
                                                    independentView );           //independentView
        }
#   pragma endregion

#   pragma region PRE_PASS
        // We need the pass to be PRE_PASS even if we skip the prePass draw stage as it is the default state subsequent operations expect
        params._stagePass._passType = RenderPassType::PRE_PASS;
        if ( doPrePass )
        {
            prePass( params, camSnapshot, bufferInOut, memCmdInOut );
            if ( _stage == RenderStage::DISPLAY )
            {
                resolveMainScreenTarget( params, bufferInOut );
            }
        }
#   pragma endregion
#   pragma region HI_Z
        if ( doOcclusionPass )
        {
            //ToDo: Find a way to skip occlusion culling for low number of nodes in view but also keep light culling up and running -Ionut
            DIVIDE_ASSERT( params._stagePass._passType == RenderPassType::PRE_PASS );

            // This also renders into our HiZ texture that we may want to use later in PostFX
            occlusionPass( *prepared._commandBuffer, camSnapshot, prepared._visibleNodeCount, params._target, params._targetHIZ, bufferInOut );
        }
#   pragma endregion

#   pragma region MAIN_PASS
        // Same as for PRE_PASS. Subsequent operations expect a certain state
        params._stagePass._passType = RenderPassType::MAIN_PASS;
        if ( _stage == RenderStage::DISPLAY )
        {
            if ( !doPrePass )
            {
                _context.invalidatePreviousDepthHistory( playerIdx );
            }
            _context.getRenderer().postFX().prePass( playerIdx, camSnapshot, bufferInOut );
            if ( doPrePass )
            {
                // Preserve current depth after temporal effects have consumed the previous frame.
                _context.storePreviousDepthHistory( playerIdx, params._target, bufferInOut );
            }
        }
        if ( hasAlphaTestedNodes && doPrePass && HasAlphaTestedDepthPass( _stage ) )
        {
            RenderPassParams depthParams = params;
            depthParams._stagePass._passType = RenderPassType::PRE_PASS;
            alphaTestedDepthPass( depthParams, camSnapshot, bufferInOut, memCmdInOut );
        }
        if ( _stage == RenderStage::DISPLAY && doPrePass )
        {
            _context.getRenderer().postFX().lightingPass( playerIdx, camSnapshot, bufferInOut );
        }
        if ( doMainPass ) [[likely]]
        {
            // Shadow main passes already draw every bin, alpha-tested casters included.
            if ( hasAlphaTestedNodes && _stage != RenderStage::SHADOW && params._target != INVALID_RENDER_TARGET_ID )
            {
                DIVIDE_ASSERT( doPrePass || !HasAlphaTestedDepthPass( _stage ) );
                // Drawn first so its depth stops the opaque main pass's EQUAL test from shading what it covers.
                alphaTestedPass( params, camSnapshot, *target, doPrePass, doOcclusionPass, bufferInOut, memCmdInOut );
                for ( U8 i = 0u; i < to_base( RTColourAttachmentSlot::COUNT ); ++i )
                {
                    params._clearDescriptorMainPass[i]._enabled = false;
                }
            }
            // If we draw translucents, no point in resolving now. We can resolve after translucent pass
            mainPass( params, camSnapshot, *target, doPrePass, doOcclusionPass, bufferInOut, memCmdInOut );
        }
        else [[unlikely]]
        {
            DIVIDE_UNEXPECTED_CALL();
        }
#   pragma endregion

#   pragma region TRANSPARENCY_PASS
        if ( drawTranslucents && hasTranslucentNodes )
        {
            // If doOITPass is false, use forward pass shaders (i.e. MAIN_PASS again for transparents)
            if ( doOITPass )
            {
                params._stagePass._passType = RenderPassType::OIT_PASS;
                woitPass( params, camSnapshot, bufferInOut, memCmdInOut );
            }
            else
            {
                params._stagePass._passType = RenderPassType::TRANSPARENCY_PASS;
                transparencyPass( params, camSnapshot, bufferInOut, memCmdInOut );
            }
        }
#   pragma endregion

#   pragma region HIGHLIGHT_PASS
        if ( DrawsHighlights( _stage, doPrePass ) )
        {
            highlightPass( params, camSnapshot, *target, bufferInOut, memCmdInOut );
        }
#   pragma endregion

        if ( revealGateArmed )
        {
            if ( pendingShaderForGate )
            {
                revealGate.noteUnsettled();
            }
            if ( callerPendingShaderOut != nullptr )
            {
                *callerPendingShaderOut = true;
            }
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    U32 RenderPassExecutor::renderQueueSize() const
    {
        return to_U32( _renderQueuePackages.size() );
    }

    void RenderPassExecutor::OnRenderingComponentCreation( RenderingComponent* rComp )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        DIVIDE_ASSERT( Attorney::RenderingCompRenderPassExecutor::getIndirectionBufferEntry( rComp ) == NodeIndirectionData::INVALID_IDX );
        DIVIDE_ASSERT( Attorney::RenderingCompRenderPassExecutor::getIndirectionNodeData( rComp )._transformIDX == NodeIndirectionData::INVALID_IDX );

        const ClaimedSlot transformSlot = ClaimSlot( s_transformBuffer, []( const ClaimedSlot& slot )
        {
            if ( slot._backed )
            {
                UpdateBufferRange( s_transformBuffer._pendingUpdateRange, slot._index );
            }
        } );
        const U32 transformIDX = transformSlot._index;

        const ClaimedSlot indirectionSlot = ClaimSlot( s_indirectionBuffer, [transformIDX]( const ClaimedSlot& slot )
        {
            auto& data = s_indirectionBuffer._data;
            if ( slot._backed )
            {
                data._gpuData[slot._index]._transformIDX = transformIDX;
                UpdateBufferRange( s_indirectionBuffer._pendingUpdateRange, slot._index );
            }
            else
            {
                data._pendingTransformLinks.emplace_back( slot._index, transformIDX );
            }
        } );

        Attorney::RenderingCompRenderPassExecutor::setIndirectionBufferEntry( rComp, indirectionSlot._index );
        Attorney::RenderingCompRenderPassExecutor::setTransformIDX( rComp, transformIDX );
    }

    void RenderPassExecutor::OnRenderingComponentDestruction( RenderingComponent* rComp )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        const U32 indirectionIDX = Attorney::RenderingCompRenderPassExecutor::getIndirectionBufferEntry( rComp );
        DIVIDE_ASSERT (indirectionIDX != NodeIndirectionData::INVALID_IDX);
        {
            LockGuard<SharedMutex> w_lock(s_indirectionBuffer._data._freeListLock);
            DIVIDE_ASSERT( !s_indirectionBuffer._data._freeList[indirectionIDX] );
            s_indirectionBuffer._data._freeList[indirectionIDX] = true;
            if ( indirectionIDX < s_indirectionBuffer._data._gpuData.size() )
            {
                UpdateBufferRange(s_indirectionBuffer._pendingUpdateRange, indirectionIDX);
                s_indirectionBuffer._data._gpuData[indirectionIDX] = {};
            }
        }
        Attorney::RenderingCompRenderPassExecutor::setIndirectionBufferEntry(rComp, NodeIndirectionData::INVALID_IDX);

        const NodeIndirectionData& data = Attorney::RenderingCompRenderPassExecutor::getIndirectionNodeData(rComp);
        DIVIDE_ASSERT( data._transformIDX != NodeIndirectionData::INVALID_IDX );
        {
            LockGuard<SharedMutex> w_lock(s_transformBuffer._data._freeListLock);
            s_transformBuffer._data._freeList[data._transformIDX] = true;
            if ( data._transformIDX < s_transformBuffer._data._gpuData.size() )
            {
                UpdateBufferRange(s_transformBuffer._pendingUpdateRange, data._transformIDX);
                s_transformBuffer._data._gpuData[data._transformIDX] = {};
            }
            Attorney::RenderingCompRenderPassExecutor::setTransformIDX(rComp, NodeIndirectionData::INVALID_IDX);
        }
    }

} //namespace Divide
