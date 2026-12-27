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
#ifndef VK_RESOURCES_H
#define VK_RESOURCES_H

#include "Platform/Video/Headers/RenderAPIWrapper.h"
#include "Core/Headers/RenderSmokeTest.h"

#include "vkInitializers.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Platform/Video/Headers/BlendingProperties.h"
#include "Platform/Video/RenderBackend/Vulkan/Vulkan-Descriptor-Allocator/descriptor_allocator.h"

#include <EASTL/fixed_function.h>

namespace vke
{
    FWD_DECLARE_MANAGED_CLASS( DescriptorAllocatorPool );
};

VK_DEFINE_HANDLE( VmaAllocator )

namespace NS_GLIM {
    enum class GLIM_ENUM : int;
}; //namespace NS_GLIM

// Custom define for better code readability
#define VK_FLAGS_NONE 0

// Default fence timeout in nanoseconds
#define DEFAULT_FENCE_TIMEOUT 100000000000


namespace Divide {

class VKDevice;
class vkShaderProgram;
class Pipeline;
enum class DescriptorSetBindingType : U8;

[[noreturn]] void ReportVulkanDeviceLost( const char* operation, const VKDevice* device = nullptr ) noexcept;

FWD_DECLARE_MANAGED_CLASS( VKSwapChain );


namespace Debug {
    extern PFN_vkCmdBeginDebugUtilsLabelEXT vkCmdBeginDebugUtilsLabelEXT;
    extern PFN_vkCmdEndDebugUtilsLabelEXT vkCmdEndDebugUtilsLabelEXT;
    extern PFN_vkCmdInsertDebugUtilsLabelEXT vkCmdInsertDebugUtilsLabelEXT;
    extern PFN_vkSetDebugUtilsObjectNameEXT vkSetDebugUtilsObjectNameEXT;
    extern PFN_vkSetDebugUtilsObjectTagEXT vkSetDebugUtilsObjectTagEXT;

    void SetObjectName(VkDevice device, uint64_t object, VkObjectType objectType, const char* name);
    void SetObjectTag(VkDevice device, uint64_t object, const VkObjectType objectType, size_t tagSize, void* tagData, uint64_t tagName);
};

constexpr U32 INVALID_VK_QUEUE_INDEX = U32_MAX;

enum class QueueType : U8
{
    GRAPHICS,
    COMPUTE,
    TRANSFER,
    COUNT
};

/// One submit serial per immediate command context, indexed by QueueType
using VKImmediateSerials = std::array<U64, to_base( QueueType::COUNT )>;

struct VKQueue {
    VkQueue _queue{};
    VkCommandPool _pool{ VK_NULL_HANDLE };
    U32 _index{ INVALID_VK_QUEUE_INDEX };
    U32 _optimalImageTransferToQueueFamilies{ 0u };
    QueueType _type{QueueType::COUNT};
};

/// A queue type the device has no separate family for runs on the graphics queue, so its resources never change owner.
[[nodiscard]] constexpr bool IsSeparateQueueFamily( const U32 graphicsFamily, const U32 family ) noexcept
{
    return family != INVALID_VK_QUEUE_INDEX && graphicsFamily != INVALID_VK_QUEUE_INDEX && family != graphicsFamily;
}

/// Initial uploads copy on the transfer queue only when it is a separate family and the engine allows it (decision 0035)
[[nodiscard]] constexpr QueueType SelectUploadQueue( const bool transferUploadsEnabled, const U32 graphicsFamily, const U32 transferFamily ) noexcept
{
    return transferUploadsEnabled && IsSeparateQueueFamily( graphicsFamily, transferFamily ) ? QueueType::TRANSFER : QueueType::GRAPHICS;
}

/// Queues without graphics support may not copy depth or stencil aspects to images unless maintenance10 is enabled
[[nodiscard]] constexpr bool CopyQueueSupportsAspects( const VkImageAspectFlags aspects ) noexcept
{
    return (aspects & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) == 0u;
}

/// True when maintenance9 allows an optimal-tiled exclusive image with `imageUsage` to move from a queue family
/// reporting `optimalImageTransferToQueueFamilies` to `dstFamily` without a queue family ownership transfer (decision 0035).
[[nodiscard]] constexpr bool SupportsImplicitOptimalImageOwnership( const bool maintenance9,
                                                                    const U32 optimalImageTransferToQueueFamilies,
                                                                    const U32 dstFamily,
                                                                    const VkImageUsageFlags imageUsage ) noexcept
{
    if ( !maintenance9 || dstFamily >= 32u )
    {
        return false;
    }

    if ( (optimalImageTransferToQueueFamilies & (1u << dstFamily)) == 0u )
    {
        return false;
    }

    constexpr VkImageUsageFlags EXCLUDED_USAGE =
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT |
        VK_IMAGE_USAGE_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT |
        VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR;

    return (imageUsage & EXCLUDED_USAGE) == 0u;
}

/// Queue families an upload runs on. The copy releases the resource to graphics only when they differ.
struct VKUploadFamilies
{
    /// The graphics follow-up waits on the copy at these stages, and its acquire barrier starts from them
    static constexpr VkPipelineStageFlags2 ACQUIRE_WAIT_STAGES = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    U32 _copy{ INVALID_VK_QUEUE_INDEX };
    U32 _graphics{ INVALID_VK_QUEUE_INDEX };
    /// maintenance9 lets exclusive buffers and qualifying optimal images change queue family without ownership transfers
    bool _maintenance9{ false };
    /// Copy family's VkQueueFamilyOwnershipTransferPropertiesKHR::optimalImageTransferToQueueFamilies
    U32 _optimalImageTransferToQueueFamilies{ 0u };

    [[nodiscard]] bool transfersOwnership() const noexcept { return _copy != _graphics; }
    [[nodiscard]] bool transfersBufferOwnership() const noexcept { return transfersOwnership() && !_maintenance9; }
    [[nodiscard]] bool transfersOptimalImageOwnership( const VkImageUsageFlags imageUsage ) const noexcept
    {
        return transfersOwnership() &&
               !SupportsImplicitOptimalImageOwnership( _maintenance9, _optimalImageTransferToQueueFamilies, _graphics, imageUsage );
    }
};

/// A submission waits until the immediate context of _queue has completed _serial before running _stages
struct VKQueueWait
{
    /// Queue family ownership transfer waits must cover ALL_COMMANDS so the acquire barrier on the receiving queue
    /// chains after the semaphore wait even without VK_KHR_maintenance8.
    static constexpr VkPipelineStageFlags2 OWNERSHIP_ACQUIRE_STAGES = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;

    [[nodiscard]] static constexpr VKQueueWait ForOwnershipAcquire( const QueueType queue, const U64 serial ) noexcept
    {
        return
        {
            ._serial = serial,
            ._stages = OWNERSHIP_ACQUIRE_STAGES,
            ._queue = queue
        };
    }

    U64 _serial{ 0u };
    VkPipelineStageFlags2 _stages{ VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT };
    QueueType _queue{ QueueType::COUNT };
};

/// Turns a barrier into the release half of a queue family ownership transfer. The producing queue keeps the source
/// scope and any layout change; the destination scope belongs to the acquire.
template<typename Barrier>
constexpr void MakeQueueRelease( Barrier& barrier, const U32 srcFamily, const U32 dstFamily ) noexcept
{
    barrier.srcQueueFamilyIndex = srcFamily;
    barrier.dstQueueFamilyIndex = dstFamily;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_NONE;
    barrier.dstAccessMask = VK_ACCESS_2_NONE;
}

/// Turns a barrier into the acquire half of a queue family ownership transfer and widens the paired timeline wait to
/// ALL_COMMANDS so the acquire always orders after the release without relying on VK_KHR_maintenance8.
template<typename Barrier>
constexpr void MakeQueueAcquire( Barrier& barrier, const U32 srcFamily, const U32 dstFamily, VKQueueWait& wait ) noexcept
{
    wait._stages = VKQueueWait::OWNERSHIP_ACQUIRE_STAGES;
    barrier.srcQueueFamilyIndex = srcFamily;
    barrier.dstQueueFamilyIndex = dstFamily;
    barrier.srcStageMask = VKQueueWait::OWNERSHIP_ACQUIRE_STAGES;
    barrier.srcAccessMask = VK_ACCESS_2_NONE;
}

/// Turns a barrier into the acquire half of a queue family ownership transfer whose submission wait was built with
/// VKQueueWait::ForOwnershipAcquire.
template<typename Barrier>
constexpr void MakeQueueAcquire( Barrier& barrier, const U32 srcFamily, const U32 dstFamily ) noexcept
{
    barrier.srcQueueFamilyIndex = srcFamily;
    barrier.dstQueueFamilyIndex = dstFamily;
    barrier.srcStageMask = VKQueueWait::OWNERSHIP_ACQUIRE_STAGES;
    barrier.srcAccessMask = VK_ACCESS_2_NONE;
}

struct CompiledPipeline
{
    static constexpr U16 INVALID_PENDING_BUILD_SLOT = U16_MAX;

    VkPipelineBindPoint _bindPoint{ VK_PIPELINE_BIND_POINT_MAX_ENUM };
    vkShaderProgram* _program{ nullptr };
    I64 _programGUID{ I64_LOWEST };
    VkPipeline _vkPipeline{ VK_NULL_HANDLE };
    VkPipeline _vkPipelineWireframe{ VK_NULL_HANDLE };
    VkPipelineLayout _vkPipelineLayout{ VK_NULL_HANDLE };
    VkDescriptorSetLayout _perPassLayout{ VK_NULL_HANDLE };
    U32 _perPassBindingMask{ U32_MAX }; ///< See PipelineDescriptor
    PrimitiveTopology _topology{ PrimitiveTopology::COUNT };
    VkShaderStageFlags _stageFlags{ VK_FLAGS_NONE };
    VkDescriptorSetLayout* _descriptorSetlayout{ nullptr };
    U16 _pendingBuildSlot{ INVALID_PENDING_BUILD_SLOT };
    bool _multiDrawCompatible{ false };
    bool _isValid{false};
    /// A failed wireframe build is not retried by every wireframe draw
    bool _wireframeBuildFailed{ false };
};

/// Only graphics pipelines that rasterise triangles have a wireframe variant, and it is built the first time a wireframe draw needs it
[[nodiscard]] constexpr bool SupportsWireframeVariant( const VkPipelineBindPoint bindPoint, const PrimitiveTopology topology ) noexcept
{
    return bindPoint == VK_PIPELINE_BIND_POINT_GRAPHICS &&
           ( topology == PrimitiveTopology::TRIANGLES ||
             topology == PrimitiveTopology::TRIANGLE_STRIP ||
             topology == PrimitiveTopology::TRIANGLE_FAN ||
             topology == PrimitiveTopology::TRIANGLES_ADJACENCY ||
             topology == PrimitiveTopology::TRIANGLE_STRIP_ADJACENCY );
}

[[nodiscard]] constexpr bool IndexedIndirectBatchBuffersCompatible( const BufferUsageType first,
                                                                    const BufferUsageType second ) noexcept
{
    return ( first == BufferUsageType::VERTEX_BUFFER && second == BufferUsageType::INDEX_BUFFER ) ||
           ( first == BufferUsageType::INDEX_BUFFER && second == BufferUsageType::VERTEX_BUFFER );
}

struct VKRenderingSignature
{
    std::array<VkFormat, to_base( RTColourAttachmentSlot::COUNT )> _colourFormats{};
    U32 _colourAttachmentCount{ 0u };
    U32 _viewMask{ 0u };
    VkFormat _depthFormat{ VK_FORMAT_UNDEFINED };
    VkFormat _stencilFormat{ VK_FORMAT_UNDEFINED };
    U8 _sampleCount{ 0u };

    [[nodiscard]] static VKRenderingSignature From( const VkPipelineRenderingCreateInfo& info, U8 sampleCount ) noexcept;
    bool operator==( const VKRenderingSignature& ) const noexcept = default;
};

struct VKPipelineCacheKey
{
    size_t _pipelineStateHash{ 0u };
    size_t _blendStateHash{ 0u };
    U32 _colourWrite{ 0u };
    VKRenderingSignature _rendering{};

    [[nodiscard]] static VKPipelineCacheKey From( const Pipeline& pipeline, const VKRenderingSignature& rendering ) noexcept;
    bool operator==( const VKPipelineCacheKey& ) const noexcept = default;
};

struct VKPipelineCacheKeyHash
{
    [[nodiscard]] size_t operator()( const VKPipelineCacheKey& key ) const noexcept;
};

/// Newly compiled pipelines are written to the pipeline cache file once compilation has gone quiet,
/// or after a bounded wait while pipelines keep arriving
[[nodiscard]] constexpr bool PipelineCacheSaveDue( const U64 nowUS, const U64 firstMissUS, const U64 lastMissUS ) noexcept
{
    return nowUS - lastMissUS >= Config::Vulkan::PIPELINE_CACHE_SAVE_QUIET_US ||
           nowUS - firstMissUS >= Config::Vulkan::PIPELINE_CACHE_SAVE_MAX_DELAY_US;
}

struct PipelineBuilder
{
    fixed_vector<VkPipelineShaderStageCreateInfo, to_base(ShaderType::COUNT)> _shaderStages;
    VkPipelineVertexInputStateCreateInfo _vertexInputInfo;
    VkPipelineInputAssemblyStateCreateInfo _inputAssembly;
    VkViewport _viewport;
    VkRect2D _scissor;
    VkPipelineRasterizationStateCreateInfo _rasterizer;
    fixed_vector<VkPipelineColorBlendAttachmentState, to_base( RTColourAttachmentSlot::COUNT )> _colorBlendAttachments;
    VkPipelineMultisampleStateCreateInfo _multisampling;
    VkPipelineLayout _pipelineLayout;
    VkPipelineDepthStencilStateCreateInfo _depthStencil;
    VkPipelineTessellationStateCreateInfo _tessellation;
    /// Pipelines this builder created that the pipeline cache could not serve
    U32 _pipelineCacheMisses{ 0u };
    /// The next graphics build is the derived wireframe debug variant, not a material's own pipeline
    bool _derivedWireframeVariant{ false };
    /// Cleared by builds that create no pipeline for drawing, such as priming
    bool _countWarmup{ true };
    /// Attachment formats for a build that runs off the render thread. Null reads the render thread's current target.
    const VkPipelineRenderingCreateInfo* _renderInfo{ nullptr };

    VkPipeline build_pipeline( VkDevice device, VkPipelineCache pipelineCache, bool graphics );

    private:
    VkPipeline build_compute_pipeline( VkDevice device, VkPipelineCache pipelineCache );
    VkPipeline build_graphics_pipeline( VkDevice device, VkPipelineCache pipelineCache );
};

struct VkPipelineEntry
{
    VkPipeline _pipeline{ VK_NULL_HANDLE };
    VkPipelineLayout _layout{ VK_NULL_HANDLE };
};

struct DynamicBinding
{
    U32 _offset{ 0u };
    U8 _slot{ U8_MAX };
};

using DynamicBindings = fixed_vector<DynamicBinding, MAX_BINDINGS_PER_DESCRIPTOR_SET>;

class VKImmediateSubmitStatus
{
public:
    [[nodiscard]] bool record( const VkResult result ) noexcept
    {
        if ( result != VK_SUCCESS )
        {
            _failed.store( true, std::memory_order_release );
            return false;
        }
        return true;
    }

    [[nodiscard]] bool failed() const noexcept { return _failed.load( std::memory_order_acquire ); }
    void reset() noexcept { _failed.store( false, std::memory_order_release ); }

private:
    std::atomic_bool _failed{ false };
};

/// Command buffer slots of an immediate context. A submitter claims a slot under the context's lock, waits for the
/// slot's previous submission without the lock, then records into the slot and releases it with its new serial.
template<size_t N>
struct VKImmediateSlots
{
    static constexpr size_t INVALID_SLOT = N;

    /// Claims the free slot whose last submission is oldest, so its wait is the most likely to be over already.
    /// Returns INVALID_SLOT if every slot is claimed.
    [[nodiscard]] size_t claim() noexcept
    {
        size_t slot = INVALID_SLOT;
        for ( size_t i = 0u; i < N; ++i )
        {
            if ( !_claimed[i] && ( slot == INVALID_SLOT || _serials[i] < _serials[slot] ) )
            {
                slot = i;
            }
        }
        if ( slot != INVALID_SLOT )
        {
            _claimed[slot] = true;
        }
        return slot;
    }

    [[nodiscard]] bool hasFree() const noexcept
    {
        return std::ranges::find( _claimed, false ) != std::ranges::end( _claimed );
    }

    /// Serial of the slot's last submission, or 0 if it has none that can still be pending.
    [[nodiscard]] U64 serial( const size_t slot ) const noexcept { return _serials[slot]; }

    /// Frees a claimed slot. serial is the slot's newest submission: the new one, or the previous one if nothing was submitted.
    void release( const size_t slot, const U64 serial ) noexcept
    {
        DIVIDE_ASSERT( slot < N && _claimed[slot] );
        _claimed[slot] = false;
        _serials[slot] = serial;
    }

  private:
    std::array<U64, N> _serials{};
    std::array<bool, N> _claimed{};
};


/// Records and submits short command buffers outside the frame on one queue. Each submission signals its serial on
/// the context's timeline semaphore, which other queues wait on and deferred deletion polls (decision 0034).
struct VKImmediateCmdContext
{
    static constexpr U8 BUFFER_COUNT = 4u;
    static constexpr size_t MAX_QUEUE_WAITS = to_base( QueueType::COUNT );

    using FlushCallback = std::function<void( VkCommandBuffer cmd, QueueType queue, U32 queueIndex )>;
    explicit VKImmediateCmdContext( const Configuration& config, VKDevice& context, QueueType type );
    ~VKImmediateCmdContext();

    /// Records and submits one command buffer after the listed serials of other contexts complete. If the claimed
    /// slot's previous submission is still running, waits for it without holding the submit lock.
    /// Returns the submission's serial, or 0 if nothing was submitted.
    U64 flushCommandBuffer( FlushCallback&& function, const char* scopeName, std::span<const VKQueueWait> waits = {} );

    /// Serial of the newest flushCommandBuffer call. It advances before the callback records, so resources
    /// retired from inside the callback are covered by the submission that uses them.
    [[nodiscard]] U64 submitSerial() const noexcept { return _submitSerial.load( std::memory_order_acquire ); }

    /// Queries the timeline semaphore without blocking. Writes the completed serial on VK_SUCCESS and 0 otherwise,
    /// allowing callers that require a valid cross-queue dependency to distinguish a failed query from serial 0.
    [[nodiscard]] VkResult queryCompletedSerial( U64& serialOut ) const;

    /// Newest serial at or below which every submission is complete, read from the timeline semaphore. Never blocks.
    [[nodiscard]] U64 pollCompletedSerial() const;

    /// Blocks until the given serial completes. The caller must not hold a lock the frame path needs.
    [[nodiscard]] VkResult waitForSerial( U64 serial ) const;

    [[nodiscard]] VkSemaphore timeline() const noexcept { return _timeline; }
    [[nodiscard]] U32 queueFamily() const noexcept { return _queueIndex; }

    /// Completed serial given the timeline's counter and the serial of a submission that failed and will never
    /// signal. Every later flush is refused after a failure, so the failed serial counts as complete once the
    /// submissions before it are.
    [[nodiscard]] static U64 CompletedSerial( U64 counterValue, U64 abandonedSerial ) noexcept;

  private:
    void releaseSlot( size_t slot, U64 serial, bool wakeAll );

    Mutex _submitLock;
    /// Signalled when a slot is released, for submitters that found every slot claimed
    std::condition_variable _slotReleased;
    std::array<VkCommandBuffer, BUFFER_COUNT> _commandBuffers{};
    VKImmediateSlots<BUFFER_COUNT> _slots;
    VKDevice& _context;
    const Configuration& _config;
    VkCommandPool _commandPool{ VK_NULL_HANDLE };
    VkSemaphore _timeline{ VK_NULL_HANDLE };
    std::atomic<U64> _submitSerial{ 0u };
    std::atomic<U64> _abandonedSerial{ 0u };
    const U32 _queueIndex;
    const QueueType _type;
    /// Only contexts on the graphics queue hand a binary semaphore to the next frame; other queues are waited on by serial
    const bool _joinsFrameChain;
};

FWD_DECLARE_MANAGED_STRUCT( VKImmediateCmdContext );

struct VMAAllocatorInstance
{
    VmaAllocator* _allocator{ nullptr };
    Mutex _allocatorLock;
    /// Largest buffer placed in device-local, host-visible memory. Limited only when that heap is a small BAR window.
    size_t _maxMappableDeviceLocalBytes{ std::numeric_limits<size_t>::max() };
    /// Memory types that are device-local but not host-visible (0 on devices where every device-local type is mappable)
    U32 _unmappableDeviceLocalTypeBits{ 0u };
};

struct DescriptorAllocator
{
    U8 _frameCount{ 1u };
    vke::DescriptorAllocatorHandle _handle{};
    vke::DescriptorAllocatorPool_uptr _allocatorPool{ nullptr };
};

struct VKBufferBindingState
{
    struct VertexBinding
    {
        VkBuffer _buffer{ VK_NULL_HANDLE };
        VkDeviceSize _offset{ 0u };
        bool _valid{ false };
    };

    [[nodiscard]] bool updateVertexBinding( const U16 binding, const VkBuffer buffer, const VkDeviceSize offset ) noexcept
    {
        if ( binding >= _vertexBindings.size() )
        {
            return true;
        }

        VertexBinding& current = _vertexBindings[binding];
        if ( current._valid && current._buffer == buffer && current._offset == offset )
        {
            return false;
        }

        current = { buffer, offset, true };
        return true;
    }

    [[nodiscard]] bool updateIndexBinding( const VkBuffer buffer, const VkDeviceSize offset, const VkIndexType type ) noexcept
    {
        if ( _indexValid && _indexBuffer == buffer && _indexOffset == offset && _indexType == type )
        {
            return false;
        }

        _indexBuffer = buffer;
        _indexOffset = offset;
        _indexType = type;
        _indexValid = true;
        return true;
    }

    void reset() noexcept { *this = {}; }

private:
    std::array<VertexBinding, to_base( AttribLocation::COUNT )> _vertexBindings{};
    VkBuffer _indexBuffer{ VK_NULL_HANDLE };
    VkDeviceSize _indexOffset{ 0u };
    VkIndexType _indexType{ VK_INDEX_TYPE_UINT16 };
    bool _indexValid{ false };
};

struct VKPerWindowState
{
    DisplayWindow* _window{ nullptr };
    VKSwapChain_uptr _swapChain{ nullptr };
    VkSurfaceKHR _surface{ VK_NULL_HANDLE };

    VkExtent2D _windowExtents{};
    bool _skipEndFrame{ false };
    bool _frameInProgress{ false };
    bool _recreateAfterPresent{ false };
    bool _needsRecreate{ false };
    VKBufferBindingState _bufferBindings{};

    struct VKDynamicState
    {
        RenderStateBlock _block{};
        bool _frontFaceInverted{ false };
        bool _isSet{ false };

        [[nodiscard]] bool needsStencilTestUpdate( const bool enabled ) const noexcept
        {
            return !_isSet || _block._stencilEnabled != enabled;
        }

        [[nodiscard]] bool needsStencilValuesReset() const noexcept
        {
            return !_isSet || !_block._stencilEnabled;
        }

    } _activeState;
};

struct VKStateTracker
{
    void init( const Configuration& config, VKDevice* device, VKPerWindowState* mainWindow );
    void reset();
    void setDefaultState();

    VKImmediateCmdContext* IMCmdContext( QueueType type ) const;
    [[nodiscard]] VKImmediateSerials immediateSubmitSerials() const noexcept;
    [[nodiscard]] VKImmediateSerials pollImmediateCompletedSerials() const;
    /// Queue that copies the initial contents of new textures and buffers
    [[nodiscard]] QueueType uploadQueue() const noexcept { return _uploadQueue; }
    [[nodiscard]] bool supportsMaintenance9() const noexcept { return _maintenance9; }
    [[nodiscard]] U32 uploadOptimalImageTransferToQueueFamilies() const noexcept { return _uploadOptimalImageTransferToQueueFamilies; }

    VKDevice* _device{ nullptr };
    VKImmediateSubmitStatus _immediateSubmitStatus{};
    VKPerWindowState* _activeWindow{ nullptr };
    VkCommandBuffer _computeRegion{ VK_NULL_HANDLE }; ///< Inside an async compute region, commands record here

    VMAAllocatorInstance _allocatorInstance{};
    std::array<DescriptorAllocator, to_base( DescriptorSetUsage::COUNT )> _descriptorAllocators;
    CompiledPipeline _pipeline{};
    const Pipeline* _logicalPipeline{ nullptr };
    /// Program of the last bind when that bind was skipped because its pipeline is still being built.
    /// Uniforms sent to it are still staged, so a sender that uploads only on change loses nothing.
    vkShaderProgram* _deferredProgram{ nullptr };
    VKRenderingSignature _renderingSignature{};
    VKRenderingSignature _boundRenderingSignature{};

    VkPipelineRenderingCreateInfo _pipelineRenderInfo{};

    VkBuffer _drawIndirectBuffer{ VK_NULL_HANDLE };
    size_t _drawIndirectBufferOffset{ 0u };

    VkShaderStageFlags _pipelineStageMask{ VK_FLAGS_NONE };

    RenderTargetID _activeRenderTargetID{ INVALID_RENDER_TARGET_ID };
    size_t _activeRenderTargetColourAttachmentCount{ 0u };
    vec2<U16> _activeRenderTargetDimensions{ 1u };

    U8 _activeMSAASamples{ 1u };
    bool _pushConstantsValid{ false };
    /// The active camera is mirrored (see RenderAPIWrapper::setFrontFaceFlipped)
    bool _frontFaceFlipped{ false };

    bool* _enabledAPIDebugging;
    bool* _assertOnAPIError;

    [[nodiscard]] bool needsGraphicsPipelineRebind( const bool requiresImmediateBind = false ) const noexcept
    {
        return _logicalPipeline != nullptr &&
               _pipeline._bindPoint == VK_PIPELINE_BIND_POINT_GRAPHICS &&
               ( requiresImmediateBind || _boundRenderingSignature != _renderingSignature );
    }


   private:
    std::array<VKImmediateCmdContext_uptr, to_base( QueueType::COUNT )> _cmdContexts;
    QueueType _uploadQueue{ QueueType::GRAPHICS };
    bool _maintenance9{ false };
    U32 _uploadOptimalImageTransferToQueueFamilies{ 0u };
};

FWD_DECLARE_MANAGED_STRUCT( VKStateTracker );


struct VKDeletionQueue
{
    /// Fixed inline storage so queuing a deletion never heap-allocates; capture handles by value
    using QueuedItem = eastl::fixed_function<32, void( VkDevice )>;

    enum class Flags : U8
    {
        TREAT_AS_TRANSIENT = toBit( 1 ),
        COUNT = 1
    };

    /// pendingSerials: the submit serial of every immediate command context that may still reference the resource
    void push( QueuedItem&& function, const VKImmediateSerials& pendingSerials = {} );
    void flush( VkDevice device, bool force = false );
    struct Backlog
    {
        size_t _pending{ 0u };
        size_t _waitingOnImmediateWork{ 0u };
    };

    /// Counts one frame down for every entry whose recorded immediate submissions have all completed.
    /// Entries still waiting on immediate work keep their frame count.
    Backlog onFrameEnd( const VKImmediateSerials& completedSerials = {} );

    [[nodiscard]] bool empty() const;

    [[nodiscard]] static bool ImmediateWorkCompleted( const VKImmediateSerials& recordedSerials, const VKImmediateSerials& completedSerials ) noexcept;

    struct Entry
    {
        QueuedItem _callback;
        VKImmediateSerials _immediateSerials{};
        U8 _framesLeft{ 0u };
    };

    mutable Mutex _deletionLock;
    vector<Entry> _deletionQueue;
    PROPERTY_RW( U32, flags, 0u );
};

struct VKTransferQueue
{
    struct TransferRequest
    {
        VkDeviceSize srcOffset{ 0u };
        VkDeviceSize dstOffset{ 0u };
        VkDeviceSize size{ 0u };
        VkBuffer     srcBuffer{ VK_NULL_HANDLE };
        VkBuffer     dstBuffer{ VK_NULL_HANDLE };

        VkAccessFlags2 dstAccessMask{ VK_ACCESS_2_NONE };
        VkPipelineStageFlags2 dstStageMask{ VK_PIPELINE_STAGE_2_NONE };
    };

    moodycamel::ConcurrentQueue<TransferRequest> _requests;
    std::atomic_bool _dirty{ false };
};

struct VKImageBarrierQueue
{
    Mutex _lock;
    fixed_vector<VkImageMemoryBarrier2, 16, true> _imageBarriers;
};

struct VKSubmitSempahore
{
    static constexpr size_t CAPACITY = 16u;
    using Container = fixed_vector<VkSemaphore, CAPACITY, true>;

    Mutex _lock;
    Container _pendingSubmitSemaphores;
};

/// True when two byte ranges [offsetA, offsetA + sizeA) and [offsetB, offsetB + sizeB) overlap (overflow-safe).
[[nodiscard]] constexpr bool BufferRangesOverlap( const VkDeviceSize offsetA, const VkDeviceSize sizeA,
                                                  const VkDeviceSize offsetB, const VkDeviceSize sizeB ) noexcept
{
    if ( sizeA == 0u || sizeB == 0u )
    {
        return false;
    }
    return offsetA <= offsetB ? (offsetB - offsetA) < sizeA : (offsetA - offsetB) < sizeB;
}

/// True when two buffer transfer requests write to overlapping byte ranges of the same destination buffer.
[[nodiscard]] constexpr bool TransferRequestDestinationsOverlap( const VKTransferQueue::TransferRequest& a,
                                                                 const VKTransferQueue::TransferRequest& b ) noexcept
{
    return a.dstBuffer != VK_NULL_HANDLE &&
           a.dstBuffer == b.dstBuffer &&
           BufferRangesOverlap( a.dstOffset, a.size, b.dstOffset, b.size );
}

struct VkBufferTransferProcessor
{
    /// Arbitrarily selected "good enough" flush point
    static constexpr size_t MAX_BUFFER_COPIES_PER_FLUSH = 32u;
    using BarrierContainer = std::array<VkBufferMemoryBarrier2, MAX_BUFFER_COPIES_PER_FLUSH>;
    using BatchedTransferQueue = std::array<VKTransferQueue::TransferRequest, MAX_BUFFER_COPIES_PER_FLUSH>;

    void flushBarriers(VkCommandBuffer cmdBuffer) noexcept;
    void processCurrentBatch(VkCommandBuffer cmdBuffer, bool moreTransfersFollow = false) noexcept;
    void enqueueTransfer(const VKTransferQueue::TransferRequest& request, VkCommandBuffer cmdBuffer) noexcept;
    [[nodiscard]] bool hasOverlappingDestination(const VKTransferQueue::TransferRequest& request) const noexcept;
    [[nodiscard]] std::span<const VkBufferMemoryBarrier2> pendingBarriers() const noexcept { return { _barriers.data(), _barrierCount }; }
    void addBarrier(const VkBufferMemoryBarrier2& barrier, VkCommandBuffer cmdBuffer) noexcept;
    void reset() noexcept;

    size_t _transferBatchedCount{ 0u };
    BatchedTransferQueue _transferQueueBatched{};

private:
    void flushCopies(VkCommandBuffer cmdBuffer) noexcept;

private:

    struct PerBufferCopies
    {
        VkBuffer _srcBuffer{ VK_NULL_HANDLE };
        VkBuffer _dstBuffer{ VK_NULL_HANDLE };
        fixed_vector<VkBufferCopy2, MAX_BUFFER_COPIES_PER_FLUSH> _copiesPerBuffer;
    };

    using CopyContainer = std::array<PerBufferCopies, MAX_BUFFER_COPIES_PER_FLUSH>;

    size_t _barrierCount{ 0u };
    size_t _copyRequestsCount{ 0u };
    CopyContainer _copyRequests{};
    BarrierContainer _barriers{};
};

using TransferQueueRequestsContainer = std::array<VKTransferQueue::TransferRequest, VkBufferTransferProcessor::MAX_BUFFER_COPIES_PER_FLUSH>;

void PrepareTransferRequest(const VKTransferQueue::TransferRequest& request, bool toWrite, VkBufferMemoryBarrier2& memBarrierOut);

/// Buffer barriers SubmitTransferRequest records. A request without a source buffer copies nothing and gets only the post-write barrier.
struct TransferRequestBarriers
{
    std::array<VkBufferMemoryBarrier2, 2> _barriers{};
    U32 _count{ 0u };
};
[[nodiscard]] TransferRequestBarriers PrepareTransferRequestBarriers( const VKTransferQueue::TransferRequest& request );

//ref:  SaschaWillems / Vulkan / VulkanTools
inline std::string VKErrorString(VkResult errorCode)
{
    switch (errorCode)
    {
#define STR(r) case VK_ ##r: return #r
        STR(NOT_READY);
        STR(TIMEOUT);
        STR(EVENT_SET);
        STR(EVENT_RESET);
        STR(INCOMPLETE);
        STR(ERROR_OUT_OF_HOST_MEMORY);
        STR(ERROR_OUT_OF_DEVICE_MEMORY);
        STR(ERROR_INITIALIZATION_FAILED);
        STR(ERROR_DEVICE_LOST);
        STR(ERROR_MEMORY_MAP_FAILED);
        STR(ERROR_LAYER_NOT_PRESENT);
        STR(ERROR_EXTENSION_NOT_PRESENT);
        STR(ERROR_FEATURE_NOT_PRESENT);
        STR(ERROR_INCOMPATIBLE_DRIVER);
        STR(ERROR_TOO_MANY_OBJECTS);
        STR(ERROR_FORMAT_NOT_SUPPORTED);
        STR(ERROR_SURFACE_LOST_KHR);
        STR(ERROR_NATIVE_WINDOW_IN_USE_KHR);
        STR(SUBOPTIMAL_KHR);
        STR(ERROR_OUT_OF_DATE_KHR);
        STR(ERROR_INCOMPATIBLE_DISPLAY_KHR);
        STR(ERROR_VALIDATION_FAILED_EXT);
        STR(ERROR_INVALID_SHADER_NV);
#undef STR
    default:
        return "UNKNOWN_ERROR";
    }
}
#ifndef VK_CHECK
#define VK_CHECK(x)                                                                                           \
    do                                                                                                        \
    {                                                                                                         \
        const VkResult err = (x);                                                                            \
        if ( err != VK_SUCCESS )                                                                              \
        {                                                                                                     \
            if ( err == VK_ERROR_DEVICE_LOST && RenderSmokeTest::Enabled() )                                 \
            {                                                                                                 \
                ReportVulkanDeviceLost( #x );                                                                \
            }                                                                                                 \
            const std::string vkErrorString = VKErrorString( err );                                          \
            const std::string vkFailureMsg = vkErrorString + " (" + std::to_string( static_cast<int>( err ) ) + ")"; \
            Console::errorfn( LOCALE_STR( "ERROR_GENERIC_VK" ), vkFailureMsg.c_str() );                    \
            DIVIDE_UNEXPECTED_CALL_MSG( vkFailureMsg.c_str() );                                               \
        }                                                                                                     \
    } while ( 0 )
#endif //VK_CHECK

#ifndef VK_PROFILE
#define VK_PROFILE(FUNCTION, ...) \
do                                \
{                                 \
    PROFILE_VK_EVENT(#FUNCTION);  \
    FUNCTION(__VA_ARGS__);        \
} while ( 0 )

#endif //VK_PROFILE

// Conditionally executes code only when unit testing is enabled, allowing tests to pass VK_NULL_HANDLE
#ifndef VK_UT_IF_CHECK
#   if defined(ENABLE_UNIT_TESTING)
#       define VK_UT_IF_CHECK( X ) if ( (X) )
#       define VK_NON_UT_ASSERT( X )
#   else //ENABLE_UNIT_TESTING
#       define VK_UT_IF_CHECK( X ) /* nothing */
#       define VK_NON_UT_ASSERT( X ) DIVIDE_ASSERT( (X) )
#   endif //ENABLE_UNIT_TESTING
#endif //VK_UT_IF_CHECK
    struct VulkanQueryType
    {
        VkQueryType _queryType { VK_QUERY_TYPE_MAX_ENUM };
        VkQueryPipelineStatisticFlagBits _statistics { VK_QUERY_PIPELINE_STATISTIC_FLAG_BITS_MAX_ENUM };
        bool _accurate{false};
    };
    extern std::array<VkBlendFactor, to_base(BlendProperty::COUNT)> vkBlendTable;
    extern std::array<VkBlendOp, to_base(BlendOperation::COUNT)> vkBlendOpTable;
    extern std::array<VkCompareOp, to_base(ComparisonFunction::COUNT)> vkCompareFuncTable;
    extern std::array<VkStencilOp, to_base(StencilOperation::COUNT)> vkStencilOpTable;
    extern std::array<VkCullModeFlags, to_base(CullMode::COUNT)> vkCullModeTable;
    extern std::array<VkPolygonMode, to_base(FillMode::COUNT)> vkFillModeTable;
    extern std::array<VkImageType, to_base(TextureType::COUNT)> vkTextureTypeTable;
    extern std::array<VkImageViewType, to_base(TextureType::COUNT)> vkTextureViewTypeTable;
    extern std::array<VkPrimitiveTopology, to_base(PrimitiveTopology::COUNT)> vkPrimitiveTypeTable;
    extern std::array<VkSamplerAddressMode, to_base(TextureWrap::COUNT)> vkWrapTable;
    extern std::array<VkShaderStageFlagBits, to_base(ShaderType::COUNT)> vkShaderStageTable;
    extern std::array<VulkanQueryType, to_base( QueryType::COUNT )> vkQueryTypeTable;

    struct GenericDrawCommand;
namespace VKUtil {
    constexpr U8 k_invalidSyncID = U8_MAX;

    void SubmitRenderCommand( const GenericDrawCommand& drawCommand,
                              const VkCommandBuffer commandBuffer,
                              bool indexed = false );


    void OnStartup(VkDevice device);

    [[nodiscard]] VkFormat InternalFormat(GFXImageFormat baseFormat, GFXDataFormat dataType, GFXImagePacking packing) noexcept;
    [[nodiscard]] VkFormat InternalFormat(GFXDataFormat format, U8 componentCount, bool normalized) noexcept;
    [[nodiscard]] VkDescriptorType vkDescriptorType(DescriptorSetBindingType type ) noexcept;
}; //namespace VKUtil
}; //namespace Divide

inline bool operator==(const VkDescriptorSetLayoutBinding& lhs, const VkDescriptorSetLayoutBinding& rhs) noexcept 
{
    return lhs.binding == rhs.binding &&
           lhs.descriptorType == rhs.descriptorType &&
           lhs.descriptorCount == rhs.descriptorCount &&
           lhs.stageFlags == rhs.stageFlags &&
           lhs.pImmutableSamplers == rhs.pImmutableSamplers;
}

inline bool operator!=( const VkDescriptorSetLayoutBinding& lhs, const VkDescriptorSetLayoutBinding& rhs ) noexcept
{
    return lhs.binding != rhs.binding ||
           lhs.descriptorType != rhs.descriptorType ||
           lhs.descriptorCount != rhs.descriptorCount ||
           lhs.stageFlags != rhs.stageFlags ||
           lhs.pImmutableSamplers !=  rhs.pImmutableSamplers;
}

inline bool operator==(const VkViewport& lhs, const VkViewport& rhs) noexcept
{
    return lhs.x == rhs.x &&
           lhs.y == rhs.y &&
           lhs.width == rhs.width &&
           lhs.height == rhs.height &&
           lhs.minDepth == rhs.minDepth &&
           lhs.maxDepth == rhs.maxDepth;
}
inline bool operator!=(const VkViewport& lhs, const VkViewport& rhs) noexcept
{
    return lhs.x != rhs.x ||
           lhs.y != rhs.y ||
           lhs.width != rhs.width ||
           lhs.height != rhs.height ||
           lhs.minDepth != rhs.minDepth ||
           lhs.maxDepth != rhs.maxDepth;
}
inline bool operator==(const VkRect2D& lhs, const VkRect2D& rhs) noexcept
{
    return lhs.offset.x == rhs.offset.x &&
           lhs.offset.y == rhs.offset.y &&
           lhs.extent.width == rhs.extent.width &&
           lhs.extent.height == rhs.extent.height;
}
inline bool operator!=(const VkRect2D& lhs, const VkRect2D& rhs) noexcept 
{
    return lhs.offset.x != rhs.offset.x ||
           lhs.offset.y != rhs.offset.y ||
           lhs.extent.width != rhs.extent.width ||
           lhs.extent.height != rhs.extent.height;
}
#endif //VK_RESOURCES_H
