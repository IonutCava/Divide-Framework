/*
   Copyright (c) 2026 DIVIDE-Studio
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
#ifndef DVD_GL_WRAPPER_H_
#define DVD_GL_WRAPPER_H_

#include "glStateTracker.h"
#include "glHardwareQuery.h"

#include "Platform/Video/Headers/Commands.h"
#include "Platform/Video/Headers/CommandTypes.h"
#include "Platform/Video/Headers/RenderAPIWrapper.h"
#include "Platform/Video/Headers/ResolvedBindingCache.h"
#include "Platform/Video/RenderBackend/OpenGL/Buffers/Headers/glMemoryManager.h"

struct FONScontext;
struct ImDrawData;

namespace Divide
{

namespace Time
{
    class ProfileTimer;
}

enum class ShaderResult : U8;

class DisplayWindow;
class glHardwareQueryRing;
class glHardwareQueryPool;

struct BufferLockEntry;
struct GLTextureBindQueue;

FWD_DECLARE_MANAGED_STRUCT(SyncObject);

namespace Attorney
{
    class GLAPITestAccess;
}

/// OpenGL implementation of the RenderAPIWrapper
class GL_API final : public RenderAPIWrapper
{
    friend class glShader;
    friend class glTexture;
    friend class glGPUBuffer;
    friend class glFramebuffer;
    friend class glVertexArray;
    friend class glShaderProgram;
    friend class glSamplerObject;

    friend struct GLStateTracker;
    friend class Attorney::GLAPITestAccess;

public:
    // Auto-delete locks older than this number of frames
    static constexpr U32 s_LockFrameLifetime = 3u; //(APP->Driver->GPU)

public:
    GL_API(GFXDevice& context);
    ~GL_API() override;

private:
    /// Try and create a valid OpenGL context taking in account the specified command line arguments
    ErrorCode initRenderingAPI(I32 argc, char** argv, Configuration& config) override;
    /// Clear everything that was setup in initRenderingAPI()
    void closeRenderingAPI() override;

    [[nodiscard]] bool drawToWindow( DisplayWindow& window ) override;
    [[nodiscard]] bool prepareFlushWindow( DisplayWindow& window ) override;
    [[nodiscard]] bool flushWindow( DisplayWindow& window) override;
    [[nodiscard]] bool frameStarted() override;
    [[nodiscard]] bool frameEnded() override;
    [[nodiscard]] bool waitForGPUIdle() noexcept override;
    [[nodiscard]] bool frameSlotBusy() noexcept override;

    void endPerformanceQueries();
    /// GPU_TIME is last in GlobalQueryTypes, so the cheap timer-only path starts the query loops there.
    [[nodiscard]] U8 firstPerformanceQuery() const noexcept;

    void idle(bool fast) override;
    [[nodiscard]] bool queueBufferReadback( BufferReadbackRequest&& request ) override;

    void preFlushCommandBuffer(Handle<GFX::CommandBuffer> commandBuffer) override;

    bool flushCommand( GFX::CommandBase* cmd ) override;

    void postFlushCommandBuffer( Handle<GFX::CommandBuffer> commandBuffer ) override;

    void writePassTimestamp( U32 index ) override;
    [[nodiscard]] U32 readPassTimestamps( std::span<F32> outMS, U64& frameNumberOut ) override;
    void writeRegionTimestamp( GFX::RegionPoint point, U32 tag );
    [[nodiscard]] bool readRegionTiming( RegionTiming& timingOut ) override;

    void onThreadCreated( const size_t threadIndex, const std::thread::id& threadID ) override;

    /// Reset as much of the GL default state as possible within the limitations given
    void clearStates(GLStateTracker& stateTracker) const;

    [[nodiscard]] bool bindShaderResources( const DescriptorSetEntries& descriptorSetEntries ) override;

    [[nodiscard]] bool makeTextureViewResident( gl46core::GLubyte bindingSlot, const ImageView& imageView, size_t imageViewHash, SamplerDescriptor sampler, size_t samplerHash ) const;

    bool setViewportInternal(const Rect<I32>& viewport) override;
    bool setScissorInternal( const Rect<I32>& scissor ) override;
    void setFrontFaceFlipped( bool flipped ) override;


    void flushTextureBindQueue();

    [[nodiscard]] gl46core::GLuint getGLTextureView(ImageView srcView, size_t srcViewHash, U8 lifetimeInFrames) const;

    void initDescriptorSets() override;

    [[nodiscard]] RenderTarget_uptr  newRenderTarget( const RenderTargetDescriptor& descriptor ) const override;
    [[nodiscard]] GPUBuffer_uptr     newGPUBuffer( U32 ringBufferLength, const std::string_view name ) const override;
    [[nodiscard]] ShaderBuffer_uptr  newShaderBuffer( const ShaderBufferDescriptor& descriptor ) const override;

public:
    [[nodiscard]] static GLStateTracker& GetStateTracker() noexcept;
    [[nodiscard]] static GLUtil::GLMemory::GLMemoryType GetMemoryTypeForUsage( gl46core::GLenum usage) noexcept;
    [[nodiscard]] static GLUtil::GLMemory::DeviceAllocator& GetMemoryAllocator(GLUtil::GLMemory::GLMemoryType memoryType) noexcept;

    /// Stalls until the GPU catches up, to release retired memory. Returns false if no fence completed or on worker threads.
    [[nodiscard]] static bool WaitForEndFrameFences();

    static void AddDebugMessage( const Configuration& config, const char* message, U32 id = U32_MAX );
    static void PushDebugMessage( const Configuration& config, const char* message, U32 id = U32_MAX );
    static void PopDebugMessage( const Configuration& config );

    [[nodiscard]] static bool DeleteShaderPrograms( gl46core::GLuint count, gl46core::GLuint * programs);
    [[nodiscard]] static bool DeleteSamplers( gl46core::GLuint count, gl46core::GLuint* samplers);
    [[nodiscard]] static bool DeleteBuffers( gl46core::GLuint count, gl46core::GLuint* buffers);
    [[nodiscard]] static bool DeleteFramebuffers( gl46core::GLuint count, gl46core::GLuint* framebuffers);
    /// Main-thread deletions unbind tracked uses immediately; other threads defer deletion to the main thread's frame end.
    [[nodiscard]] static bool DeleteTextures( gl46core::GLuint count, gl46core::GLuint* textures);

    [[nodiscard]] static gl46core::GLuint GetSamplerHandle(SamplerDescriptor sampler, size_t& samplerHashInOut);

    [[nodiscard]] static glHardwareQueryPool* GetHardwareQueryPool() noexcept;

    /// Protects every CPU write of the current command buffer. Each fence costs GPU time, so the writes share one that is placed
    /// after the last command. Main thread only. The first call in a command buffer reserves the fence.
    [[nodiscard]] static SyncObjectHandle PendingWriteFence();
    /// Main thread only. Does nothing if the command buffer had no CPU write.
    static void PlacePendingWriteFence();

    [[nodiscard]] static gl46core::GLsync CreateFenceSync();
    static void DestroyFenceSync( gl46core::GLsync& sync);
    /// Waits until every command of the calling context is complete, so other contexts can use the objects it created
    /// or changed. Expensive: a worker calls it once per new buffer chunk and once per texture upload. Never call it
    /// while holding a lock that the main thread takes. Returns false if the fence could not be created or the wait
    /// failed.
    [[nodiscard]] static bool CompleteForOtherContexts();

protected:
    static ShaderResult BindPipeline(GFXDevice& context, const Pipeline& pipeline);
    static bool Draw( GenericDrawCommand cmd );
private:

    enum class GlobalQueryTypes : U8
    {
        VERTICES_SUBMITTED = 0,
        PRIMITIVES_GENERATED,
        TESSELLATION_PATCHES,
        TESSELLATION_EVAL_INVOCATIONS,
        GPU_TIME,
        COUNT
    };

    struct glHardwareQueryEntry
    {
        glHardwareQueryEntry() = default;
        glHardwareQueryEntry(glHardwareQueryRing* query, QueryType type, U8 index) noexcept
            : _query(query)
            , _type(type)
            , _index(index)
        {
        }

        glHardwareQueryRing* _query{ nullptr };
        QueryType _type{ QueryType::COUNT };
        U8 _index{ 0u };
    };

    struct StableSampledBinding
    {
        gl46core::GLubyte _bindingSlot{ INVALID_TEXTURE_BINDING };
        gl46core::GLuint _sampler{ GL_NULL_HANDLE };
    };

    struct PendingBufferReadback
    {
        gl46core::GLsync _sync{ nullptr };
        BufferReadbackRequest _request;
    };

    void pollBufferReadbacks( I64 windowGUID );
    void discardBufferReadbacks();
    [[nodiscard]] bool queueTextureViewResident( gl46core::GLubyte bindingSlot, gl46core::GLuint& sampler,
                                                 const ImageView& imageView, size_t imageViewHash,
                                                 const SamplerDescriptor* samplerToResolve = nullptr,
                                                 size_t samplerHash = 0u ) const;

    static GLTextureBindQueue s_TexBindQueue;

    static void DeleteTexturesInTrackedContext( gl46core::GLuint count, gl46core::GLuint* textures );
    static void ProcessPendingTextureDeletions();

    static Mutex s_pendingTextureDeletionLock;
    static vector<gl46core::GLuint> s_pendingTextureDeletions;
    using HardwareQueryContext = std::array<glHardwareQueryEntry, to_base(QueryType::COUNT)>;
    static constexpr size_t InitialSamplerMapSize = 64u;

    struct CachedSamplerEntry
    {
        CachedSamplerEntry() = default;
        CachedSamplerEntry(const size_t hash, const gl46core::GLuint glHandle) noexcept
            : _hash(hash)
            , _glHandle(glHandle)
        {
        }

        size_t _hash = SIZE_MAX;
        gl46core::GLuint _glHandle = GL_NULL_HANDLE;
    };
    using SamplerObjectMap = fixed_vector<CachedSamplerEntry, InitialSamplerMapSize, true>;
    ResolvedBindingCache<StableSampledBinding, 4096u> _stableSampledBindingCache;

private:
    GFXDevice& _context;
    Time::ProfileTimer& _swapBufferTimer;

    HardwareQueryContext _primitiveQueries;
    /// Hardware query objects used for performance measurements
    std::array<glHardwareQueryRing_uptr, to_base(GlobalQueryTypes::COUNT)> _performanceQueries;
    // OpenGL rendering is not thread-safe anyway, so this works
    eastl::stack<HardwareQueryContext> _queryContext;
    U8 _firstActivePerformanceQuery{0u};
    bool _runPipelineStatQueries{false};
    bool _performanceQueriesActive{false};
    bool _performanceQueriesEnded{false};
    /// Per-command-buffer GL_TIMESTAMP queries, ring-buffered over frames so results are read several frames after issue.
    static constexpr U8 GL_PASS_TIMESTAMP_FRAMES = 6u;
    std::array<std::array<gl46core::GLuint, GPU_PASS_TIMESTAMP_CAPACITY>, GL_PASS_TIMESTAMP_FRAMES> _passTimestampQueries{};
    std::array<U32, GL_PASS_TIMESTAMP_FRAMES> _passTimestampCounts{};
    std::array<U64, GL_PASS_TIMESTAMP_FRAMES> _passTimestampFrames{};
    bool _passTimestampQueriesCreated{false};
    /// Ring of timed regions, one per frame, read in the order they were written
    struct RegionQueries
    {
        std::array<gl46core::GLuint, to_base( GFX::RegionPoint::COUNT )> _points{};
        U32 _tag{ 0u };
    };
    static constexpr U32 GL_REGION_TIMESTAMP_FRAMES = 8u;
    std::array<RegionQueries, GL_REGION_TIMESTAMP_FRAMES> _regionQueries{};
    U64 _regionFrame{ U64_MAX };
    U32 _regionWrites{ 0u };
    U32 _regionReads{ 0u };
    U8  _regionPoints{ 0u };
    bool _regionQueriesCreated{false};
    bool _screenPassRecorded{false};
    bool _deviceInitialized{false};
    bool _uniformContextFenceFailed{false};
    std::array<vector<gl46core::GLsync>, Config::MAX_FRAMES_IN_FLIGHT> _uniformContextFences;

    bool _meshShadersSupported{false};
    PushConstantsStruct _lastPushConstants{};
    gl46core::GLuint _dummyVAO{ GL_NULL_HANDLE };
    vector<PendingBufferReadback> _pendingBufferReadbacks;

private:

    static void CompleteEndFrameFence();

    static SharedMutex s_samplerMapLock;
    static SamplerObjectMap s_samplerMap;
    static GLStateTracker s_stateTracker;
    /// Main thread only. Invalid between command buffers. See `PendingWriteFence`.
    static SyncObjectHandle s_pendingWriteFence;

    static std::array<GLUtil::GLMemory::DeviceAllocator, to_base(GLUtil::GLMemory::GLMemoryType::COUNT)> s_memoryAllocators;
    static std::array<size_t, to_base(GLUtil::GLMemory::GLMemoryType::COUNT)> s_memoryAllocatorSizes;

    static GLUtil::glTextureViewCache s_textureViewCache;

    static std::unique_ptr<glHardwareQueryPool> s_hardwareQueryPool;

    static std::atomic_uint s_fenceSyncCounter[s_LockFrameLifetime];
};

};  // namespace Divide

#endif //DVD_GL_WRAPPER_H_
