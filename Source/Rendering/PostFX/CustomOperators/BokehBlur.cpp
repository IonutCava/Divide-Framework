// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/BokehBlur.h"

#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

namespace Divide
{
    namespace
    {
        constexpr F32 FILM_HEIGHT_MM = 24.f;
        constexpr F32 RADIUS_TEXELS  = 8.f; ///< Largest radius of a disc in the small image. The gather visits its whole square.
        constexpr U32 MIN_TEXEL_SIZE = 2u;
        constexpr std::array<const char*, 3u> VARIANTS{ "Shrink", "Gather", "Combine" };
    }

    BokehLens LensFrom( const F32 focalLengthMM, const F32 aperture ) noexcept
    {
        const F32 discMM = SQUARED( focalLengthMM ) / std::max( aperture, EPSILON_F32 );
        return
        {
            ._blur        = discMM * 0.5f / FILM_HEIGHT_MM * 0.001f,
            ._focalLength = focalLengthMM * 0.001f
        };
    }

    F32 FocalLengthMM( const Angle::DEGREES_F verticalFoV ) noexcept
    {
        const Angle::RADIANS_F halfAngle = Angle::to_RADIANS( verticalFoV ) * 0.5f;
        return FILM_HEIGHT_MM * 0.5f / std::max( std::tan( halfAngle ), EPSILON_F32 );
    }

    U32 BokehTexelSize( const F32 radiusPixels ) noexcept
    {
        return std::max( to_U32( std::ceil( radiusPixels / RADIUS_TEXELS ) ), MIN_TEXEL_SIZE );
    }

    BokehBlur::BokehBlur( GFXDevice& context, std::atomic_uint& taskCounter )
        : _context( context )
    {
        static_assert( VARIANTS.size() == to_base( Pass::COUNT ) );

        ShaderModuleDescriptor vertModule = {};
        vertModule._moduleType = ShaderType::VERTEX;
        vertModule._sourceFile = "baseVertexShaders.glsl";
        vertModule._variant    = "FullScreenQuad";

        for ( U8 i = 0u; i < to_base( Pass::COUNT ); ++i )
        {
            ShaderModuleDescriptor fragModule = {};
            fragModule._moduleType = ShaderType::FRAGMENT;
            fragModule._sourceFile = "bokeh.glsl";
            fragModule._variant    = VARIANTS[i];

            ShaderProgramDescriptor shaderDescriptor = {};
            shaderDescriptor._modules.push_back( vertModule );
            shaderDescriptor._modules.push_back( fragModule );
            shaderDescriptor._globalDefines.emplace_back( "smallSize PushData0[0].xy" );
            shaderDescriptor._globalDefines.emplace_back( "texelSize PushData0[0].z" );
            shaderDescriptor._globalDefines.emplace_back( "showFocus (PushData0[0].w > 0.5f)" );
            shaderDescriptor._globalDefines.emplace_back( "focalDepth PushData0[1].x" );
            shaderDescriptor._globalDefines.emplace_back( "nearStart PushData0[1].y" );
            shaderDescriptor._globalDefines.emplace_back( "nearRange PushData0[1].z" );
            shaderDescriptor._globalDefines.emplace_back( "farStart PushData0[1].w" );
            shaderDescriptor._globalDefines.emplace_back( "farRange PushData0[2].x" );
            shaderDescriptor._globalDefines.emplace_back( "nearRadius PushData0[2].y" );
            shaderDescriptor._globalDefines.emplace_back( "farRadius PushData0[2].z" );
            shaderDescriptor._globalDefines.emplace_back( "lensBlur PushData0[2].w" );
            shaderDescriptor._globalDefines.emplace_back( "autoFocusPoint PushData0[3].xy" );
            shaderDescriptor._globalDefines.emplace_back( "autoFocus (PushData0[3].z > 0.5f)" );
            shaderDescriptor._globalDefines.emplace_back( "blades PushData0[3].w" );
            shaderDescriptor._globalDefines.emplace_back( "highlights PushData1[0].x" );
            shaderDescriptor._globalDefines.emplace_back( "rim PushData1[0].y" );
            shaderDescriptor._globalDefines.emplace_back( "catEye PushData1[0].z" );
            shaderDescriptor._globalDefines.emplace_back( "lensLength PushData1[0].w" );

            ResourceDescriptor<ShaderProgram> shader( Util::StringFormat( "Bokeh{}", VARIANTS[i] ), shaderDescriptor );
            shader.waitForReady( false );

            Stage& stage  = _stages[i];
            stage._shader = CreateResource( shader, taskCounter );

            PipelineDescriptor pipelineDescriptor = {};
            pipelineDescriptor._stateBlock          = _context.get2DStateBlock();
            pipelineDescriptor._shaderProgramHandle = stage._shader;
            pipelineDescriptor._primitiveTopology   = PrimitiveTopology::TRIANGLES;
            stage._pipeline = _context.newPipeline( pipelineDescriptor );
        }
    }

    BokehBlur::~BokehBlur()
    {
        for ( Stage& stage : _stages )
        {
            DestroyResource( stage._shader );
        }
    }

    bool BokehBlur::ready() const noexcept
    {
        return std::ranges::all_of( _stages, []( const Stage& stage )
        {
            return ResourceCache::Inspect( stage._shader )._state == ResourceState::RES_LOADED;
        } );
    }

    void BokehBlur::execute( const BokehFocus& focus,
                             const DepthOfFieldBlur& blur,
                             const RenderTargetHandle& input,
                             const RenderTargetHandle& linearDepth,
                             const RenderTargetHandle& output,
                             GFX::CommandBuffer& bufferInOut ) const
    {
        const vec2<U16> size   = input._rt->getResolution();
        const F32 nearRadius   = focus._nearRadius * size.height;
        const F32 farRadius    = focus._farRadius * size.height;
        const U32 texelSize    = BokehTexelSize( std::max( nearRadius, farRadius ) );
        const Rect<I32> small  = { 0, 0, to_I32( (size.width + texelSize - 1u) / texelSize ), to_I32( (size.height + texelSize - 1u) / texelSize ) };
        const float2 focusPoint = focus._autoFocusPoint.value_or( float2{ 0.f } );
        const BokehLens lens    = focus._lens.value_or( BokehLens{ ._blur = -1.f } );
        const U8 blades = blur._blades < DepthOfFieldBlur::MIN_BLADES ? U8{ 0u } : std::min( blur._blades, DepthOfFieldBlur::MAX_BLADES );

        PushConstantsStruct constants{};
        constants.data[0]._vec[0].set( to_F32( small.sizeX ), to_F32( small.sizeY ), to_F32( texelSize ), focus._showFocus ? 1.f : 0.f );
        constants.data[0]._vec[1].set( focus._focalDepth, focus._nearStart, std::max( focus._nearRange, EPSILON_F32 ), focus._farStart );
        constants.data[0]._vec[2].set( std::max( focus._farRange, EPSILON_F32 ), nearRadius, farRadius, lens._blur * size.height );
        constants.data[0]._vec[3].set( focusPoint.x, focusPoint.y, focus._autoFocusPoint ? 1.f : 0.f, to_F32( blades ) );
        constants.data[1]._vec[0].set( CLAMPED_01( blur._highlights ), CLAMPED_01( blur._rim ), CLAMPED_01( blur._catEye ), lens._focalLength );

        // The small images live in a corner of full targets that nothing else uses at this point
        const RenderTargetHandle gathered
        {
            _context.renderTargetPool().getRenderTarget( RenderTargetNames::UTILS.BLUR ),
            RenderTargetNames::UTILS.BLUR
        };

        const auto draw = [&bufferInOut, &constants, this]( const Pass pass, const std::array<const RenderTargetHandle*, 3u>& textures, const RenderTargetHandle& target, const Rect<I32>& viewport )
        {
            constexpr std::array<PerDrawSlot, 3u> SLOTS{ PerDrawSlot::TEX_0, PerDrawSlot::TEX_1, PerDrawSlot::TEX_2 };

            auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
            for ( size_t i = 0u; i < textures.size(); ++i )
            {
                if ( textures[i] != nullptr )
                {
                    const auto& attachment = textures[i]->_rt->getAttachment( RTAttachmentType::COLOUR );
                    DescriptorSetBinding& binding = AddBinding( *cmd, SLOTS[i], ShaderStageVisibility::FRAGMENT );
                    Set( binding._data, Get( attachment->texture() )->getView(), attachment->_descriptor._sampler );
                }
            }

            RTDrawDescriptor colourOnly{};
            std::ranges::fill( colourOnly._drawMask, false );
            colourOnly._drawMask[to_base( GFXDevice::ScreenTargets::ALBEDO )] = true;

            GFX::BeginRenderPassCommand* renderPass = GFX::EnqueueCommand<GFX::BeginRenderPassCommand>( bufferInOut );
            renderPass->_name       = VARIANTS[to_base( pass )];
            renderPass->_target     = target._targetID;
            renderPass->_descriptor = colourOnly;
            renderPass->_clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = DEFAULT_CLEAR_ENTRY;

            GFX::EnqueueCommand<GFX::PushViewportCommand>( bufferInOut )->_viewport = viewport;
            GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _stages[to_base( pass )]._pipeline;
            GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData = constants;
            GFX::EnqueueCommand<GFX::DrawCommand>( bufferInOut )->_drawCommands.emplace_back();
            GFX::EnqueueCommand<GFX::PopViewportCommand>( bufferInOut );
            GFX::EnqueueCommand<GFX::EndRenderPassCommand>( bufferInOut );
        };

        const Rect<I32> whole = { 0, 0, to_I32( size.width ), to_I32( size.height ) };
        draw( Pass::SHRINK,  { &input,  &linearDepth, nullptr   }, output,   small );
        draw( Pass::GATHER,  { &output, nullptr,      nullptr   }, gathered, small );
        draw( Pass::COMBINE, { &input,  &linearDepth, &gathered }, output,   whole );
    }

} //namespace Divide
