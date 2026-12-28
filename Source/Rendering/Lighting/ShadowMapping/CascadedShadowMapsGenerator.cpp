// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/CascadedShadowMapsGenerator.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/Headers/ShadowPassState.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Scenes/Headers/SceneState.h"

#include "ECS/Components/Headers/DirectionalLightComponent.h"

#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"

#include "Core/Headers/Kernel.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/SamplerDescriptor.h"

namespace Divide
{

    namespace
    {
        Configuration::Rendering::ShadowMapping g_shadowSettings;
    }

    CascadedShadowMapsGenerator::CascadedShadowMapsGenerator( GFXDevice& context )
        : ShadowMapGenerator( context, ShadowType::CSM )
    {
        Console::printfn( LOCALE_STR( "LIGHT_CREATE_SHADOW_FB"), "EVCSM" );

        const RenderTarget* rt = ShadowMap::getShadowMap( _type )._rt;

        g_shadowSettings = context.context().config().rendering.shadowMapping;
        {
            ShaderModuleDescriptor vertModule{ ShaderType::VERTEX,   "baseVertexShaders.glsl", "FullScreenQuad" };
            ShaderModuleDescriptor geomModule{ ShaderType::GEOMETRY, "blur.glsl",              "GaussBlur" };
            ShaderModuleDescriptor fragModule{ ShaderType::FRAGMENT, "blur.glsl",              "GaussBlur.Layered" };

            geomModule._defines.emplace_back( "verticalBlur uint(PushData0[1].x)" );
            geomModule._defines.emplace_back( "layerCount int(PushData0[1].y)" );
            geomModule._defines.emplace_back( "layerOffsetRead int(PushData0[1].z)" );
            geomModule._defines.emplace_back( "layerOffsetWrite int(PushData0[1].w)" );

            fragModule._defines.emplace_back( "LAYERED" );
            fragModule._defines.emplace_back( "CSM_MOMENT_BLUR" );
            fragModule._defines.emplace_back( "layer uint(PushData0[0].x)" );
            fragModule._defines.emplace_back( "size PushData0[0].yz" );
            fragModule._defines.emplace_back( "softShadows uint(PushData0[0].w)" );
            fragModule._defines.emplace_back( "verticalBlur uint(PushData0[1].x)" );

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( geomModule );
            shaderDescriptor._modules.push_back( fragModule );
            shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "GS_MAX_INVOCATIONS {}", Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT ) );

            {
                ResourceDescriptor<ShaderProgram> blurDepthMapShader( Util::StringFormat( "GaussBlur_{}_invocations", Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT ), shaderDescriptor );
                blurDepthMapShader.waitForReady( true );
                _blurDepthMapShader = CreateResource( blurDepthMapShader );
                PipelineDescriptor pipelineDescriptor = {};
                pipelineDescriptor._stateBlock = _context.get2DStateBlock();
                pipelineDescriptor._shaderProgramHandle = _blurDepthMapShader;
                pipelineDescriptor._primitiveTopology = PrimitiveTopology::POINTS;

                _blurPipelineCSM = _context.newPipeline( pipelineDescriptor );
            }
            shaderDescriptor._globalDefines[0]._define = "GS_MAX_INVOCATIONS 1u";
            {
                ResourceDescriptor<ShaderProgram> blurDepthMapShader( "GaussBlur_1_invocations", shaderDescriptor );
                blurDepthMapShader.waitForReady( true );
                _blurAOMapShader = CreateResource( blurDepthMapShader );
                PipelineDescriptor pipelineDescriptor = {};
                pipelineDescriptor._stateBlock = _context.get2DStateBlock();
                pipelineDescriptor._shaderProgramHandle = _blurAOMapShader;
                pipelineDescriptor._primitiveTopology = PrimitiveTopology::POINTS;

                _blurPipelineAO = _context.newPipeline( pipelineDescriptor );
            }
        }

        _shaderConstants.data[0]._vec[1].y = to_F32( Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT );
        _shaderConstants.data[0]._vec[1].z = 0.f;
        _shaderConstants.data[0]._vec[1].w = 0.f;

        updateBlurOffsets( rt->getWidth() );

        SamplerDescriptor sampler{};
        sampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        sampler._mipSampling = TextureMipSampling::NONE;
        sampler._anisotropyLevel = 0u;

        const auto& texDescriptor = Get(rt->getAttachment( RTAttachmentType::COLOUR )->texture())->descriptor();
        // Draw FBO
        {
            // MSAA rendering is supported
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

            RenderTargetDescriptor desc = {};
            desc._attachments = 
            {
                InternalRTAttachmentDescriptor{ colourDescriptor, sampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0},
                InternalRTAttachmentDescriptor{ depthDescriptor, sampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 }
            };

            desc._resolution = rt->getResolution();
            desc._name = "CSM_ShadowMap_Draw";
            desc._msaaSamples = g_shadowSettings.csm.MSAASamples;

            _drawBufferDepth = context.renderTargetPool().allocateRT( desc );
            _drawBufferDepth._rt->allowSkippedDraws( true );
        }

        //Blur FBO
        {
            TextureDescriptor blurMapDescriptor{};
            blurMapDescriptor._texType         = TextureType::TEXTURE_2D_ARRAY;
            blurMapDescriptor._dataType        = texDescriptor._dataType;
            blurMapDescriptor._baseFormat      = texDescriptor._baseFormat;
            blurMapDescriptor._packing         = texDescriptor._packing;
            blurMapDescriptor._layerCount      = ShadowMap::CSMCascadesPerLight();
            blurMapDescriptor._mipMappingState = MipMappingState::OFF;

            // Carries each texel's unfiltered depth from the horizontal pass to the vertical one.
            TextureDescriptor casterDepthDescriptor = ShadowMap::CasterDepthDescriptor( ShadowMap::CSMCascadesPerLight() );

            RenderTargetDescriptor desc = {};
            desc._attachments = 
            {
                InternalRTAttachmentDescriptor{ blurMapDescriptor, sampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
                InternalRTAttachmentDescriptor{ casterDepthDescriptor, ShadowMap::CasterDepthSampler(), RTAttachmentType::COLOUR, ShadowMap::CSM_CASTER_DEPTH_SLOT }
            };

            desc._name = "CSM_Blur";
            desc._resolution = rt->getResolution();

            _blurBuffer = _context.renderTargetPool().allocateRT( desc );
            _blurBuffer._rt->allowSkippedDraws( true );
        }

        WAIT_FOR_CONDITION( _blurPipelineAO != nullptr );
    }

    void CascadedShadowMapsGenerator::updateBlurOffsets( const U16 resolution ) noexcept
    {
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

        blurSizeConstants[0]->set( 1.f / resolution );
        for ( size_t i = 1u; i < blurSizeConstants.size(); ++i )
        {
            blurSizeConstants[i]->set((*blurSizeConstants[i - 1]) * 0.5f);
        }
    }

    bool CascadedShadowMapsGenerator::updateLayout( const CSMSlotLayout& layout )
    {
        const bool drawUsable = _drawBufferDepth._rt->resizeLayers( layout._resolution, layout._resolution, 1u );
        const bool blurUsable = _blurBuffer._rt->resizeLayers( layout._resolution, layout._resolution, layout._cascadesPerSlot );
        updateBlurOffsets( layout._resolution );
        // Every slot's layers moved or were cleared.
        _staticLayers = {};
        return drawUsable && blurUsable;
    }

    CascadedShadowMapsGenerator::~CascadedShadowMapsGenerator()
    {
        if ( !_context.renderTargetPool().deallocateRT( _blurBuffer ) ||
             !_context.renderTargetPool().deallocateRT( _drawBufferDepth ) )
        {
            DIVIDE_UNEXPECTED_CALL();
        }

        DestroyResource( _blurDepthMapShader );
        DestroyResource( _blurAOMapShader );
    }

    CascadedShadowMapsGenerator::SplitDepths CascadedShadowMapsGenerator::calculateSplitDepths( DirectionalLightComponent& light, const float2 nearFarPlanes ) const noexcept
    {
        //Between 0 and 1, change these to check the results
        constexpr F32 minDistance = 0.0f;
        constexpr F32 maxDistance = 1.0f;

        SplitDepths depths = {};

        const U8 numSplits = light.csmSplitCount();
        const F32 nearClip = nearFarPlanes.min;
        const F32 farClip = nearFarPlanes.max;
        const F32 clipRange = farClip - nearClip;

        DIVIDE_ASSERT( clipRange > 0.f, "CascadedShadowMapsGenerator::calculateSplitDepths error: invalid clip range specified!" );

        const F32 minZ = nearClip + minDistance * clipRange;
        const F32 maxZ = nearClip + maxDistance * clipRange;

        const F32 range = maxZ - minZ;
        const F32 ratio = maxZ / minZ;

        U8 i = 0;
        for ( ; i < numSplits; ++i )
        {
            const F32 p = to_F32( i + 1 ) / numSplits;
            const F32 log = minZ * std::pow( ratio, p );
            const F32 uniform = minZ + range * p;
            const F32 d = g_shadowSettings.csm.splitLambda * (log - uniform) + uniform;
            depths[i] = (d - nearClip) / clipRange;
            light.setShadowFloatValue( i, d );
        }

        for ( ; i < Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT; ++i )
        {
            depths[i] = F32_MAX;
            light.setShadowFloatValue( i, -depths[i] );
        }

        return depths;
    }

    void CascadedShadowMapsGenerator::applyFrustumSplits( DirectionalLightComponent& light, const Camera& shadowCamera, U8 numSplits, const ShadowRefreshPlan& refreshPlan ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const CameraSnapshot& cameraSnapshot = shadowCamera.snapshot();
        const float2 cameraPlanes = cameraSnapshot._zPlanes;
        const SplitDepths splitDepths = calculateSplitDepths( light, cameraPlanes );
        const F32 clipRange = cameraPlanes.max - cameraPlanes.min;

        for ( U8 cascadeIterator = 0; cascadeIterator < numSplits; ++cascadeIterator )
        {
            if ( !ShadowLayerSelected( refreshPlan.candidateMask(), cascadeIterator ) )
            {
                continue;
            }
            Camera* lightCam = ShadowMap::shadowCameras( ShadowType::CSM )[cascadeIterator];

            F32 prevSplitDistance = 0.f;
            if ( cascadeIterator > 0u )
            {
                // Include the preceding split's transition region in this cascade.
                const F32 previousStart = cascadeIterator > 1u
                                        ? cameraPlanes.min + clipRange * splitDepths[cascadeIterator - 2u]
                                        : 0.f;
                const F32 previousEnd = cameraPlanes.min + clipRange * splitDepths[cascadeIterator - 1u];
                prevSplitDistance = CSMOverlapNearFraction( cameraPlanes.min, clipRange, previousStart, previousEnd );
            }
            const F32 splitDistance = splitDepths[cascadeIterator];

            const float4 sliceSphere = ShadowMap::CascadeSliceSphere( cameraSnapshot, prevSplitDistance, splitDistance );
            const ShadowCasterBounds& previous = light.cascadeBoundsFeedback()[cascadeIterator];
            const bool fit = cascadeIterator > 0 && light.csmUseSceneAABBFit()[cascadeIterator] && previous._valid;
            const float3 lightPosition = ShadowMap::FitCascadeCamera( *lightCam, sliceSphere, light.directionCache(),
                light.csmNearClipOffset(), ShadowMap::CSMLayout()._resolution, fit ? &previous._bounds : nullptr,
                light.cascadeRadius( cascadeIterator ), Config::Lighting::CSM_MIN_LIGHT_REACH_M, &light.cascadeGrid( refreshPlan._player, cascadeIterator ) );

            light.setShadowLightPos( cascadeIterator, lightPosition );
            light.setShadowVPMatrix( cascadeIterator, ShadowMap::BiasedViewProjection( lightCam->viewProjectionMatrix() ) );
        }
    }

    U32 CascadedShadowMapsGenerator::render( const Camera& playerCamera,
                                             Light& light,
                                             U16 lightIndex,
                                             ShadowRefreshFeedback& feedbackOut,
                                             GFX::CommandBuffer& bufferInOut,
                                             GFX::MemoryBarrierCommand& memCmdInOut,
                                             const ShadowRefreshPlan& refreshPlan )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        auto& dirLight = static_cast<DirectionalLightComponent&>(light);

        const U8 numSplits = dirLight.csmSplitCount();
        dirLight.cascadeBoundsFeedback().resize( numSplits );
        // Cascades snap to a grid, so most of them keep their view while the player camera moves.
        // Fitting an unchanged cascade again reproduces the matrices it already has.
        applyFrustumSplits( dirLight, playerCamera, numSplits, refreshPlan );

        RenderPassParams params = {};
        params._sourceNode = light.sgn();
        params._stagePass = { RenderStage::SHADOW, RenderPassType::COUNT, lightIndex, static_cast<RenderStagePass::VariantType>(ShadowType::CSM) };
        params._target = _drawBufferDepth._targetID;
        params._maxLoD = -1;
        params._refreshLightData = false;
        params._useMSAA = _context.context().config().rendering.shadowMapping.csm.MSAASamples;

        params._clearDescriptorMainPass[RT_DEPTH_ATTACHMENT_IDX] = DEFAULT_DEPTH_CLEAR_ENTRY;
        params._clearDescriptorMainPass[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;

        params._targetDescriptorMainPass._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;

        const U16 layerOffset = dirLight.getShadowArrayOffset();
        const U16 layerCount  = ShadowMap::CSMLayout().layerCount();
        if ( !DIVIDE_ASSERT( to_size( layerOffset ) + numSplits <= layerCount, "CSM shadow cache layers out of range" ) )
        {
            return 0u;
        }

        const auto& config = _context.context().config();
        std::array<F32, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT> splitEnds{};
        for ( U8 i = 0u; i < numSplits; ++i )
        {
            splitEnds[i] = dirLight.getShadowFloatValues( i );
        }

        const bool softShadows = config.rendering.shadowMapping.csm.softShadows && dirLight.shadowSourceAngle() > 0.f;
        std::array<ShadowStaticCacheKey, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT> cacheKeys{};
        U32 layerMask = refreshPlan.updateMask();
        for ( U8 i = 0u; i < numSplits; ++i )
        {
            if ( !ShadowLayerSelected( refreshPlan.candidateMask(), i ) )
            {
                continue;
            }
            cacheKeys[i] = ShadowMap::StaticCacheKey( config,                                          //config
                                                      light,                                           //light
                                                      *ShadowMap::shadowCameras( ShadowType::CSM )[i], //shadowCamera
                                                      playerCamera,                                    //playerCamera
                                                      *_drawBufferDepth._rt,                           //target
                                                      numSplits );                                     //splitCount
            cacheKeys[i]._minCasterExtent = ShadowMap::CascadeMinCasterExtent( { splitEnds.data(), numSplits }, i, CasterSizeCull::ALL_BANDS );
            const StaticCacheLayer& layer = _staticLayers[layerOffset + i];
            if ( !layer._hasDrawnKey || layer._softShadows != softShadows || layer._drawnKey != cacheKeys[i] )
            {
                layerMask |= 1u << i;
            }
        }
        if ( layerMask == 0u )
        {
            return 0u;
        }

        auto cmd = GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut);
        Util::StringFormatTo( cmd->_scopeName, "Cascaded Shadow Pass Light: [ {} ]", lightIndex );
        cmd->_scopeId = lightIndex;

        RenderPassManager* rpm = _context.context().kernel().renderPassManager().get();
        const RenderTargetHandle& rtHandle = ShadowMap::getShadowMap( _type );
        const RenderTargetHandle& staticTarget = ShadowMap::getShadowMapCache(_type);
        U32 staticRebuildMask = 0u;
        U32 staticReuseMask = 0u;
        U32 staticBypassMask = 0u;

        const U16 baseCullFlags = params._cullFlags;

        // One cascade per refresh may write its static cache, so a camera cut does not rebuild every base in the
        // frame that already redraws every caster. The farthest goes first: it holds the most casters and keeps
        // its view the longest.
        bool cacheBuildAvailable = true;
        for ( I8 i = numSplits - 1; i >= 0 && i < numSplits; i-- )
        {
            if (!ShadowLayerSelected(layerMask, to_U8(i)))
            {
                continue;
            }
            Util::StringFormatTo( params._passName, "CSM_PASS_{}", i );
            params._stagePass._pass = static_cast<RenderStagePass::PassIndex>(i);
            params._pendingShaderOut = &feedbackOut._pendingCascades[to_size( i )];
            params._cullFlags = baseCullFlags;
            if ( !TreeShadowEnabledForPass( params._stagePass, config.rendering.shadowMapping.csm.treeShadowMaxCascade ) )
            {
                params._cullFlags |= to_base( CullOptions::CULL_TREE_NODES );
            }
            // The size cull follows where the cascade starts, so adding cascades does not hide large casters nearby.
            const Config::Lighting::CSMCasterSizeBand& sizeBand =
                ShadowMap::CascadeCasterSizeBand( { splitEnds.data(), numSplits }, to_U8( i ) );
            const F32 minCasterExtent = sizeBand._minExtent;
            params._minExtents.set( minCasterExtent );
            if ( sizeBand._drawsMarkedCasters )
            {
                params._cullFlags |= to_base( CullOptions::KEEP_ANY_SIZE_CASTERS );
            }
            params._shadowBoundsFeedback = SelectCascadeBoundsFeedback(
                dirLight.cascadeBoundsFeedback()[i], to_U8( i ), dirLight.csmUseSceneAABBFit()[i] );
            if ( params._shadowBoundsFeedback != nullptr )
            {
                STUBBED( "CascadedShadowMapsGenerator::render: Validate AABBFit for first cascade!" );
            }

            const U16 cacheIndex = to_U16(layerOffset + i);
            StaticCacheLayer& cache = _staticLayers[cacheIndex];
            cache._drawnKey    = cacheKeys[i];
            cache._hasDrawnKey = true;
            cache._softShadows = softShadows;
            feedbackOut._dynamicCascades[to_size( i )] = false;

            ShadowStaticCacheAction cacheAction = ShadowStaticCacheAction::BYPASS;
            if ( config.rendering.shadowMapping.csm.staticCaching )
            {
                cacheAction = cache._state.plan( cacheKeys[i], ShadowLayerSelected( refreshPlan._staticMask, to_U8( i ) ), cacheBuildAvailable );
                cacheBuildAvailable = cacheBuildAvailable && cacheAction != ShadowStaticCacheAction::BUILD;
            }
            else
            {
                // Nothing tracks the static casters while caching is off.
                cache._state._valid = false;
            }
            if ( cacheAction != ShadowStaticCacheAction::BYPASS )
            {
                cache._combinedBounds = params._shadowBoundsFeedback;
                if ( cacheAction == ShadowStaticCacheAction::BUILD )
                {
                    cache._pendingKey = cacheKeys[i];
                    cache._rebuilt = true;
                    cache._pendingCasters = false;
                    cache._pendingOut = params._pendingShaderOut;
                    cache._staticBounds.reset();
                    RenderPassParams staticParams = params;
                    staticParams._target = staticTarget._targetID;
                    staticParams._pendingShaderOut = &cache._pendingCasters;
                    staticParams._shadowBoundsFeedback = &cache._staticBounds;
                    staticParams._drawMask = to_U8(1u << to_base(RenderPassParams::Flags::DRAW_STATIC_NODES));
                    staticParams._targetDescriptorMainPass._autoResolveMSAA = false;
                    staticParams._targetDescriptorMainPass._keepMSAADataAfterResolve = true;
                    staticParams._targetDescriptorMainPass._writeLayers[0]._layer = {cacheIndex, 1u};
                    staticParams._targetDescriptorMainPass._writeLayers[RT_DEPTH_ATTACHMENT_IDX]._layer = {cacheIndex, 1u};
                    Util::StringFormatTo(staticParams._passName, "CSM_STATIC_{}", i);
                    rpm->doCustomPass(ShadowMap::shadowCameras(ShadowType::CSM)[i], staticParams, bufferInOut, memCmdInOut);
                    staticRebuildMask |= 1u << i;
                }
                else
                {
                    staticReuseMask |= 1u << i;
                }

                GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "CSM Restore Static Base";
                ShadowMap::restoreStaticBase(staticTarget._targetID, _drawBufferDepth._targetID, cacheIndex, bufferInOut);
                GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
                RenderPassParams dynamicParams = params;
                dynamicParams._dynamicNodesOut = &feedbackOut._dynamicCascades[to_size( i )];
                dynamicParams._drawMask = to_U8(1u << to_base(RenderPassParams::Flags::DRAW_DYNAMIC_NODES));
                dynamicParams._clearDescriptorMainPass[RT_DEPTH_ATTACHMENT_IDX]._enabled = false;
                dynamicParams._clearDescriptorMainPass[0]._enabled = false;
                rpm->doCustomPass(ShadowMap::shadowCameras(ShadowType::CSM)[i], dynamicParams, bufferInOut, memCmdInOut);
            }
            else
            {
                staticBypassMask |= 1u << i;
                RenderPassParams combinedParams = params;
                combinedParams._dynamicNodesOut = &feedbackOut._dynamicCascades[to_size( i )];
                rpm->doCustomPass( ShadowMap::shadowCameras( ShadowType::CSM )[i], combinedParams, bufferInOut, memCmdInOut );
            }
            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "CSM Resolve";
            GFX::BlitRenderTargetCommand* blitRenderTargetCommand = GFX::EnqueueCommand<GFX::BlitRenderTargetCommand>( bufferInOut );
            blitRenderTargetCommand->_source = _drawBufferDepth._targetID;
            blitRenderTargetCommand->_destination = rtHandle._targetID;
            blitRenderTargetCommand->_params.emplace_back( ShadowMap::ScratchBlit( to_U16( layerOffset + i ) ) );
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }

        if (RenderSmokeTest::PerfModeRequested() && GFXDevice::FrameCount() % 64u == 0u)
        {
            Console::printfn( "[CSMCacheMetrics] frame={} light={} rebuilt={} reused={} bypassed={} samples={}", //format
                              GFXDevice::FrameCount(),                                                           //frame
                              light.getGUID(),                                                                   //light
                              staticRebuildMask,                                                                 //rebuilt
                              staticReuseMask,                                                                   //reused
                              staticBypassMask,                                                                  //bypassed
                              _drawBufferDepth._rt->getSampleCount() );                                          //samples
        }

        // Now we can either blur our target or just skip to mipmap computation.
        // Read the live setting: the lookup decides from it whether the caster depths were written.
        if ( _context.context().config().rendering.shadowMapping.csm.enableBlurring )
        {
            _shaderConstants.data[0]._vec[0].w = softShadows ? 1.f : 0.f;
            ForEachShadowLayerRange(layerMask, numSplits, [&](const U8 first, const U8 count)
            {
                blurTarget(to_U16(layerOffset + first), count, bufferInOut, first);
            });
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        return layerMask;
    }

    void CascadedShadowMapsGenerator::blurTarget( const U16 layerOffset, const U16 layerCount, GFX::CommandBuffer & bufferInOut, const U8 firstLayer )
    {
        const RenderTargetHandle& rtHandle = ShadowMap::getShadowMap( _type );
        const auto& shadowAtt = rtHandle._rt->getAttachment( RTAttachmentType::COLOUR );

        auto constants = _shaderConstants;
        const F32 blurScale = ShadowBlurTexelScale(firstLayer);
        constants.data[0]._vec[2] *= blurScale;
        constants.data[0]._vec[3] *= blurScale;
        for (auto& offsets : constants.data[1]._vec)
        {
            offsets *= blurScale;
        }

        constexpr U8 depthSlot = to_base( ShadowMap::CSM_CASTER_DEPTH_SLOT );

        GFX::BeginRenderPassCommand beginRenderPassCmd{};
        beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::WHITE, true };
        beginRenderPassCmd._clearDescriptor[depthSlot] = { DefaultColours::WHITE, true };
        beginRenderPassCmd._descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
        beginRenderPassCmd._descriptor._drawMask[depthSlot] = true;
        beginRenderPassCmd._descriptor._writeLayers[to_base(RTColourAttachmentSlot::SLOT_0)]._layer._count = ALL_LAYERS;
        beginRenderPassCmd._descriptor._writeLayers[depthSlot]._layer._count = ALL_LAYERS;

        // Blur horizontally
        beginRenderPassCmd._target = _blurBuffer._targetID;
        beginRenderPassCmd._name = "DO_CSM_BLUR_PASS_HORIZONTAL";
        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "CSM Blur Horizontal";
        GFX::EnqueueCommand( bufferInOut, beginRenderPassCmd );

        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = layerCount == 1u ? _blurPipelineAO : _blurPipelineCSM;
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, shadowAtt->texture(), shadowAtt->_descriptor._sampler );
            // The horizontal pass never reads binding 1, but the shared layout needs it filled.
            const auto& shadowDepthAtt = rtHandle._rt->getAttachment( RTAttachmentType::COLOUR, ShadowMap::CSM_CASTER_DEPTH_SLOT );
            DescriptorSetBinding& depthBinding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
            Set( depthBinding._data, shadowDepthAtt->texture(), shadowDepthAtt->_descriptor._sampler );
        }

        constants.data[0]._vec[1].x = 0.f;
        constants.data[0]._vec[1].y = to_F32( layerCount );
        constants.data[0]._vec[1].z = to_F32( layerOffset );
        constants.data[0]._vec[1].w = 0.f;

        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData = constants;

        GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();

        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );

        // Blur vertically
        beginRenderPassCmd._target = rtHandle._targetID;
        beginRenderPassCmd._name = "DO_CSM_BLUR_PASS_VERTICAL";
        beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { DefaultColours::WHITE, false };
        beginRenderPassCmd._clearDescriptor[depthSlot] = { DefaultColours::WHITE, false };

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "CSM Blur Vertical";
        GFX::EnqueueCommand( bufferInOut, beginRenderPassCmd );
        const auto& blurAtt = _blurBuffer._rt->getAttachment( RTAttachmentType::COLOUR );
        const auto& blurDepthAtt = _blurBuffer._rt->getAttachment( RTAttachmentType::COLOUR, ShadowMap::CSM_CASTER_DEPTH_SLOT );
        {
            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
            Set( binding._data, blurAtt->texture(), blurAtt->_descriptor._sampler );
            DescriptorSetBinding& depthBinding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
            Set( depthBinding._data, blurDepthAtt->texture(), blurDepthAtt->_descriptor._sampler );
        }

        constants.data[0]._vec[1].x = 1.f;
        constants.data[0]._vec[1].y = to_F32( layerCount );
        constants.data[0]._vec[1].z = 0.f;
        constants.data[0]._vec[1].w = to_F32( layerOffset );

        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData = constants;

        GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();

        GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

    void CascadedShadowMapsGenerator::finishRender()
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
            if (cache._combinedBounds != nullptr)
            {
                cache._combinedBounds->add(cache._staticBounds);
            }
            cache._combinedBounds = nullptr;
        }
    }

    void CascadedShadowMapsGenerator::updateMSAASampleCount( const U8 sampleCount )
    {
        if ( _context.context().config().rendering.shadowMapping.csm.MSAASamples != sampleCount )
        {
            _context.context().config().rendering.shadowMapping.csm.MSAASamples = sampleCount;
            _drawBufferDepth._rt->updateSampleCount( sampleCount );
            ShadowMap::getShadowMapCache(_type)._rt->updateSampleCount(sampleCount);
            for (auto& cache : _staticLayers)
            {
                cache._state._valid = false;
            }
        }
    }
}
