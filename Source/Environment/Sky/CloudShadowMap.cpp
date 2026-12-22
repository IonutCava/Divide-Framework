// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/CloudShadowMap.h"

#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"

namespace Divide
{

static_assert( Config::Sky::CLOUD_SHADOW_RESOLUTION % Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME == 0u, "Strips must meet the end of the map" );
static_assert( Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME % Config::Sky::CLOUD_SHADOW_GROUP_SIZE == 0u, "Strips are made of whole workgroups" );

CloudShadowRows CloudShadowSchedule::next( const CloudShadowKey& key ) noexcept
{
    if ( !_drawn )
    {
        _drawn = true;
        _key = key;
        return { ._first = 0u, ._count = Config::Sky::CLOUD_SHADOW_RESOLUTION };
    }

    if ( _key != key )
    {
        _key = key;
        _staleRows = Config::Sky::CLOUD_SHADOW_RESOLUTION;
    }
    if ( _staleRows == 0u )
    {
        return {};
    }

    const CloudShadowRows rows{ ._first = _nextRow, ._count = Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME };
    _nextRow = (_nextRow + rows._count) % Config::Sky::CLOUD_SHADOW_RESOLUTION;
    _staleRows -= rows._count;
    return rows;
}

F32 CloudShadowStrength( const F32 sceneStrength, const F32 lightHeight ) noexcept
{
    const F32 t = std::clamp( lightHeight / Config::Sky::CLOUD_HORIZON_FADE_HEIGHT, 0.f, 1.f );
    return std::clamp( sceneStrength, 0.f, 1.f ) * t * t * (3.f - 2.f * t);
}

CloudShadowMap::CloudShadowMap( GFXDevice& context )
    : _context( context )
{
    ShaderModuleDescriptor computeModule{};
    computeModule._moduleType = ShaderType::COMPUTE;
    computeModule._sourceFile = "cloudShadow.glsl";
    computeModule._defines.emplace_back( Util::StringFormat( "CLOUD_SHADOW_RESOLUTION {}", Config::Sky::CLOUD_SHADOW_RESOLUTION ) );
    computeModule._defines.emplace_back( Util::StringFormat( "CLOUD_SHADOW_GROUP_SIZE {}", Config::Sky::CLOUD_SHADOW_GROUP_SIZE ) );
    computeModule._defines.emplace_back( Util::StringFormat( "CLOUD_SHADOW_STEPS {}", Config::Sky::CLOUD_SHADOW_STEPS ) );

    ShaderProgramDescriptor shaderDescriptor{};
    shaderDescriptor._modules.push_back( computeModule );

    ResourceDescriptor<ShaderProgram> shader( "CloudShadowMap", shaderDescriptor );
    shader.waitForReady( true );
    _program = CreateResource( shader );

    const ResourcePtr<ShaderProgram> program = Get( _program );
    if ( program == nullptr || program->getState() != ResourceState::RES_LOADED )
    {
        Console::errorfn( "The cloud shadow shader failed to load, so the clouds cast no shadows" );
        if ( program != nullptr )
        {
            DestroyResource( _program );
        }
        _program = INVALID_HANDLE<ShaderProgram>;
        return;
    }

    PipelineDescriptor pipelineDescriptor{};
    pipelineDescriptor._shaderProgramHandle = _program;
    pipelineDescriptor._primitiveTopology = PrimitiveTopology::COMPUTE;
    pipelineDescriptor._stateBlock = _context.getNoDepthTestBlock();
    _pipeline = _context.newPipeline( pipelineDescriptor );
}

CloudShadowMap::~CloudShadowMap()
{
    if ( ready() )
    {
        DIVIDE_EXPECTED_CALL( _context.renderTargetPool().deallocateRT( _target ) );
    }
    if ( _program != INVALID_HANDLE<ShaderProgram> )
    {
        DestroyResource( _program );
    }
}

void CloudShadowMap::allocateTarget()
{
    SamplerDescriptor sampler{};
    sampler._wrapU = TextureWrap::REPEAT;
    sampler._wrapV = TextureWrap::REPEAT;
    sampler._wrapW = TextureWrap::REPEAT;
    sampler._minFilter = TextureFilter::LINEAR;
    sampler._magFilter = TextureFilter::LINEAR;
    sampler._mipSampling = TextureMipSampling::NONE;
    sampler._anisotropyLevel = 0u;

    TextureDescriptor descriptor{};
    descriptor._dataType = GFXDataFormat::UNSIGNED_BYTE;
    descriptor._baseFormat = GFXImageFormat::RED;
    descriptor._packing = GFXImagePacking::NORMALIZED;
    descriptor._mipMappingState = MipMappingState::OFF;
    AddImageUsageFlag( descriptor, ImageUsage::SHADER_WRITE );

    RenderTargetDescriptor desc{};
    desc._attachments =
    {
        InternalRTAttachmentDescriptor{ descriptor, sampler, RTAttachmentType::COLOUR, RTColourAttachmentSlot::SLOT_0 }
    };
    desc._resolution.set( to_U16( Config::Sky::CLOUD_SHADOW_RESOLUTION ) );
    desc._name = "CloudShadowMap";
    _target = _context.renderTargetPool().allocateRT( desc );
}

void CloudShadowMap::update( const CloudShadowKey& key, const CloudTextures& textures, GFX::CommandBuffer& bufferInOut )
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    // Split screen renders every player's view in one frame, and they share the map
    const U64 frame = GFXDevice::FrameCount();
    if ( _pipeline == nullptr || (ready() && _lastFrame == frame) )
    {
        return;
    }
    _lastFrame = frame;

    if ( !ready() )
    {
        allocateTarget();
    }

    const CloudShadowRows rows = _schedule.next( key );
    if ( RenderSmokeTest::PerfModeRequested() && frame % 64u == 0u )
    {
        Console::printfn( "[CloudShadowMetrics] frame={} rows={} coverage={:.3f}", frame, rows._count, key._coverage );
    }
    if ( rows._count == 0u )
    {
        return;
    }

    GFX::EnqueueCommand<GFX::BeginDebugScopeCommand>( bufferInOut )->_scopeName = "Cloud Shadow Map";
    GFX::EnqueueCommand<GFX::BindPipelineCommand>( bufferInOut )->_pipeline = _pipeline;

    const ImageView view = Get( _target._rt->getAttachment( RTAttachmentType::COLOUR )->texture() )->getView( TextureType::TEXTURE_2D, { 0u, 1u }, { 0u, 1u } );
    GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
    {
        ._targetView = view,
        ._sourceLayout = ImageUsage::SHADER_READ,
        ._targetLayout = ImageUsage::SHADER_WRITE
    } );

    auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
    const auto bindTexture = [&]( const PerDrawSlot slot, const Handle<Texture> texture )
    {
        DescriptorSetBinding& binding = AddBinding( *cmd, slot, ShaderStageVisibility::COMPUTE );
        Set( binding._data, texture, textures._sampler );
    };
    // The slots clouds.cmn reads, shared with the sky's material
    bindTexture( PerDrawSlot::TEX_2, textures._shape );
    bindTexture( PerDrawSlot::TEX_3, textures._weather );
    bindTexture( PerDrawSlot::TEX_4, textures._detail );
    bindTexture( PerDrawSlot::TEX_9, textures._curl );
    {
        DescriptorSetBinding& binding = AddBinding( *cmd, PerDrawSlot::IMAGE_0, ShaderStageVisibility::COMPUTE );
        Set( binding._data, view, ImageUsage::SHADER_WRITE );
    }

    PushConstantsStruct& pushConstants = GFX::EnqueueCommand<GFX::SendPushConstantsCommand>( bufferInOut )->_fastData;
    pushConstants.data[0]._vec[0].set( key._directionToLight, key._coverage );
    pushConstants.data[0]._vec[1].set( key._layerHeights.x, key._layerHeights.y, key._planetRadius, key._density );
    pushConstants.data[0]._vec[2].set( to_F32( rows._first ), key._shapeOffset, 0.f, 0.f );

    GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut )->_workGroupSize =
    {
        Config::Sky::CLOUD_SHADOW_RESOLUTION / Config::Sky::CLOUD_SHADOW_GROUP_SIZE,
        rows._count / Config::Sky::CLOUD_SHADOW_GROUP_SIZE,
        1u
    };

    GFX::EnqueueCommand<GFX::MemoryBarrierCommand>( bufferInOut )->_textureLayoutChanges.emplace_back( TextureLayoutChange
    {
        ._targetView = view,
        ._sourceLayout = ImageUsage::SHADER_WRITE,
        ._targetLayout = ImageUsage::SHADER_READ
    } );
    GFX::EnqueueCommand<GFX::EndDebugScopeCommand>( bufferInOut );
}

void CloudShadowMap::Bind( const CloudShadowMap* map, GFX::CommandBuffer& bufferInOut )
{
    auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
    DescriptorSetBinding& binding = AddBinding( *cmd, PerFrameSlot::CLOUD_SHADOW, ShaderStageVisibility::FRAGMENT );
    if ( map != nullptr && map->ready() )
    {
        const RTAttachment* attachment = map->_target._rt->getAttachment( RTAttachmentType::COLOUR );
        Set( binding._data, attachment->texture(), attachment->_descriptor._sampler );
    }
    else
    {
        Set( binding._data, Texture::DefaultTexture2D(), SamplerDescriptor{} );
    }
}

} //namespace Divide
