// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/SingleShadowMapGenerator.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Scenes/Headers/SceneState.h"
#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/Headers/LocalShadowGeometry.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

#include "ECS/Components/Headers/TransformComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Rendering/Lighting/Headers/Light.h"

namespace Divide {

namespace
{
    Configuration::Rendering::ShadowMapping g_shadowSettings;
};

SingleShadowMapGenerator::SingleShadowMapGenerator(GFXDevice& context)
    : ShadowMapGenerator(context, ShadowType::SINGLE)
{

    Console::printfn(LOCALE_STR("LIGHT_CREATE_SHADOW_FB"), "Single Shadow Map");

    g_shadowSettings = context.context().config().rendering.shadowMapping;
    {
        ShaderModuleDescriptor vertModule{ ShaderType::VERTEX,   "baseVertexShaders.glsl", "FullScreenQuad" };
        ShaderModuleDescriptor geomModule{ ShaderType::GEOMETRY, "blur.glsl",              "GaussBlur" };
        ShaderModuleDescriptor fragModule{ ShaderType::FRAGMENT, "blur.glsl",              "GaussBlur.Layered" };

        geomModule._defines.emplace_back( "verticalBlur uint(PushData0[1].x)" );
        geomModule._defines.emplace_back( "layerCount int(PushData0[1].y)" );
        geomModule._defines.emplace_back( "layerOffsetRead int(PushData0[1].z)" );
        geomModule._defines.emplace_back( "layerOffsetWrite int(PushData0[1].w)" );

        geomModule._defines.emplace_back( "layerOffsetWrite int(PushData0[1].w)" );

        fragModule._defines.emplace_back( "LAYERED" );
        fragModule._defines.emplace_back( "layer uint(PushData0[0].x)" );
        fragModule._defines.emplace_back( "size PushData0[0].yz" );
        fragModule._defines.emplace_back( "kernelSize int(PushData0[0].w)" );
        fragModule._defines.emplace_back( "verticalBlur uint(PushData0[1].x)" );

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back(vertModule);
        shaderDescriptor._modules.push_back(geomModule);
        shaderDescriptor._modules.push_back(fragModule);
        shaderDescriptor._globalDefines.emplace_back(Util::StringFormat("GS_MAX_INVOCATIONS {}", Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS));

        ResourceDescriptor<ShaderProgram> blurDepthMapShader(Util::StringFormat("GaussBlur_{}_invocations", Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS), shaderDescriptor );
        blurDepthMapShader.waitForReady(true);

        _blurDepthMapShader = CreateResource(blurDepthMapShader);
        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._stateBlock = _context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = _blurDepthMapShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::POINTS;

        _blurPipeline = _context.newPipeline( pipelineDescriptor );
    }

    _shaderConstants.data[0]._vec[1].y = 1.f;
    _shaderConstants.data[0]._vec[1].z = 0.f;
    _shaderConstants.data[0]._vec[1].w = 0.f;

    std::array<float2*, 12> blurSizeConstants = {
            &_shaderConstants.data[0]._vec[2].xy,
            &_shaderConstants.data[0]._vec[2].zw,
            &_shaderConstants.data[0]._vec[3].xy,
            &_shaderConstants.data[0]._vec[3].zw,
            &_shaderConstants.data[1]._vec[0].xy,
            &_shaderConstants.data[1]._vec[0].zw,
            &_shaderConstants.data[1]._vec[1].xy,
            &_shaderConstants.data[1]._vec[1].zw,
            &_shaderConstants.data[1]._vec[2].xy,
            &_shaderConstants.data[1]._vec[2].zw,
            &_shaderConstants.data[1]._vec[3].xy,
            &_shaderConstants.data[1]._vec[3].zw
    };

    blurSizeConstants[0]->set( 1.f / g_shadowSettings.spot.shadowMapResolution );
    for ( size_t i = 1u; i < blurSizeConstants.size(); ++i )
    {
        blurSizeConstants[i]->set((*blurSizeConstants[i - 1]) * 0.5f);
    }

    SamplerDescriptor sampler = {};
    sampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
    sampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
    sampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
    sampler._mipSampling = TextureMipSampling::NONE;
    sampler._anisotropyLevel = 0u;

    const RenderTarget* rt = ShadowMap::getShadowMap(_type)._rt;
    const auto& texDescriptor = Get(rt->getAttachment(RTAttachmentType::COLOUR)->texture())->descriptor();

    //Draw FBO
    {
        RenderTargetDescriptor desc = {};
        desc._resolution = rt->getResolution();

        TextureDescriptor colourDescriptor{};
        colourDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        colourDescriptor._dataType = texDescriptor._dataType;
        colourDescriptor._baseFormat = texDescriptor._baseFormat;
        colourDescriptor._layerCount = 1u;
        colourDescriptor._mipMappingState = MipMappingState::OFF;

        TextureDescriptor depthDescriptor{};
        depthDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        depthDescriptor._dataType = GFXDataFormat::UNSIGNED_INT;
        depthDescriptor._baseFormat = GFXImageFormat::RED;
        depthDescriptor._packing = GFXImagePacking::DEPTH;
        depthDescriptor._layerCount = 1u;
        depthDescriptor._mipMappingState = MipMappingState::OFF;

        desc._attachments = 
        {
            InternalRTAttachmentDescriptor{ colourDescriptor, sampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
            InternalRTAttachmentDescriptor{ depthDescriptor, sampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 }
        };

        desc._name = "Single_ShadowMap_Draw";
        desc._msaaSamples = g_shadowSettings.spot.MSAASamples;

        _drawBufferDepth = context.renderTargetPool().allocateRT(desc);
        _drawBufferDepth._rt->allowSkippedDraws( true );
    }

    //Blur FBO
    {
        TextureDescriptor blurMapDescriptor{};
        blurMapDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        blurMapDescriptor._dataType = texDescriptor._dataType;
        blurMapDescriptor._baseFormat = texDescriptor._baseFormat;
        blurMapDescriptor._layerCount = 1u;
        blurMapDescriptor._mipMappingState = MipMappingState::OFF;

        RenderTargetDescriptor desc = {};
        desc._attachments = 
        {
            InternalRTAttachmentDescriptor{ blurMapDescriptor, sampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
        };

        desc._name = "Single_Blur";
        desc._resolution = rt->getResolution();

        _blurBuffer = _context.renderTargetPool().allocateRT(desc);
        _blurBuffer._rt->allowSkippedDraws( true );
    }

    WAIT_FOR_CONDITION(_blurPipeline != nullptr);
}

SingleShadowMapGenerator::~SingleShadowMapGenerator()
{
    DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT(_blurBuffer) );
    DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT(_drawBufferDepth) );

    DestroyResource( _blurDepthMapShader );
}

void ConfigureSpotShadowCamera(Camera& camera, const float3& position, const quatf& orientation, const F32 farPlane)
{
    // Camera stores world-to-view rotation. Invert the light frame as a whole so the
    // filter's right axis follows the light smoothly through both vertical directions.
    camera.setEye(position);
    camera.setOrientation(orientation.getConjugate());
    camera.setProjection(1.f, 90.f, float2(0.01f, farPlane));
    camera.updateLookAt();
}

U32 SingleShadowMapGenerator::render( const Camera& playerCamera,
                                      Light& light,
                                      U16 lightIndex,
                                      ShadowRefreshFeedback& feedbackOut,
                                      GFX::CommandBuffer& bufferInOut,
                                      GFX::MemoryBarrierCommand& memCmdInOut,
                                      const ShadowRefreshPlan& refreshPlan )
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    const float3 lightPos = light.positionCache();
    const F32 farPlane = light.range() * 1.2f;

    auto& shadowCameras = ShadowMap::shadowCameras(ShadowType::SINGLE);
    Camera& camera = *shadowCameras[0];
    const TransformComponent& transform = *light.sgn()->get<TransformComponent>();
    ConfigureSpotShadowCamera(camera, lightPos, transform.getWorldOrientation(), farPlane);

    mat4<F32> lightVP = light.getShadowVPMatrix(0);
    mat4<F32>::Multiply(camera.projectionMatrix(), camera.viewMatrix(), lightVP);
    light.setShadowLightPos(0, lightPos);
    light.setShadowFloatValue(0, camera.snapshot()._zPlanes.max);
    light.setShadowVPMatrix(0, ShadowMap::BiasedViewProjection( lightVP ));

    RenderPassParams params = {};
    params._sourceNode = light.sgn();
    params._pendingShaderOut = &feedbackOut._hasPendingCasters;
    params._stagePass = { RenderStage::SHADOW, RenderPassType::COUNT, lightIndex, static_cast<RenderStagePass::VariantType>(ShadowType::SINGLE) };
    params._target = _drawBufferDepth._targetID;
    params._passName = "SingleShadowMap";
    params._maxLoD = -1;
    params._refreshLightData = false;
    params._useMSAA = _context.context().config().rendering.shadowMapping.spot.MSAASamples;
    params._clearDescriptorMainPass[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;
    params._clearDescriptorMainPass[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;
    params._targetDescriptorMainPass._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

    const U16 cacheIndex = light.getShadowArrayOffset();
    if ( !DIVIDE_ASSERT( cacheIndex < _staticLayers.size(), "Spot shadow cache index out of range" ) )
    {
        return 0u;
    }

    auto cmd = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>(bufferInOut);
    Util::StringFormatTo( cmd->_scopeName, "Single Shadow Pass Light: [ {} ]", lightIndex);
    cmd->_scopeId = lightIndex;

    StaticCacheLayer& cache = _staticLayers[cacheIndex];
    const auto& config = _context.context().config();
    RenderPassManager& rpm = *_context.context().kernel().renderPassManager();
    bool rebuilt = false;
    if (config.rendering.shadowMapping.spot.staticCaching)
    {
        const RenderTargetHandle& staticTarget = ShadowMap::getShadowMapCache(_type);
        const ShadowStaticCacheKey key = ShadowMap::StaticCacheKey(
            config, light, camera, playerCamera, *_drawBufferDepth._rt, 0u);
        rebuilt = cache._state.needsRefresh(key, ShadowLayerSelected(refreshPlan._staticMask, 0u));
        if (rebuilt)
        {
            cache._pendingKey = key;
            cache._rebuilt = true;
            cache._pendingCasters = false;
            cache._pendingOut = &feedbackOut._hasPendingCasters;
            RenderPassParams staticParams = params;
            staticParams._target = staticTarget._targetID;
            staticParams._passName = "SingleShadowMap_Static";
            staticParams._pendingShaderOut = &cache._pendingCasters;
            staticParams._drawMask = to_U8(1u << to_base(RenderPassParams::Flags::DRAW_STATIC_NODES));
            staticParams._targetDescriptorMainPass._autoResolveMSAA = false;
            staticParams._targetDescriptorMainPass._keepMSAADataAfterResolve = true;
            staticParams._targetDescriptorMainPass._writeLayers[0]._layer = {cacheIndex, 1u};
            staticParams._targetDescriptorMainPass._writeLayers[RT_DEPTH_ATTACHMENT_IDX]._layer = {cacheIndex, 1u};
            rpm.doCustomPass(shadowCameras[0], staticParams, bufferInOut, memCmdInOut);
        }
        ShadowMap::restoreStaticBase(staticTarget._targetID, _drawBufferDepth._targetID, cacheIndex, bufferInOut);
        params._drawMask = to_U8(1u << to_base(RenderPassParams::Flags::DRAW_DYNAMIC_NODES));
        params._clearDescriptorMainPass[RT_DEPTH_ATTACHMENT_IDX]._enabled = false;
        params._clearDescriptorMainPass[0]._enabled = false;
    }
    else
    {
        cache._state._valid = false;
    }
    rpm.doCustomPass(shadowCameras[0], params, bufferInOut, memCmdInOut);
    if (RenderSmokeTest::PerfModeRequested() && GFXDevice::FrameCount() % 64u == 0u)
    {
        Console::printfn("[SpotCacheMetrics] frame={} light={} layer={} rebuilt={} reused={} samples={}",
            GFXDevice::FrameCount(), light.getGUID(), cacheIndex, rebuilt,
            config.rendering.shadowMapping.spot.staticCaching && !rebuilt, _drawBufferDepth._rt->getSampleCount());
    }

    GFX::BlitRenderTargetCommand blitRenderTargetCommand = {};
    blitRenderTargetCommand._source = _drawBufferDepth._targetID;
    blitRenderTargetCommand._destination = ShadowMap::getShadowMap( _type )._targetID;
    blitRenderTargetCommand._params.emplace_back( ShadowMap::ScratchBlit( light.getShadowArrayOffset() ) );

    GFX::EnqueueCommand(bufferInOut, blitRenderTargetCommand);

    if ( g_shadowSettings.spot.enableBlurring )
    {
        blurTarget( light.getShadowArrayOffset(), bufferInOut );
    }

    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>(bufferInOut);
    return refreshPlan.updateMask();
}

void SingleShadowMapGenerator::blurTarget( const U16 layerOffset, GFX::CommandBuffer& bufferInOut )
{
    const RenderTargetHandle& handle = ShadowMap::getShadowMap( _type );
    const RenderTarget* shadowMapRT = handle._rt;
    const auto& shadowAtt = shadowMapRT->getAttachment( RTAttachmentType::COLOUR );

    // Now we can either blur our target or just skip to mipmap computation
    GFX::BeginRenderPassCommand beginRenderPassCmd{};
    beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::WHITE, true };
    beginRenderPassCmd._descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
    beginRenderPassCmd._descriptor._writeLayers[to_base( RTColourAttachmentSlot::SLOT_0 )]._layer._count = ALL_LAYERS;

    // Blur horizontally
    beginRenderPassCmd._target = _blurBuffer._targetID;
    beginRenderPassCmd._name = "DO_SM_BLUR_PASS_HORIZONTAL";
    GFX::EnqueueCommand(bufferInOut, beginRenderPassCmd);

    GFX::EnqueueCommand<GFX::BindPipelineCommand>(bufferInOut)->_pipeline = _blurPipeline;
    {
        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
        Set( binding._data, shadowAtt->texture(), shadowAtt->_descriptor._sampler );
    }

    _shaderConstants.data[0]._vec[1].x = 0.f;
    _shaderConstants.data[0]._vec[1].y = 1.f;
    _shaderConstants.data[0]._vec[1].z = to_F32( layerOffset );
    _shaderConstants.data[0]._vec[1].w = 0.f;

    GFX::EnqueueCommand<GFX::SendPushConstantsCommand>(bufferInOut)->_fastData = _shaderConstants;

    GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();

    GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);

    // Blur vertically
    beginRenderPassCmd._target = handle._targetID;
    beginRenderPassCmd._name = "DO_SM_BLUR_PASS_VERTICAL";
    beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::WHITE, false };
    GFX::EnqueueCommand(bufferInOut, beginRenderPassCmd);

    const auto& blurAtt = _blurBuffer._rt->getAttachment(RTAttachmentType::COLOUR);
    {
        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>(bufferInOut);
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
        Set( binding._data, blurAtt->texture(), blurAtt->_descriptor._sampler );
    }


    _shaderConstants.data[0]._vec[1].x = 1.f;
    _shaderConstants.data[0]._vec[1].y = 1.f;
    _shaderConstants.data[0]._vec[1].z = 0.f;
    _shaderConstants.data[0]._vec[1].w = to_F32( layerOffset );

    GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData = _shaderConstants;

    GFX::EnqueueCommand<GFX::DrawCommand>(bufferInOut)->_drawCommands.emplace_back();

    GFX::EnqueueCommand<GFX::EndRenderPassCommand>(bufferInOut);

}

void SingleShadowMapGenerator::finishRender()
{
    for (auto& cache : _staticLayers)
    {
        if (cache._rebuilt)
        {
            cache._state.complete(cache._pendingKey, cache._pendingCasters);
            *cache._pendingOut |= cache._pendingCasters;
            cache._pendingOut = nullptr;
            cache._rebuilt = false;
        }
    }
}

void SingleShadowMapGenerator::updateMSAASampleCount(const U8 sampleCount)
{
    if (_context.context().config().rendering.shadowMapping.spot.MSAASamples != sampleCount)
    {
        _context.context().config().rendering.shadowMapping.spot.MSAASamples = sampleCount;
        _drawBufferDepth._rt->updateSampleCount(sampleCount);
        ShadowMap::getShadowMapCache(_type)._rt->updateSampleCount(sampleCount);
        for (auto& cache : _staticLayers)
        {
            cache._state._valid = false;
        }
    }
}
};
