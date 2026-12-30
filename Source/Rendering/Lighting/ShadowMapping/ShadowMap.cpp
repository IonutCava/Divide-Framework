// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/ShadowMap.h"
#include "Headers/CascadedShadowMapsGenerator.h"
#include "Headers/CubeShadowMapGenerator.h"
#include "Headers/SingleShadowMapGenerator.h"
#include "Headers/WorldAOGenerator.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Scenes/Headers/SceneState.h"
#include "Graphs/Headers/SceneGraph.h"

#include "Managers/Headers/ProjectManager.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Lighting/Headers/ShadowPassState.h"
#include "Rendering/Lighting/Headers/VolumetricScattering.h"
#include "Rendering/RenderPass/Headers/RenderPassCuller.h"

#include "Platform/Video/Buffers/RenderTarget/Headers/RenderTarget.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/DepthConvention.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Rendering/Lighting/Headers/CascadeGridAnchor.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] float3 CascadeUpAxis( const float3& direction ) noexcept
        {
            return Cross( direction, WORLD_Y_AXIS ).lengthSquared() <= EPSILON_F32 ? WORLD_Z_AXIS : WORLD_Y_AXIS;
        }
    }

    float3 ShadowMap::SnapCascadeCenter( const float3& center, const float3& lightDirection, const F32 step, const float3& anchor ) noexcept
    {
        if ( step <= 0.f || lightDirection.lengthSquared() <= EPSILON_F32 )
        {
            return center;
        }

        const float3 forward = Normalized( lightDirection );
        float3 right = Cross( forward, CascadeUpAxis( forward ) );
        right.normalize();
        const float3 up = Cross( right, forward );

        const auto snap = [step]( const F32 value ) noexcept
        {
            return std::round( value / step ) * step;
        };
        const float3 offset = center - anchor;
        return anchor + right * snap( Dot( offset, right ) ) + up * snap( Dot( offset, up ) ) + forward * snap( Dot( offset, forward ) );
    }

    float4 ShadowMap::CascadeSliceSphere( const CameraSnapshot& camera, const F32 nearFraction, const F32 farFraction,
                                          const bool reverseDepth ) noexcept
    {
        static constexpr F32 ndcCorners[4][2]{ { -1.f, 1.f }, { 1.f, 1.f }, { 1.f, -1.f }, { -1.f, -1.f } };

        const F32 clipRange = camera._zPlanes.max - camera._zPlanes.min;
        const F32 sliceDepths[2]{ camera._zPlanes.min + clipRange * nearFraction, camera._zPlanes.min + clipRange * farFraction };

        // The corners stay in view space until the centre is known. Unprojecting them through the inverse view-projection
        // adds float error that changes with the view, and the rounded radius then flips between steps from frame to frame.
        // Only near-plane points are unprojected: at the far plane the inverse projection loses most of its precision.
        float3 corners[8];
        float3 center = VECTOR3_ZERO;
        for ( U8 i = 0u; i < 4u; ++i )
        {
            const F32 deviceNearDepth = reverseDepth ? 1.f : 0.f;
            const float4 nearPoint = camera._invProjectionMatrix * float4( ndcCorners[i][0], ndcCorners[i][1], deviceNearDepth, 1.f );
            const float3 nearCorner = nearPoint.xyz / nearPoint.w;
            for ( U8 j = 0u; j < 2u; ++j )
            {
                float3& corner = corners[i + j * 4u];
                corner = camera._isOrthoCamera ? float3( nearCorner.x, nearCorner.y, -sliceDepths[j] )
                                               : nearCorner * (sliceDepths[j] / -nearCorner.z);
                center += corner;
            }
        }
        center /= 8.f;

        F32 radiusSq = 0.f;
        for ( const float3& corner : corners )
        {
            radiusSq = std::max( radiusSq, (corner - center).lengthSquared() );
        }

        const F32 radius = std::ceil( Sqrt<F32>( radiusSq ) * 16.f ) / 16.f;
        return float4( (camera._invViewMatrix * float4( center, 1.f )).xyz, radius );
    }

    float3 ShadowMap::FitCascadeCamera( Camera& camera, const float4& sliceSphere, const float3& lightDirection,
                                        const F32 nearOffset, const U32 resolution, const BoundingBox* casters, F32& coverageRadius,
                                        const F32 minLightReach, CascadeGridAnchor* grid )
    {
        if ( grid != nullptr && grid->_lightDirection != lightDirection )
        {
            // The last centre lies on the old grid, so turning the grid about it moves the texels around the camera least.
            grid->_point = grid->_center;
            grid->_lightDirection = lightDirection;
        }
        const float3 anchor = grid != nullptr ? grid->_point : VECTOR3_ZERO;

        // Changing texel size resamples every leaf shadow. Tighten only after a meaningful zoom,
        // and leave room for growth without immediately crossing the shrink threshold on reversal.
        constexpr F32 slack = Config::Lighting::CSM_RADIUS_SLACK;
        if ( coverageRadius == 0.f || coverageRadius > sliceSphere.w * (1.f + slack) )
        {
            coverageRadius = sliceSphere.w;
        }
        else if ( coverageRadius < sliceSphere.w )
        {
            coverageRadius = sliceSphere.w * (1.f + slack * 0.5f);
        }
        const F32 radius = coverageRadius;
        // Divide the padded map into cells. On a 2048 map a cell moves exactly 128 texels,
        // preserving derivative quads and the first seven mip levels.
        // Reserve half a cell for centre snapping and half a texel for rounding the origin.
        constexpr F32 cellFraction = 1.f / 16.f;
        const F32 texelFraction = resolution > 1u ? 1.f / resolution : 0.f;
        const F32 halfWidth = radius / (1.f - cellFraction - texelFraction);
        const F32 snapStep = 2.f * halfWidth * cellFraction;
        const float3 center = SnapCascadeCenter( sliceSphere.xyz, lightDirection, snapStep, anchor );
        if ( grid != nullptr )
        {
            grid->_center = center;
        }

        // Keep the margin in depth too, including the positive near clip even for small slices.
        // Scene fitting may only extend depth towards the light, never change the lateral grid.
        constexpr F32 nearClip = 0.0001f;
        const F32 paddedRadius = radius + snapStep * 0.5f;
        const F32 halfDepth = std::max( halfWidth, paddedRadius + nearClip );
        // A negative offset moves the eye into the slice. Keep fitted casters in front of it.
        const F32 availableDepth = halfDepth + std::min( 0.f, nearOffset ) - nearClip;
        // The centre snaps by up to half a step along the light, so reserve that much for the reach from the slice centre.
        const F32 reachShortfall = minLightReach + snapStep * 0.5f - availableDepth - std::max( 0.f, nearOffset );
        const F32 reachExtension = minLightReach > 0.f ? QuantiseUpToStep( std::max( 0.f, reachShortfall ), snapStep ) : 0.f;
        const F32 casterExtension = casters != nullptr ? CascadeCasterDepthExtension( *casters, center, lightDirection, availableDepth, snapStep ) : 0.f;
        const F32 extension = std::max( reachExtension, casterExtension );
        const float3 position = center - lightDirection * (nearOffset + extension + halfDepth);
        // Build the rotation at the origin. Subtracting distant world positions can rotate
        // a nearly vertical light or reverse its direction when a signed offset crosses the centre.
        mat4<F32> lightView = Camera::LookAt( VECTOR3_ZERO, lightDirection, CascadeUpAxis( lightDirection ) );
        lightView.setTranslation( (lightView * float4{ -position, 0.f }).xyz );
        const mat4<F32>& view = camera.lookAt( lightView );
        const float2 clip{ nearClip, 2.f * halfDepth + extension + std::max( 0.f, nearOffset ) };
        mat4<F32> projection = Camera::Ortho( -halfWidth, halfWidth, -halfWidth, halfWidth, clip.min, clip.max );
        if ( resolution > 1u )
        {
            const mat4<F32> shadowMatrix = mat4<F32>::Multiply( projection, view );
            const float4 origin = shadowMatrix * float4{ anchor, 1.f } * (resolution * 0.5f);
            float4 roundedOrigin = origin;
            roundedOrigin.round();
            projection.translate( float3{ (roundedOrigin.xy - origin.xy) * 2.f / resolution, 0.f } );
        }
        camera.setProjection( projection, clip, true );
        camera.updateLookAt();
        return position;
    }

    // ShadowStaticCacheKey tells the bands apart by their minimum extent alone.
    static_assert( std::ranges::adjacent_find( Config::Lighting::CSM_CASTER_SIZE_BANDS,
                                               std::ranges::greater_equal{},
                                               &Config::Lighting::CSMCasterSizeBand::_minExtent ) == std::ranges::end( Config::Lighting::CSM_CASTER_SIZE_BANDS ) );

    const Config::Lighting::CSMCasterSizeBand& ShadowMap::CascadeCasterSizeBand( const std::span<const F32> splitEnds,
                                                                                 const U8 cascade ) noexcept
    {
        const F32 cascadeStartDistance = cascade > 0u && cascade <= splitEnds.size() ? splitEnds[cascade - 1u] : 0.f;
        const Config::Lighting::CSMCasterSizeBand* reached = &Config::Lighting::CSM_CASTER_SIZE_BANDS[0];
        for ( const Config::Lighting::CSMCasterSizeBand& band : Config::Lighting::CSM_CASTER_SIZE_BANDS )
        {
            if ( cascadeStartDistance < band._fromDistance )
            {
                break;
            }
            reached = &band;
        }
        return *reached;
    }

    F32 ShadowMap::CascadeMinCasterExtent( const std::span<const F32> splitEnds,
                                           const U8 cascade,
                                           const CasterSizeCull sizeCull ) noexcept
    {
        const Config::Lighting::CSMCasterSizeBand& band = CascadeCasterSizeBand( splitEnds, cascade );
        const bool sizeCulled = sizeCull == CasterSizeCull::ALL_BANDS || (sizeCull == CasterSizeCull::UNMARKED_BANDS && !band._drawsMarkedCasters);
        return sizeCulled ? band._minExtent : 0.f;
    }

    U32 ShadowMap::CascadesReachedBy( const std::span<const mat4<F32>> shadowMatrices,
                                      const std::span<const F32> splitEnds,
                                      const BoundingSphere& caster,
                                      const CasterSizeCull sizeCull ) noexcept
    {
        U32 reached = 0u;
        for ( U8 i = 0u; i < shadowMatrices.size(); ++i )
        {
            const F32 minCasterExtent = CascadeMinCasterExtent( splitEnds, i, sizeCull );
            if ( CSMCasterReachesCascade( shadowMatrices[i], caster._sphere.center, caster._sphere.radius, minCasterExtent ) )
            {
                reached |= 1u << i;
            }
        }
        return reached;
    }

    F32 ShadowMap::CascadeCasterDepthExtension( const BoundingBox& casters, const float3& center, const float3& lightDirection,
                                                const F32 halfDepth, const F32 step ) noexcept
    {
        if ( lightDirection.lengthSquared() <= EPSILON_F32 )
        {
            return 0.f;
        }

        const float3 forward = Normalized( lightDirection );
        const float3 halfExtent = casters.getHalfExtent();
        const F32 projectedHalfExtent = Dot( halfExtent, float3( std::abs( forward.x ), std::abs( forward.y ), std::abs( forward.z ) ) );
        const F32 reachTowardsLight = projectedHalfExtent - Dot( casters.getCenter() - center, forward );
        return QuantiseUpToStep( std::max( 0.f, reachTowardsLight - halfDepth ), step );
    }

    ShadowStaticCacheKey ShadowMap::StaticCacheKey(const Configuration& config, const Light& light, const Camera& shadowCamera,
                                                   const Camera& playerCamera, const RenderTarget& target,
                                                   const U8 splitCount)
    {
        const auto& filter = config.debug.renderFilter;
        const SceneGraph* sceneGraph = light.sgn()->sceneGraph();
        const auto& scene = *sceneGraph->parentScene().state();
        const auto& eye = playerCamera.snapshot()._eye;

        std::array<F32, 2> terrainSnap{};
        for ( const SceneGraphNode* terrainNode : sceneGraph->getNodesByType( SceneNodeType::TYPE_TERRAIN ) )
        {
            const float2 snap = terrainNode->getNode<Terrain>().tessParams().SnapGridSize();
            terrainSnap[0] = std::max( terrainSnap[0], snap.x );
            terrainSnap[1] = std::max( terrainSnap[1], snap.y );
        }
        const std::array<F32, 3> anchorStep = ShadowRangeAnchorStep( terrainSnap, scene.renderState().generalVisibility() );

        ShadowStaticCacheKey key
        {
            ._owner = light.getGUID(),
            ._coverageRevision = light.sgn()->sceneGraph()->worldAORevision(),
            ._renderMask = (filter.primitives ? toBit(0) : 0u) |
                           (filter.meshes ? toBit(1) : 0u) |
                           (filter.terrain ? toBit(2) : 0u) |
                           (filter.vegetation ? toBit(3) : 0u) |
                           (filter.treeInstances ? toBit(4) : 0u) |
                           (filter.particles ? toBit(5) : 0u) |
                           (scene.renderState().isEnabledOption(SceneRenderState::RenderOptions::RENDER_GEOMETRY) ? toBit(6) : 0u) |
                           (scene.renderState().isEnabledOption(SceneRenderState::RenderOptions::RENDER_WIREFRAME) ? toBit(7) : 0u),
            ._resolution = {target.getWidth(), target.getHeight()},
            ._visibilityDistances = {scene.renderState().generalVisibility(), scene.renderState().treeVisibility(), config.rendering.shadowMapping.csm.treeShadowDistance},
            ._rangeCameraEye = SnapShadowRangeAnchor( {eye.x, eye.y, eye.z}, anchorStep ),
            ._samples = target.getSampleCount(),
            ._splitCount = splitCount,
            ._treeShadowMaxCascade = config.rendering.shadowMapping.csm.treeShadowMaxCascade,
            ._treeWindMaxCascade = config.rendering.shadowMapping.csm.treeWindMaxCascade
        };
        std::copy_n(shadowCamera.viewProjectionMatrix().mat, key._viewProjection.size(), key._viewProjection.begin());
        return key;
    }

    void ShadowMap::restoreStaticBase(const RenderTargetID source, const RenderTargetID destination,
                                     const U16 sourceLayer, GFX::CommandBuffer& bufferInOut)
    {
        auto* copy = GFX::EnqueueCommand<GFX::BlitRenderTargetCommand>(bufferInOut);
        copy->_source = source;
        copy->_destination = destination;
        for (const U8 attachment : {U8{0u}, to_U8(RT_DEPTH_ATTACHMENT_IDX)})
        {
            copy->_params.push_back(
            {
                ._input = {._layerOffset = sourceLayer, ._index = attachment},
                ._output = {._layerOffset = 0u, ._index = attachment},
                ._copySamples = true
            });
        }
    }

    U16 ShadowMap::WorldAOCullFlags() noexcept
    {
        return to_base(CullOptions::CULL_AGAINST_CLIPPING_PLANES |
                       CullOptions::CULL_AGAINST_FRUSTUM |
                       CullOptions::CULL_VEGETATION_NODES |
                       CullOptions::CULL_SKINNED_NODES |
                       CullOptions::CULL_TERRAIN_NODES |
                       CullOptions::CULL_TRANSLUCENT_NODES);
    }

    namespace
    {
        Mutex s_shadowPreviewLock;
        Handle<ShaderProgram> s_layeredPreviewShader = INVALID_HANDLE<ShaderProgram>;
        Handle<ShaderProgram> s_cubePreviewShader = INVALID_HANDLE<ShaderProgram>;

        Handle<ShaderProgram> CreateShadowPreviewShader( const bool cubemap )
        {
            ShaderModuleDescriptor vertModule = {};
            vertModule._moduleType = ShaderType::VERTEX;
            vertModule._sourceFile = "baseVertexShaders.glsl";
            vertModule._variant = "FullScreenQuad";
            if ( cubemap )
            {
                vertModule._defines.emplace_back( "SPLAT_R_CHANNEL" );
            }

            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "fbPreview.glsl";
            fragModule._variant = cubemap ? "Cube.Shadow" : "Layered.LinearDepth";

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );

            ResourceDescriptor<ShaderProgram> descriptor(
                cubemap ? "fbPreview.Cube.Shadow" : "fbPreview.Layered.LinearDepth", shaderDescriptor );
            descriptor.waitForReady( true );
            return CreateResource( descriptor );
        }
    }

    Mutex ShadowMap::s_shadowMapUsageLock;
    std::array<ShadowMap::LayerLifetimeMask, to_base( ShadowType::COUNT )> ShadowMap::s_shadowMapLifetime;
    std::array<std::unique_ptr<ShadowMapGenerator>, to_base( ShadowType::COUNT )> ShadowMap::s_shadowMapGenerators;
    std::array<std::unique_ptr<WorldAOGenerator>, Config::MAX_LOCAL_PLAYER_COUNT> ShadowMap::s_worldAOGenerators;

    vector<DebugView_ptr> ShadowMap::s_debugViews;
    std::array<RenderTargetHandle, to_base( ShadowType::COUNT )> ShadowMap::s_shadowMaps;
    std::array<RenderTargetHandle, to_base( ShadowType::COUNT )> ShadowMap::s_shadowMapCaches;
    Light* ShadowMap::s_shadowPreviewLight = nullptr;

    std::array<U16, to_base( ShadowType::COUNT )> ShadowMap::s_shadowPassIndex;
    std::array<ShadowMap::ShadowCameraPool, to_base( ShadowType::COUNT )> ShadowMap::s_shadowCameras;
    CSMSlotLayout ShadowMap::s_csmLayout{};

    ShadowMapGenerator::ShadowMapGenerator( GFXDevice& context, const ShadowType type ) noexcept
        : _context( context ),
        _type( type )
    {
    }

    Pipeline* ShadowMapGenerator::createBlurPipeline( const U32 invocationCount, const std::span<const char* const> fragmentDefines, Handle<ShaderProgram>& shaderOut ) const
    {
        ShaderModuleDescriptor vertModule{ ShaderType::VERTEX,   "baseVertexShaders.glsl", "FullScreenQuad" };
        ShaderModuleDescriptor geomModule{ ShaderType::GEOMETRY, "blur.glsl",              "GaussBlur" };
        ShaderModuleDescriptor fragModule{ ShaderType::FRAGMENT, "blur.glsl",              "GaussBlur.Layered" };

        geomModule._defines.emplace_back( "verticalBlur uint(PushData0[1].x)" );
        geomModule._defines.emplace_back( "layerCount int(PushData0[1].y)" );
        geomModule._defines.emplace_back( "layerOffsetRead int(PushData0[1].z)" );
        geomModule._defines.emplace_back( "layerOffsetWrite int(PushData0[1].w)" );

        fragModule._defines.emplace_back( "LAYERED" );
        fragModule._defines.emplace_back( "layer uint(PushData0[0].x)" );
        fragModule._defines.emplace_back( "size PushData0[0].yz" );
        fragModule._defines.emplace_back( "verticalBlur uint(PushData0[1].x)" );
        for ( const char* define : fragmentDefines )
        {
            fragModule._defines.emplace_back( define );
        }

        ShaderProgramDescriptor shaderDescriptor = {};
        shaderDescriptor._modules.push_back( vertModule );
        shaderDescriptor._modules.push_back( geomModule );
        shaderDescriptor._modules.push_back( fragModule );
        shaderDescriptor._globalDefines.emplace_back( Util::StringFormat( "GS_MAX_INVOCATIONS {}", invocationCount ) );

        ResourceDescriptor<ShaderProgram> blurShader( Util::StringFormat( "GaussBlur_{}_invocations", invocationCount ), shaderDescriptor );
        blurShader.waitForReady( true );
        shaderOut = CreateResource( blurShader );

        PipelineDescriptor pipelineDescriptor = {};
        pipelineDescriptor._stateBlock = _context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = shaderOut;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::POINTS;
        return _context.newPipeline( pipelineDescriptor );
    }

    RenderTargetHandle ShadowMapGenerator::allocateDrawBuffer( const char* name, const U8 msaaSamples ) const
    {
        const RenderTarget* rt = ShadowMap::getShadowMap( _type )._rt;
        const auto& texDescriptor = Get( rt->getAttachment( RTAttachmentType::COLOUR )->texture() )->descriptor();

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
            InternalRTAttachmentDescriptor{ colourDescriptor, BlurSampler(), RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
            InternalRTAttachmentDescriptor{ depthDescriptor, BlurSampler(), RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 }
        };
        desc._resolution = rt->getResolution();
        desc._name = name;
        desc._msaaSamples = msaaSamples;

        RenderTargetHandle handle = _context.renderTargetPool().allocateRT( desc );
        handle._rt->allowSkippedDraws( true );
        return handle;
    }

    SamplerDescriptor ShadowMapGenerator::BlurSampler() noexcept
    {
        SamplerDescriptor sampler{};
        sampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        sampler._mipSampling = TextureMipSampling::NONE;
        sampler._anisotropyLevel = 0u;
        return sampler;
    }

    void ShadowMapGenerator::SetBlurOffsets( const U16 resolution, PushConstantsStruct& constantsOut ) noexcept
    {
        // Twelve offsets, each half the previous one, packed in pairs from the third vector on.
        F32 offset = 1.f / resolution;
        for ( U8 i = 2u; i < 8u; ++i )
        {
            constantsOut.data[i / 4u]._vec[i % 4u].set( offset, offset, offset * 0.5f, offset * 0.5f );
            offset *= 0.25f;
        }
    }

    void ShadowMapGenerator::blurLayers( const RenderTargetHandle& blurBuffer, Pipeline* pipeline, PushConstantsStruct constants, const U16 layerOffset, const U16 layerCount, GFX::CommandBuffer& bufferInOut ) const
    {
        constexpr U8 colourSlot = to_base( RTColourAttachmentSlot::SLOT_0 );
        constexpr U8 depthSlot = to_base( ShadowMap::CSM_CASTER_DEPTH_SLOT );

        const RenderTargetHandle& shadowMap = ShadowMap::getShadowMap( _type );
        const bool hasCasterDepth = _type == ShadowType::CSM;

        for ( const bool vertical : { false, true } )
        {
            const RenderTargetHandle& source = vertical ? blurBuffer : shadowMap;

            GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = vertical ? "Shadow Blur Vertical" : "Shadow Blur Horizontal";

            GFX::BeginRenderPassCommand beginRenderPassCmd{};
            beginRenderPassCmd._target = vertical ? shadowMap._targetID : blurBuffer._targetID;
            beginRenderPassCmd._name = vertical ? "DO_SHADOW_BLUR_PASS_VERTICAL" : "DO_SHADOW_BLUR_PASS_HORIZONTAL";
            beginRenderPassCmd._clearDescriptor[colourSlot] = { DefaultColours::WHITE, !vertical };
            beginRenderPassCmd._descriptor._drawMask[colourSlot] = true;
            beginRenderPassCmd._descriptor._writeLayers[colourSlot]._layer._count = ALL_LAYERS;
            if ( hasCasterDepth )
            {
                beginRenderPassCmd._clearDescriptor[depthSlot] = { DefaultColours::WHITE, !vertical };
                beginRenderPassCmd._descriptor._drawMask[depthSlot] = true;
                beginRenderPassCmd._descriptor._writeLayers[depthSlot]._layer._count = ALL_LAYERS;
            }
            GFX::EnqueueCommand( bufferInOut, beginRenderPassCmd );

            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = pipeline;
            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                const auto& colourAtt = source._rt->getAttachment( RTAttachmentType::COLOUR );
                DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::TEX_0, ShaderStageVisibility::FRAGMENT );
                Set( binding._data, colourAtt->texture(), colourAtt->_descriptor._sampler );
                if ( hasCasterDepth )
                {
                    // The horizontal pass never reads binding 1, but the shared layout needs it filled.
                    const auto& depthAtt = source._rt->getAttachment( RTAttachmentType::COLOUR, ShadowMap::CSM_CASTER_DEPTH_SLOT );
                    DescriptorSetBinding& depthBinding = AddBinding( *cmd, PerDrawSlot::TEX_1, ShaderStageVisibility::FRAGMENT );
                    Set( depthBinding._data, depthAtt->texture(), depthAtt->_descriptor._sampler );
                }
            }

            // Direction, layer count, first layer read, first layer written
            constants.data[0]._vec[1].set( vertical ? 1.f : 0.f, to_F32( layerCount ), vertical ? 0.f : to_F32( layerOffset ), vertical ? to_F32( layerOffset ) : 0.f );
            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData = constants;

            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();

            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
            GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
        }
    }

    ShadowType ShadowMap::getShadowTypeForLightType( const LightType type ) noexcept
    {
        switch ( type )
        {
            case LightType::DIRECTIONAL: return ShadowType::CSM;
            case LightType::POINT: return ShadowType::CUBEMAP;
            case LightType::SPOT: return ShadowType::SINGLE;

            default:
            case LightType::COUNT: break;
        }

        return ShadowType::COUNT;
    }

    LightType ShadowMap::getLightTypeForShadowType( const ShadowType type ) noexcept
    {
        switch ( type )
        {
            case ShadowType::CSM: return LightType::DIRECTIONAL;
            case ShadowType::CUBEMAP: return LightType::POINT;
            case ShadowType::SINGLE: return LightType::SPOT;

            default:
            case ShadowType::COUNT: break;
        }

        return LightType::COUNT;
    }

    TextureDescriptor ShadowMap::CasterDepthDescriptor( const U16 layerCount ) noexcept
    {
        TextureDescriptor descriptor{};
        descriptor._texType = TextureType::TEXTURE_2D_ARRAY;
        descriptor._dataType = GFXDataFormat::UNSIGNED_SHORT;
        descriptor._baseFormat = GFXImageFormat::RED;
        descriptor._packing = GFXImagePacking::NORMALIZED;
        descriptor._layerCount = layerCount;
        descriptor._mipMappingState = MipMappingState::OFF;
        return descriptor;
    }

    SamplerDescriptor ShadowMap::CasterDepthSampler() noexcept
    {
        // Only gathered and fetched, never filtered.
        SamplerDescriptor sampler{};
        sampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        sampler._minFilter = TextureFilter::NEAREST;
        sampler._magFilter = TextureFilter::NEAREST;
        sampler._mipSampling = TextureMipSampling::NONE;
        sampler._anisotropyLevel = 0u;
        return sampler;
    }

    void ShadowMap::initShadowMaps( GFXDevice& context )
    {
        for ( U8 t = 0; t < to_base( ShadowType::COUNT ); ++t )
        {
            const ShadowType type = static_cast<ShadowType>(t);
            const U8 cameraCount = type == ShadowType::SINGLE ? 1 : type == ShadowType::CUBEMAP ? 6 : Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT;

            for ( U32 i = 0; i < cameraCount; ++i )
            {
                s_shadowCameras[t].emplace_back( Camera::CreateCamera( Util::StringFormat( "ShadowCamera_{}_{}", Names::shadowType[t], i ).c_str(), Camera::Mode::STATIC));
            }
        }

        Configuration::Rendering::ShadowMapping& settings = context.context().config().rendering.shadowMapping;

        settings.csm.shadowMapResolution = ShadowMapResolution( settings.csm.shadowMapResolution );

        // Start with the smallest layout. updateCSMLayout grows it when local players join.
        s_csmLayout = RequiredCSMLayout( context.context().config(), 1u, 1u );
        const U16 csmLayerCount = s_csmLayout.layerCount();
        Console::printfn( "[ShadowMap] CSM slots: {}, cascades per slot: {}, resolution: {}",
                          s_csmLayout._slotCount, s_csmLayout._cascadesPerSlot, s_csmLayout._resolution );
        settings.spot.shadowMapResolution = ShadowMapResolution( settings.spot.shadowMapResolution );
        settings.point.shadowMapResolution = ShadowMapResolution( settings.point.shadowMapResolution );

        SamplerDescriptor shadowMapSampler = {};
        shadowMapSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        shadowMapSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        shadowMapSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;

        SamplerDescriptor shadowMapSamplerCache = {};
        shadowMapSamplerCache._wrapU = TextureWrap::CLAMP_TO_EDGE;
        shadowMapSamplerCache._wrapV = TextureWrap::CLAMP_TO_EDGE;
        shadowMapSamplerCache._wrapW = TextureWrap::CLAMP_TO_EDGE;
        shadowMapSamplerCache._magFilter = TextureFilter::LINEAR;
        shadowMapSamplerCache._minFilter = TextureFilter::LINEAR;
        shadowMapSamplerCache._mipSampling = TextureMipSampling::NONE;
        shadowMapSamplerCache._anisotropyLevel = 0u;

        for ( auto& generator : s_shadowMapGenerators )
        {
            generator.reset();
        }
        s_worldAOGenerators = {};
        // World AO renders in the shadow stage, which only runs while shadow mapping is enabled.
        if ( settings.enabled )
        {
            s_worldAOGenerators[0] = std::make_unique<WorldAOGenerator>( context, PlayerIndex{ 0u } );
        }

        for ( U8 i = 0; i < to_U8( ShadowType::COUNT ); ++i )
        {
            switch ( static_cast<ShadowType>(i) )
            {
                case ShadowType::CSM:
                case ShadowType::SINGLE:
                {
                    const bool isCSM = i == to_U8( ShadowType::CSM );
                    if ( isCSM && !settings.enabled && !settings.csm.enabled )
                    {
                        continue;
                    }
                    if ( !isCSM && !settings.spot.enabled )
                    {
                        continue;
                    }

                    shadowMapSampler._anisotropyLevel = isCSM ? settings.csm.maxAnisotropicFilteringLevel : settings.spot.maxAnisotropicFilteringLevel;

                    // Default filters, LINEAR is OK for this
                    TextureDescriptor shadowMapDescriptor{};
                    shadowMapDescriptor._dataType        = isCSM ? GFXDataFormat::FLOAT_32 : GFXDataFormat::FLOAT_16;
                    shadowMapDescriptor._texType         = TextureType::TEXTURE_2D_ARRAY;
                    shadowMapDescriptor._baseFormat      = GFXImageFormat::RG;
                    shadowMapDescriptor._packing         = GFXImagePacking::UNNORMALIZED;
                    shadowMapDescriptor._mipMappingState = MipMappingState::MANUAL;
                    shadowMapDescriptor._layerCount      = isCSM ? csmLayerCount : Config::Lighting::MAX_SHADOW_CASTING_SPOT_LIGHTS;

                    RenderTargetDescriptor desc = {};
                    desc._resolution.set( isCSM ? s_csmLayout._resolution : to_U16( settings.spot.shadowMapResolution ) );
                    {
                        desc._attachments = 
                        {
                            InternalRTAttachmentDescriptor{ shadowMapDescriptor, shadowMapSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
                        };
                        if ( isCSM )
                        {
                            TextureDescriptor casterDepthDescriptor = CasterDepthDescriptor( shadowMapDescriptor._layerCount );
                            desc._attachments.emplace_back( casterDepthDescriptor, CasterDepthSampler(), RTAttachmentType::COLOUR, CSM_CASTER_DEPTH_SLOT );
                        }

                        desc._name = isCSM ? "CSM_ShadowMap" : "Single_ShadowMap";
                        s_shadowMaps[i] = context.renderTargetPool().allocateRT( desc );
                        s_shadowMaps[i]._rt->allowSkippedDraws( true );
                    }
                    {
                        TextureDescriptor shadowMapCacheDescriptor = shadowMapDescriptor;
                        shadowMapCacheDescriptor._mipMappingState = MipMappingState::OFF;

                        desc._name = isCSM ? "CSM_ShadowMap_StaticCache" : "Single_ShadowMap_StaticCache";
                        shadowMapCacheDescriptor._layerCount = shadowMapDescriptor._layerCount;
                        TextureDescriptor depthDescriptor{};
                        depthDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
                        depthDescriptor._dataType = GFXDataFormat::UNSIGNED_INT;
                        depthDescriptor._baseFormat = GFXImageFormat::RED;
                        depthDescriptor._packing = GFXImagePacking::DEPTH;
                        depthDescriptor._layerCount = shadowMapCacheDescriptor._layerCount;
                        depthDescriptor._mipMappingState = MipMappingState::OFF;
                        desc._attachments =
                        {
                            InternalRTAttachmentDescriptor{shadowMapCacheDescriptor, shadowMapSamplerCache, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0, false},
                            InternalRTAttachmentDescriptor{depthDescriptor, shadowMapSamplerCache, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0, false}
                        };
                        desc._msaaSamples = isCSM ? settings.csm.MSAASamples : settings.spot.MSAASamples;
                        s_shadowMapCaches[i] = context.renderTargetPool().allocateRT( desc );
                        s_shadowMapCaches[i]._rt->allowSkippedDraws( true );
                    }
                    if ( isCSM )
                    {
                        s_shadowMapGenerators[i] = std::make_unique<CascadedShadowMapsGenerator>( context );
                    }
                    else
                    {
                        s_shadowMapGenerators[i] = std::make_unique<SingleShadowMapGenerator>( context );
                    }

                    s_shadowMapLifetime[i].resize( shadowMapDescriptor._layerCount );
                } break;
                case ShadowType::CUBEMAP:
                {
                    if ( !settings.point.enabled )
                    {
                        continue;
                    }

                    TextureDescriptor colourMapDescriptor{};
                    colourMapDescriptor._texType = TextureType::TEXTURE_CUBE_ARRAY;
                    colourMapDescriptor._dataType = GFXDataFormat::FLOAT_16;
                    colourMapDescriptor._baseFormat = GFXImageFormat::RG;
                    colourMapDescriptor._packing = GFXImagePacking::UNNORMALIZED;
                    colourMapDescriptor._layerCount = Config::Lighting::MAX_SHADOW_CASTING_POINT_LIGHTS;
                    colourMapDescriptor._mipMappingState = MipMappingState::MANUAL;
                    shadowMapSampler._mipSampling = TextureMipSampling::NONE;
                    shadowMapSampler._anisotropyLevel = 0u;

                    TextureDescriptor depthDescriptor{};
                    depthDescriptor._texType = TextureType::TEXTURE_CUBE_ARRAY;
                    depthDescriptor._dataType = GFXDataFormat::UNSIGNED_INT;
                    depthDescriptor._baseFormat = GFXImageFormat::RED;
                    depthDescriptor._packing = GFXImagePacking::DEPTH;
                    depthDescriptor._layerCount = colourMapDescriptor._layerCount;
                    depthDescriptor._mipMappingState = MipMappingState::MANUAL;

                    RenderTargetDescriptor desc = {};

                    desc._resolution.set( to_U16( settings.point.shadowMapResolution ) );
                    {
                        desc._name = "Cube_ShadowMap";
                        desc._attachments = 
                        {
                            InternalRTAttachmentDescriptor{ colourMapDescriptor, shadowMapSampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0},
                            InternalRTAttachmentDescriptor{ depthDescriptor, shadowMapSampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 },
                        };
                        s_shadowMaps[i] = context.renderTargetPool().allocateRT( desc );
                        s_shadowMaps[i]._rt->allowSkippedDraws( true );
                    }
                    {
                        TextureDescriptor shadowMapCacheDescriptor = colourMapDescriptor;
                        shadowMapCacheDescriptor._mipMappingState = MipMappingState::OFF;

                        desc._attachments = 
                        {
                            InternalRTAttachmentDescriptor{ shadowMapCacheDescriptor, shadowMapSamplerCache, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 },
                            InternalRTAttachmentDescriptor{ depthDescriptor, shadowMapSampler, RTAttachmentType::DEPTH, RTColourAttachmentSlot::SLOT_0 },
                        };

                        desc._name = "Cube_ShadowMap_StaticCache";
                        s_shadowMapCaches[i] = context.renderTargetPool().allocateRT( desc );
                        s_shadowMapCaches[i]._rt->allowSkippedDraws( true );
                    }

                    s_shadowMapGenerators[i] = std::make_unique<CubeShadowMapGenerator>( context );
                    s_shadowMapLifetime[i].resize( colourMapDescriptor._layerCount );
                } break;
                default:
                case ShadowType::COUNT: break;
            }
        }
    }

    void ShadowMap::destroyShadowMaps( GFXDevice& context )
    {
        {
            LockGuard<Mutex> lock( s_shadowPreviewLock );
            setDebugViewLightLocked( context, nullptr );
            DestroyResource( s_layeredPreviewShader );
            DestroyResource( s_cubePreviewShader );
        }

        for ( U8 t = 0u; t < to_base( ShadowType::COUNT ); ++t )
        {
            for ( auto& camera : s_shadowCameras[t] )
            {
                Camera::DestroyCamera( camera );
            }
            s_shadowCameras[t].clear();
        }

        // A start that failed before the shadow maps were created may not have a render target pool either
        for ( auto* handles : { &s_shadowMaps, &s_shadowMapCaches } )
        {
            for ( RenderTargetHandle& handle : *handles )
            {
                if ( handle._rt != nullptr )
                {
                    DIVIDE_EXPECTED_CALL( context.renderTargetPool().deallocateRT( handle ) );
                }
            }
        }

        for ( auto& generator : s_shadowMapGenerators )
        {
            generator.reset();
        }
        s_worldAOGenerators = {};
    }

    void ShadowMap::reset()
    {
        LockGuard<Mutex> w_lock( s_shadowMapUsageLock );
        for (LayerLifetimeMask& lifetimeMask : s_shadowMapLifetime)
        {
            for ( auto& mast : lifetimeMask )
            {
                mast._lifetime = MAX_SHADOW_FRAME_LIFETIME;
                mast._lightGUID = -1;
                mast._contentLayers = 0u;
            }
        }
    }

    void ShadowMap::resetShadowMaps( )
    {
        LockGuard<Mutex> w_lock( s_shadowMapUsageLock );
        for ( U32 i = 0u; i < to_base( ShadowType::COUNT ); ++i )
        {
            s_shadowPassIndex[i] = 0u;
        }
        for ( LayerLifetimeMask& lifetimePerType : s_shadowMapLifetime )
        {
            for ( ShadowLayerData& lifetime : lifetimePerType )
            {
                if ( lifetime._lifetime < MAX_SHADOW_FRAME_LIFETIME )
                {
                    ++lifetime._lifetime;
                }
            }
        }
    }

    void ShadowMap::bindShadowMaps( const PlayerIndex playerPass, GFX::CommandBuffer& bufferInOut )
    {
        constexpr std::array<PerFrameSlot, to_base( ShadowType::COUNT )> shadowBindSlots
        {
            PerFrameSlot::SHADOW_SINGLE,  // SINGLE
            PerFrameSlot::SHADOW_LAYERED, // CSM
            PerFrameSlot::SHADOW_CUBE     // CUBEMAP
        };

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );

        for ( U8 i = 0u; i < to_base( ShadowType::COUNT ); ++i )
        {
            RenderTargetHandle& sm = s_shadowMaps[i];
            if ( sm._rt == nullptr )
            {
                continue;
            }

            const ShadowType shadowType = static_cast<ShadowType>(i);
            RTAttachment* shadowTexture = sm._rt->getAttachment( RTAttachmentType::COLOUR );
            DescriptorSetBinding& binding = AddBinding( *cmd, shadowBindSlots[i], ShaderStageVisibility::FRAGMENT );
            Set( binding._data, shadowTexture->texture(), shadowTexture->_descriptor._sampler );

            if ( shadowType == ShadowType::CSM )
            {
                RTAttachment* casterDepth = sm._rt->getAttachment( RTAttachmentType::COLOUR, CSM_CASTER_DEPTH_SLOT );
                DescriptorSetBinding& depthBinding = AddBinding( *cmd, PerFrameSlot::CSM_CASTER_DEPTH, ShaderStageVisibility::FRAGMENT );
                Set( depthBinding._data, casterDepth->texture(), casterDepth->_descriptor._sampler );
            }
        }

        if ( const auto& generator = s_worldAOGenerators[playerPass]; generator != nullptr )
        {
            RTAttachment* worldAODepth = generator->target()._rt->getAttachment( RTAttachmentType::DEPTH );
            DescriptorSetBinding& worldAOBinding = AddBinding( *cmd, PerFrameSlot::WORLD_AO, ShaderStageVisibility::FRAGMENT );
            Set( worldAOBinding._data, worldAODepth->texture(), worldAODepth->_descriptor._sampler );
        }

        DescriptorSetBinding& binding = AddBinding( *cmd, PerFrameSlot::LIGHT_SHADOW, ShaderStageVisibility::FRAGMENT );
        Set( binding._data, LightPool::ShadowBuffer(), { 0u, 1u } );
    }

    void ShadowMap::freeShadowMapOffset( const Light& light, const U8 firstView )
    {
        const ShadowType sType = getShadowTypeForLightType( light.getLightType() );

        LockGuard<Mutex> w_lock( s_shadowMapUsageLock );
        LayerLifetimeMask& layers = s_shadowMapLifetime[to_U32( sType )];
        ReleaseShadowViews( layers, light.getGUID(), firstView, light.shadowViewCount(), MAX_SHADOW_FRAME_LIFETIME );
    }

    bool ShadowMap::tryReuseShadowMaps( const Light& light )
    {
        LockGuard<Mutex> w_lock( s_shadowMapUsageLock );
        return tryReuseShadowMapsLocked( light );
    }

    bool ShadowMap::tryReuseShadowMapsLocked( const Light& light )
    {
        const U16        offset       = light.getShadowArrayOffset();
        const ShadowType shadowType   = getShadowTypeForLightType( light.getLightType() );
        const U32        contentCount = getLightLayerRequirements( light );

        const size_t reservationCount = ShadowReservationCount( contentCount,
                                                                s_csmLayout._cascadesPerSlot,
                                                                shadowType == ShadowType::CSM );
        if ( offset == ALL_LAYERS || reservationCount == 0u )
        {
            return false;
        }

        LayerLifetimeMask& lifetimeMask = s_shadowMapLifetime[to_U32( shadowType )];
        return TryReuseShadowLayers( lifetimeMask, LayerOwner( light ), offset, reservationCount, contentCount );
    }

    bool ShadowMap::commitLayerRange( Light& light )
    {
        const ShadowType shadowType   = getShadowTypeForLightType( light.getLightType() );
        const U32        contentCount = getLightLayerRequirements( light );
        DIVIDE_ASSERT( shadowType != ShadowType::CSM || contentCount <= s_csmLayout._cascadesPerSlot,
                       "Directional light exceeds the cascade count of the CSM slots." );

        const size_t reservationCount = ShadowReservationCount( contentCount,
                                                                s_csmLayout._cascadesPerSlot,
                                                                shadowType == ShadowType::CSM );
        if ( reservationCount == 0u ) [[unlikely]]
        {
            return false;
        }

        const U16 crtArrayOffset = light.getShadowArrayOffset();

        LockGuard<Mutex> w_lock( s_shadowMapUsageLock );
        LayerLifetimeMask& lifetimeMask = s_shadowMapLifetime[to_U32( shadowType )];
        if ( crtArrayOffset != ALL_LAYERS ) [[likely]]
        {
            if ( tryReuseShadowMapsLocked( light ) ) [[likely]]
            {
                return true;
            }
            ReleaseShadowLayers( lifetimeMask, LayerOwner( light ), MAX_SHADOW_FRAME_LIFETIME );
            light.setShadowArrayOffset( ALL_LAYERS );
        }
        size_t offset = FindAvailableShadowLayers( lifetimeMask, reservationCount, MAX_SHADOW_FRAME_LIFETIME );
        if ( offset == lifetimeMask.size() )
        {
            // Layers not used recently can be reclaimed before their cache lifetime expires. Every player pass ages the
            // layers, so a directional layer must miss a whole frame of passes: another player may hold it this frame.
            const U16 unusedPasses = shadowType == ShadowType::CSM ? to_U16( Config::MAX_LOCAL_PLAYER_COUNT + 1u ) : 1u;
            offset = FindAvailableShadowLayers( lifetimeMask, reservationCount, unusedPasses );
        }
        if ( offset == lifetimeMask.size() )
        {
            return false;
        }

        for ( size_t i = offset; i < offset + reservationCount; ++i )
        {
            lifetimeMask[i]._lifetime = 0u;
            lifetimeMask[i]._lightGUID = LayerOwner( light );
            lifetimeMask[i]._contentLayers = to_U16( contentCount );
        }
        light.setShadowArrayOffset( to_U16( offset ) );
        return true;
    }

    CSMSlotLayout ShadowMap::RequiredCSMLayout( const Configuration& config, const U32 directionalLights, const U8 localPlayers ) noexcept
    {
        const auto& csm = config.rendering.shadowMapping.csm;
        return ComputeCSMSlotLayout( to_U8( std::min( directionalLights, U32{ Config::Lighting::MAX_SHADOW_CASTING_DIRECTIONAL_LIGHTS } ) ),
                                     std::min( localPlayers, Config::MAX_LOCAL_PLAYER_COUNT ),
                                     CSMCascadeCount( csm.splitCount, Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT ),
                                     ShadowMapResolution( csm.shadowMapResolution ),
                                     Config::Lighting::MIN_CSM_SLOTS,
                                     Config::Lighting::MIN_CSM_SLOT_RESOLUTION );
    }

    bool ShadowMap::updateCSMLayout( GFXDevice& context, const CSMSlotLayout& layout )
    {
        constexpr U8 csmIndex = to_base( ShadowType::CSM );
        if ( layout == s_csmLayout || s_shadowMaps[csmIndex]._rt == nullptr )
        {
            return false;
        }
        DIVIDE_ASSERT( layout.layerCount() <= CSM_LAYER_COUNT && layout._resolution > 0u );

        Console::printfn( "[ShadowMap] CSM slots: {} -> {}, cascades per slot: {} -> {}, resolution: {} -> {}",
                          s_csmLayout._slotCount, layout._slotCount,
                          s_csmLayout._cascadesPerSlot, layout._cascadesPerSlot,
                          s_csmLayout._resolution, layout._resolution );
        s_csmLayout = layout;

        {
            LockGuard<Mutex> w_lock( s_shadowMapUsageLock );
            const U16 layerCount = layout.layerCount();
            bool usable = s_shadowMaps[csmIndex]._rt->resizeLayers( layout._resolution, layout._resolution, layerCount );
            usable = s_shadowMapCaches[csmIndex]._rt->resizeLayers( layout._resolution, layout._resolution, layerCount ) && usable;

            // Every reservation is dropped: the callers clear the lights' offsets to match.
            LayerLifetimeMask& lifetimeMask = s_shadowMapLifetime[csmIndex];
            lifetimeMask.clear();
            lifetimeMask.resize( layerCount );

            if ( s_shadowMapGenerators[csmIndex] != nullptr )
            {
                usable = static_cast<CascadedShadowMapsGenerator&>( *s_shadowMapGenerators[csmIndex] ).updateLayout( layout ) && usable;
            }
            if ( !usable )
            {
                Console::errorfn( "[ShadowMap] Failed to recreate the CSM targets with {} layers of {} x {}. "
                                  "Directional shadows may be wrong. Try a lower shadowMapResolution.",
                                  layerCount, layout._resolution, layout._resolution );
            }
        }

        // The preview holds the replaced textures and layer offsets. Selecting the light again shows the new ones.
        LockGuard<Mutex> previewLock( s_shadowPreviewLock );
        if ( s_shadowPreviewLight != nullptr && s_shadowPreviewLight->getLightType() == LightType::DIRECTIONAL )
        {
            setDebugViewLightLocked( context, nullptr );
        }
        return true;
    }

    I64 ShadowMap::LayerOwner( const Light& light ) noexcept
    {
        return ShadowLayerOwner( light.getGUID(), light.shadowView(), Config::MAX_LOCAL_PLAYER_COUNT );
    }

    U32 ShadowMap::getLightLayerRequirements( const Light& light )
    {
        switch ( light.getLightType() )
        {
            case LightType::DIRECTIONAL: return to_U32( static_cast<const DirectionalLightComponent&>(light).csmSplitCount() );
            case LightType::SPOT:
            case LightType::POINT: return 1u;

            default:
            case LightType::COUNT: break;
        }

        return 0u;
    }

    bool ShadowMap::markShadowMapsUsed( Light& light )
    {
        if ( !commitLayerRange( light ) )
        {
            Console::errorfn( "Unable to allocate shadow layers for light [{}] (requested {}).",
                              light.getGUID(), getLightLayerRequirements( light ) );
            return false;
        }

        return true;
    }

    bool ShadowMap::generateShadowMaps( const Camera& playerCamera,
                                        Light& light,
                                        ShadowRefreshFeedback& feedbackOut,
                                        GFX::CommandBuffer& bufferInOut,
                                        GFX::MemoryBarrierCommand& memCmdInOut,
                                        const ShadowRefreshPlan& refreshPlan,
                                        U32& refreshedLayersOut )
    {
        refreshedLayersOut = 0u;
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const U8 shadowTypeIdx = to_base( getShadowTypeForLightType( light.getLightType() ) );
        if ( s_shadowMapGenerators[shadowTypeIdx] == nullptr ) [[unlikely]]
        {
            Console::errorfn( "Missing shadow generator for light [{}] (shadow type {}).", light.getGUID(), shadowTypeIdx );
            return false;
        }

        if ( markShadowMapsUsed( light ) ) [[likely]]
        {
            refreshedLayersOut = s_shadowMapGenerators[shadowTypeIdx]->render( playerCamera,                       //playerCamera
                                                                               light,                              //light
                                                                               s_shadowPassIndex[shadowTypeIdx]++, //lightIndex
                                                                               feedbackOut,                        //feedbackOut
                                                                               bufferInOut,                        //bufferInOut
                                                                               memCmdInOut,                        //memCmdInOut
                                                                               refreshPlan );                      //refreshPlan
            return true;
        }

        return false;
    }

    U32 ShadowMap::writeDirectionalShadows( const Configuration& config, const DirectionalShadowSources& sources, DirectionalShadowData& dataOut ) noexcept
    {
        const auto& settings = config.rendering.shadowMapping.csm;
        U32 contributors = 0u;
        for ( size_t i = 0u; i < sources.size(); ++i )
        {
            CSMShadowProperties& target = dataOut[i];
            const DirectionalLightComponent* light = sources[i]._light;
            if ( light == nullptr )
            {
                // The march checks every slot, including those vacated since the previous frame.
                target._scattering = VECTOR4_ZERO;
                continue;
            }

            const Light::ShadowProperties& properties = light->getShadowProperties();
            const F32 sourceAngle = settings.softShadows ? light->shadowSourceAngle() : 0.f;
            const U8 coarsestSplit = to_U8( std::clamp( to_I32( light->csmSplitCount() ) - 1, 0, to_I32( Config::Lighting::MAX_CSM_SPLITS_PER_LIGHT ) - 1 ) );
            const F32 texelsPerMetre = DirectionalLightComponent::CascadeTexelsPerMetre( properties._lightVP[coarsestSplit], s_csmLayout._resolution );

            target._details = properties._lightDetails;
            target._softness = DirectionalLightComponent::ShadowSoftness( Angle::DEGREES_F{ sourceAngle }, texelsPerMetre );
            // Only the blur writes the caster depths.
            target._softness.w = settings.enableBlurring ? 1.f : 0.f;
            target._direction = { light->directionCache(), sources[i]._shadedByClouds ? 1.f : 0.f };
            target._scattering = VolumetricScattering::LightScattering( light->volumetricScattering(), light->getDiffuseColour(),
                                                                        sources[i]._intensity, light->volumetricIntensity() );
            if ( target._scattering.w > 0.f )
            {
                ++contributors;
            }
            std::copy_n( properties._lightPosition.begin(), target._position.size(), target._position.begin() );
            std::copy_n( properties._lightVP.begin(), target._vpMatrix.size(), target._vpMatrix.begin() );
        }
        return contributors;
    }

    void ShadowMap::finishShadowMaps()
    {
        for (auto& generator : s_shadowMapGenerators)
        {
            if (generator != nullptr)
            {
                generator->finishRender();
            }
        }
    }

    void ShadowMap::updateWorldAOViews( GFXDevice& context, const U8 localPlayerCount )
    {
        // Without a first one, shadow mapping was off when the shadow maps were created
        for ( PlayerIndex i = 1u; i < s_worldAOGenerators.size() && s_worldAOGenerators[0] != nullptr; ++i )
        {
            auto& generator = s_worldAOGenerators[i];
            if ( i >= localPlayerCount )
            {
                generator.reset();
            }
            else if ( generator == nullptr )
            {
                generator = std::make_unique<WorldAOGenerator>( context, i );
            }
        }
    }

    const WorldAOLevelData& ShadowMap::generateWorldAO( const PlayerIndex playerPass, const WorldAOCacheKey& key, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        const auto& generator = s_worldAOGenerators[playerPass];
        DIVIDE_ASSERT( generator != nullptr, "World AO needs shadow mapping enabled when the shadow maps are created." );
        return generator->generate( key, bufferInOut, memCmdInOut );
    }

    const RenderTargetHandle& ShadowMap::getShadowMap( const LightType type )
    {
        return getShadowMap( getShadowTypeForLightType( type ) );
    }

    const RenderTargetHandle& ShadowMap::getShadowMapCache( const LightType type )
    {
        return getShadowMapCache( getShadowTypeForLightType( type ) );
    }
    const RenderTargetHandle& ShadowMap::getShadowMap( const ShadowType type )
    {
        return s_shadowMaps[to_base( type )];
    }

    const RenderTargetHandle& ShadowMap::getShadowMapCache( const ShadowType type )
    {
        return s_shadowMapCaches[to_base( type )];
    }

    void ShadowMap::setMSAASampleCount( const ShadowType type, const U8 sampleCount )
    {
        if ( s_shadowMapGenerators[to_base( type )] != nullptr )
        {
            s_shadowMapGenerators[to_base( type )]->updateMSAASampleCount( sampleCount );
        }
    }

    bool ShadowMap::prepareDebugViewShader( const LightType type )
    {
        if ( type == LightType::COUNT )
        {
            Console::errorfn( "[Shadow Preview] Cannot preview an invalid light type." );
            return false;
        }

        const bool cubemap = type == LightType::POINT;
        {
            LockGuard<Mutex> lock( s_shadowPreviewLock );
            if ( (cubemap ? s_cubePreviewShader : s_layeredPreviewShader) != INVALID_HANDLE<ShaderProgram> )
            {
                return true;
            }
        }

        Handle<ShaderProgram> created = CreateShadowPreviewShader( cubemap );
        if ( created == INVALID_HANDLE<ShaderProgram> )
        {
            Console::errorfn( "[Shadow Preview] Failed to load the shadow preview shader." );
            return false;
        }

        {
            LockGuard<Mutex> lock( s_shadowPreviewLock );
            Handle<ShaderProgram>& cached = cubemap ? s_cubePreviewShader : s_layeredPreviewShader;
            if ( cached == INVALID_HANDLE<ShaderProgram> )
            {
                cached = created;
                created = INVALID_HANDLE<ShaderProgram>;
            }
        }
        DestroyResource( created );
        return true;
    }

    void ShadowMap::setDebugViewLight( GFXDevice& context, Light* light )
    {
        LockGuard<Mutex> lock( s_shadowPreviewLock );
        setDebugViewLightLocked( context, light );
    }

    void ShadowMap::clearDebugViewLight( GFXDevice& context, const Light* light )
    {
        LockGuard<Mutex> lock( s_shadowPreviewLock );
        if ( light != nullptr && s_shadowPreviewLight == light )
        {
            setDebugViewLightLocked( context, nullptr );
        }
    }

    void ShadowMap::setDebugViewLightLocked( GFXDevice& context, Light* light )
    {
        if ( light == s_shadowPreviewLight )
        {
            return;
        }

        if ( !s_debugViews.empty() )
        {
            for ( const DebugView_ptr& view : s_debugViews )
            {
                context.removeDebugView( view.get() );
            }
            s_debugViews.clear();
        }

        s_shadowPreviewLight = light;

        if ( light != nullptr && light->castsShadows() )
        {
            const LightType lightType = light->getLightType();
            if ( lightType == LightType::COUNT )
            {
                Console::errorfn( "[Shadow Preview] Cannot preview an invalid light type." );
                s_shadowPreviewLight = nullptr;
                return;
            }
            const Handle<ShaderProgram> previewShader = lightType == LightType::POINT ? s_cubePreviewShader : s_layeredPreviewShader;
            if ( previewShader == INVALID_HANDLE<ShaderProgram> )
            {
                Console::errorfn( "[Shadow Preview] Failed to load the shadow preview shader." );
                s_shadowPreviewLight = nullptr;
                return;
            }

            switch ( lightType )
            {
                case LightType::DIRECTIONAL:
                {
                    const U8 splitCount = static_cast<DirectionalLightComponent&>(*light).csmSplitCount();

                    constexpr I16 Base = 2;
                    for ( U8 i = 0; i < splitCount; ++i )
                    {
                        DebugView_ptr shadow = std::make_shared<DebugView>( to_I16( I16_MAX - 1 - splitCount + i ) );
                        shadow->_texture = getShadowMap( LightType::DIRECTIONAL )._rt->getAttachment( RTAttachmentType::COLOUR )->texture();
                        shadow->_sampler = getShadowMap( LightType::DIRECTIONAL )._rt->getAttachment( RTAttachmentType::COLOUR )->_descriptor._sampler;
                        shadow->_shader = previewShader;
                        shadow->_shaderData.set( _ID( "layer" ), PushConstantType::INT, to_I32( i ) + to_I32( light->getShadowArrayOffset() ) );
                        shadow->_groupID = Base + to_I16( light->shadowPropertyIndex() );
                        shadow->_enabled = true;
                        Util::StringFormatTo( shadow->_name, "CSM_{}", i + light->getShadowArrayOffset() );
                        s_debugViews.push_back( shadow );
                    }
                } break;
                case LightType::SPOT:
                {
                    constexpr I16 Base = 22;

                    DebugView_ptr shadow = std::make_shared<DebugView>( to_I16( I16_MAX - 1 ) );
                    shadow->_texture = getShadowMap( LightType::SPOT )._rt->getAttachment( RTAttachmentType::COLOUR )->texture();
                    shadow->_sampler = getShadowMap( LightType::SPOT )._rt->getAttachment( RTAttachmentType::COLOUR )->_descriptor._sampler;
                    shadow->_shader = previewShader;
                    shadow->_shaderData.set( _ID( "layer" ), PushConstantType::INT, to_I32( light->getShadowArrayOffset() ) );
                    shadow->_enabled = true;
                    shadow->_groupID = Base + to_I16( light->shadowPropertyIndex() );
                    Util::StringFormatTo( shadow->_name, "SM_{}", light->getShadowArrayOffset() );
                    s_debugViews.push_back( shadow );
                }break;
                case LightType::POINT:
                {
                    constexpr I16 Base = 222;

                    for ( U8 i = 0u; i < 6u; ++i )
                    {
                        DebugView_ptr shadow = std::make_shared<DebugView>( to_I16( I16_MAX - 1 - 6 + i ) );
                        shadow->_texture = getShadowMap( LightType::POINT )._rt->getAttachment( RTAttachmentType::COLOUR )->texture();
                        shadow->_sampler = getShadowMap( LightType::POINT )._rt->getAttachment( RTAttachmentType::COLOUR )->_descriptor._sampler;
                        shadow->_shader = previewShader;
                        shadow->_shaderData.set( _ID( "layer" ), PushConstantType::INT, to_I32( light->getShadowArrayOffset() ) );
                        shadow->_shaderData.set( _ID( "face" ), PushConstantType::INT, to_I32( i ) );
                        shadow->_groupID = Base + to_I16( light->shadowPropertyIndex() );
                        shadow->_enabled = true;
                        Util::StringFormatTo( shadow->_name, "CubeSM_{}_face_{}", light->getShadowArrayOffset(), i );
                        s_debugViews.push_back( shadow );
                    }
                } break;

                default:
                case LightType::COUNT: break;
            }

            for ( const DebugView_ptr& view : s_debugViews )
            {
                context.addDebugView( view );
            }
        }
    }
} //namespace Divide
