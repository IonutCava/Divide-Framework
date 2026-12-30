// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/HeatHazePreRenderOperator.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Rendering/PostFX/Headers/PreRenderBatch.h"
#include "Scenes/Headers/Scene.h"

namespace Divide {

HeatHazePreRenderOperator::HeatHazePreRenderOperator(GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter)
    : PreRenderOperator(context, parent, FilterType::FILTER_HEAT_HAZE, taskCounter)
{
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

    ShaderModuleDescriptor fragModule{ ShaderType::FRAGMENT, "heatHaze.glsl" };
    fragModule._defines.emplace_back(Util::StringFormat("VOLUMES_VEC4_COUNT {}", Config::HeatHaze::MAX_VISIBLE_VOLUMES * HeatHaze::VOLUME_VEC4_COUNT));

    ShaderProgramDescriptor shaderDescriptor{};
    shaderDescriptor._modules.push_back(ShaderModuleDescriptor{ ShaderType::VERTEX, "baseVertexShaders.glsl", "FullScreenQuad" });
    shaderDescriptor._modules.push_back(fragModule);

    ResourceDescriptor<ShaderProgram> descriptor("HeatHaze", shaderDescriptor);
    descriptor.waitForReady(false);
    _shader = CreateResource(descriptor, taskCounter);

    PipelineDescriptor pipelineDescriptor{};
    pipelineDescriptor._stateBlock = _context.get2DStateBlock();
    pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
    pipelineDescriptor._shaderProgramHandle = _shader;
    _pipeline = _context.newPipeline(pipelineDescriptor);
}

HeatHazePreRenderOperator::~HeatHazePreRenderOperator()
{
    DestroyResource(_shader);
}

bool HeatHazePreRenderOperator::ready() const noexcept
{
    return ResourceCache::Inspect(_shader)._state == ResourceState::RES_LOADED && PreRenderOperator::ready();
}

const Scene* HeatHazePreRenderOperator::activeScene() const
{
    const auto& projectManager = _context.context().kernel().projectManager();
    return projectManager != nullptr && projectManager->activeProject() != nullptr ? projectManager->activeProject()->getActiveScene()
                                                                                   : nullptr;
}

bool HeatHazePreRenderOperator::execute([[maybe_unused]] const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, const RenderTargetHandle& input, const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut)
{
    HeatHaze::Counters& counters = HeatHaze::GetCounters();

    HeatHaze::VisibleVolumes volumes{};
    const Scene* scene = activeScene();
    const size_t volumeCount = scene == nullptr || _context.materialDebugFlag() != MaterialDebugFlag::COUNT
                                   ? 0u
                                   : HeatHaze::CollectVisible(scene->heatHazeVolumes(), cameraSnapshot, input._rt->getHeight(), volumes);
    if (volumeCount == 0u)
    {
        counters.skippedFrames.fetch_add(1u, std::memory_order_relaxed);
        return false;
    }

    counters.drawnFrames.fetch_add(1u, std::memory_order_relaxed);
    if (counters.peakVolumes.load(std::memory_order_relaxed) < to_U32(volumeCount))
    {
        counters.peakVolumes.store(to_U32(volumeCount), std::memory_order_relaxed);
    }

    if (!_parent.hasLinearDepth())
    {
        _parent.lineariseDepth(cameraSnapshot, bufferInOut); // The output may be the screen target, whose own depth can't be read
    }

    RTAttachment* screenAtt = input._rt->getAttachment(RTAttachmentType::COLOUR, GFXDevice::ScreenTargets::ALBEDO);
    RTAttachment* linearDepthAtt = _parent.getLinearDepthRT()._rt->getAttachment(RTAttachmentType::COLOUR);

    GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>(bufferInOut);
    renderPassCmd->_target = output._targetID;
    renderPassCmd->_descriptor = _screenOnlyDraw;
    renderPassCmd->_clearDescriptor[to_base(RTColourAttachmentSlot::SLOT_0)] = DEFAULT_CLEAR_ENTRY;
    renderPassCmd->_name = "DO_HEAT_HAZE_PASS";

    GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _pipeline;
    auto constantsCmd = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut);
    _viewUniforms.record(GFXDevice::FrameCount(), {}, [&cameraSnapshot, &volumes, volumeCount, constantsCmd](UniformData& uniforms)
    {
        const mat4<F32>& projection = cameraSnapshot._projectionMatrix;
        uniforms.set(_ID("invProjectionMatrix"), PushConstantType::MAT4, cameraSnapshot._invProjectionMatrix);
        uniforms.set(_ID("invViewMatrix"), PushConstantType::MAT4, cameraSnapshot._invViewMatrix);
        uniforms.set(_ID("volumes"), PushConstantType::VEC4, reinterpret_cast<const float4*>(volumes.data()), volumes.size() * HeatHaze::VOLUME_VEC4_COUNT);
        uniforms.set(_ID("viewParams"), PushConstantType::VEC4, float4(to_F32(volumeCount), std::abs(projection.m[0][0]), std::abs(projection.m[1][1]), 0.f));
        constantsCmd->_uniformData = &uniforms;
    });

    auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
    {
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT);
        Set(binding._data, screenAtt->texture(), _linearSampler);
    }
    {
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT);
        Set(binding._data, linearDepthAtt->texture(), _nearestSampler);
    }

    GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();
    GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);

    return true;
}

} //namespace Divide
