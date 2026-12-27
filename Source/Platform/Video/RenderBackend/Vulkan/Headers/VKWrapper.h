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
#ifndef DVD_VK_WRAPPER_H_
#define DVD_VK_WRAPPER_H_

#include "vkDevice.h"
#include "vkSwapChain.h"
#include "vkMemAllocatorInclude.h"

#include "Platform/Video/Headers/Commands.h"
#include "Platform/Video/Headers/RenderAPIWrapper.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/GPUBuffer.h"

#include "vkDescriptors.h"
#include "Platform/Video/Headers/ResolvedBindingCache.h"

namespace Divide
{

class Pipeline;
struct PendingPipelineBuild;
struct PendingPipelineBuildPool;
namespace Attorney
{
    class VKAPITestAccess;
}

enum class ShaderResult : U8;

FWD_DECLARE_MANAGED_STRUCT( VMABuffer );

class VK_API final : public RenderAPIWrapper
{
    friend class Attorney::VKAPITestAccess;

public:
    static constexpr VkPipelineStageFlagBits2 ALL_SHADER_STAGES_NO_MESH = VK_PIPELINE_STAGE_2_VERTEX_SHADER_BIT |
                                                                          VK_PIPELINE_STAGE_2_TESSELLATION_CONTROL_SHADER_BIT |
                                                                          VK_PIPELINE_STAGE_2_TESSELLATION_EVALUATION_SHADER_BIT |
                                                                          VK_PIPELINE_STAGE_2_GEOMETRY_SHADER_BIT |
                                                                          VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT |
                                                                          VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

    static constexpr VkPipelineStageFlagBits2 ALL_SHADER_STAGES_WITH_MESH = ALL_SHADER_STAGES_NO_MESH |
                                                                            VK_PIPELINE_STAGE_2_TASK_SHADER_BIT_EXT |
                                                                            VK_PIPELINE_STAGE_2_MESH_SHADER_BIT_EXT;

    static VkPipelineStageFlagBits2 AllShaderStages() noexcept;

public:
 
    VK_API(GFXDevice& context) noexcept;
    ~VK_API() override;

    [[nodiscard]] VKDevice* getDevice() { return _device.get(); }

    [[nodiscard]] GFXDevice& context() noexcept { return _context; }
    [[nodiscard]] const GFXDevice& context() const noexcept { return _context; }

protected:
    [[nodiscard]] static VkCommandBuffer GetCurrentCommandBuffer() noexcept;

    void idle(bool fast) noexcept override;
    [[nodiscard]] bool waitForGPUIdle() noexcept override;
    [[nodiscard]] bool frameSlotBusy() noexcept override;
    [[nodiscard]] bool queueBufferReadback( BufferReadbackRequest&& request ) noexcept override;

    [[nodiscard]] bool drawToWindow( DisplayWindow& window ) override;
    [[nodiscard]] bool prepareFlushWindow( DisplayWindow& window ) override;
    [[nodiscard]] bool flushWindow( DisplayWindow& window ) override;
    [[nodiscard]] bool frameStarted() override;
    [[nodiscard]] bool frameEnded() override;

    [[nodiscard]] ErrorCode initRenderingAPI(I32 argc, char** argv, Configuration& config) noexcept override;
    void closeRenderingAPI() override;
    void preFlushCommandBuffer( Handle<GFX::CommandBuffer> commandBuffer) override;
    bool flushCommand( GFX::CommandBase* cmd ) noexcept override;
    void postFlushCommandBuffer( Handle<GFX::CommandBuffer> commandBuffer ) noexcept override;
    [[nodiscard]] bool supportsIndirectDrawBatching( const GenericDrawCommand& draw ) const noexcept override;
    void writePassTimestamp( U32 index ) override;
    [[nodiscard]] U32 readPassTimestamps( std::span<F32> outMS, U64& frameNumberOut ) override;
    [[nodiscard]] bool readRegionTiming( RegionTiming& timingOut ) override;
    /// Bound state belongs to a command buffer, so commands that now record elsewhere have to bind it again
    void switchCommandBuffer( VkCommandBuffer cmdBuffer );
    bool setViewportInternal(const Rect<I32>& newViewport) noexcept override;
    bool setScissorInternal(const Rect<I32>& newScissor) noexcept override;
    void setFrontFaceFlipped( bool flipped ) noexcept override;

    void onThreadCreated( const size_t threadIndex, const std::thread::id& threadID ) noexcept override;
    void initDescriptorSets() override;

    [[nodiscard]] RenderTarget_uptr newRenderTarget( const RenderTargetDescriptor& descriptor ) const override;
    [[nodiscard]] GPUBuffer_uptr    newGPUBuffer( U32 ringBufferLength, const std::string_view name ) const override;
    [[nodiscard]] ShaderBuffer_uptr newShaderBuffer( const ShaderBufferDescriptor& descriptor ) const override;

private:
    void initStatePerWindow( VKPerWindowState& windowState );
    void destroyStatePerWindow( I64 windowGUID, VKPerWindowState& windowState );
    [[nodiscard]] bool recreateSwapChain( VKPerWindowState& windowState );
    void pollBufferReadbacks( VkFence fence, I64 windowGUID = I64_LOWEST );
    void discardBufferReadbacks( I64 windowGUID = I64_LOWEST );
    /// Delivers the texture readbacks that the given fence, or every fence if null, covers
    void pollTextureReadbacks( VkFence fence, I64 windowGUID );

    bool setViewportInternal( const Rect<I32>& newViewport, VkCommandBuffer cmdBuffer ) noexcept;
    bool setScissorInternal( const Rect<I32>& newScissor, VkCommandBuffer cmdBuffer ) noexcept;
    void destroyPipelineCache();
    void destroyPipeline( CompiledPipeline& pipeline, bool defer );
    /// True when draws into the active target may be skipped while the reveal gate holds (decision 0036)
    [[nodiscard]] bool canDeferPipelineBuild() const;
    /// Takes over a pipeline a worker thread has finished building. Returns false if the build failed.
    [[nodiscard]] bool adoptPipelineBuild( CompiledPipeline& pipelineInOut, const PendingPipelineBuild& build );
    /// Blocks until every worker build has finished and takes each result over
    void finishPendingPipelineBuilds();
    /// Once a frame: takes over finished worker builds, and waits for the rest once the reveal gate no longer holds
    void collectPipelineBuilds();
    /// Destroys the results of worker builds the render thread stopped waiting for
    void discardAbandonedPipelineBuilds( bool wait );
    /// Shader modules outlive every pipeline build that may still read them
    void destroyRetiredShaderModules();
    void loadPipelineCache( VkPhysicalDevice physicalDevice, VkDevice device );
    void writePipelineCacheFile() const;
    void savePipelineCacheWhenSettled();
    VkDescriptorSetLayout createLayoutFromBindings( const DescriptorSetUsage usage, const ShaderProgram::BindingsPerSetArray& bindings, DynamicBindings& dynamicBindings );

    ShaderResult bindPipeline(const Pipeline& pipeline, VkCommandBuffer cmdBuffer);
    /// Builds the bound pipeline's wireframe variant the first time a wireframe draw needs it. Returns VK_NULL_HANDLE if it has none.
    [[nodiscard]] VkPipeline ensureWireframePipeline( VKStateTracker& stateTracker );
    void notePipelineCacheMisses( U32 misses );
    void bindDynamicState(const RenderStateBlock& currentState, VkCommandBuffer cmdBuffer) noexcept;
    [[nodiscard]] bool bindShaderResources( const DescriptorSetEntries& descriptorSetEntries ) override;



    static bool Draw(GenericDrawCommand cmd, VkCommandBuffer cmdBuffer);
public:
    friend struct VKImmediateCmdContext;

    [[nodiscard]] static VKStateTracker& GetStateTracker() noexcept;
    [[nodiscard]] static VkSampler GetSamplerHandle(SamplerDescriptor sampler, size_t& samplerHashInOut);

    static void EnqueueImageBarriers( std::span<VkImageMemoryBarrier2> barriers );
    static void RecordOrEnqueueImageBarriers( std::span<VkImageMemoryBarrier2> barriers );
    static void RegisterCustomAPIDelete(VKDeletionQueue::QueuedItem&& cbk, bool isResourceTransient);
    static void RegisterTransferRequest(const VKTransferQueue::TransferRequest& request);
    static void FlushBufferTransferRequests( VkCommandBuffer cmdBuffer );
    static void SubmitTransferRequest(const VKTransferQueue::TransferRequest& request, VkCommandBuffer cmd);

    using UploadCallback = std::function<void( VkCommandBuffer cmd, const VKUploadFamilies& families )>;
    /// Records copy on the upload queue, then finish on graphics after the copy completes. Without a separate transfer
    /// queue, or when the copy needs graphics (copyNeedsGraphics), both record into one graphics submission (decision 0035).
    /// The resource must not have been used on graphics yet.
    static void SubmitUpload( UploadCallback&& copy, UploadCallback&& finish, const char* scopeName, bool copyNeedsGraphics = false );
    static void PushPendingSubmitSemaphore(VkSemaphore semaphore);

    static void AddDebugMessage( const Configuration& config, VkCommandBuffer cmdBuffer, const char* message, U32 id = U32_MAX);
    /// gpuProfile adds a GPU profiler zone, which only command buffers for the graphics queue may record
    static void PushDebugMessage( const Configuration& config, VkCommandBuffer cmdBuffer, const char* message, U32 id = U32_MAX, bool gpuProfile = true);
    static void PopDebugMessage( const Configuration& config, VkCommandBuffer cmdBuffer, bool gpuProfile = true);

    static void OnShaderReloaded( I64 programGUID );
    /// Destroys the module on the render thread once no pipeline build can still be reading it. Callable from any thread.
    static void RetireShaderModule( VkShaderModule shaderModule );
private:
    GFXDevice& _context;
    vkb::Instance _vkbInstance;
    VKDevice_uptr _device{ nullptr };
    VmaAllocator _allocator{VK_NULL_HANDLE};
    VkPipelineCache _pipelineCache{ VK_NULL_HANDLE };
    string _pipelineCacheFileName;
    U64 _pipelineCacheDriverHash{ 0u };
    /// When the oldest and the newest pipelines missing from the cache file were compiled
    U64 _pipelineCacheFirstMissUS{ 0u };
    U64 _pipelineCacheLastMissUS{ 0u };
    bool _pipelineCacheDirty{ false };
    /// Background saves are best effort, so shutdown rewrites the file whenever this run compiled a pipeline
    bool _pipelineCacheGrew{ false };
    std::atomic_bool _pipelineCacheSaving{ false }; ///< A background task reads _pipelineCache

    struct PendingBufferReadback
    {
        VkFence _fence{ VK_NULL_HANDLE };
        BufferReadbackRequest _request;
    };
    vector<PendingBufferReadback> _pendingBufferReadbacks;
    struct PendingTextureReadback
    {
        ImageReadbackData _data;
        DELEGATE_STD<void, const ImageReadbackData&> _callback;
        VMABuffer_uptr _staging;
        VkFence _fence{ VK_NULL_HANDLE };
        I64 _windowGUID{ 0 };
    };
    vector<PendingTextureReadback> _pendingTextureReadbacks;
    DescriptorLayoutCache_uptr _descriptorLayoutCache{nullptr};

    hashMap<I64, VKPerWindowState> _perWindowState;
    hashMap<VKPipelineCacheKey, CompiledPipeline, VKPipelineCacheKeyHash> _compiledPipelines;
    /// Fixed-capacity pool of graphics pipeline builds running on worker threads behind the splash
    std::unique_ptr<PendingPipelineBuildPool> _pendingBuildPool;
    vector<I64> _shaderReloadsToProcess;

    std::array<DynamicBindings, to_base( DescriptorSetUsage::COUNT )> _descriptorDynamicBindings;
    std::array<VkDescriptorSetLayout, to_base( DescriptorSetUsage::COUNT )> _descriptorSetLayouts;
    struct StableImageBinding
    {
        VkDescriptorType _type{ VK_DESCRIPTOR_TYPE_MAX_ENUM };
        VkDescriptorImageInfo _imageInfo{};
    };
    ResolvedBindingCache<StableImageBinding, 4096u> _stableImageBindingCache;

    PushConstantsStruct _lastPushConstants{};
    bool _hasLastPushConstants{ false };

private:
    using SamplerObjectMap = hashMap<size_t, VkSampler, NoHash<size_t>>;

    static SharedMutex s_samplerMapLock;
    static SamplerObjectMap s_samplerMap;
    static VKStateTracker s_stateTracker;
    static VKDeletionQueue s_transientDeleteQueue;
    static VKDeletionQueue s_deviceDeleteQueue;
    static VKTransferQueue s_transferQueue;
    static VKImageBarrierQueue s_imageBarrierQueue;
    static VKSubmitSempahore s_submitSemaphores;

    static Mutex s_reloadedShadersLock;
    static vector<I64> s_reloadedShaders;
    static Mutex s_retiredShaderModulesLock;
    static fixed_vector<VkShaderModule, Config::Vulkan::MAX_RETIRED_SHADER_MODULES, true> s_retiredShaderModules;
    static std::atomic_bool s_hasRetiredShaderModules;

public:
    struct DepthFormatInformation
    {
        [[nodiscard]] static constexpr bool SupportsSampledDepthStencil( const VkFormatFeatureFlags features ) noexcept
        {
            constexpr VkFormatFeatureFlags requiredFeatures = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                                               VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            return ( features & requiredFeatures ) == requiredFeatures;
        }

        bool _d24s8Supported{false};
        bool _d32s8Supported{false};
        bool _d24x8Supported{false};
        bool _d32FSupported{false};
    };

    static bool s_hasDebugMarkerSupport;
    static bool s_hasDescriptorBufferSupport;
    static U32  s_maxDescriptorSetStorageBuffersDynamic;
    static U32  s_maxDescriptorSetUniformBuffersDynamic;
    static U32  s_maxPushDescriptors;
    static DepthFormatInformation s_depthFormatInformation;
};

};  // namespace Divide

#endif //DVD_VK_WRAPPER_H_
