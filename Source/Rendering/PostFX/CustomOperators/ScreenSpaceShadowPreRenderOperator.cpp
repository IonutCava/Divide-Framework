// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/ScreenSpaceShadowPreRenderOperator.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/Commands.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/PostFX/Headers/PreRenderBatch.h"
#include "Rendering/PostFX/Headers/ScreenSpaceShadowSettings.h"
#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneState.h"

namespace Divide
{
    ScreenSpaceShadowPreRenderOperator::ScreenSpaceShadowPreRenderOperator( GFXDevice& context, PreRenderBatch& parent, std::atomic_uint& taskCounter )
        : PreRenderOperator( context, parent, FilterType::FILTER_SS_SHADOWS, taskCounter )
    {
        SamplerDescriptor nearestSampler{};
        nearestSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        nearestSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        nearestSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        nearestSampler._minFilter = TextureFilter::NEAREST;
        nearestSampler._magFilter = TextureFilter::NEAREST;
        nearestSampler._mipSampling = TextureMipSampling::NONE;
        nearestSampler._anisotropyLevel = 0u;

        TextureDescriptor marchTexture{};
        marchTexture._dataType = GFXDataFormat::UNSIGNED_BYTE;
        marchTexture._baseFormat = GFXImageFormat::RED;
        marchTexture._packing = GFXImagePacking::NORMALIZED;
        marchTexture._mipMappingState = MipMappingState::OFF;

        RenderTargetDescriptor marchDescriptor{};
        marchDescriptor._attachments =
        {
            InternalRTAttachmentDescriptor{ marchTexture, nearestSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
        };
        marchDescriptor._name = "Screen_Space_Shadow_March";
        marchDescriptor._resolution = parent.screenRT()._rt->getResolution();
        _marchTarget = _context.renderTargetPool().allocateRT( marchDescriptor );

        const auto loadShader = [&taskCounter]( const char* name, const ShaderModuleDescriptor& fragmentModule )
        {
            ShaderProgramDescriptor shaderDescriptor{};
            shaderDescriptor._modules.push_back( ShaderModuleDescriptor{ ShaderType::VERTEX, "baseVertexShaders.glsl", "FullScreenQuad" } );
            shaderDescriptor._modules.push_back( fragmentModule );

            ResourceDescriptor<ShaderProgram> shader( name, shaderDescriptor );
            shader.waitForReady( false );
            return CreateResource( shader, taskCounter );
        };
        ShaderModuleDescriptor marchModule{ ShaderType::FRAGMENT, "screenSpaceShadows.glsl", "March" };
        marchModule._defines.emplace_back( Util::StringFormat( "MIN_FACING_COSINE {:.3f}f", Config::Lighting::SCREEN_SPACE_SHADOW_MIN_FACING_COSINE ) );
        const ShaderModuleDescriptor filterModule{ ShaderType::FRAGMENT, "screenSpaceShadows.glsl", "Filter" };

        _marchShader  = loadShader( "screenSpaceShadowMarch", marchModule );
        _filterShader = loadShader( "screenSpaceShadowFilter", filterModule );

        PipelineDescriptor pipelineDescriptor{};
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;
        pipelineDescriptor._stateBlock = _context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = _marchShader;
        _marchPipeline = _context.newPipeline( pipelineDescriptor );

        // SSAO owns the red channel of the shared target
        pipelineDescriptor._stateBlock._colourWrite.b[0] = pipelineDescriptor._stateBlock._colourWrite.b[2] = pipelineDescriptor._stateBlock._colourWrite.b[3] = false;
        pipelineDescriptor._stateBlock._colourWrite.b[1] = true;
        pipelineDescriptor._shaderProgramHandle = _filterShader;
        _filterPipeline = _context.newPipeline( pipelineDescriptor );
    }

    ScreenSpaceShadowPreRenderOperator::~ScreenSpaceShadowPreRenderOperator()
    {
        if ( !_context.renderTargetPool().deallocateRT( _marchTarget ) )
        {
            DIVIDE_UNEXPECTED_CALL();
        }
        DestroyResource( _marchShader );
        DestroyResource( _filterShader );
    }

    bool ScreenSpaceShadowPreRenderOperator::ready() const noexcept
    {
        return _marchShader != INVALID_HANDLE<ShaderProgram> && Get( _marchShader )->getState() == ResourceState::RES_LOADED &&
               _filterShader != INVALID_HANDLE<ShaderProgram> && Get( _filterShader )->getState() == ResourceState::RES_LOADED &&
               PreRenderOperator::ready();
    }

    void ScreenSpaceShadowPreRenderOperator::reshape( const U16 width, const U16 height )
    {
        PreRenderOperator::reshape( width, height );
        _marchTarget._rt->resize( width, height );
    }

    bool ScreenSpaceShadowPreRenderOperator::execute( [[maybe_unused]] const PlayerIndex idx, const CameraSnapshot& cameraSnapshot, [[maybe_unused]] const RenderTargetHandle& input, [[maybe_unused]] const RenderTargetHandle& output, GFX::CommandBuffer& bufferInOut )
    {
        const Configuration& config = _context.context().config();
        const Scene& scene = *_context.context().kernel().projectManager()->activeProject()->getActiveScene();
        const ScreenSpaceShadowParams params = ScreenSpaceShadows::Resolve( config, scene.state()->renderState().screenSpaceShadowSettings() );

        float3 directionToLight{};
        bool march = config.rendering.shadowMapping.enabled && config.rendering.shadowMapping.csm.enabled &&
                     !cameraSnapshot._isOrthoCamera && ScreenSpaceShadows::HasEffect( params );
        if ( march )
        {
            march = scene.lightPool()->screenSpaceShadowDirection( directionToLight );
        }

        // SSAO cleared both channels to fully lit if it ran this frame
        const bool clearTarget = !_parent.parent().getFilterState( FilterType::FILTER_SS_AMBIENT_OCCLUSION );
        if ( !march && !clearTarget )
        {
            return false;
        }

        const RTAttachment* depthAtt = _parent.screenRT()._rt->getAttachment( RTAttachmentType::DEPTH );
        if ( march )
        {
            GFX::BeginRenderPassCommand* marchPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            marchPassCmd->_name = "DO_SCREEN_SPACE_SHADOW_MARCH";
            marchPassCmd->_target = _marchTarget._targetID;
            marchPassCmd->_descriptor = _screenOnlyDraw;

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _marchPipeline;

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );

            const float3 directionWV = ( cameraSnapshot._viewMatrix * float4( directionToLight, 0.f ) ).xyz;
            PushConstantsStruct& pushData = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
            pushData.data[0] = cameraSnapshot._projectionMatrix;
            pushData.data[1]._vec[0].set( directionWV, params._reach );
            pushData.data[1]._vec[1].set( params._thickness, params._fadeDistance, params._strength, to_F32( params._sampleCount ) );
            pushData.data[1]._vec[2].set( cameraSnapshot._zPlanes.x, to_F32( params._rayCount ), 0.f, 0.f );

            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        }

        GFX::BeginRenderPassCommand* resultPassCmd = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
        resultPassCmd->_name = "DO_SCREEN_SPACE_SHADOW_FILTER";
        resultPassCmd->_target = RenderTargetNames::SSAO_RESULT;
        resultPassCmd->_descriptor = _screenOnlyDraw;
        if ( clearTarget )
        {
            resultPassCmd->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::WHITE, true };
        }

        if ( march )
        {
            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _filterPipeline;

            const RTAttachment* marchAtt = _marchTarget._rt->getAttachment( RTAttachmentType::COLOUR );
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
            }
            {
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, marchAtt->texture(), marchAtt->_descriptor._sampler );
            }

            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData.data[0] = cameraSnapshot._projectionMatrix;
            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
        }
        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );

        return false;
    }
} // namespace Divide
