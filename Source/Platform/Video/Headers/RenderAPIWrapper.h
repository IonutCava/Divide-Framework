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
#ifndef DVD_RENDER_API_H_
#define DVD_RENDER_API_H_

#include "Platform/Video/Headers/DescriptorSetsFwd.h"

#include <EASTL/fixed_function.h>

namespace CEGUI {
    class Texture;
};

namespace Divide {

namespace GFX {
    class CommandBuffer;
    struct CommandBase;
    enum class CommandType : U8;
};

enum class ErrorCode : I8;

template <typename T> class vec4;

class Texture;
class ShaderProgram;
class ResourceCache;
class DisplayWindow;

struct Configuration;
struct GenericDrawCommand;
struct TextElementBatch;
struct RenderTargetDescriptor;
struct ShaderBufferDescriptor;

FWD_DECLARE_MANAGED_CLASS( Renderer );
FWD_DECLARE_MANAGED_CLASS( GPUBuffer );
FWD_DECLARE_MANAGED_CLASS( RenderTarget );
FWD_DECLARE_MANAGED_CLASS( ShaderBuffer );

struct BufferReadbackRequest
{
    ShaderBuffer* _buffer{ nullptr };
    U32 _offsetElementCount{ 0u };
    U32 _elementCount{ 0u };
    /// The caller-owned destination must remain valid until completion is reported.
    std::pair<bufferPtr, size_t> _target{ nullptr, 0u };
    U16 _queueIndex{ U16_MAX };
    I64 _windowGUID{ I64_LOWEST };
    /// Fixed inline storage: invoked per frame for cull-counter readbacks and must never heap-allocate
    eastl::fixed_function<32, void( bool )> _completion;
};

struct VideoModes {
    // Video resolution
    I32 Width, Height;
    // Red bits per pixel
    I32 RedBits;
    // Green bits per pixel
    I32 GreenBits;
    // Blue bits per pixel
    I32 BlueBits;
};

/// Queries are expensive, so this result MAY BE SEVERAL frames out of date!
struct PerformanceMetrics
{
    PerformanceMetrics() = default;
    PerformanceMetrics( const PerformanceMetrics& other ) noexcept
    {
        *this = other;
    }

    PerformanceMetrics& operator=( const PerformanceMetrics& other ) noexcept
    {
        _gpuTimeInMS = other._gpuTimeInMS;
        _verticesSubmitted = other._verticesSubmitted;
        _primitivesGenerated = other._primitivesGenerated;
        _tessellationPatches = other._tessellationPatches;
        _tessellationInvocations = other._tessellationInvocations;
        _generatedRenderTargetCount = other._generatedRenderTargetCount;
        _queuedGPUFrames = other._queuedGPUFrames;
        std::copy( std::begin( other._syncObjectsInFlight ), std::end( other._syncObjectsInFlight ), std::begin( _syncObjectsInFlight ) );
        std::copy( std::begin( other._scratchBufferQueueUsage ), std::end( other._scratchBufferQueueUsage ), std::begin( _scratchBufferQueueUsage ) );
        _uniformBufferVRAMUsage = other._uniformBufferVRAMUsage;
        _bufferVRAMUsage.store( other._bufferVRAMUsage.load( std::memory_order_relaxed ), std::memory_order_relaxed );
        _gpuBufferCount.store( other._gpuBufferCount.load( std::memory_order_relaxed ), std::memory_order_relaxed );
        return *this;
    }

    F32 _gpuTimeInMS{ 0.f };
    /// Returns the time in milliseconds that it took to render one frame
    U64 _verticesSubmitted{ 0u };
    /// Returns the total number of vertices submitted between frame start and end (before swap buffers)
    /// Includes all vertices, including GUI and debug stuff (but the delta should still be useful)
    U64 _primitivesGenerated{ 0u };
    ///  Number of patches processed by the tessellation control shader
    U64 _tessellationPatches{ 0u };
    /// Number of times the tessellation control shader has been invoked
    U64 _tessellationInvocations{ 0u };
    U32 _generatedRenderTargetCount{ 0u };
    /// How many frames are still queued up for execution on the GPU
    U64 _queuedGPUFrames{ 0u };
    /// Number of active sync objects
    U32 _syncObjectsInFlight[3]{};
    /// Scratch buffer queue usage
    U32 _scratchBufferQueueUsage[2]{};
    /// Total retained bytes allocated for shader uniform upload pages
    size_t _uniformBufferVRAMUsage{0u};
    /// Total VRAM usage for all shader buffers
    std::atomic_size_t _bufferVRAMUsage{ 0u };
    /// Total buffers created
    std::atomic_size_t _gpuBufferCount{ 0u };
};

struct DeviceInformation
{
    struct VersionInformation {
        U8 _major   { 0u };
        U8 _minor   { 0u };
        U8 _patch   { 0u };
        U8 _variant { 0u };
    };

    /// The active adapter's name as the driver reports it
    Str<256> _deviceName;
    U32 _maxWorkgroupCount[3] = {65535u, 65535u, 65535u};
    U32 _maxWorkgroupSize[3] = {1024u, 1024u, 64u};
    U32 _maxWorkgroupInvocations = 1024u;
    size_t _maxBufferSizeBytes = 0u;
    size_t _maxSizeBytesUBO = 64 * 1024;
    size_t _maxSizeBytesSSBO = 1024 * 1024 * 1024u;
    size_t _maxComputeSharedMemoryBytes = 1024 * 1024 * 1024;
    size_t _offsetAlignmentBytesVBO = sizeof(U32);
    size_t _offsetAlignmentBytesIBO = sizeof(U32);
    size_t _offsetAlignmentBytesUBO = 256u;
    size_t _offsetAlignmentBytesSSBO = 16u;
    size_t _nonCoherentAtomSize = 1u;
    U32 _maxVertAttributeBindings = 16u;
    U32 _maxVertAttributes = 16u;
    U32 _maxVertOutputComponents = 16u;
    U32 _maxSSBOBufferBindings = 32u;
    U32 _shaderCompilerThreads = 1u;
    U32 _maxTextureUnits = 32u;
    U32 _maxTextureSize = 4096u;
    U32 _max3DTextureSize = 4096u;
    U32 _maxRTColourAttachments = 4u;
    U32 _maxAnisotropy = 0u;
    U32 _maxClipDistances = Config::MAX_CLIP_DISTANCES;
    U32 _maxCullDistances = Config::MAX_CULL_DISTANCES;
    U32 _maxClipAndCullDistances = Config::MAX_CLIP_DISTANCES + Config::MAX_CULL_DISTANCES;
    U32 _maxDrawIndirectCount = std::numeric_limits<U16>::max();
    VersionInformation _versionInfo = { 4u, 6u };
    GPUVendor _vendor = GPUVendor::COUNT;
    GPURenderer _renderer = GPURenderer::COUNT;
    /// True if the presentation surface (default framebuffer / swapchain) performs linear -> sRGB encoding on write.
    /// If false, the final pass to the screen must encode to sRGB in the shader.
    bool _screenSRGB = true;

    struct
    {
        bool _supported = false;

        struct CommonParams
        {
            U32  _maxWorkgroupCount[3] = { 65535u, 65535u, 65535u };
            U32  _maxWorkgroupSize[3] = { 128u, 128u, 128u };
            U32  _maxWorkgroupInvocations = 128u;
            U32  _maxUniformBlocks = 12u;
            U32  _maxTextureImageUnits = 16u;
            U32  _maxAtomicCounterBuffers = 8u;
            U32  _maxAtomicCounters = 8u;
            U32  _maxImageUniforms = 8u;
            U32  _maxShaderStorageBlocks = 12u;
            U32  _maxUniformComponents = 512u;
            U32  _maxCombinedUniformComponents = U32_MAX;
        };

        struct : public CommonParams
        {
            U32  _maxOutputMemorySizeBytes = 32768u;
            U32  _maxPayloadAndOutputMemorySizeBytes = 48128u;
            U32  _maxOutputPrimitives = 256u;
            U32  _maxOutputVertices = 256u;
            U32  _maxOutputComponents = 128u;
            U32  _maxOutputLayers = 1u;
            U32  _maxMultiviewViewCount = 1u;
            U32  _perVertexOutputGranularity = U32_MAX;
            U32  _perPrimitiveOutputGranularity = U32_MAX;
            U32  _maxSharedMemorySizeBytes = 28672u;
            U32  _maxPayloadAndSharedMemorySizeBytes = 28672u;
            bool _prefersLocalInvocationVertexOutput = false;
            bool _prefersLocalInvocationPrimitiveOutput = false;
            bool _prefersCompactVertexOutput = false;
            bool _prefersCompactPrimitiveOutput = false;
        } _mesh;

        struct : public CommonParams
        {
           U32 _maxPayloadSizeBytes = 16384u;
           U32 _maxSharedMemorySizeBytes = 32768u;
           U32 _maxPayloadAndSharedMemorySizeBytes = 32768u;
        } _task;

    } _meshShading;
};

/// True if a compute workgroup with the given local size can run on this device. Device limits are inclusive maxima.
[[nodiscard]] constexpr bool SupportsComputeWorkgroup( const DeviceInformation& info, const U32 x, const U32 y, const U32 z ) noexcept
{
    return x > 0u && y > 0u && z > 0u &&
           x <= info._maxWorkgroupSize[0] &&
           y <= info._maxWorkgroupSize[1] &&
           z <= info._maxWorkgroupSize[2] &&
           to_U64( x ) * y * z <= info._maxWorkgroupInvocations;
}

/// Largest 1D compute workgroup size that does not exceed `preferred`, fits the device limits and is a multiple of `granularity` (e.g. a wave size) when the limits allow it.
[[nodiscard]] constexpr U32 FitComputeWorkgroup1D( const DeviceInformation& info, const U32 preferred, const U32 granularity ) noexcept
{
    U32 size = preferred;
    if ( size > info._maxWorkgroupSize[0] )
    {
        size = info._maxWorkgroupSize[0];
    }
    if ( size > info._maxWorkgroupInvocations )
    {
        size = info._maxWorkgroupInvocations;
    }
    if ( granularity > 1u && size >= granularity )
    {
        size -= size % granularity;
    }

    return size > 0u ? size : 1u;
}


struct DebugScope
{
    const char* _name = nullptr;
    U32 _id{ U32_MAX };
};

/// Maximum GPU timestamps per frame for per-command-buffer GPU timing (one before each submitted command buffer plus one after the last).
constexpr U32 GPU_PASS_TIMESTAMP_CAPACITY = 512u;

NOINITVTABLE_CLASS(RenderAPIWrapper) : NonCopyable
{
public:
    virtual ~RenderAPIWrapper() = default;

    /// False if nothing this backend is given can ever be seen, so work that only feeds pictures should be skipped
    [[nodiscard]] virtual bool canRender() const noexcept { return true; }

protected:
    friend class GFXDevice;

    [[nodiscard]] virtual bool drawToWindow(DisplayWindow& window) = 0;
    [[nodiscard]] virtual bool prepareFlushWindow(DisplayWindow& window) = 0;
    /// Returns true only when the acquired window frame was successfully submitted/presented.
    [[nodiscard]] virtual bool flushWindow(DisplayWindow& window) = 0;
    [[nodiscard]] virtual bool frameStarted() = 0;
    [[nodiscard]] virtual bool frameEnded() = 0;
    [[nodiscard]] virtual bool waitForGPUIdle() noexcept = 0;
    /// Non-blocking: true if the next frameStarted() call would block waiting for the GPU to release a frame slot.
    [[nodiscard]] virtual bool frameSlotBusy() noexcept { return false; }

    virtual void idle(bool fast) = 0;
    [[nodiscard]] virtual bool queueBufferReadback( BufferReadbackRequest&& request ) = 0;

    virtual ErrorCode initRenderingAPI(I32 argc, char** argv, Configuration& config) = 0;
    virtual void closeRenderingAPI() = 0;

    virtual void preFlushCommandBuffer(Handle<GFX::CommandBuffer> commandBuffer) = 0;
    /// Returns true only when a DRAW_COMMANDS command submitted at least one draw.
    virtual bool flushCommand(GFX::CommandBase* cmd) = 0;
    virtual void postFlushCommandBuffer(Handle<GFX::CommandBuffer> commandBuffer) = 0;
    [[nodiscard]] virtual bool supportsIndirectDrawBatching( const GenericDrawCommand& ) const noexcept { return false; }

    /// Records GPU timestamp `index` (< GPU_PASS_TIMESTAMP_CAPACITY) at the current submission point of the main window's frame.
    virtual void writePassTimestamp( [[maybe_unused]] U32 index ) {}
    /// Copies the most recent resolved set of pass timestamps, in milliseconds relative to the first one, and the frame number they were written in.
    /// Call before any writePassTimestamp() in the frame. Returns the number of timestamps copied (0 if unavailable).
    [[nodiscard]] virtual U32 readPassTimestamps( [[maybe_unused]] std::span<F32> outMS, [[maybe_unused]] U64& frameNumberOut ) { return 0u; }
    /// Returns when the GPU finished the main window's most recently resolved frame, on the SDL_GetTicksNS() clock, and that frame's number.
    /// Call after readPassTimestamps(). Returns zero if unavailable or if the frame is too old to place its timestamp.
    [[nodiscard]] virtual U64 readFrameFinishedNS( [[maybe_unused]] U64& frameNumberOut ) { return 0u; }

    virtual bool setViewportInternal(const Rect<I32>& newViewport) = 0;
    virtual bool setScissorInternal(const Rect<I32>& newScissor) = 0;
    /// A mirrored view (see Camera::IsMirroredView) reverses on-screen winding, so front faces swap with back faces until this is set
    virtual void setFrontFaceFlipped( bool flipped ) = 0;

    virtual void onThreadCreated( const size_t threadIndex, const std::thread::id& threadID ) = 0;

    virtual bool bindShaderResources( const DescriptorSetEntries& descriptorSetEntries ) = 0;

    virtual void initDescriptorSets() = 0;
    
    virtual RenderTarget_uptr newRenderTarget( const RenderTargetDescriptor& descriptor ) const = 0;
    virtual GPUBuffer_uptr    newGPUBuffer( U32 ringBufferLength, std::string_view name ) const = 0;
    virtual ShaderBuffer_uptr newShaderBuffer( const ShaderBufferDescriptor& descriptor ) const = 0;
};

FWD_DECLARE_MANAGED_CLASS(RenderAPIWrapper);

};  // namespace Divide

#endif //DVD_RENDER_API_H_
