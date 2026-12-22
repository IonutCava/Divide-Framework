// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/PlanarReflectionFilter.h"

#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Headers/Pipeline.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"

namespace Divide
{
    namespace
    {
        constexpr U32 GROUP_SIZE = Config::PlanarFilter::GROUP_SIZE;

        [[nodiscard]] vec2<U16> SourceResolution( const vec2<U16> planarResolution ) noexcept
        {
            return vec2<U16>{ to_U16( std::max( planarResolution.width / 2u, 1u ) ), to_U16( std::max( planarResolution.height / 2u, 1u ) ) };
        }

        void ChangeLayout( const ImageView& view, const ImageUsage from, const ImageUsage to, GFX::CommandBuffer& bufferInOut )
        {
            GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
            {
                ._targetView   = view,
                ._sourceLayout = from,
                ._targetLayout = to
            } );
        }

        /// Writes the texels 'area' (x, y, width, height) of 'target' with the bound pipeline, reading 'source' and, if set, 'depth'
        void Dispatch( const RTAttachment& source,
                       const RTAttachment* depth,
                       const ImageView& target,
                       const Rect<I32>& area,
                       const PushConstantsStruct& pushConstants,
                       GFX::CommandBuffer& bufferInOut )
        {
            ChangeLayout( target, ImageUsage::SHADER_READ, ImageUsage::SHADER_WRITE, bufferInOut );
            {
                auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
                cmd->_usage = DescriptorSetUsage::PER_DRAW;
                Set( AddBinding( cmd->_set, PerDrawSlot::TEX_0, ShaderStageVisibility::COMPUTE )._data, source.texture(), source._descriptor._sampler );
                if ( depth != nullptr )
                {
                    Set( AddBinding( cmd->_set, PerDrawSlot::TEX_1, ShaderStageVisibility::COMPUTE )._data, depth->texture(), depth->_descriptor._sampler );
                }
                Set( AddBinding( cmd->_set, PerDrawSlot::IMAGE_0, ShaderStageVisibility::COMPUTE )._data, target, ImageUsage::SHADER_WRITE );
            }
            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData = pushConstants;
            GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize =
            {
                (to_U32( area.z ) + GROUP_SIZE - 1u) / GROUP_SIZE,
                (to_U32( area.w ) + GROUP_SIZE - 1u) / GROUP_SIZE,
                1u
            };
            ChangeLayout( target, ImageUsage::SHADER_WRITE, ImageUsage::SHADER_READ, bufferInOut );
        }
    }

    PlanarReflectionFilter::PlanarReflectionFilter( GFXDevice& context, std::atomic_uint& loadTasks )
        : _context( context )
    {
        const auto createProgram = [&context, &loadTasks]( const char* variant, const char* name, Handle<ShaderProgram>& shaderOut, Pipeline*& pipelineOut )
        {
            ShaderModuleDescriptor computeModule = {};
            computeModule._moduleType = ShaderType::COMPUTE;
            computeModule._sourceFile = "planarReflectionFilter.glsl";
            computeModule._variant = variant;
            computeModule._defines.emplace_back( Util::StringFormat( "LOCAL_SIZE {}", GROUP_SIZE ) );
            computeModule._defines.emplace_back( Util::StringFormat( "NUM_SAMPLES {}u", Config::PlanarFilter::SAMPLE_COUNT ) );
            computeModule._defines.emplace_back( "texelOffset ivec2(PushData0[0].xy)" );
            computeModule._defines.emplace_back( "planeDistance PushData0[0].z" );
            computeModule._defines.emplace_back( "coveredArea PushData0[1]" );
            computeModule._defines.emplace_back( "planeNormalV PushData0[2].xyz" );
            computeModule._defines.emplace_back( "filterLevel PushData0[2].w" );
            computeModule._defines.emplace_back( "tanHalfFoV PushData0[3].xy" );
            computeModule._defines.emplace_back( "zPlanes PushData0[3].zw" );

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( computeModule );

            ResourceDescriptor<ShaderProgram> shaderResource( name, shaderDescriptor );
            shaderResource.waitForReady( false );
            shaderOut = CreateResource( shaderResource, loadTasks );

            PipelineDescriptor pipelineDescriptor = {};
            pipelineDescriptor._stateBlock = context.get2DStateBlock();
            pipelineDescriptor._shaderProgramHandle = shaderOut;
            pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
            pipelineOut = context.newPipeline( pipelineDescriptor );
        };

        createProgram( "Resample", "PlanarReflectionResample", _resampleShader, _resamplePipeline );
        createProgram( "Filter", "PlanarReflectionFilter", _filterShader, _filterPipeline );
    }

    PlanarReflectionFilter::~PlanarReflectionFilter()
    {
        DestroyResource( _resampleShader );
        DestroyResource( _filterShader );

        const auto release = [this]( RenderTargetHandle& handle )
        {
            if ( handle._rt != nullptr )
            {
                DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT( handle ) );
            }
        };
        for ( RenderTargetHandle& target : _filteredTargets )
        {
            release( target );
        }
        release( _source );
    }

    const RTAttachment* PlanarReflectionFilter::filteredAttachment( const U16 slot ) const
    {
        const RenderTarget* target = _filteredTargets[slot]._rt;
        return target == nullptr ? nullptr : target->getAttachment( RTAttachmentType::COLOUR );
    }

    void PlanarReflectionFilter::allocateRequestedTargets()
    {
        const U32 requested = _requestedSlots.exchange( 0u, std::memory_order_relaxed );
        if ( requested == 0u )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        TextureDescriptor colourDescriptor{};
        colourDescriptor._dataType        = GFXDataFormat::FLOAT_16;
        colourDescriptor._packing         = GFXImagePacking::UNNORMALIZED;
        colourDescriptor._mipMappingState = MipMappingState::MANUAL;
        AddImageUsageFlag( colourDescriptor, ImageUsage::SHADER_WRITE );

        SamplerDescriptor sampler = {};
        sampler._wrapU       = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapV       = TextureWrap::CLAMP_TO_EDGE;
        sampler._wrapW       = TextureWrap::CLAMP_TO_EDGE;
        sampler._minFilter   = TextureFilter::LINEAR;
        sampler._magFilter   = TextureFilter::LINEAR;
        sampler._mipSampling = TextureMipSampling::LINEAR;
        sampler._anisotropyLevel = 0u;

        RenderTargetDescriptor descriptor = {};
        descriptor._attachments =
        {
            InternalRTAttachmentDescriptor{ colourDescriptor, sampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
        };

        GFXRTPool& pool = _context.renderTargetPool();
        const RenderTarget* capture = pool.getRenderTarget( RenderTargetNames::REFLECT::PLANAR[0] );
        const vec2<U16> planarResolution{ capture->getWidth(), capture->getHeight() };

        if ( _source._rt == nullptr )
        {
            descriptor._name = "Reflection_Planar_Filter_Source";
            descriptor._resolution = SourceResolution( planarResolution );
            _source = pool.allocateRT( descriptor );
        }

        descriptor._resolution = planarResolution;
        for ( U16 slot = 0u; slot < _filteredTargets.size(); ++slot )
        {
            if ( (requested & (1u << slot)) != 0u && _filteredTargets[slot]._rt == nullptr )
            {
                Util::StringFormatTo( descriptor._name, "Reflection_Planar_Filtered_{}", slot );
                _filteredTargets[slot] = pool.allocateRT( descriptor );
            }
        }
    }

    void PlanarReflectionFilter::updateResolution( const vec2<U16> planarResolution )
    {
        if ( _source._rt != nullptr )
        {
            const vec2<U16> sourceResolution = SourceResolution( planarResolution );
            _source._rt->resize( sourceResolution.width, sourceResolution.height );
        }
        for ( const RenderTargetHandle& target : _filteredTargets )
        {
            if ( target._rt != nullptr )
            {
                target._rt->resize( planarResolution.width, planarResolution.height );
            }
        }
    }

    void PlanarReflectionFilter::resample( const Params& params,
                                           const RenderTarget& target,
                                           const PushConstantsStruct& pushConstants,
                                           GFX::CommandBuffer& bufferInOut ) const
    {
        // The whole target: texels outside the area must repeat this reflection, not keep an older one
        const RTAttachment* destination = target.getAttachment( RTAttachmentType::COLOUR );
        Dispatch( *params._capture->getAttachment( RTAttachmentType::COLOUR ),         //source
                  params._capture->getAttachment( RTAttachmentType::DEPTH ),           //depth
                  Get( destination->texture() )->getView( { 0u, 1u } ),                //target
                  { 0, 0, to_I32( target.getWidth() ), to_I32( target.getHeight() ) }, //area
                  pushConstants,                                                       //pushConstants
                  bufferInOut );                                                       //bufferInOut
    }

    void PlanarReflectionFilter::apply( const Params& params, GFX::CommandBuffer& bufferInOut )
    {
        DIVIDE_ASSERT( params._capture != nullptr && params._snapshot != nullptr && params._slot < _filteredTargets.size() );

        const RenderTarget* filtered = _filteredTargets[params._slot]._rt;
        if ( filtered == nullptr )
        {
            _requestedSlots.fetch_or( 1u << params._slot, std::memory_order_relaxed );
            return;
        }

        GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Planar reflection filter";

        const I32 captureWidth = to_I32( params._capture->getWidth() );
        const I32 captureHeight = to_I32( params._capture->getHeight() );
        const Rect<I32>& area = params._renderArea;

        // The screen's own edges have nothing outside them to mix in: the sampler clamps there
        const I32 left   = area.x == 0 ? 0 : area.x + params._borderTexels;
        const I32 bottom = area.y == 0 ? 0 : area.y + params._borderTexels;
        const I32 right  = area.x + area.z == captureWidth ? captureWidth : area.x + area.z - params._borderTexels;
        const I32 top    = area.y + area.w == captureHeight ? captureHeight : area.y + area.w - params._borderTexels;

        // Rays of an orthographic view are parallel, which leaves no angles to blur over: treat it as a narrow perspective view of
        // distant objects
        const CameraSnapshot& snapshot = *params._snapshot;
        const float2 tanHalfFoV = snapshot._isOrthoCamera
                                      ? float2{ Config::PlanarFilter::ORTHO_TAN_HALF_FOV, Config::PlanarFilter::ORTHO_TAN_HALF_FOV }
                                      : float2{ 1.f / snapshot._projectionMatrix.m[0][0], 1.f / snapshot._projectionMatrix.m[1][1] };

        PushConstantsStruct pushConstants{};
        pushConstants.data[0]._vec[0].z = snapshot._isOrthoCamera ? 0.f : params._mirrorPlane.signedDistanceToPoint( snapshot._eye );
        pushConstants.data[0]._vec[1].set( to_F32( left ) / captureWidth,
                                           to_F32( bottom ) / captureHeight,
                                           to_F32( right ) / captureWidth,
                                           to_F32( top ) / captureHeight );
        pushConstants.data[0]._vec[2].xyz = Normalized( (snapshot._viewMatrix * float4( params._mirrorPlane._normal, 0.f )).xyz );
        pushConstants.data[0]._vec[3].xy = tanHalfFoV;
        pushConstants.data[0]._vec[3].zw = snapshot._zPlanes;

        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _resamplePipeline;
        resample( params, *filtered, pushConstants, bufferInOut );
        resample( params, *_source._rt, pushConstants, bufferInOut );

        const RTAttachment* sourceAtt = _source._rt->getAttachment( RTAttachmentType::COLOUR );
        GFX::ComputeMipMapsCommand mipMapsCommand = {};
        mipMapsCommand._texture = sourceAtt->texture();
        mipMapsCommand._layerRange = { 0u, 1u };
        mipMapsCommand._usage = ImageUsage::SHADER_READ;
        GFX::EnqueueCommand( bufferInOut, mipMapsCommand );

        GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _filterPipeline;

        const ResourcePtr<Texture> filteredTex = Get( filtered->getAttachment( RTAttachmentType::COLOUR )->texture() );
        const U8 lastLevel = to_U8( std::min<U16>( Config::PlanarFilter::LEVEL_COUNT, filteredTex->mipCount() - 1u ) );
        for ( U8 level = 1u; level <= lastLevel; ++level )
        {
            const I32 levelWidth = std::max( to_I32( filtered->getWidth() ) >> level, 1 );
            const I32 levelHeight = std::max( to_I32( filtered->getHeight() ) >> level, 1 );
            const F32 scaleX = to_F32( levelWidth ) / filtered->getWidth();
            const F32 scaleY = to_F32( levelHeight ) / filtered->getHeight();

            // One texel more on each side, for bilinear reads next to the edge
            const I32 x0 = std::max( to_I32( std::floor( area.x * scaleX ) ) - 1, 0 );
            const I32 y0 = std::max( to_I32( std::floor( area.y * scaleY ) ) - 1, 0 );
            const I32 x1 = std::min( to_I32( std::ceil( (area.x + area.z) * scaleX ) ) + 1, levelWidth );
            const I32 y1 = std::min( to_I32( std::ceil( (area.y + area.w) * scaleY ) ) + 1, levelHeight );

            pushConstants.data[0]._vec[0].xy.set( to_F32( x0 ), to_F32( y0 ) );
            pushConstants.data[0]._vec[2].w = to_F32( level );
            Dispatch( *sourceAtt,                              //source
                      nullptr,                                 //depth
                      filteredTex->getView( { level, 1u } ),   //target
                      { x0, y0, x1 - x0, y1 - y0 },            //area
                      pushConstants,                           //pushConstants
                      bufferInOut );                           //bufferInOut
        }

        GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
    }

} // namespace Divide
