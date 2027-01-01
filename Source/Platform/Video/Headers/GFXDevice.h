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
#ifndef DVD_HARDWARE_VIDEO_GFX_DEVICE_H_
#define DVD_HARDWARE_VIDEO_GFX_DEVICE_H_

#include "ClipPlanes.h"
#include "GFXShaderData.h"
#include "Pipeline.h"
#include "Commands.h"
#include "CullCounterReadbackState.h"
#include "PushConstants.h"
#include "RenderAPIWrapper.h"
#include "GPUAdapter.h"
#include "RenderStagePass.h"
#include "IMPrimitiveDescriptors.h"
#include "ResourceBindingMetrics.h"
#include "DrawBatchingMetrics.h"
#include "Platform/Video/Shaders/Headers/UniformUploadFailurePolicy.h"

#include "Core/Math/Headers/Line.h"
#include "Core/Headers/FrameListener.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "Platform/Video/Headers/DescriptorSets.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Buffers/VertexBuffer/Headers/VertexBuffer.h"
#include "Geometry/Material/Headers/MaterialEnums.h"
#include "Rendering/Camera/Headers/Frustum.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Rendering/Camera/Headers/CameraTrail.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/RenderPass/Headers/RenderPass.h"

namespace Divide
{

struct RenderPassParams;

enum class SceneNodeType : U16;
enum class WindowEvent : U8;

class GUI;
class GUIText;
class SceneGUIElements;

class Light;
class Camera;
class Quad3D;
class Texture;
class Object3D;
class GFXRTPool;
class PlanarTargets;
struct PlanarTargetDemand;
class IMPrimitive;
class WindowManager;
class ResourceCache;
class SceneGraphNode;
class ProjectManager;
class SceneShaderData;
class SceneRenderState;
class KernelApplication;
class ShaderComputeQueue;
class UniformUploadArena;

struct SizeChangeParams;
struct ShaderBufferDescriptor;

enum class ShadowType : U8;

FWD_DECLARE_MANAGED_CLASS( VertexBuffer )

namespace Time
{
    class ProfileTimer;
};

namespace Attorney
{
    class GFXDeviceAPI;
    class GFXDeviceKernel;
    class GFXDeviceGraphicsResource;
    class GFXDeviceGFXRTPool;
    class GFXDeviceProjectManager;
    class GFXDeviceShaderProgram;
    class GFXDeviceWindowManager;
    class GFXDeviceTestAccess;
    class KernelApplication;
};

namespace TypeUtil
{
    [[nodiscard]] const char* GraphicResourceTypeToName(GraphicsResource::Type type) noexcept;

    [[nodiscard]] const char* RenderStageToString(RenderStage stage) noexcept;
    [[nodiscard]] RenderStage StringToRenderStage(const char* stage) noexcept;

    [[nodiscard]] const char* RenderPassTypeToString(RenderPassType pass) noexcept;
    [[nodiscard]] RenderPassType StringToRenderPassType(const char* pass) noexcept;
};

struct DebugView final : GUIDWrapper
{
    using AttachmentSource = eastl::fixed_function<16, const RTAttachment*()>;
    using Availability = eastl::fixed_function<16, bool()>;

    DebugView()
        : DebugView(-1)
    {
    }

    explicit DebugView(const I16 sortIndex)
        : GUIDWrapper()
        , _sortIndex(to_I16(sortIndex))
    {
        _shaderData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 0.f );
        _shaderData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.f );
        _shaderData.set( _ID( "channelCount" ), PushConstantType::UINT, 4u );
        _shaderData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
        _shaderData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
        _shaderData.set( _ID( "scaleAndBias" ), PushConstantType::UINT, 0u );
        _shaderData.set( _ID( "normalizeOutput" ), PushConstantType::UINT, 0u );
        _shaderData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 0u );
    }

    [[nodiscard]] bool available() const { return !_availability || _availability(); }

    UniformData _shaderData;
    string _name;
    // Render targets recreate their textures on resize and MSAA changes; a view with a source re-reads texture and sampler every frame.
    AttachmentSource _attachmentSource;
    Availability _availability; ///< while false: neither listed nor drawn, but still registered
    Handle<ShaderProgram> _shader = INVALID_HANDLE<ShaderProgram>;
    Handle<Texture> _texture = INVALID_HANDLE<Texture>;
    SamplerDescriptor _sampler{};
    I16 _groupID = -1;
    I16 _sortIndex = -1;
    PerDrawSlot _textureBindSlot = PerDrawSlot::TEX_0;
    std::atomic_bool _enabled{ false };
    bool _cycleMips = false;
};

FWD_DECLARE_MANAGED_STRUCT(DebugView);

class DebugViewRegistry final
{
  public:
    [[nodiscard]] bool beginDefaultViewInitialization();
    DebugView* add(const DebugView_ptr& view);
    bool remove(const DebugView* view);
    void releaseRetired();
    void clear();
    void getNames(vector<std::tuple<string, I16, I16, bool>>& namesOut) const;

  private:
    friend class GFXDevice;
    mutable Mutex _lock;
    vector<DebugView_ptr> _active;
    vector<DebugView_ptr> _retired;
    bool _defaultViewsInitialized = false;
};

template<typename Descriptor, size_t N>
struct DebugPrimitiveHandler
{
    static constexpr U8 g_maxFrameLifetime = 6u;

    struct DataEntry
    {
        Descriptor _descriptor;
        I64 _id = 0u;
        U8 _frameLifeTime = 0u;
    };

    DebugPrimitiveHandler() noexcept;

    ~DebugPrimitiveHandler();

    [[nodiscard]] size_t size() const noexcept;

    void reset();
    void add(const I64 ID, const Descriptor& data) noexcept;
    void addLocked(const I64 ID, const Descriptor& data) noexcept;

    Mutex _dataLock;
    fixed_vector<IMPrimitive*, N, true>  _debugPrimitives;
    fixed_vector<DataEntry, N, true> _debugData;
};

struct ImShaders
{
    explicit ImShaders( std::atomic_uint& loadTasks );
    ~ImShaders();

    PROPERTY_R_IW( Handle<ShaderProgram>, imShader, INVALID_HANDLE<ShaderProgram> );
    PROPERTY_R_IW( Handle<ShaderProgram>, imShaderNoTexture, INVALID_HANDLE<ShaderProgram> );
    PROPERTY_R_IW( Handle<ShaderProgram>, imWorldShader, INVALID_HANDLE<ShaderProgram> );
    PROPERTY_R_IW( Handle<ShaderProgram>, imWorldShaderNoTexture, INVALID_HANDLE<ShaderProgram> );
    PROPERTY_R_IW( Handle<ShaderProgram>, imOverlayShaderNoTexture, INVALID_HANDLE<ShaderProgram> ); ///< editor and debug drawing, see overlayAlpha.cmn
    PROPERTY_R_IW( Handle<ShaderProgram>, imWorldOITShader, INVALID_HANDLE<ShaderProgram> );
    PROPERTY_R_IW( Handle<ShaderProgram>, imWorldOITShaderNoTexture, INVALID_HANDLE<ShaderProgram> );
};

FWD_DECLARE_MANAGED_STRUCT( ImShaders );

struct PerPassUtils
{
    RenderTargetID HI_Z { INVALID_RENDER_TARGET_ID };
    RenderTargetID BLUR { INVALID_RENDER_TARGET_ID };
};

struct RenderTargetNames
{
    static PerPassUtils   UTILS;
    static RenderTargetID BACK_BUFFER;
    static RenderTargetID SCREEN;
    static std::array<RenderTargetID, Config::MAX_LOCAL_PLAYER_COUNT> SCREEN_PREV;
    static RenderTargetID NORMALS_RESOLVED;
    static RenderTargetID SSAO_RESULT;
    static RenderTargetID BLOOM_RESULT;
    static RenderTargetID GOD_RAYS_RESULT;
    static RenderTargetID SSR_RESULT;
    static std::array<RenderTargetID, Config::MAX_LOCAL_PLAYER_COUNT> PREVIOUS_DEPTH;
    static RenderTargetID OIT;

    // No CUBE OIT for cube reflections and refractions (yet) -Ionut
    struct REFLECT
    {
        static std::array<RenderTargetID, Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW> PLANAR;
        static std::array<RenderTargetID, Config::MAX_REFLECTIVE_PLANAR_NODES_IN_VIEW> PLANAR_OIT;
        static std::array<RenderTargetID, Config::MAX_REFLECTIVE_CUBE_NODES_IN_VIEW>   CUBE;
        static PerPassUtils UTILS;
    };

    struct REFRACT
    {
        static std::array<RenderTargetID, Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW> PLANAR;
        static std::array<RenderTargetID, Config::MAX_REFRACTIVE_PLANAR_NODES_IN_VIEW> PLANAR_OIT;
        static std::array<RenderTargetID, Config::MAX_REFRACTIVE_CUBE_NODES_IN_VIEW>   CUBE;
        static PerPassUtils UTILS;
    };
};

/// Per-command-buffer GPU times, summed by command buffer name over a number of frames.
struct GPUPassTimingTable
{
    using Name = Str<64>;

    struct Entry
    {
        Name _name;
        D64 _totalMS{ 0.0 };
    };

    std::array<Entry, GPU_PASS_TIMESTAMP_CAPACITY> _entries{};
    size_t _entryCount{ 0u };
    U32 _frameCount{ 0u };

    void reset() noexcept
    {
        _entryCount = 0u;
        _frameCount = 0u;
    }
};

/// CPU idle work done at frame start while the GPU still owned the next frame slot.
/// `_baselineFrame` is `GFXDevice::FrameCount()` at the last reset; callers use `windowFrames` for the log denominator.
struct FrameSlotIdleStats
{
    U64 _totalUS{ 0u };
    U64 _maxUS{ 0u };
    U64 _baselineFrame{ 0u };
    U32 _idleCount{ 0u };

    void record( const U64 durationUS ) noexcept
    {
        ++_idleCount;
        _totalUS += durationUS;
        _maxUS = std::max( _maxUS, durationUS );
    }

    [[nodiscard]] U32 windowFrames( const U64 currentFrame ) const noexcept
    {
        return to_U32( std::max( currentFrame - _baselineFrame, U64{ 1u } ) );
    }

    void resetAtFrame( const U64 currentFrame ) noexcept
    {
        _totalUS = 0u;
        _maxUS = 0u;
        _idleCount = 0u;
        _baselineFrame = currentFrame;
    }
};

/// Adds one frame of pass timings: timestampsMS[i] is written before passNames[i] and timestampsMS[passNames.size()] after the last pass.
/// Ignores the frame if fewer than passNames.size() + 1 timestamps are supplied.
void AccumulateGPUPassTimings( std::span<const F32> timestampsMS, std::span<const GPUPassTimingTable::Name> passNames, GPUPassTimingTable& table ) noexcept;

/// Strips per-instance decorations from a debug scope name so timings of e.g. every "Custom pass ( SHADOW - x )" merge into one entry:
/// leading " - " markers and everything from the first " (" or " [" are removed.
[[nodiscard]] std::string_view NormalizeGPUScopeName( std::string_view scopeName ) noexcept;

/// Rough around the edges Adapter pattern abstracting the actual rendering API and access to the GPU
class GFXDevice final : public PlatformContextComponent, public FrameListener
{
    friend class Attorney::GFXDeviceAPI;
    friend class Attorney::GFXDeviceKernel;
    friend class Attorney::GFXDeviceGraphicsResource;
    friend class Attorney::GFXDeviceGFXRTPool;
    friend class Attorney::GFXDeviceShaderProgram;
    friend class Attorney::GFXDeviceWindowManager;
    friend class Attorney::GFXDeviceProjectManager;
    friend class Attorney::GFXDeviceTestAccess;

public:
    struct ScreenTargets
    {
        constexpr static RTColourAttachmentSlot ALBEDO = RTColourAttachmentSlot::SLOT_0;
        constexpr static RTColourAttachmentSlot VELOCITY = RTColourAttachmentSlot::SLOT_1;
        constexpr static RTColourAttachmentSlot NORMALS = RTColourAttachmentSlot::SLOT_2;
        constexpr static RTColourAttachmentSlot MODULATE = RTColourAttachmentSlot::SLOT_3;
        constexpr static RTColourAttachmentSlot ACCUMULATION = ALBEDO;
        constexpr static RTColourAttachmentSlot REVEALAGE = VELOCITY;
    };

    struct GFXDescriptorSet
    {
        PROPERTY_RW(DescriptorSet, impl);
        PROPERTY_RW(bool, dirty, true);
        PROPERTY_R( U64, materialRevision, 0u );
        [[nodiscard]] const std::array<U64, MAX_BINDINGS_PER_DESCRIPTOR_SET>& stableBindingRevisions() const noexcept
        {
            return _stableBindingRevisions;
        }

        void clear();
        void update(DescriptorSetUsage usage, const DescriptorSet& newBindingData);
        void update(DescriptorSetUsage usage, const DescriptorSetBinding& newBindingData);
        void update( const GFX::BindShaderResourcesCommand& command );

    private:
        std::array<ResourceBindingHandle, MAX_BINDINGS_PER_DESCRIPTOR_SET> _bindingOwners{};
        std::array<U64, MAX_BINDINGS_PER_DESCRIPTOR_SET> _stableBindingRevisions{};
    };

    using GFXDescriptorSets = std::array<GFXDescriptorSet, to_base(DescriptorSetUsage::COUNT)>;

public:  // GPU interface
    explicit GFXDevice( PlatformContext& context );
    ~GFXDevice() override;

    ErrorCode initRenderingAPI(I32 argc, char** argv, RenderAPI API);
    ErrorCode postInitRenderingAPI(vec2<U16> renderResolution);
    void closeRenderingAPI();

    void idle(bool fast, U64 deltaTimeUSGame, U64 deltaTimeUSApp);

    void flushCommandBuffer(Handle<GFX::CommandBuffer>&& commandBuffer);

    void debugDraw( const SceneRenderState& sceneRenderState, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
    void debugDrawLines(const I64 ID, IM::LineDescriptor descriptor) noexcept;
    void debugDrawBox(const I64 ID, IM::BoxDescriptor descriptor) noexcept;
    void debugDrawOBB(const I64 ID, IM::OBBDescriptor descriptor) noexcept;
    void debugDrawSphere(const I64 ID, IM::SphereDescriptor descriptor) noexcept;
    void debugDrawCone(const I64 ID, IM::ConeDescriptor descriptor) noexcept;
    void debugDrawFrustum(const I64 ID, IM::FrustumDescriptor descriptor) noexcept;
    [[nodiscard]] bool validateAndUploadDescriptorSets();
    /// Generate a cubemap from the given position
    /// It renders the entire scene graph (with culling) as default
    /// use the callback param to override the draw function
    void generateCubeMap(RenderPassParams& params,
                         U16 arrayOffset,
                         const float3& pos,
                         float2 zPlanes,
                         GFX::CommandBuffer& commandsInOut,
                         GFX::MemoryBarrierCommand& memCmdInOut,
                         mat4<F32>* viewProjectionOut = nullptr);

    void generateDualParaboloidMap(RenderPassParams& params,
                                   U16 arrayOffset,
                                   const float3& pos,
                                   float2 zPlanes,
                                   GFX::CommandBuffer& bufferInOut,
                                   GFX::MemoryBarrierCommand& memCmdInOut,
                                   mat4<F32>* viewProjectionOut = nullptr);

    const GFXShaderData::CamData& cameraData() const noexcept;
    const GFXShaderData::PrevFrameData& previousFrameData( PlayerIndex player ) const noexcept;
    [[nodiscard]] bool previousDepthHistoryValid( PlayerIndex player ) const noexcept;
    void invalidatePreviousDepthHistory( PlayerIndex player ) noexcept;
    void storePreviousDepthHistory( PlayerIndex player, RenderTargetID source, GFX::CommandBuffer& bufferInOut );

    /// Returns true if the viewport was changed
    bool setViewport(const Rect<I32>& viewport);
    bool setViewport( I32 x, I32 y, I32 width, I32 height );
    bool setScissor(const Rect<I32>& scissor);
    bool setScissor( I32 x, I32 y, I32 width, I32 height );
    void setDepthRange(float2 depthRange);
    /// Updates previousFrameData. Shaders get the matrix through GFX::SetPreviousViewProjectionCommand.
    void setPreviousViewProjectionMatrix( PlayerIndex player, const mat4<F32>& prevViewMatrix, const mat4<F32> prevProjectionMatrix );

    void setCameraSnapshot(PlayerIndex index, const CameraSnapshot& snapshot) noexcept;
    CameraSnapshot& getCameraSnapshot(PlayerIndex index) noexcept;
    const CameraSnapshot& getCameraSnapshot(PlayerIndex index) const noexcept;

    /// Records where this player's rendering camera is and makes its trail the active one.
    /// Call once per rendered view on the main thread, before the view's passes are built.
    void recordCameraTrail( PlayerIndex index, const float3& eye, U64 appTimeUS, I64 cameraGUID ) noexcept;
    /// Trail of the camera whose view is being rendered. Read-only while the passes are built.
    [[nodiscard]] const CameraTrail& activeCameraTrail() const noexcept;

    F32 renderingAspectRatio() const noexcept;
    /// The back buffer's size: every local player's view is laid out inside it
    vec2<U16> renderingResolution() const noexcept;
    /// One local player's view: the size of the screen-sized targets each view renders into (decision 0052)
    vec2<U16> viewResolution() const noexcept;
    /// Resizes the screen-sized targets to one view. The Kernel calls it when the layout of local player views changes.
    void setViewResolution( vec2<U16> resolution );

    void setScreenMSAASampleCount(U8 sampleCount);
    void setShadowMSAASampleCount(ShadowType type, U8 sampleCount);
    /// Applied at the start of the next frame, so a frame never sees the flag change halfway through.
    void queueMaterialDebugFlag(MaterialDebugFlag flag) noexcept;

    /// Save a screenshot in PNG format
    void screenshot(std::string_view fileName, GFX::CommandBuffer& bufferInOut ) const;

    ShaderComputeQueue& shaderComputeQueue() noexcept;
    const ShaderComputeQueue& shaderComputeQueue() const noexcept;

public:  // Accessors and Mutators

    [[nodiscard]] Renderer& getRenderer() const;
    /// returns the standard state block
    [[nodiscard]] const RenderStateBlock& getNoDepthTestBlock() const noexcept;
    [[nodiscard]] const RenderStateBlock& get2DStateBlock() const noexcept;
    [[nodiscard]] GFXRTPool& renderTargetPool() noexcept;
    [[nodiscard]] const GFXRTPool& renderTargetPool() const noexcept;
    [[nodiscard]] RTAttachment* displayNormalsAttachment() const;
    [[nodiscard]] Handle<ShaderProgram> getRTPreviewShader(bool depthOnly) const noexcept;
    void registerDrawCall() noexcept;
    void registerDrawCalls(U32 count) noexcept;

    DebugView* addDebugView(const std::shared_ptr<DebugView>& view);
    bool removeDebugView(DebugView* view);
    void toggleDebugView(I16 index, bool state);
    void toggleDebugGroup(I16 groupID, bool state);
    void getDebugViewNames(vector<std::tuple<string, I16, I16, bool>>& namesOut);
    [[nodiscard]] bool getDebugGroupState(I16 groupID) const;

    [[nodiscard]] PerformanceMetrics& getPerformanceMetrics() noexcept;
    [[nodiscard]] const PerformanceMetrics& getPerformanceMetrics() const noexcept;
    /// GPU time per command buffer name, accumulated while queryPerformanceStats() is enabled. Callers reset it after consuming.
    [[nodiscard]] GPUPassTimingTable& gpuPassTimings() noexcept { return _gpuPassTimings; }
    [[nodiscard]] ResourceBindingMetrics& resourceBindingMetrics() noexcept { return _resourceBindingMetrics; }
    [[nodiscard]] DrawBatchingMetrics& drawBatchingMetrics() noexcept { return _drawBatchingMetrics; }
    [[nodiscard]] FrameSlotIdleStats& frameSlotIdleStats() noexcept { return _frameSlotIdleStats; }

    void onThreadCreated(const size_t threadIndex, const std::thread::id& threadID) const;

    static void FrameInterpolationFactor(const D64 interpolation) noexcept { s_interpolationFactor = interpolation; }
    [[nodiscard]] static D64 FrameInterpolationFactor() noexcept { return s_interpolationFactor; }
    /// False on a host without pictures: the simulation runs, but nothing is drawn. Ask this instead of comparing renderAPI().
    /// True until a backend has started
    [[nodiscard]] bool canRender() const noexcept { return _api == nullptr || _api->canRender(); }

    [[nodiscard]] static U64 FrameCount() noexcept { return s_frameCount.load(std::memory_order_relaxed); }

    static const DeviceInformation& GetDeviceInformation() noexcept;
    static void OverrideDeviceInformation(const DeviceInformation& info) noexcept;
    /// Registers every descriptor slot of every set, in the order that assigns the OpenGL binding points.
    static void RegisterDescriptorSetLayouts();

    /// Every GPU the backend can see and the one in use. Empty for backends that cannot enumerate GPUs.
    [[nodiscard]] static const GPUSelectionState& GetGPUSelection() noexcept;
    static void OverrideGPUSelection(const GPUSelectionState& state);
    /// Saves 'adapter' (nullptr = automatic) as the GPU to use from the next start.
    static void SetPreferredGPU(Configuration& config, const GPUAdapterInfo* adapter);
    /// Render aspect ratio with 'planeResolution' as the short side, clamped to [16, 4096] and to the render resolution's
    [[nodiscard]] static vec2<U16> PlanarTargetResolution(vec2<U16> renderResolution, U16 planeResolution) noexcept;
    /// See PlanarTargets::update
    [[nodiscard]] bool updatePlanarTargets(const PlanarTargetDemand& demand);

    [[nodiscard]] static bool IsSubmitCommand(GFX::CommandType type) noexcept;

    static void AddDebugMessage(const char* message, U32 id = U32_MAX);
    static void PushDebugMessage(const char* message, U32 id = U32_MAX);
    static void PopDebugMessage();
    /// Clears the calling thread's debug scopes only.
    static void ClearDebugMessages();

public:
    [[nodiscard]] RenderTarget_uptr newRenderTarget( const RenderTargetDescriptor& descriptor );

    /// Create and return a new immediate mode emulation primitive.
    [[nodiscard]] IMPrimitive*       newIMP( std::string_view name);
    [[nodiscard]] bool               destroyIMP(IMPrimitive*& primitive);

    
    [[nodiscard]] GPUBuffer_uptr newGPUBuffer(U32 ringBufferLength, std::string_view name);

    [[nodiscard]] VertexBuffer_uptr newVB(const VertexBuffer::Descriptor& descriptor);

    [[nodiscard]] ShaderBuffer_uptr     newShaderBuffer(const ShaderBufferDescriptor& descriptor);
    [[nodiscard]] UniformUploadArena& uniformUploadArena() noexcept { return *_uniformUploadArena; }
    void reportUniformUploadFailure( std::string_view shaderName, std::string_view blockName, UniformUploadResult result ) noexcept;
    /// Create and return a new graphics pipeline. This is only used for caching and doesn't use the object arena
    [[nodiscard]] Pipeline*             newPipeline(const PipelineDescriptor& descriptor);

    // Render the texture using a custom viewport
    /// isUserInterface lays an interface over the target: sRGB colours already multiplied by alpha, as rendering into a cleared,
    /// transparent target leaves them. The result is linear, so it needs a target that stores or later converts to sRGB.
    void drawTextureInViewport(const ImageView& texture, SamplerDescriptor sampler, const Rect<I32>& viewport, bool convertToSrgb, bool drawToDepthOnly, bool isUserInterface, GFX::CommandBuffer& bufferInOut);

    /// Separable blur of the first colour attachment, which must be 2D. Reaches 'kernelSize' texels to each side (at most
    /// Config::Blur::MAX_KERNEL_SIZE), with Gaussian weights (sigma = kernelSize / 3) or tent weights.
    /// The destination may be the source render target.
    void blurTarget(RenderTargetHandle& blurSource,
                    RenderTargetHandle& blurBuffer,
                    const RenderTargetHandle& blurTarget,
                    I32 kernelSize,
                    bool gaussian,
                    GFX::CommandBuffer& bufferInOut);

    void updateSceneDescriptorSet(GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut ) const;

    [[nodiscard]] GFXDescriptorSet& descriptorSet(DescriptorSetUsage usage) noexcept;
    [[nodiscard]] const GFXDescriptorSet& descriptorSet(DescriptorSetUsage usage) const noexcept;

    PROPERTY_RW(MaterialDebugFlag, materialDebugFlag, MaterialDebugFlag::COUNT);
    PROPERTY_RW(RenderAPI, renderAPI, RenderAPI::COUNT);
    PROPERTY_RW(bool, queryPerformanceStats, false);
    /// Opt-in vertex/primitive/tessellation counters. Much more expensive than the GPU timer (~10x frame time on GL/AMD).
    PROPERTY_RW(bool, queryPipelineStatistics, false);
    /// When set together with queryPerformanceStats, pass timings are split into exclusive time per (normalised) debug scope.
    PROPERTY_RW(bool, queryGPUScopeTimings, false);
    PROPERTY_RW(bool, enableOcclusionCulling, true);
    /// Frames that may be active at once, including the one being built. A new frame waits until the GPU is down to one fewer.
    /// A lower limit means newer input on screen. The GPU can then run dry whenever the CPU is late.
    PROPERTY_R(U8, framesInFlight, Config::MAX_FRAMES_IN_FLIGHT);
    /// Clamped to [1, Config::MAX_FRAMES_IN_FLIGHT]. Applies from the next frame.
    void framesInFlight( U8 count ) noexcept;
    /// Whether the last frameEnded() presented to the window. frameEnded()'s result reports frame success, not presentation.
    PROPERTY_R_IW(bool, lastFramePresented, false);
    void noteIncompleteFrame() noexcept;
    void noteBindFailed( std::atomic_bool* failure = nullptr ) noexcept;
    PROPERTY_R_IW(U32, frameDrawCalls, 0u);
    PROPERTY_R_IW(U32, frameDrawCallsPrev, 0u);
    PROPERTY_R_IW(uint4, lastCullCount, VECTOR4_ZERO);     ///< X = culled items HiZ, Y = culled items overflow, Z = baseInstance == 0 count, W = skipped cull count
    PROPERTY_R_IW(Rect<I32>, activeViewport, UNIT_VIEWPORT);
    PROPERTY_R_IW(Rect<I32>, activeScissor, UNIT_VIEWPORT);
    PROPERTY_R(std::unique_ptr<SceneShaderData>, sceneData);
    PROPERTY_R(ImShaders_uptr, imShaders);

   [[nodiscard]] bool framePreRender( const FrameEvent& evt ) override;
   [[nodiscard]] bool frameStarted( const FrameEvent& evt ) override;
   [[nodiscard]] bool frameEnded( const FrameEvent& evt ) noexcept override;

   /// Per thread: asset-loader workers record immediate command buffers while the main thread flushes frames.
   static thread_local DebugScope s_debugScope[Config::MAX_DEBUG_SCOPE_DEPTH];
   static thread_local DebugScope s_lastInsertedDebugMessage;
   static thread_local U8         s_debugScopeDepth;

protected:

    void update(U64 deltaTimeUSFixed, U64 deltaTimeUSApp);

    [[nodiscard]] ErrorCode initDescriptorSets();

    void setScreenMSAASampleCountInternal(U8 sampleCount);
    void setShadowMSAASampleCountInternal(ShadowType type, U8 sampleCount);

    // returns true if the window and the viewport have different aspect ratios
    void fitViewportInWindow();

    void drawToWindow( DisplayWindow& window );
    [[nodiscard]] bool flushWindow( DisplayWindow& window );

    void onWindowSizeChange(const SizeChangeParams& params);
    void onResolutionChange(const SizeChangeParams& params);

    void initDebugViews();
    void renderDebugViews(Rect<I32> targetViewport, I32 padding, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

    void flushCommandBufferInternal(Handle<GFX::CommandBuffer> commandBuffer);

    [[nodiscard]] PipelineDescriptor& getDebugPipeline(const IM::BaseDescriptor& descriptor) noexcept;
    void debugDrawLines( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut);
    void debugDrawBoxes( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
    void debugDrawOBBs( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
    void debugDrawCones( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
    void debugDrawSpheres( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );
    void debugDrawFrustums( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

protected:
    friend class RenderPassManager;
    void renderDebugUI(const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut );

protected:
    friend class RenderPass;
    friend class RenderPassExecutor;

    void occlusionCull(const RenderPass::PassData& passData,
                       Handle<Texture> hizBuffer,
                       SamplerDescriptor sampler,
                       const CameraSnapshot& cameraSnapshot,
                       bool countCulledNodes,
                       GFX::CommandBuffer& bufferInOut);

    /// Clamps indirect draw instance counts to GPU-written counts. The PER_BATCH command buffer must be bound. Records follow the commands in the same buffer: {commandIndex, countElement, 0, 0, 0}.
    void patchInstanceCounts(ShaderBuffer* countBuffer, U32 recordOffset, U32 recordCount, GFX::CommandBuffer& bufferInOut);

    // Returns the HiZ texture that can be sent directly to occlusionCull
    std::pair<Handle<Texture>, SamplerDescriptor> constructHIZ(RenderTargetID depthBuffer, RenderTargetID HiZTarget, GFX::CommandBuffer& cmdBufferInOut, bool dilateBaseLevel = true);

    [[nodiscard]] RenderAPIWrapper& getAPIImpl() { return *_api; }
    [[nodiscard]] const RenderAPIWrapper& getAPIImpl() const { return *_api; }

private:
    [[nodiscard]] bool executeQueuedCommandBuffers( DisplayWindow& window );
    /// Upload draw related data to the GPU (view & projection matrices, viewport settings, etc)
    [[nodiscard]] bool uploadGPUBlock();
    void resizeGPUBlocks(size_t targetSizeCam, size_t targetSizeCullCounter);
    void setClipPlanes(const FrustumClipPlanes& clipPlanes);
    void renderFromCamera(const CameraSnapshot& cameraSnapshot);
    void shadowingSettings(const F32 lightBleedBias, const F32 minShadowVariance) noexcept;
    void prevViewProjectionMatrix(const mat4<F32>& vpMatrix) noexcept;

    [[nodiscard]] ErrorCode createAPIInstance(RenderAPI api);

    void releaseRenderingResources();

private:
    RenderAPIWrapper_uptr _api;
    Renderer_uptr _renderer;
    std::unique_ptr<UniformUploadArena> _uniformUploadArena;
    UniformUploadFailurePolicy _uniformUploadFailurePolicy{};
    bool _displayStageDrawSubmittedThisFrame = false;
    bool _incompleteFrame = false;
    std::atomic_bool* _passBindFailure{ nullptr };

    std::unique_ptr<ShaderComputeQueue> _shaderComputeQueue;

    DebugPrimitiveHandler<IM::LineDescriptor, 16u> _debugLines;
    DebugPrimitiveHandler<IM::BoxDescriptor, 16u> _debugBoxes;
    DebugPrimitiveHandler<IM::OBBDescriptor, 16u> _debugOBBs;
    DebugPrimitiveHandler<IM::SphereDescriptor, 16u> _debugSpheres;
    DebugPrimitiveHandler<IM::ConeDescriptor, 16u> _debugCones;
    DebugPrimitiveHandler<IM::FrustumDescriptor, 8u> _debugFrustums;

    CameraSnapshot  _activeCameraSnapshot;

    std::unique_ptr<GFXRTPool> _rtPool;
    std::unique_ptr<PlanarTargets> _planarTargets;

    static constexpr U8 s_invalidQueueSampleCount = 255u;
    U8 _queuedScreenSampleChange = s_invalidQueueSampleCount;
    std::array<U8, to_base(ShadowType::COUNT)> _queuedShadowSampleChange;
    std::optional<MaterialDebugFlag> _queuedMaterialDebugFlag{};
    /// The default render state but with depth testing disabled
    RenderStateBlock _defaultStateNoDepthTest{};
    /// Special render state for 2D rendering
    RenderStateBlock _state2DRendering{};
    RenderStateBlock _stateDepthOnlyRendering{};
    /// The interpolation factor between the current and the last frame
    FrustumClipPlanes _clippingPlanes;

    /// shader used to preview the depth buffer
    Handle<ShaderProgram> _previewDepthMapShader = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _previewRenderTargetColour = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _previewRenderTargetDepth = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _renderTargetDraw = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _hIZConstructProgram = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _hIZCullProgram = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _instanceCountPatchProgram = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _displayShader = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _depthShader = INVALID_HANDLE<ShaderProgram>;
    Handle<ShaderProgram> _blurShader = INVALID_HANDLE<ShaderProgram>;


    Pipeline* _hIZPipeline = nullptr;
    Pipeline* _hIZCullPipeline = nullptr;
    Pipeline* _instanceCountPatchPipeline = nullptr;
    PipelineDescriptor _debugGizmoPipeline;
    PipelineDescriptor _debugGizmoPipelineNoDepth;
    PipelineDescriptor _debugGizmoPipelineNoCull;
    PipelineDescriptor _debugGizmoPipelineNoCullNoDepth;
    GFX::BindPipelineCommand _drawFSTexturePipelineCmd;
    GFX::BindPipelineCommand _drawFSTexturePipelineBlendCmd;
    GFX::BindPipelineCommand _drawFSDepthPipelineCmd;
    GFX::BindPipelineCommand _blurPipelineCmd;

    GFXDescriptorSets _descriptorSets;
    Mutex _graphicsResourceMutex;
    vector<std::tuple<GraphicsResource::Type, I64, U64>> _graphicResources;

    vec2<U16> _renderingResolution;
    vec2<U16> _viewResolution;
    GFXShaderData _gpuBlock;
    std::array<bool, Config::MAX_LOCAL_PLAYER_COUNT> _previousDepthHistoryValid{};

    DebugViewRegistry _debugViews;

    Mutex _queuedCommandbufferLock;
    Mutex _cullCounterLock;

    /// Command buffer names submitted per frame, kept long enough to match backend timestamps resolved several frames later.
    static constexpr U8 GPU_PASS_NAME_HISTORY = 8u;
    struct GPUPassNameFrame
    {
        std::array<GPUPassTimingTable::Name, GPU_PASS_TIMESTAMP_CAPACITY> _names{};
        U64 _frameNumber{ U64_MAX };
        U32 _count{ 0u };
    };
    std::array<GPUPassNameFrame, GPU_PASS_NAME_HISTORY> _gpuPassNames{};
    std::array<F32, GPU_PASS_TIMESTAMP_CAPACITY> _gpuPassTimestampScratch{};
    GPUPassTimingTable _gpuPassTimings{};
    ResourceBindingMetrics _resourceBindingMetrics{};
    DrawBatchingMetrics _drawBatchingMetrics{};
    FrameSlotIdleStats _frameSlotIdleStats{};

    /// Debug scope timing state, only valid while flushWindow() translates main-window command buffers with scope timing enabled.
    static constexpr U8 GPU_SCOPE_MAX_DEPTH = 16u;
    void writeGPUPassTimestamp( const GPUPassTimingTable::Name& name );
    void writeGPUScopeTimestamp( const GPUPassTimingTable::Name& name );
    void flushPendingGPUScopeTimestamp();
    void pushGPUScopeTimestamp( std::string_view scopeName );
    void popGPUScopeTimestamp();
    GPUPassNameFrame* _gpuScopeNames{ nullptr };
    bool _gpuScopeTimingActive{ false };
    bool _gpuScopePendingPop{ false };
    std::array<GPUPassTimingTable::Name, GPU_SCOPE_MAX_DEPTH + 1u> _gpuScopeStack{};
    U8 _gpuScopeDepth{ 0u };
    U32 _gpuScopeSlotLimit{ 0u };

    struct GFXBuffers
    {
        static constexpr U8 PER_FRAME_BUFFER_COUNT = 3u;

        struct PerFrameBuffers
        {
            fixed_vector<BufferRange<>, 64u, true> _camBufferWriteRanges;
            ShaderBuffer_uptr _camDataBuffer = nullptr;
            ShaderBuffer_uptr _cullCounter = nullptr;
            CullCounterReadbackState _cullCounterReadbacks;
            size_t _camWritesThisFrame = 0u;
            size_t _renderWritesThisFrame = 0u;
        } _perFrameBuffers[PER_FRAME_BUFFER_COUNT];

        size_t _perFrameBufferIndex = 0u;
        bool _needsResizeCam = false;
        [[nodiscard]] inline PerFrameBuffers& crtBuffers() noexcept;

        [[nodiscard]] inline const PerFrameBuffers& crtBuffers() const noexcept;

        inline void reset(const bool camBuffer, const bool cullBuffer) noexcept;

        inline void onEndFrame() noexcept;

    } _gfxBuffers;

    U64 _nextCullCounterSequence{ 0u };
    U64 _lastCompletedCullCounterSequence{ 0u };

    Mutex _pipelineCacheLock;
    hashMap<size_t, Pipeline, NoHash<size_t>> _pipelineCache;

    static constexpr U8 MAX_CAMERA_SNAPSHOTS = 32u;
    std::stack<CameraSnapshot, fixed_vector<CameraSnapshot, MAX_CAMERA_SNAPSHOTS>> _cameraSnapshots;

    std::array<CameraSnapshot, Config::MAX_LOCAL_PLAYER_COUNT> _cameraSnapshotHistory;
    std::array<CameraTrail, Config::MAX_LOCAL_PLAYER_COUNT> _cameraTrails;
    PlayerIndex _activeCameraTrail = 0u;

    static constexpr U8 INLINE_VIEWPORT_STACK_DEPTH = 8u;
    std::stack<Rect<I32>, fixed_vector<Rect<I32>, INLINE_VIEWPORT_STACK_DEPTH, true>> _viewportStack;
    Mutex _imprimitiveMutex;

    PerformanceMetrics _performanceMetrics{};

    using IMPrimitivePool = MemoryPool<IMPrimitive, 1 << 15>;
    static IMPrimitivePool s_IMPrimitivePool;

    static D64 s_interpolationFactor;
    static std::atomic<U64> s_frameCount;

    static DeviceInformation s_deviceInformation;
    static GPUSelectionState s_gpuSelection;
};

namespace Attorney
{
    class GFXDeviceKernel
    {
        static void onWindowSizeChange(GFXDevice& device, const SizeChangeParams& params)
        {
            device.onWindowSizeChange(params);
        }

        static void onResolutionChange(GFXDevice& device, const SizeChangeParams& params)
        {
            device.onResolutionChange(params);
        }
        
        static void update(GFXDevice& device, const U64 deltaTimeUSFixed, const U64 deltaTimeUSApp)
        {
            device.update(deltaTimeUSFixed, deltaTimeUSApp);
        }

        friend class Divide::Kernel;
        friend class Divide::KernelApplication;
    };

    class GFXDeviceGraphicsResource
    {
       static void onResourceCreate(GFXDevice& device, GraphicsResource::Type type, I64 GUID, U64 nameHash)
       {
           LockGuard<Mutex> w_lock(device._graphicsResourceMutex);
           device._graphicResources.emplace_back(type, GUID, nameHash);
       }

       static void onResourceDestroy(GFXDevice& device, GraphicsResource::Type type, I64 GUID,  U64 nameHash)
       {
           LockGuard<Mutex> w_lock(device._graphicsResourceMutex);
           const bool success = dvd_erase_if(device._graphicResources,
                                             [type, GUID, nameHash](const auto& crtEntry) noexcept -> bool {
                                                if (std::get<1>(crtEntry) != GUID)
                                                {
                                                    return false;
                                                }

                                                DIVIDE_ASSERT(std::get<0>(crtEntry) == type && std::get<2>(crtEntry) == nameHash);
                                                return true;
                                             });
           DIVIDE_GPU_ASSERT(success);
   
       }

       friend class Divide::GraphicsResource;
    };

    class GFXDeviceGFXRTPool
    {
        static RenderTarget_uptr newRenderTarget(GFXDevice& device, const RenderTargetDescriptor& descriptor)
        {
            return device.newRenderTarget(descriptor);
        }

        friend class Divide::GFXRTPool;
    }; 
    
    class GFXDeviceProjectManager
    {
        static void shadowingSettings(GFXDevice& device, const F32 lightBleedBias, const F32 minShadowVariance) noexcept
        { 
            device.shadowingSettings(lightBleedBias, minShadowVariance);
        }

        friend class Divide::ProjectManager;
    };

    class GFXDeviceWindowManager
    {
        static void drawToWindow( GFXDevice& device, DisplayWindow& window )
        {
            device.drawToWindow( window );
        }
        [[nodiscard]] static bool flushWindow( GFXDevice& device, DisplayWindow& window )
        {
            return device.flushWindow( window );
        }

        friend class Divide::DisplayWindow;
        friend class Divide::WindowManager;
    };

};  // namespace Attorney
};  // namespace Divide

#include "GFXDevice.inl"

#endif //DVD_HARDWARE_VIDEO_GFX_DEVICE_H_
