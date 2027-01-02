// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/VolumetricScatterPreRenderOperator.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Rendering/PostFX/Headers/PreRenderBatch.h"
#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneState.h"

namespace Divide {

namespace
{
    constexpr F32 TEMPORAL_HISTORY_WEIGHT = 0.9f;
    // Rotates the march jitter so temporal accumulation sees a different sample set each frame.
    constexpr U64 NOISE_FRAME_PERIOD = 64u;

    [[nodiscard]] Handle<ShaderProgram> CreateVariant(const char* name, const char* variant, const ModuleDefines& defines, std::atomic_uint& taskCounter)
    {
        ShaderModuleDescriptor fragModule{ ShaderType::FRAGMENT, "volumetricScatter.glsl", variant };
        fragModule._defines = defines;

        ShaderProgramDescriptor shaderDescriptor{};
        shaderDescriptor._modules.push_back(ShaderModuleDescriptor{ ShaderType::VERTEX, "baseVertexShaders.glsl", "FullScreenQuad" });
        shaderDescriptor._modules.push_back(fragModule);

        ResourceDescriptor<ShaderProgram> descriptor(name, shaderDescriptor);
        descriptor.waitForReady(false);
        return CreateResource(descriptor, taskCounter);
    }
}

VolumetricScatterPreRenderOperator::VolumetricScatterPreRenderOperator(GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter)
    : PreRenderOperator(context, parent, FilterType::FILTER_VOLUMETRIC_SCATTERING, taskCounter)
{
    _settings = VolumetricScattering::Sanitise(context.context().config().rendering.postFX.volumetricScattering);
    _fullResolution = parent.screenRT()._rt->getResolution();

    _nearestSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
    _nearestSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
    _nearestSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
    _nearestSampler._minFilter = TextureFilter::NEAREST;
    _nearestSampler._magFilter = TextureFilter::NEAREST;
    _nearestSampler._mipSampling = TextureMipSampling::NONE;
    _nearestSampler._anisotropyLevel = 0u;

    _linearSampler = _nearestSampler;
    _linearSampler._minFilter = TextureFilter::LINEAR;
    _linearSampler._magFilter = TextureFilter::LINEAR;

    _march                 = allocateTarget( "Volumetric_Scatter_March" );
    _resolve               = allocateTarget( "Volumetric_Scatter_History" );
    _views.front()._target = allocateTarget( "Volumetric_Scatter_History" );

    ModuleDefines marchDefines{ { "DISABLE_SHADOW_MAPPING_POINT" } };
    if (!context.context().config().rendering.shadowMapping.spot.enabled)
    {
        // No spot texture is allocated or bound in this configuration.
        marchDefines.emplace_back("DISABLE_SHADOW_MAPPING_SPOT");
    }
    _marchShader = CreateVariant("VolumetricScatterMarch", "March", marchDefines, taskCounter);
    _temporalShader = CreateVariant("VolumetricScatterTemporal", "Temporal", {}, taskCounter);
    _compositeShader = CreateVariant("VolumetricScatterComposite", "Composite", {}, taskCounter);

    PipelineDescriptor pipelineDescriptor{};
    pipelineDescriptor._stateBlock = _context.get2DStateBlock();
    pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;

    pipelineDescriptor._shaderProgramHandle = _marchShader;
    _marchPipeline = _context.newPipeline(pipelineDescriptor);

    pipelineDescriptor._shaderProgramHandle = _temporalShader;
    _temporalPipeline = _context.newPipeline(pipelineDescriptor);

    pipelineDescriptor._shaderProgramHandle = _compositeShader;
    _compositePipeline = _context.newPipeline(pipelineDescriptor);

    parametersChanged();
    refreshDebugView();
}

VolumetricScatterPreRenderOperator::~VolumetricScatterPreRenderOperator()
{
    if (_marchDebugView != nullptr)
    {
        _context.removeDebugView(_marchDebugView.get());
    }

    DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT( _march ) );
    DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT( _resolve ) );
    for ( ViewState& view : _views )
    {
        DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT( view._target ) );
    }

    DestroyResource(_marchShader);
    DestroyResource(_temporalShader);
    DestroyResource(_compositeShader);
}

bool VolumetricScatterPreRenderOperator::ready() const noexcept
{
    return IsLoaded(_marchShader) && IsLoaded(_temporalShader) && IsLoaded(_compositeShader) && PreRenderOperator::ready();
}

void VolumetricScatterPreRenderOperator::parametersChanged()
{
    const U8 previousScale = _settings.resolutionScale;
    _settings = VolumetricScattering::Sanitise(_context.context().config().rendering.postFX.volumetricScattering);
    if (previousScale != _settings.resolutionScale)
    {
        resizeTargets();
    }
    if (!_settings.temporal)
    {
        resetHistory();
    }
}

void VolumetricScatterPreRenderOperator::reshape(const U16 width, const U16 height)
{
    PreRenderOperator::reshape(width, height);
    _fullResolution.set(width, height);
    // Not in resizeTargets: the editor can call that after a view is recorded, while queued commands still use its target
    for ( size_t i = 1u; i < _views.size(); ++i )
    {
        DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT( _views[i]._target ) );
    }
    resizeTargets();
}

void VolumetricScatterPreRenderOperator::onToggle(const bool state)
{
    PreRenderOperator::onToggle(state);
    resetHistory();
}

void VolumetricScatterPreRenderOperator::onCameraCut(const PlayerIndex idx)
{
    _views[idx]._history.reset();
}

void VolumetricScatterPreRenderOperator::resetHistory() noexcept
{
    for ( ViewState& view : _views )
    {
        view._history.reset();
    }
}

RenderTargetHandle VolumetricScatterPreRenderOperator::allocateTarget( const char* name )
{
    TextureDescriptor scatterDescriptor{};
    scatterDescriptor._dataType        = GFXDataFormat::FLOAT_16;
    scatterDescriptor._baseFormat      = GFXImageFormat::RGBA;
    scatterDescriptor._packing         = GFXImagePacking::UNNORMALIZED;
    scatterDescriptor._mipMappingState = MipMappingState::OFF;

    RenderTargetDescriptor desc{};
    desc._attachments =
    {
        InternalRTAttachmentDescriptor{ scatterDescriptor, _nearestSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
    };
    desc._name        = name;
    desc._resolution  = VolumetricScattering::ScatterResolution( _fullResolution, _settings.resolutionScale );
    desc._msaaSamples = 0u;
    return _context.renderTargetPool().allocateRT( desc );
}

void VolumetricScatterPreRenderOperator::resizeTargets()
{
    const vec2<U16> resolution = VolumetricScattering::ScatterResolution(_fullResolution, _settings.resolutionScale);
    _march._rt->resize(resolution.width, resolution.height);
    _resolve._rt->resize( resolution.width, resolution.height );
    for ( ViewState& view : _views )
    {
        if ( view._target._rt != nullptr )
        {
            view._target._rt->resize( resolution.width, resolution.height );
        }
    }
    resetHistory();
    refreshDebugView();
}

void VolumetricScatterPreRenderOperator::refreshDebugView()
{
    // Resizing recreates the attachment textures, so swap in a new view rather than editing one the grid may be drawing.
    bool wasEnabled = false;
    if (_marchDebugView != nullptr)
    {
        wasEnabled = _marchDebugView->_enabled.load(std::memory_order_relaxed);
        _context.removeDebugView(_marchDebugView.get());
    }

    const RTAttachment* marchAtt = _march._rt->getAttachment(RTAttachmentType::COLOUR);
    _marchDebugView = std::make_shared<DebugView>();
    _marchDebugView->_shader = _context.getRTPreviewShader(false);
    _marchDebugView->_texture = marchAtt->texture();
    _marchDebugView->_sampler = _nearestSampler;
    _marchDebugView->_name = "Volumetric Scatter (raw march)";
    _marchDebugView->_shaderData.set(_ID("channelCount"), PushConstantType::UINT, 3u);
    _marchDebugView->_shaderData.set(_ID("multiplier"), PushConstantType::FLOAT, 4.f);
    _marchDebugView->_shaderData.set(_ID("skipLinearisation"), PushConstantType::UINT, 1u);
    _marchDebugView->_enabled = wasEnabled;
    _context.addDebugView(_marchDebugView);
}

float2 VolumetricScatterPreRenderOperator::sceneFog() const
{
    PlatformContext& platformContext = _context.context();
    const auto&      projectManager  = platformContext.kernel().projectManager();
    if ( !platformContext.config().rendering.enableFog ||
         projectManager == nullptr ||
         projectManager->activeProject() == nullptr )
    {
        return VECTOR2_ZERO;
    }

    const Scene* scene = projectManager->activeProject()->getActiveScene();
    if ( scene == nullptr )
    {
        return VECTOR2_ZERO;
    }

    const FogDetails fog = scene->state()->renderState().fogDetails();
    return { fog._colourAndDensity.a, fog._colourSunScatter.a };
}

bool VolumetricScatterPreRenderOperator::execute(const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut)
{
    const auto& shadowConfig = _context.context().config().rendering.shadowMapping;
    // Without a shadow pass this frame the shadow block is stale, and without scene fog there is nothing to march through.
    VolumetricScattering::Counters& counters = VolumetricScattering::GetCounters();
    const float2 fog = sceneFog();
    ViewState& view = _views[idx];
    if ( !shadowConfig.enabled ||
         !LightPool::HasVolumetricScatterCandidate() ||
         !VolumetricScattering::FogIsMedium( fog ) )
    {
        view._history.reset();
        counters.skippedFrames.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    // Frames where the batch skipped this operator (e.g. the WORLD_AO debug view) leave the history stale.
    const U64 frame = GFXDevice::FrameCount();
    const bool isHistoryValid = view._history.begin( frame );

    RTAttachment* screenAtt = input._rt->getAttachment(RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO);
    RTAttachment* depthAtt = _parent.screenRT()._rt->getAttachment(RTAttachmentType::DEPTH);

    // A copy: the swap below hands the target to the view before the composite reads it
    const RenderTargetHandle resolved = _settings.temporal ? _resolve : _march;

    const vec2<U16> marchResolution = _march._rt->getResolution();
    counters.marchedFrames.fetch_add(1u, std::memory_order_relaxed);
    counters.marchWidth.store(marchResolution.width, std::memory_order_relaxed);
    counters.marchHeight.store(marchResolution.height, std::memory_order_relaxed);
    if (_settings.temporal && !isHistoryValid)
    {
        counters.historyResets.fetch_add(1u, std::memory_order_relaxed);
    }

    { // March
        ShadowMap::bindShadowMaps(idx, bufferInOut);

        GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
        renderPassCmd->_target = _march._targetID;
        renderPassCmd->_descriptor = _screenOnlyDraw;
        renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)]._enabled = false;
        renderPassCmd->_name = "DO_VOLUMETRIC_SCATTER_MARCH";

        GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _marchPipeline;
        auto constantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut);
        _viewUniforms.record(frame, {}, [this, frame, &cameraSnapshot, &fog, constantsCmd](UniformData& uniforms)
        {
            uniforms.set(_ID("invProjectionMatrix"), PushConstantType::MAT4, cameraSnapshot._invProjectionMatrix);
            uniforms.set(_ID("invViewMatrix"), PushConstantType::MAT4, cameraSnapshot._invViewMatrix);
            uniforms.set(_ID("mediumParams"), PushConstantType::VEC4, float4(fog.x, _settings.anisotropy, _settings.maxDistance, _settings.intensity));
            uniforms.set(_ID("marchParams"), PushConstantType::VEC4, float4(to_F32(_settings.sampleCount), to_F32(frame % NOISE_FRAME_PERIOD), fog.y, 0.f));
            constantsCmd->_uniformData = &uniforms;
        });

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler);
        }

        GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
    }

    if (_settings.temporal)
    {
        if ( view._target._rt == nullptr )
        {
            view._target = allocateTarget( "Volumetric_Scatter_History" );
        }

        const GFXShaderData::PrevFrameData& prevFrameData = _context.previousFrameData(idx);

        RTAttachment* marchAtt = _march._rt->getAttachment(RTAttachmentType::COLOUR);
        // Unused without valid history, and the history target may never have been written yet.
        RTAttachment* historyAtt = isHistoryValid ? view._target._rt->getAttachment(RTAttachmentType::COLOUR) : marchAtt;

        GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
        renderPassCmd->_target = resolved._targetID;
        renderPassCmd->_descriptor = _screenOnlyDraw;
        renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)]._enabled = false;
        renderPassCmd->_name = "DO_VOLUMETRIC_SCATTER_TEMPORAL";

        GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _temporalPipeline;
        auto constantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut);
        _viewUniforms.record(frame, {}, [isHistoryValid, &cameraSnapshot, &prevFrameData, constantsCmd](UniformData& uniforms)
        {
            uniforms.set(_ID("invProjectionMatrix"), PushConstantType::MAT4, cameraSnapshot._invProjectionMatrix);
            uniforms.set(_ID("invViewMatrix"), PushConstantType::MAT4, cameraSnapshot._invViewMatrix);
            uniforms.set(_ID("previousViewMatrix"), PushConstantType::MAT4, prevFrameData._previousViewMatrix);
            uniforms.set(_ID("previousViewProjectionMatrix"), PushConstantType::MAT4, prevFrameData._previousViewProjectionMatrix);
            uniforms.set(_ID("historyWeight"), PushConstantType::FLOAT, isHistoryValid ? TEMPORAL_HISTORY_WEIGHT : 0.f);
            constantsCmd->_uniformData = &uniforms;
        });

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, marchAtt->texture(), _nearestSampler);
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, historyAtt->texture(), _linearSampler);
        }

        GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);

        std::swap( _resolve, view._target );
        view._history.markResolved();
    }

    { // Composite
        RTAttachment* scatterAtt = resolved._rt->getAttachment(RTAttachmentType::COLOUR);

        GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
        renderPassCmd->_target = output._targetID;
        renderPassCmd->_descriptor = _screenOnlyDraw;
        renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)] = DEFAULT_CLEAR_ENTRY;
        renderPassCmd->_name = "DO_VOLUMETRIC_SCATTER_COMPOSITE";

        GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _compositePipeline;
        auto constantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut);
        _viewUniforms.record(frame, {}, [&cameraSnapshot, constantsCmd](UniformData& uniforms)
        {
            uniforms.set(_ID("invProjectionMatrix"), PushConstantType::MAT4, cameraSnapshot._invProjectionMatrix);
            constantsCmd->_uniformData = &uniforms;
        });

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, screenAtt->texture(), screenAtt->_descriptor._sampler);
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, scatterAtt->texture(), _nearestSampler);
        }
        {
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_2, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler);
        }

        GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
    }

    return true;
}

} //namespace Divide
