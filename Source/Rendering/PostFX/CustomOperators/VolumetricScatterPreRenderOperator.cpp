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

    [[nodiscard]] bool IsLoaded(const Handle<ShaderProgram> shader)
    {
        return shader != INVALID_HANDLE<ShaderProgram> && Get(shader)->getState() == ResourceState::RES_LOADED;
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

    {
        TextureDescriptor scatterDescriptor{};
        scatterDescriptor._dataType = GFXDataFormat::FLOAT_16;
        scatterDescriptor._baseFormat = GFXImageFormat::RGBA;
        scatterDescriptor._packing = GFXImagePacking::UNNORMALIZED;
        scatterDescriptor._mipMappingState = MipMappingState::OFF;

        RenderTargetDescriptor desc{};
        desc._attachments =
        {
            InternalRTAttachmentDescriptor{ scatterDescriptor, _nearestSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
        };
        desc._resolution = VolumetricScattering::ScatterResolution(_fullResolution, _settings.resolutionScale);
        desc._msaaSamples = 0u;

        desc._name = "Volumetric_Scatter_March";
        _march = _context.renderTargetPool().allocateRT(desc);
        desc._name = "Volumetric_Scatter_History_0";
        _history[0] = _context.renderTargetPool().allocateRT(desc);
        desc._name = "Volumetric_Scatter_History_1";
        _history[1] = _context.renderTargetPool().allocateRT(desc);
    }

    _marchShader = CreateVariant("VolumetricScatterMarch", "March", { ModuleDefine{ "DISABLE_SHADOW_MAPPING_SPOT" }, ModuleDefine{ "DISABLE_SHADOW_MAPPING_POINT" } }, taskCounter);
    _temporalShader = CreateVariant("VolumetricScatterTemporal", "Temporal", {}, taskCounter);
    _compositeShader = CreateVariant("VolumetricScatterComposite", "Composite", {}, taskCounter);

    WAIT_FOR_CONDITION(ready());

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

    if (!_context.renderTargetPool().deallocateRT(_march) ||
        !_context.renderTargetPool().deallocateRT(_history[0]) ||
        !_context.renderTargetPool().deallocateRT(_history[1]))
    {
        DIVIDE_UNEXPECTED_CALL();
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
        _historyValid = false;
    }
}

void VolumetricScatterPreRenderOperator::reshape(const U16 width, const U16 height)
{
    PreRenderOperator::reshape(width, height);
    _fullResolution.set(width, height);
    resizeTargets();
}

void VolumetricScatterPreRenderOperator::onToggle(const bool state)
{
    PreRenderOperator::onToggle(state);
    _historyValid = false;
}

void VolumetricScatterPreRenderOperator::resizeTargets()
{
    const vec2<U16> resolution = VolumetricScattering::ScatterResolution(_fullResolution, _settings.resolutionScale);
    _march._rt->resize(resolution.width, resolution.height);
    _history[0]._rt->resize(resolution.width, resolution.height);
    _history[1]._rt->resize(resolution.width, resolution.height);
    _historyValid = false;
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

float2 VolumetricScatterPreRenderOperator::sceneFogParameters() const
{
    PlatformContext& platformContext = _context.context();
    if (!_settings.useSceneFog || !platformContext.config().rendering.enableFog)
    {
        return VECTOR2_ZERO;
    }

    const auto& projectManager = platformContext.kernel().projectManager();
    if (projectManager == nullptr || projectManager->activeProject() == nullptr)
    {
        return VECTOR2_ZERO;
    }

    Scene* scene = projectManager->activeProject()->getActiveScene();
    if (scene == nullptr)
    {
        return VECTOR2_ZERO;
    }

    const FogDetails fog = scene->state()->renderState().fogDetails();
    return { fog._colourAndDensity.a, fog._colourSunScatter.a };
}

bool VolumetricScatterPreRenderOperator::execute(const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut)
{
    const auto& shadowConfig = _context.context().config().rendering.shadowMapping;
    // Without a shadow pass this frame the shadow block is stale, and there is nothing to march through.
    VolumetricScattering::Counters& counters = VolumetricScattering::GetCounters();
    const U8 lightCount = LightPool::VolumetricScatterLightCount();
    counters.lightCount.store(lightCount, std::memory_order_relaxed);
    if (!shadowConfig.enabled || !shadowConfig.csm.enabled || lightCount == 0u)
    {
        _historyValid = false;
        counters.skippedFrames.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    if (idx != _historyPlayer)
    {
        _historyPlayer = idx;
        _historyValid = false;
    }

    // Frames where the batch skipped this operator (e.g. the WORLD_AO debug view) leave the history stale.
    const U64 frame = GFXDevice::FrameCount();
    if (frame != _lastExecutedFrame + 1u)
    {
        _historyValid = false;
    }
    _lastExecutedFrame = frame;

    RTAttachment* screenAtt = input._rt->getAttachment(RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO);
    RTAttachment* depthAtt = _parent.screenRT()._rt->getAttachment(RTAttachmentType::DEPTH);

    const U8 writeIndex = _historyIndex;
    const U8 readIndex = (_historyIndex + 1u) % 2u;
    const RenderTargetHandle& resolved = _settings.temporal ? _history[writeIndex] : _march;

    const vec2<U16> marchResolution = _march._rt->getResolution();
    counters.marchedFrames.fetch_add(1u, std::memory_order_relaxed);
    counters.marchWidth.store(marchResolution.width, std::memory_order_relaxed);
    counters.marchHeight.store(marchResolution.height, std::memory_order_relaxed);
    if (_settings.temporal && !_historyValid)
    {
        counters.historyResets.fetch_add(1u, std::memory_order_relaxed);
    }

    { // March
        ShadowMap::bindShadowMaps(bufferInOut);

        const float2 fog = sceneFogParameters();
        // Scene fog mode never falls back to the standalone density: no scene fog means no medium.
        const F32 standaloneDensity = _settings.useSceneFog ? 0.f : _settings.density;
        _marchUniforms.set(_ID("invProjectionMatrix"), PushConstantType::MAT4, cameraSnapshot._invProjectionMatrix);
        _marchUniforms.set(_ID("invViewMatrix"), PushConstantType::MAT4, cameraSnapshot._invViewMatrix);
        _marchUniforms.set(_ID("mediumParams"), PushConstantType::VEC4, float4(standaloneDensity, _settings.anisotropy, _settings.maxDistance, _settings.intensity));
        _marchUniforms.set(_ID("marchParams"), PushConstantType::VEC4, float4(to_F32(_settings.sampleCount), to_F32(GFXDevice::FrameCount() % NOISE_FRAME_PERIOD), fog.x, fog.y));

        GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
        renderPassCmd->_target = _march._targetID;
        renderPassCmd->_descriptor = _screenOnlyDraw;
        renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)]._enabled = false;
        renderPassCmd->_name = "DO_VOLUMETRIC_SCATTER_MARCH";

        GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _marchPipeline;
        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut)->_uniformData = &_marchUniforms;

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        cmd->_usage = DescriptorSetUsage::PER_DRAW;
        {
            DescriptorSetBinding& binding = AddBinding(cmd->_set, 0u, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler);
        }

        GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
    }

    if (_settings.temporal)
    {
        const GFXShaderData::PrevFrameData& prevFrameData = _context.previousFrameData(idx);
        _temporalUniforms.set(_ID("invProjectionMatrix"), PushConstantType::MAT4, cameraSnapshot._invProjectionMatrix);
        _temporalUniforms.set(_ID("invViewMatrix"), PushConstantType::MAT4, cameraSnapshot._invViewMatrix);
        _temporalUniforms.set(_ID("previousViewMatrix"), PushConstantType::MAT4, prevFrameData._previousViewMatrix);
        _temporalUniforms.set(_ID("previousViewProjectionMatrix"), PushConstantType::MAT4, prevFrameData._previousViewProjectionMatrix);
        _temporalUniforms.set(_ID("historyWeight"), PushConstantType::FLOAT, _historyValid ? TEMPORAL_HISTORY_WEIGHT : 0.f);

        RTAttachment* marchAtt = _march._rt->getAttachment(RTAttachmentType::COLOUR);
        // Unused without valid history, and the history target may never have been written yet.
        RTAttachment* historyAtt = _historyValid ? _history[readIndex]._rt->getAttachment(RTAttachmentType::COLOUR) : marchAtt;

        GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
        renderPassCmd->_target = _history[writeIndex]._targetID;
        renderPassCmd->_descriptor = _screenOnlyDraw;
        renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)]._enabled = false;
        renderPassCmd->_name = "DO_VOLUMETRIC_SCATTER_TEMPORAL";

        GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _temporalPipeline;
        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut)->_uniformData = &_temporalUniforms;

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        cmd->_usage = DescriptorSetUsage::PER_DRAW;
        {
            DescriptorSetBinding& binding = AddBinding(cmd->_set, 0u, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, marchAtt->texture(), _nearestSampler);
        }
        {
            DescriptorSetBinding& binding = AddBinding(cmd->_set, 1u, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, historyAtt->texture(), _linearSampler);
        }

        GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);

        _historyIndex = readIndex;
        _historyValid = true;
    }

    { // Composite
        _compositeUniforms.set(_ID("invProjectionMatrix"), PushConstantType::MAT4, cameraSnapshot._invProjectionMatrix);

        RTAttachment* scatterAtt = resolved._rt->getAttachment(RTAttachmentType::COLOUR);

        GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
        renderPassCmd->_target = output._targetID;
        renderPassCmd->_descriptor = _screenOnlyDraw;
        renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)] = DEFAULT_CLEAR_ENTRY;
        renderPassCmd->_name = "DO_VOLUMETRIC_SCATTER_COMPOSITE";

        GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _compositePipeline;
        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut)->_uniformData = &_compositeUniforms;

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        cmd->_usage = DescriptorSetUsage::PER_DRAW;
        {
            DescriptorSetBinding& binding = AddBinding(cmd->_set, 0u, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, screenAtt->texture(), screenAtt->_descriptor._sampler);
        }
        {
            DescriptorSetBinding& binding = AddBinding(cmd->_set, 1u, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, scatterAtt->texture(), _nearestSampler);
        }
        {
            DescriptorSetBinding& binding = AddBinding(cmd->_set, 2u, ShaderStageVisibility::FRAGMENT);
            Set(binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler);
        }

        GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);
    }

    return true;
}

} //namespace Divide
