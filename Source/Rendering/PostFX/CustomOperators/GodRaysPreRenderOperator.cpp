// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/GodRaysPreRenderOperator.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/PostFX/Headers/PreRenderBatch.h"
#include "Scenes/Headers/Scene.h"

namespace Divide {

namespace GodRays
{
    bool ProjectLightToScreen( const float3& worldDirection,
                               const mat4<F32>& viewMatrix,
                               const mat4<F32>& projectionMatrix,
                               float2& uvOut ) noexcept
    {
        const float4 viewDir = viewMatrix * float4( -worldDirection, 0.f );
        // Camera looks down -Z; skip lights behind the camera.
        if ( viewDir.z >= -EPSILON_F32 )
        {
            return false;
        }

        const float4 clip = projectionMatrix * viewDir;
        if ( std::abs( clip.w ) <= EPSILON_F32 )
        {
            return false;
        }

        const float2 ndc = clip.xy / clip.w;
        uvOut = ndc * 0.5f + float2( 0.5f );
        // Allow a little overscan so shafts still fade in near the screen edge.
        return uvOut.x > -0.25f && uvOut.x < 1.25f &&
               uvOut.y > -0.25f && uvOut.y < 1.25f;
    }

    F32 SunHaloScreenRadius( const F32 sunDiskSize, const F32 projectionScaleY ) noexcept
    {
        constexpr F32 maxHaloAngle = M_PI_f / 3.f;
        const F32 haloAngle = std::min( SUN_HALO_SCALE * SUN_ANGULAR_DIAMETER_RAD * std::max( sunDiskSize, 0.f ), maxHaloAngle );
        // NDC spans 2 units per screen height, UV spans 1.
        return 0.5f * projectionScaleY * std::tan( haloAngle );
    }
}

GodRaysPreRenderOperator::GodRaysPreRenderOperator( GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter )
    : PreRenderOperator( context, parent, FilterType::FILTER_GOD_RAYS, taskCounter )
{
    ShaderModuleDescriptor vertModule = {};
    vertModule._moduleType = ShaderType::VERTEX;
    vertModule._sourceFile = "baseVertexShaders.glsl";
    vertModule._variant = "FullScreenQuad";

    {
        ShaderModuleDescriptor fragModule = {};
        fragModule._moduleType = ShaderType::FRAGMENT;
        fragModule._sourceFile = "godRays.glsl";
        fragModule._variant = "Occlusion";
        fragModule._defines.emplace_back( "dvd_lightColour PushData0[0].xyzw" );
        fragModule._defines.emplace_back( "dvd_lightScreenPos PushData0[1].xy" );
        fragModule._defines.emplace_back( "dvd_aspectRatio PushData0[1].z" );
        fragModule._defines.emplace_back( "dvd_haloRadius PushData0[1].w" );

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back( vertModule );
        shaderDescriptor._modules.push_back( fragModule );

        ResourceDescriptor<ShaderProgram> occlusion( "GodRays.Occlusion", shaderDescriptor );
        occlusion.waitForReady( false );
        _occlusionShader = CreateResource( occlusion, taskCounter );

        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._stateBlock = _context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = _occlusionShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        _occlusionPipeline = _context.newPipeline( pipelineDescriptor );
    }
    {
        ShaderModuleDescriptor fragModule = {};
        fragModule._moduleType = ShaderType::FRAGMENT;
        fragModule._sourceFile = "godRays.glsl";
        fragModule._variant = "RadialBlur";
        fragModule._defines.emplace_back( "dvd_lightScreenPos PushData0[0].xy" );
        fragModule._defines.emplace_back( "dvd_density PushData0[0].z" );
        fragModule._defines.emplace_back( "dvd_decay PushData0[0].w" );
        fragModule._defines.emplace_back( "dvd_weight PushData0[1].x" );
        fragModule._defines.emplace_back( "dvd_exposure PushData0[1].y" );
        fragModule._defines.emplace_back( "dvd_sampleCount uint(PushData0[1].z)" );

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back( vertModule );
        shaderDescriptor._modules.push_back( fragModule );

        ResourceDescriptor<ShaderProgram> blur( "GodRays.RadialBlur", shaderDescriptor );
        blur.waitForReady( false );
        _radialBlurShader = CreateResource( blur, taskCounter );

        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._stateBlock = _context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = _radialBlurShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;

        BlendingSettings& blend = pipelineDescriptor._blendStates._settings[to_U8( RTColourAttachmentSlot::SLOT_0 )];
        blend.enabled( true );
        blend.blendSrc( BlendProperty::ONE );
        blend.blendDest( BlendProperty::ONE );
        blend.blendOp( BlendOperation::ADD );

        _radialBlurPipeline = _context.newPipeline( pipelineDescriptor );
    }

    {
        SamplerDescriptor sampler{};
        sampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        sampler._minFilter = TextureFilter::LINEAR;
        sampler._magFilter = TextureFilter::LINEAR;
        sampler._mipSampling = TextureMipSampling::NONE;

        TextureDescriptor descriptor{};
        descriptor._dataType = GFXDataFormat::FLOAT_16;
        descriptor._packing = GFXImagePacking::RGB_111110F;
        descriptor._baseFormat = GFXImageFormat::RGB;
        descriptor._mipMappingState = MipMappingState::OFF;

        RenderTargetDescriptor rtDesc{};
        rtDesc._attachments = {
            InternalRTAttachmentDescriptor{ descriptor, sampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
        };
        rtDesc._name = "GodRays Occlusion";
        rtDesc._resolution = _parent.screenRT()._rt->getResolution() * 0.5f;
        rtDesc._msaaSamples = 0u;
        _occlusionRT = _context.renderTargetPool().allocateRT( rtDesc );
    }

    const auto& cfg = _context.context().config().rendering.postFX.godRays;
    _density = cfg.density;
    _decay = cfg.decay;
    _weight = cfg.weight;
    _exposure = cfg.exposure;
    _sampleCount = cfg.sampleCount;
}

GodRaysPreRenderOperator::~GodRaysPreRenderOperator()
{
    DestroyResource( _occlusionShader );
    DestroyResource( _radialBlurShader );
    if ( _occlusionRT._targetID != INVALID_RENDER_TARGET_ID )
    {
        DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT( _occlusionRT ) );
    }
}

bool GodRaysPreRenderOperator::ready() const noexcept
{
    if ( _occlusionPipeline != nullptr && _radialBlurPipeline != nullptr )
    {
        return PreRenderOperator::ready();
    }

    return false;
}

void GodRaysPreRenderOperator::reshape( const U16 width, const U16 height )
{
    PreRenderOperator::reshape( width, height );
    if ( _occlusionRT._rt != nullptr )
    {
        _occlusionRT._rt->resize( width / 2u, height / 2u );
    }
}

void GodRaysPreRenderOperator::density( const F32 val )
{
    _density = val;
    _context.context().config().rendering.postFX.godRays.density = val;
    _context.context().config().changed( true );
}

void GodRaysPreRenderOperator::decay( const F32 val )
{
    _decay = val;
    _context.context().config().rendering.postFX.godRays.decay = val;
    _context.context().config().changed( true );
}

void GodRaysPreRenderOperator::weight( const F32 val )
{
    _weight = val;
    _context.context().config().rendering.postFX.godRays.weight = val;
    _context.context().config().changed( true );
}

void GodRaysPreRenderOperator::exposure( const F32 val )
{
    _exposure = val;
    _context.context().config().rendering.postFX.godRays.exposure = val;
    _context.context().config().changed( true );
}

void GodRaysPreRenderOperator::sampleCount( const U8 val )
{
    _sampleCount = std::max<U8>( 1u, val );
    _context.context().config().rendering.postFX.godRays.sampleCount = _sampleCount;
    _context.context().config().changed( true );
}

bool GodRaysPreRenderOperator::execute( [[maybe_unused]] const PlayerIndex idx,
                                        const CameraSnapshot& cameraSnapshot,
                                        [[maybe_unused]] const RenderTargetHandle& input,
                                        [[maybe_unused]] const RenderTargetHandle& output,
                                        GFX::CommandBuffer& bufferInOut )
{
    DIVIDE_ASSERT( _enabled );

    // Tonemap adds GOD_RAYS_RESULT whenever the filter is on, so clear it to black before any early-out.
    {
        GFX::BeginRenderPassCommand* clearCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
        clearCmd->_name = "DO_GOD_RAYS_CLEAR";
        clearCmd->_target = RenderTargetNames::GOD_RAYS_RESULT;
        clearCmd->_descriptor = _screenOnlyDraw;
        clearCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { VECTOR4_ZERO, true };
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
    }

    ProjectManager* mgr = _context.context().kernel().projectManager().get();
    if ( mgr == nullptr || mgr->activeProject() == nullptr || mgr->activeProject()->getActiveScene() == nullptr )
    {
        return false;
    }

    const Scene* activeScene = mgr->activeProject()->getActiveScene();

    struct Contributor
    {
        float3 colour{};
        float2 uv{};
    };

    fixed_vector<Contributor, Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS, true> contributors;
    activeScene->lightPool()->forEachLight( LightType::DIRECTIONAL, [&]( Light* light )
    {
        if ( light == nullptr || !light->enabled() )
        {
            return;
        }

        DirectionalLightComponent* dirLight = static_cast<DirectionalLightComponent*>( light );
        if ( !dirLight->enableGodRays() )
        {
            return;
        }

        const F32 intensity = dirLight->intensity() * activeScene->lightPool()->directionalVisibility( *dirLight );
        float2 uv{};
        if ( intensity <= EPSILON_F32 || !GodRays::ProjectLightToScreen( dirLight->directionCache(), cameraSnapshot._viewMatrix, cameraSnapshot._projectionMatrix, uv ) )
        {
            return;
        }

        const FColour3 diffuse = dirLight->getDiffuseColour();
        contributors.push_back( Contributor
        {
            .colour = float3( diffuse.r * intensity, diffuse.g * intensity, diffuse.b * intensity ),
            .uv = uv
        });
    });

    if ( contributors.empty() )
    {
        return false;
    }

    RTAttachment* depthAtt = _parent.screenRT()._rt->getAttachment( RTAttachmentType::DEPTH );
    const Handle<Texture> depthTex = depthAtt->texture();
    const auto& occlusionAtt = _occlusionRT._rt->getAttachment( RTAttachmentType::COLOUR );

    const F32 aspectRatio = to_F32( _parent.screenRT()._rt->getWidth() ) / std::max( to_F32( _parent.screenRT()._rt->getHeight() ), 1.f );
    const F32 haloRadius = GodRays::SunHaloScreenRadius( activeScene->getCurrentAtmosphere()._sunDiskSize, std::abs( cameraSnapshot._projectionMatrix.m[1][1] ) );

    GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "PostFX: God Rays";

    for ( const Contributor& contributor : contributors )
    {
        {
            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            renderPassCmd->_name = "DO_GOD_RAYS_OCCLUSION";
            renderPassCmd->_target = _occlusionRT._targetID;
            renderPassCmd->_descriptor = _screenOnlyDraw;
            renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { VECTOR4_ZERO, true };

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _occlusionPipeline;

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            cmd->_usage = DescriptorSetUsage::PER_DRAW;
            {
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 0u, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, depthTex, depthAtt->_descriptor._sampler );
            }

            PushConstantsStruct& pushData = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            pushData.data[0]._vec[0].set( contributor.colour.r, contributor.colour.g, contributor.colour.b, 1.f );
            pushData.data[0]._vec[1].set( contributor.uv.x, contributor.uv.y, aspectRatio, haloRadius );

            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        }
        {
            GFX::BeginRenderPassCommand* renderPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            renderPassCmd->_name = "DO_GOD_RAYS_BLUR";
            renderPassCmd->_target = RenderTargetNames::GOD_RAYS_RESULT;
            renderPassCmd->_descriptor = _screenOnlyDraw;
            renderPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )]._enabled = false;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _radialBlurPipeline;

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            cmd->_usage = DescriptorSetUsage::PER_DRAW;
            {
                DescriptorSetBinding& binding = AddBinding( cmd->_set, 0u, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, occlusionAtt->texture(), occlusionAtt->_descriptor._sampler );
            }

            PushConstantsStruct& pushData = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            pushData.data[0]._vec[0].set( contributor.uv.x, contributor.uv.y, _density, _decay );
            pushData.data[0]._vec[1].set( _weight, _exposure, to_F32( _sampleCount ), 0.f );

            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        }
    }

    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

    return false;
}

} //namespace Divide
