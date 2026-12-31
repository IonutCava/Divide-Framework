// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/CloudShadowMap.h"

#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/GFXRTPool.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{

static_assert( Config::Sky::CLOUD_SHADOW_RESOLUTION % Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME == 0u, "Strips must meet the end of the map" );
static_assert( Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME % Config::Sky::CLOUD_SHADOW_GROUP_SIZE == 0u, "Strips are made of whole workgroups" );
static_assert( Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME % Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME == 0u, "The largest redraw is made of whole strips" );

namespace
{
    /// Roughly how far the shadows shift within the map from one key to the next, in metres: a light that turns slides the clouds
    /// above and below the height of the texels over it, and the noise moves through them.
    [[nodiscard]] F32 ShadowShift( const CloudShadowKey& from, const CloudShadowKey& to ) noexcept
    {
        // Metres sideways per metre up
        const auto slope = []( const float3& toLight )
        {
            // The shadows are faint for a light lower than this, so their shift matters less
            constexpr F32 LOWEST_LIGHT = 0.1f;
            return toLight.xz() / std::max( toLight.y, LOWEST_LIGHT );
        };

        const F32 above = to._layerHeights.y - to._layerHeights.x - Config::Sky::CLOUD_SHADOW_REFERENCE_METRES;
        const F32 reach = std::max( above, Config::Sky::CLOUD_SHADOW_REFERENCE_METRES );
        // The noise is the same where its offset wraps
        const F32 shape = std::abs( to._shapeOffset - from._shapeOffset );
        return (slope( to._directionToLight ) - slope( from._directionToLight )).length() * reach
             + std::min( shape, Config::Sky::CLOUD_PATTERN_PERIOD_METRES - shape );
    }
}

bool CloudShadowSchedule::lightRaces( const float3& directionToLight, const U64 sceneTimeUS ) noexcept
{
    const bool paused = std::exchange( _lastCallUS, sceneTimeUS ) == sceneTimeUS;
    const F32 seconds = Time::MicrosecondsToSeconds<F32>( sceneTimeUS - _lastTurnUS );
    const bool recent = seconds <= Config::Sky::CLOUD_SHADOW_RACE_PAUSE_SECONDS;
    if ( _key._directionToLight == directionToLight )
    {
        _lightRaces = _lightRaces && recent;
        return _lightRaces;
    }

    // The distance between two unit vectors is their angle for a small turn. Its cosine would round to 1.
    static const F32 radiansPerSecond = Angle::to_RADIANS( Angle::DEGREES_F{ Config::Sky::CLOUD_SHADOW_RACE_DEGREES_PER_SECOND } ).value;
    const bool fast = (directionToLight - _key._directionToLight).lengthSquared() > SQUARED( radiansPerSecond * seconds );
    // The scene moves its light only while its time runs, so a turn in a pause is an edit
    _lightRaces = fast && recent && !paused;
    _lastTurnUS = sceneTimeUS;
    return _lightRaces;
}

CloudShadowRows CloudShadowSchedule::next( const CloudShadowKey& key, const U64 sceneTimeUS ) noexcept
{
    constexpr U32 STRIP_ROWS = Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME;

    if ( !_drawn || _key._jumps != key._jumps )
    {
        _drawn = true;
        _key = key;
        _nextStrip = 0u;
        _staleStrips = 0u;
        _drawnWith.fill( key );
        return { ._first = 0u, ._count = Config::Sky::CLOUD_SHADOW_RESOLUTION };
    }

    const bool races = lightRaces( key._directionToLight, sceneTimeUS );
    const U32 maxStrips = races ? STRIPS : Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME / STRIP_ROWS;
    const F32 maxShift = races ? Config::Sky::CLOUD_SHADOW_RACE_MAX_SHIFT : Config::Sky::CLOUD_SHADOW_MAX_SHIFT;

    if ( _key != key )
    {
        _key = key;
        _staleStrips = STRIPS;
    }
    if ( _staleStrips == 0u )
    {
        return {};
    }

    const U32 first = _nextStrip;
    const U32 end = first + std::min( { maxStrips, _staleStrips, STRIPS - first } );
    U32 strip = first;
    do
    {
        _drawnWith[strip++] = key;
    }
    while ( strip < end && ShadowShift( _drawnWith[strip], key ) > maxShift );

    const U32 count = strip - first;
    _nextStrip = strip % STRIPS;
    _staleStrips -= count;
    return { ._first = first * STRIP_ROWS, ._count = count * STRIP_ROWS };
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
        Console::errorfn( LOCALE_STR( "ERROR_SKY_CLOUD_SHADOW_SHADER_FAILED" ) );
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

void CloudShadowMap::update( const CloudShadowKey& key, const U64 sceneTimeUS, const CloudTextures& textures, GFX::CommandBuffer& bufferInOut )
{
    PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

    // Split screen renders every player's view in one frame, and they share the map
    const U64 frame = GFXDevice::FrameCount();
    if ( _pipeline == nullptr || (ready() && _lastFrame == frame) )
    {
        return;
    }
    _lastFrame = frame;

    // A skipped frame discards its commands, so the rows recorded in it were never drawn
    const bool issued = _issuedDraws.exchange( 0u, std::memory_order_relaxed ) > 0u;
    if ( std::exchange( _drawRecorded, false ) && !issued )
    {
        _schedule = {};
    }

    if ( !ready() )
    {
        allocateTarget();
    }

    const CloudShadowRows rows = _schedule.next( key, sceneTimeUS );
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
    const auto bindTexture = [&cmd, &textures]( const PerDrawSlot slot, const Handle<Texture> texture )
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

    GFX::DispatchShaderTaskCommand* const dispatch = GFX::EnqueueCommand<GFX::DispatchShaderTaskCommand>( bufferInOut );
    dispatch->_issuedCount = &_issuedDraws;
    dispatch->_workGroupSize =
    {
        Config::Sky::CLOUD_SHADOW_RESOLUTION / Config::Sky::CLOUD_SHADOW_GROUP_SIZE,
        rows._count / Config::Sky::CLOUD_SHADOW_GROUP_SIZE,
        1u
    };
    _drawRecorded = true;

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
