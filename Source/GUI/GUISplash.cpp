// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/GUISplash.h"

#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/CommandBufferPool.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Utility/Headers/Colours.h"

#include <algorithm>
#include <cmath>

namespace Divide {

namespace
{
    [[nodiscard]] F32 SRGBToLinear( const F32 value ) noexcept
    {
        return value <= 0.04045f ? value / 12.92f : std::pow( ( value + 0.055f ) / 1.055f, 2.4f );
    }
}

Rect<I32> ComputeSplashViewport( const vec2<U16>& image, const vec2<U16>& drawable )
{
    if ( image.width == 0u || image.height == 0u || drawable.width == 0u || drawable.height == 0u )
    {
        return Rect<I32>( 0, 0, to_I32( drawable.width ), to_I32( drawable.height ) );
    }

    const F32 scale = std::min( to_F32( drawable.width ) / to_F32( image.width ),
                                to_F32( drawable.height ) / to_F32( image.height ) );
    I32 width  = to_I32( std::round( to_F32( image.width ) * scale ) );
    I32 height = to_I32( std::round( to_F32( image.height ) * scale ) );
    width  = width > 0 ? width : 1;
    height = height > 0 ? height : 1;
    const I32 x = ( to_I32( drawable.width ) - width ) / 2;
    const I32 y = ( to_I32( drawable.height ) - height ) / 2;
    return Rect<I32>( x, y, width, height );
}

F32 SplashPulseMultiplier( const U64 elapsedAppTimeUS, const U32 periodMS, const F32 amplitude, const bool screenIsSRGB ) noexcept
{
    if ( periodMS == 0u || amplitude <= 0.f )
    {
        return 1.f;
    }

    constexpr F32 TWO_PI = 6.28318530717958647692f;
    const U64 periodUS = to_U64( periodMS ) * 1000u;
    const F32 phase = to_F32( elapsedAppTimeUS % periodUS ) / to_F32( periodUS );
    const F32 dip = 0.5f - 0.5f * std::cos( TWO_PI * phase );
    const F32 multiplier = 1.f - std::min( amplitude, 1.f ) * dip;
    return screenIsSRGB ? multiplier : std::pow( multiplier, 1.f / 2.2f );
}

GUISplash::GUISplash(const std::string_view splashImageName, vec2<U16> dimensions)
    : _dimensions(MOV(dimensions))
{
    TextureDescriptor textureDescriptor{};
    textureDescriptor._textureOptions._alphaChannelTransparency = false;

    ResourceDescriptor<Texture> splashImage("SplashScreen Texture", textureDescriptor);
    splashImage.assetName(splashImageName);
    splashImage.assetLocation(Paths::g_imagesLocation);
    _splashImage = CreateResource(splashImage);

    ShaderModuleDescriptor vertModule = {};
    vertModule._moduleType = ShaderType::VERTEX;
    vertModule._sourceFile = "baseVertexShaders.glsl";
    vertModule._variant = "FullScreenQuad";

    ShaderModuleDescriptor fragModule = {};
    fragModule._moduleType = ShaderType::FRAGMENT;
    fragModule._sourceFile = "fbPreview.glsl";

    ShaderProgramDescriptor shaderDescriptor = {};
    shaderDescriptor._modules.push_back(vertModule);
    shaderDescriptor._modules.push_back(fragModule);

    ResourceDescriptor<ShaderProgram> splashShader("fbPreview", shaderDescriptor);
    _splashShader = CreateResource(splashShader);

    _uniformData.set( _ID( "lodLevel" ), PushConstantType::FLOAT, 1.f );
    _uniformData.set( _ID( "channelsArePacked" ), PushConstantType::UINT, 0u );
    _uniformData.set( _ID( "channelCount" ), PushConstantType::UINT, 4u );
    _uniformData.set( _ID( "startChannel" ), PushConstantType::UINT, 0u );
    _uniformData.set( _ID( "multiplier" ), PushConstantType::FLOAT, 1.f );
    _uniformData.set( _ID( "scaleAndBias" ), PushConstantType::UINT, 0u );
    _uniformData.set( _ID( "normalizeOutput" ), PushConstantType::UINT, 0u );
    _uniformData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, 0u );
}

GUISplash::~GUISplash()
{
    DestroyResource(_splashImage );
}

void GUISplash::render( GFXDevice& context,
                        const vec2<U16>& drawableSize,
                        const bool fullscreen,
                        const FColour4& backgroundColour,
                        const U64 elapsedAppTimeUS )
{
    _elapsedAppTimeUS = elapsedAppTimeUS;

    FColour4 clearColour{ backgroundColour.x, backgroundColour.y, backgroundColour.z, 1.f };
    if ( GFXDevice::GetDeviceInformation()._screenSRGB )
    {
        clearColour.x = SRGBToLinear( clearColour.x );
        clearColour.y = SRGBToLinear( clearColour.y );
        clearColour.z = SRGBToLinear( clearColour.z );
    }

    Handle<GFX::CommandBuffer> handle = GFX::AllocateCommandBuffer("Splash Screen", 16u);
    GFX::CommandBuffer& buffer = *GFX::Get(handle);

    GFX::BeginRenderPassCommand beginRenderPassCmd{};
    beginRenderPassCmd._target = SCREEN_TARGET_ID;
    beginRenderPassCmd._name = "BLIT_TO_BACKBUFFER";
    beginRenderPassCmd._descriptor._drawMask[to_base( RTColourAttachmentSlot::SLOT_0 )] = true;
    beginRenderPassCmd._clearDescriptor[to_base( RTColourAttachmentSlot::SLOT_0 )] = { clearColour, true };
    GFX::EnqueueCommand( buffer, beginRenderPassCmd);

    if ( !fullscreen )
    {
        SamplerDescriptor splashSampler = {};
        splashSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        splashSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        splashSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        splashSampler._minFilter = TextureFilter::LINEAR;
        splashSampler._magFilter = TextureFilter::LINEAR;
        splashSampler._mipSampling = TextureMipSampling::NONE;
        splashSampler._anisotropyLevel = 0u;

        PipelineDescriptor pipelineDescriptor;
        pipelineDescriptor._stateBlock = context.get2DStateBlock();
        pipelineDescriptor._shaderProgramHandle = _splashShader;
        pipelineDescriptor._primitiveTopology = PrimitiveTopology::TRIANGLES;

        GFX::BindPipelineCommand pipelineCmd;
        pipelineCmd._pipeline = context.newPipeline(pipelineDescriptor);
        GFX::EnqueueCommand( buffer, pipelineCmd);

        // The splash is drawn straight to the screen. If the screen doesn't encode to sRGB, output the (sRGB) image as-is.
        const bool screenIsSRGB = GFXDevice::GetDeviceInformation()._screenSRGB;
        _uniformData.set( _ID( "skipLinearisation" ), PushConstantType::UINT, screenIsSRGB ? 0u : 1u );
        _uniformData.set( _ID( "multiplier" ),
                          PushConstantType::FLOAT,
                          SplashPulseMultiplier( _elapsedAppTimeUS, Config::Startup::SPLASH_PULSE_PERIOD_MS, Config::Startup::SPLASH_PULSE_AMPLITUDE, screenIsSRGB ) );
        GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( buffer )->_uniformData = &_uniformData;

        const Rect<I32> viewport = ComputeSplashViewport( _dimensions, drawableSize );
        GFX::SetViewportCommand viewportCommand;
        viewportCommand._viewport.set( viewport.x, viewport.y, viewport.z, viewport.w );
        GFX::EnqueueCommand( buffer, viewportCommand);

        if ( !WaitForReady( Get(_splashShader) ) ||
             !WaitForReady( Get(_splashImage) ) )
        {
            DIVIDE_UNEXPECTED_CALL();
        }

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( buffer );
        cmd->_usage = DescriptorSetUsage::PER_DRAW;

        DescriptorSetBinding& binding = AddBinding( cmd->_set, 0u, ShaderStageVisibility::FRAGMENT );
        Set( binding._data, _splashImage, splashSampler );

        GFX::EnqueueCommand<GFX::DrawCommand>( buffer )->_drawCommands.emplace_back();
    }

    GFX::EnqueueCommand<GFX::EndRenderPassCommand>( buffer );

    context.flushCommandBuffer( MOV( handle ) );
}

}; //namespace Divide
