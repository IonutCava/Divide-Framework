// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalPool.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/CommandBuffer.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"

namespace Divide
{
    namespace
    {
        constexpr U32 RECORD_RING_LENGTH = Config::MAX_FRAMES_IN_FLIGHT + 1u;
        constexpr U32 RECORD_BUFFER_ELEMENT_SIZE = sizeof( float4 );
        static_assert(RECORD_RING_LENGTH <= Decals::DecalStore::MAX_RING_SLOTS);
        static_assert(Decals::DecalStore::BUFFER_BYTES % RECORD_BUFFER_ELEMENT_SIZE == 0u);
    }

    DecalPool::StageViews::StageViews() = default;
    DecalPool::StageViews::~StageViews() = default;

    DecalPool::DecalPool( Scene& parentScene, PlatformContext& context )
        : SceneComponent( parentScene )
        , PlatformContextComponent( context )
    {
        _textureArrays.fill( INVALID_HANDLE<Texture> );
        const Configuration::Rendering::Decals& settings = context.config().rendering.decals;
        if ( !settings.enabled )
        {
            return;
        }

        _visibleCap = Decals::ResolveVisibleCap( settings.visibleCap );
        _store = std::make_unique<Decals::DecalStore>();

        ShaderBufferDescriptor descriptor{};
        descriptor._ringBufferLength = RECORD_RING_LENGTH;
        descriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
        descriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
        descriptor._elementCount = to_U32( Decals::DecalStore::BUFFER_BYTES / RECORD_BUFFER_ELEMENT_SIZE );
        descriptor._elementSize = RECORD_BUFFER_ELEMENT_SIZE;
        descriptor._name = "DECAL_RECORDS";
        _recordBuffer = context.gfx().newShaderBuffer( descriptor );

        _textureArraysReady = createPlaceholderArrays();
        if ( !_textureArraysReady )
        {
            Console::errorfn( "DecalPool: placeholder texture arrays failed to upload; decals will not render" );
        }

        for ( U8 i = 0u; i < to_base( RenderStage::COUNT ); ++i )
        {
            const RenderStage stage = static_cast<RenderStage>( i );
            if ( !Decals::StageHasDecalSlices( stage ) )
            {
                continue;
            }
            StageViews& views = _stageViews[i];
            views._visibleLists.resize( TotalPassCountForStage( stage ) );
            views._scratch.resize( Config::Decals::MAX_ACTIVE_DECALS );
            views._visible.resize( Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW );
        }
    }

    DecalPool::~DecalPool()
    {
        for ( Handle<Texture>& texture : _textureArrays )
        {
            DestroyResource( texture );
        }
    }

    bool DecalPool::createPlaceholderArrays()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        _textureSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        _textureSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        _textureSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        _textureSampler._minFilter = TextureFilter::LINEAR;
        _textureSampler._magFilter = TextureFilter::LINEAR;
        _textureSampler._mipSampling = TextureMipSampling::LINEAR;
        _textureSampler._anisotropyLevel = 8u;

        constexpr U16 size = Config::Decals::PLACEHOLDER_LAYER_SIZE;
        constexpr U16 layerCount = to_base( Decals::PlaceholderLayer::COUNT );
        constexpr size_t layerBytes = to_size( size ) * size * 4u;

        constexpr std::array<const char*, to_base( TextureArray::COUNT )> names{ "DECAL_COLOUR_ARRAY", "DECAL_NORMAL_ARRAY", "DECAL_SURFACE_ARRAY" };
        bool needsUpload = false;
        bool created = true;
        for ( U8 i = 0u; i < to_base( TextureArray::COUNT ); ++i )
        {
            TextureDescriptor textureDescriptor{};
            textureDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
            textureDescriptor._layerCount = layerCount;
            textureDescriptor._packing = i == to_base( TextureArray::COLOUR ) ? GFXImagePacking::NORMALIZED_SRGB : GFXImagePacking::NORMALIZED;
            textureDescriptor._mipMappingState = MipMappingState::AUTO;
            textureDescriptor._textureOptions._alphaChannelTransparency = false;

            ResourceDescriptor<Texture> resource( names[i], textureDescriptor );
            resource.waitForReady( true );
            _textureArrays[i] = CreateResource( resource );
            // The resource cache shares these arrays across scenes. A pool built while another scene is active must not
            // rewrite them: that replaces images the active scene still binds, even if the incoming load later fails.
            const Texture* texture = Get( _textureArrays[i] );
            if ( texture == nullptr )
            {
                // A failed load hands back a released handle; drop it so the destructor skips it, and bind the default array instead
                _textureArrays[i] = INVALID_HANDLE<Texture>;
                created = false;
                continue;
            }
            needsUpload = needsUpload || texture->width() == 0u;
        }

        if ( !needsUpload )
        {
            return created;
        }

        // Load-time scratch, released when the arrays are built
        std::array<vector<U8>, to_base( TextureArray::COUNT )> texels{};
        for ( vector<U8>& data : texels )
        {
            data.resize( layerBytes * layerCount );
        }
        for ( U16 layer = 0u; layer < layerCount; ++layer )
        {
            const size_t offset = layerBytes * layer;
            const Decals::PlaceholderTexels target
            {
                { texels[to_base( TextureArray::COLOUR )].data() + offset, layerBytes },
                { texels[to_base( TextureArray::NORMAL )].data() + offset, layerBytes },
                { texels[to_base( TextureArray::SURFACE )].data() + offset, layerBytes }
            };
            const bool generated = Decals::GeneratePlaceholderLayer( static_cast<Decals::PlaceholderLayer>( layer ), size, target );
            DIVIDE_ASSERT( generated, "DecalPool: placeholder layer generation rejected its own buffers" );
        }

        bool uploaded = created;
        for ( U8 i = 0u; i < to_base( TextureArray::COUNT ); ++i )
        {
            Texture* texture = Get( _textureArrays[i] );
            if ( texture == nullptr || texture->width() != 0u )
            {
                continue;
            }
            // A failed upload returns before it sizes the image, so width stays 0 and the next pool retries it
            const ImageUsage usage = texture->createWithData( { reinterpret_cast<const Byte*>( texels[i].data() ), texels[i].size() }, vec3<U16>( size, size, 1u ), {} );
            uploaded = uploaded && usage != ImageUsage::UNDEFINED;
        }

        return uploaded;
    }

    void DecalPool::prepareFrame( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        if ( !enabled() )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const U64 frame = GFXDevice::FrameCount();
        if ( frame != _lastUploadFrame )
        {
            _lastUploadFrame = frame;

            _lastFrameMetrics = {};
            for ( StageViews& views : _stageViews )
            {
                _lastFrameMetrics._visible += views._visibleTotal;
                _lastFrameMetrics._capped += views._cappedTotal;
                _lastFrameMetrics._views += views._viewTotal;
                views._visibleTotal = 0u;
                views._cappedTotal = 0u;
                views._viewTotal = 0u;
            }

            if ( RenderSmokeTest::PerfModeRequested() ) [[unlikely]]
            {
                const U32 present = RenderSmokeTest::PresentCount();
                if ( present > 0u && present % Config::Decals::PERF_LOG_INTERVAL_PRESENTS == 0u && present != _lastPerfLogPresent )
                {
                    _lastPerfLogPresent = present;
                    Console::printfn( "[DecalMetrics] frame={} active={} transient={} visible={} capped={} spawned={} evicted={}",
                                      frame, _store->liveCount(), 0u, _lastFrameMetrics._visible, _lastFrameMetrics._capped, 0u, 0u );
                }
            }

            _recordBuffer->incQueue();
            const U32 ringSlot = _recordBuffer->queueIndex();
            const U32 rangeCount = _store->collectUploadRanges( ringSlot, ShaderBuffer::AlignmentRequirement( BufferUsageType::UNBOUND_BUFFER ), _uploadRanges );
            const Byte* const source = static_cast<const Byte*>( _store->gpuData() );
            // Placeholder backends have no buffer to write, so there is nothing to retry
            const bool hasBackingBuffer = _recordBuffer->getBufferImpl() != nullptr;
            _recordsReady = true;
            for ( U32 i = 0u; i < rangeCount; ++i )
            {
                const Decals::UploadRange& range = _uploadRanges[i];
                if ( !hasBackingBuffer )
                {
                    _store->acknowledgeUploadRange( ringSlot, range );
                    continue;
                }

                // A failed write returns an empty lock. A successful staged write also has an empty range, so only the buffer identifies success
                BufferLock lock = _recordBuffer->writeBytes( { range._offset, range._size }, const_cast<Byte*>( source + range._offset ) );
                if ( lock._buffer != nullptr )
                {
                    memCmdInOut._bufferLocks.push_back( lock );
                    _store->acknowledgeUploadRange( ringSlot, range );
                }
                else
                {
                    // The range stays dirty for this ring copy and is retried the next time the copy is selected
                    _recordsReady = false;
                }
            }
        }

        for ( StageViews& views : _stageViews )
        {
            views._used = 0u;
            for ( ShaderBuffer_uptr& buffer : views._visibleLists )
            {
                if ( buffer != nullptr )
                {
                    buffer->incQueue();
                }
            }
        }

        auto cmd = GFX::EnqueueCommand<GFX::BindShaderResourcesCommand>( bufferInOut );
        DescriptorSetBinding& binding = AddBinding( *cmd, PerFrameSlot::DECAL_RECORDS, ShaderStageVisibility::COMPUTE_AND_FRAGMENT );
        Set( binding._data, _recordBuffer.get() );

        constexpr std::array<PerFrameSlot, to_base( TextureArray::COUNT )> textureArraySlots
        {
            PerFrameSlot::DECAL_COLOUR_ARRAY,
            PerFrameSlot::DECAL_NORMAL_ARRAY,
            PerFrameSlot::DECAL_SURFACE_ARRAY
        };
        for ( U8 i = 0u; i < to_base( TextureArray::COUNT ); ++i )
        {
            // Shaders declare these slots even when they shade no decals, and Vulkan resolves every bound view.
            // An array whose upload failed has no image, so bind the engine's default array in its place.
            const Handle<Texture> texture = _textureArraysReady ? _textureArrays[i] : Texture::DefaultTexture2DArray();
            DescriptorSetBinding& textureBinding = AddBinding( *cmd, textureArraySlots[i], ShaderStageVisibility::FRAGMENT );
            Set( textureBinding._data, texture, _textureSampler );
        }
    }

    Decals::ViewBinding DecalPool::prepareView( const RenderStage stage, const RenderStagePass::VariantType variant, const CameraSnapshot& camera, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        if ( !enabled() || !_recordsReady || !_textureArraysReady || !Decals::StageReceivesDecals( stage, variant ) || _store->liveCount() == 0u )
        {
            return {};
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        StageViews& views = _stageViews[to_base( stage )];
        if ( views._used >= views._visibleLists.size() )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "Decal views exceed their configured stage capacity" );
        }
        const size_t viewIndex = views._used++;
        ++views._viewTotal;

        const Decals::ViewCullResult result = _store->cullView( camera, _visibleCap, views._scratch, views._visible );
        views._visibleTotal += result._visible;
        views._cappedTotal += result._capped;
        if ( result._visible == 0u )
        {
            return {};
        }

        ShaderBuffer_uptr& buffer = views._visibleLists[viewIndex];
        if ( buffer == nullptr )
        {
            ShaderBufferDescriptor descriptor{};
            descriptor._ringBufferLength = ( Config::MAX_FRAMES_IN_FLIGHT + 1u ) * Config::MAX_LOCAL_PLAYER_COUNT;
            descriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
            descriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
            descriptor._elementCount = Config::Decals::MAX_VISIBLE_DECALS_PER_VIEW;
            descriptor._elementSize = sizeof( U32 );
            Util::StringFormatTo( descriptor._name, "DECAL_VISIBLE_{}_VIEW_{}", to_base( stage ), viewIndex );
            buffer = _context.gfx().newShaderBuffer( descriptor );
        }

        const BufferLock lock = buffer->writeData( { 0u, result._visible }, views._visible.data() );
        if ( lock._buffer != nullptr )
        {
            memCmdInOut._bufferLocks.push_back( lock );
        }
        return Decals::BindingAfterVisibleWrite( buffer.get(), result._visible, lock );
    }

} // namespace Divide
