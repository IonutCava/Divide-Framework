// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/DecalPool.h"
#include "Headers/DecalSpawnQueue.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "ECS/Components/Headers/TransformComponent.h"

#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Headers/TaskPool.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/ConditionalWait.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/CommandBuffer.h"
#include "Platform/Video/Buffers/ShaderBuffer/Headers/ShaderBuffer.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Rendering/Camera/Headers/CameraSnapshot.h"
#include "Scenes/Headers/Scene.h"
#include "Utility/Headers/ImageTools.h"
#include "Utility/Headers/XMLParser.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        constexpr U32 RECORD_RING_LENGTH = Config::MAX_FRAMES_IN_FLIGHT + 1u;
        constexpr U32 RECORD_BUFFER_ELEMENT_SIZE = sizeof( float4 );
        static_assert(RECORD_RING_LENGTH <= Decals::DecalStore::MAX_RING_SLOTS);
        static_assert(Decals::DecalStore::BUFFER_BYTES % RECORD_BUFFER_ELEMENT_SIZE == 0u);
    }

    bool Decals::ResolveAttachment( const SceneGraph& graph, const I64 owner, Placement& worldInOut )
    {
        const SceneGraphNode* node = graph.findNodeByGUID( owner );
        const TransformComponent* transform = node != nullptr ? node->get<TransformComponent>() : nullptr;
        if ( transform == nullptr )
        {
            return false;
        }
        if ( !node->hasFlag( SceneGraphNode::Flags::ACTIVE ) )
        {
            // Hidden, not removed: the decal keeps its age and returns with its owner, whatever its scale is meanwhile
            worldInOut._opacity = 0.f;
            return true;
        }
        const mat4<F32>& matrix = transform->getWorldMatrix();
        worldInOut._position = matrix * worldInOut._position;
        return ResolveAttachmentAxes( ( matrix * float4{ worldInOut._axisX, 0.f } ).xyz,
                                      ( matrix * float4{ worldInOut._axisY, 0.f } ).xyz,
                                      ( matrix * float4{ worldInOut._axisZ, 0.f } ).xyz,
                                      worldInOut );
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
        _store  = std::make_unique<Decals::DecalStore>();
        _spawns = std::make_unique<Decals::SpawnQueue>();

        ShaderBufferDescriptor descriptor{};
        descriptor._ringBufferLength = RECORD_RING_LENGTH;
        descriptor._usageType = BufferUsageType::UNBOUND_BUFFER;
        descriptor._updateFrequency = BufferUpdateFrequency::OCCASIONAL;
        descriptor._elementCount = to_U32( Decals::DecalStore::BUFFER_BYTES / RECORD_BUFFER_ELEMENT_SIZE );
        descriptor._elementSize = RECORD_BUFFER_ELEMENT_SIZE;
        descriptor._name = "DECAL_RECORDS";
        _recordBuffer = context.gfx().newShaderBuffer( descriptor );

        _textureSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        _textureSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        _textureSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        _textureSampler._minFilter = TextureFilter::LINEAR;
        _textureSampler._magFilter = TextureFilter::LINEAR;
        _textureSampler._mipSampling = TextureMipSampling::LINEAR;
        _textureSampler._anisotropyLevel = 8u;

        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            _definitionAssets.reserve( Config::Decals::MAX_DECAL_DEFINITIONS );
            _requestedDefinitions.reserve( Config::Decals::MAX_DECAL_DEFINITIONS );
            _loadingDefinitions.reserve( Config::Decals::MAX_DECAL_DEFINITIONS );
            _definitionLoad._assets.reserve( Config::Decals::MAX_DECAL_DEFINITIONS );
            _definitionLoad._textureArrays.fill( INVALID_HANDLE<Texture> );
            for ( vector<Str<64>>& files : _definitionLoad._files )
            {
                files.reserve( Config::Decals::MAX_ARRAY_LAYERS );
            }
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
        if ( !_loadingDefinitions.empty() )
        {
            // Wait for the worker's last access to this pool, even if its task slot has been reused.
            TaskPool& loader = _context.taskPool( TaskPoolType::ASSET_LOADER );
            while ( !_definitionLoadFinished.load( std::memory_order_acquire ) )
            {
                PlatformContextIdleCall();
                if ( !loader.threadWaiting() )
                {
                    std::this_thread::yield();
                }
            }
            for ( Handle<Texture>& texture : _definitionLoad._textureArrays )
            {
                DestroyResource( texture );
            }
        }

        for ( Handle<Texture>& texture : _textureArrays )
        {
            DestroyResource( texture );
        }
    }

    void DecalPool::loadDefinitions( const std::span<const Str<64>> names )
    {
        if ( !enabled() || names.empty() )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        if ( !_definitionAssets.empty() )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "DecalPool: definitions load once per scene" );
        }

        const size_t definitionCount = std::min( names.size(), to_size( Config::Decals::MAX_DECAL_DEFINITIONS ) );
        if ( definitionCount < names.size() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_DECAL_DECALPOOL_SCENE_USES_DECAL_DEFINITIONS_ONLY" ), names.size(), definitionCount );
        }

        DefinitionLoad load{};
        load._textureArrays.fill( INVALID_HANDLE<Texture> );
        load._assets.swap( _definitionAssets );
        load._assets.resize( definitionCount );
        for ( size_t i = 0u; i < definitionCount; ++i )
        {
            load._assets[i]._name = names[i];
        }

        runDefinitionLoad( load, _definitionGeneration + 1u );
        adoptDefinitionLoad( load );
    }

    void DecalPool::runDefinitionLoad( DefinitionLoad& loadInOut, const U32 generation ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        for ( size_t i = loadInOut._firstNew; i < loadInOut._assets.size(); ++i )
        {
            Decals::DefinitionAsset& asset = loadInOut._assets[i];
            const Str<64>&           name  = asset._name;

            const ResourcePath file = Paths::g_decalsLocation / Util::StringFormat( "{}.xml", name.c_str() );
            XML::Document document;
            if ( !Decals::IsDecalAssetName( name ) || !XML::readXML( file, document ) )
            {
                // A visible stand-in: the missing-texture image at full opacity
                Console::errorfn( LOCALE_STR( "ERROR_DECAL_DECALPOOL_DECAL_DEFINITION_MISSING_UNREADABLE_OR" ), file );
                asset._textures[to_base( Decals::TextureArray::COLOUR )] = Decals::PLACEHOLDER_TEXTURE_MARKER;
                continue;
            }

            string errors;
            if ( !Decals::LoadDefinitionXML( document.root(), asset, &errors ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_DECAL_DECALPOOL_DECAL_DEFINITION_HAS_INVALID_ENTRIES" ), file, errors );
            }
        }

        loadInOut._droppedLayers = Decals::AssignTextureLayers( loadInOut._assets, loadInOut._files );
        loadInOut._arraysBuilt   = buildTextureArrays( loadInOut._files, generation, loadInOut._textureArrays );
    }

    void DecalPool::adoptDefinitionLoad( DefinitionLoad& loadInOut )
    {
        if ( loadInOut._droppedLayers > 0u )
        {
            Console::errorfn( LOCALE_STR( "ERROR_DECAL_DECALPOOL_DECAL_TEXTURES_DID_NOT_FIT" ), loadInOut._droppedLayers, Config::Decals::MAX_ARRAY_LAYERS );
        }

        if ( !loadInOut._arraysBuilt && loadInOut._firstNew > 0u && _textureArraysReady )
        {
            // Keep the decals that already draw: the new definitions use only the layers the current arrays hold
            Console::errorfn( LOCALE_STR( "ERROR_DECAL_DECALPOOL_REBUILDING_TEXTURE_ARRAYS_FAILED" ) );
            for ( Handle<Texture>& texture : loadInOut._textureArrays )
            {
                DestroyResource( texture );
            }
            // Every definition can be rewritten by AssignTextureLayers; clamp all of them to the retained arrays
            for ( size_t i = 0u; i < loadInOut._assets.size(); ++i )
            {
                for ( U8 a = 0u; a < to_base( Decals::TextureArray::COUNT ); ++a )
                {
                    U8& layer = Decals::DefinitionLayer( loadInOut._assets[i]._definition, static_cast<Decals::TextureArray>( a ) );
                    if ( layer != Decals::NO_LAYER && layer >= _textureArrayLayers[a] )
                    {
                        layer = Decals::NO_LAYER;
                    }
                }
            }
        }
        else
        {
            // Frames still in flight keep the old arrays alive; the resource cache releases them later
            for ( U8 i = 0u; i < to_base( Decals::TextureArray::COUNT ); ++i )
            {
                DestroyResource( _textureArrays[i] );
                _textureArrays[i]           = loadInOut._textureArrays[i];
                loadInOut._textureArrays[i] = INVALID_HANDLE<Texture>;
                _textureArrayLayers[i]      = to_U16( loadInOut._files[i].size() );
            }

            _textureArraysReady = loadInOut._arraysBuilt;
            if ( !_textureArraysReady )
            {
                Console::errorfn( LOCALE_STR( "ERROR_DECAL_DECALPOOL_DECAL_TEXTURE_ARRAYS_FAILED_BUILD" ) );
            }
        }

        for ( size_t i = 0u; i < loadInOut._assets.size(); ++i )
        {
            if ( i < loadInOut._firstNew )
            {
                const bool updated = _store->updateDefinition( to_U16( i ), loadInOut._assets[i]._definition );
                DIVIDE_ASSERT( updated, "DecalPool: the store rejected a reloaded definition" );
                continue;
            }
            const U16 index = _store->addDefinition( loadInOut._assets[i]._definition );
            // The loader accepts only blend modes the store accepts, and requests stop at the definition cap
            DIVIDE_ASSERT( index == i, "DecalPool: the store rejected a loaded definition" );
        }

        _definitionAssets.swap( loadInOut._assets );
        ++_definitionGeneration;

        Console::printfn( LOCALE_STR( "LOG_DECAL_DECALPOOL_LOADED_DECAL_DEFINITIONS_USING_COLOUR" ),
                          _definitionAssets.size(),
                          _textureArrayLayers[to_base( Decals::TextureArray::COLOUR )],
                          _textureArrayLayers[to_base( Decals::TextureArray::NORMAL )],
                          _textureArrayLayers[to_base( Decals::TextureArray::SURFACE )] );
    }

    bool DecalPool::requestDefinition( const std::string_view name )
    {
        if ( !enabled() )
        {
            return false;
        }

        const auto queued = [name]( const vector<Str<64>>& names )
        {
            for ( const Str<64>& entry : names )
            {
                if ( std::string_view{ entry } == name )
                {
                    return true;
                }
            }
            return false;
        };

        if ( findDefinition( name ) != Decals::INVALID_DEFINITION || queued( _requestedDefinitions ) || queued( _loadingDefinitions ) )
        {
            return true;
        }

        if ( _definitionAssets.size() + _loadingDefinitions.size() + _requestedDefinitions.size() >= Config::Decals::MAX_DECAL_DEFINITIONS )
        {
            return false;
        }

        _requestedDefinitions.emplace_back( name.data(), name.size() );
        return true;
    }

    void DecalPool::frameEnded()
    {
        if ( !enabled() )
        {
            return;
        }

        if ( !_loadingDefinitions.empty() )
        {
            if ( !_definitionLoadFinished.load( std::memory_order_acquire ) )
            {
                return;
            }
            _definitionLoadFinished.store( false, std::memory_order_relaxed );
            _loadingDefinitions.clear();
            adoptDefinitionLoad( _definitionLoad );
            _definitionLoad._assets.clear();
            for ( vector<Str<64>>& files : _definitionLoad._files )
            {
                files.clear();
            }
            _definitionLoad._firstNew      = 0u;
            _definitionLoad._droppedLayers = 0u;
            _definitionLoad._arraysBuilt   = false;
        }

        if ( _requestedDefinitions.empty() )
        {
            return;
        }

        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        _definitionLoad._textureArrays.fill( INVALID_HANDLE<Texture> );
        _definitionLoad._assets   = _definitionAssets;
        _definitionLoad._firstNew = _definitionAssets.size();
        for ( const Str<64>& name : _requestedDefinitions )
        {
            _definitionLoad._assets.emplace_back()._name = name;
        }
        _loadingDefinitions.swap( _requestedDefinitions );
        _requestedDefinitions.clear();

        // Cold texture cooks wait inside the load, so it runs on an asset loader thread rather than this one
        _definitionLoadFinished.store( false, std::memory_order_relaxed );
        Task* const task = CreateTask( [this, generation = _definitionGeneration + 1u]( const Task& )
        {
            runDefinitionLoad( _definitionLoad, generation );
            _definitionLoadFinished.store( true, std::memory_order_release );
        } );
        _context.taskPool( TaskPoolType::ASSET_LOADER ).enqueue( *task );
    }

    bool DecalPool::buildTextureArrays( const Decals::LayerFiles& files,
                                        const U32 generation,
                                        TextureArrays& arraysOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        bool built = true;
        for ( U8 i = 0u; i < to_base( Decals::TextureArray::COUNT ); ++i )
        {
            const vector<Str<64>>& arrayFiles = files[i];
            if ( arrayFiles.empty() )
            {
                continue;
            }

            const Decals::TextureArray array = static_cast<Decals::TextureArray>( i );
            const bool srgb = array == Decals::TextureArray::COLOUR;
            const U16 size = Decals::TextureArraySize( array );

            ImageTools::ImportOptions options{};
            // Every layer waits for its cook, so the array never mixes block-compressed and decoded layers
            options._waitForDDSConversion = true;
            // The normal array packs roughness and height next to the normal, so it is data, not a normal map
            options._isNormalMap = false;
            options._alphaChannelTransparency = array == Decals::TextureArray::COLOUR;
            options._outputFormat = ImageTools::ImageOutputFormat::BC7;

            std::bitset<Config::Decals::MAX_ARRAY_LAYERS> usePlaceholder{};
            std::optional<ImageTools::ImageData> storage;
            const auto loadLayers = [&]( const bool decodedOnly ) -> bool
            {
                // Drop earlier layers before decoding again, so a retry never holds both copies
                storage.reset();
                ImageTools::ImageData& image = storage.emplace();
                if ( decodedOnly )
                {
                    // Normalize mixed source bit depths (e.g. RGBA16 + RGBA8) to 8-bit
                    image.requestedFormat( GFXDataFormat::UNSIGNED_BYTE );
                }
                const auto loadLayer = [&]( const ResourcePath& path, const std::string_view name )
                {
                    const U16 layersBefore = image.layerCount();
                    const bool loaded = decodedOnly ? image.loadUncooked( options, srgb, size, size, path, name )
                                                    : image.loadFromFile( _context, srgb, size, size, path, name, options );
                    // A failed load must not leave a partial layer behind, or every later layer would shift
                    return loaded && image.layerCount() == layersBefore + 1u;
                };

                GFXImageFormat layerFormat = GFXImageFormat::COUNT;
                GFXDataFormat layerDataType = GFXDataFormat::COUNT;
                for ( size_t layerIdx = 0u; layerIdx < arrayFiles.size(); ++layerIdx )
                {
                    const Str<64>& file = arrayFiles[layerIdx];
                    const bool isPlaceholder = ( layerIdx < Config::Decals::MAX_ARRAY_LAYERS && usePlaceholder.test( layerIdx ) ) ||
                                               file == Decals::PLACEHOLDER_TEXTURE_MARKER;
                    const ResourcePath folder = isPlaceholder ? Paths::g_texturesLocation : Paths::g_decalTexturesLocation;
                    const std::string_view fileName = isPlaceholder ? std::string_view{ Texture::MissingTextureFileName() } : std::string_view{ file.c_str(), file.size() };
                    const U16 layersBefore = image.layerCount();
                    // The descriptor loader already reported a name that is not a plain file name
                    const bool readable = isPlaceholder || Decals::IsDecalAssetName( fileName );
                    if ( !readable || !fileExists( folder / fileName ) || !loadLayer( folder, fileName ) )
                    {
                        if ( image.layerCount() != layersBefore )
                        {
                            return false;
                        }
                        if ( !decodedOnly )
                        {
                            Console::errorfn( LOCALE_STR( "ERROR_DECAL_DECALPOOL_DECAL_TEXTURE_MISSING_OR_UNREADABLE" ), folder / fileName );
                        }
                        if ( isPlaceholder || !loadLayer( Paths::g_texturesLocation, Texture::MissingTextureFileName() ) )
                        {
                            return false;
                        }
                    }

                    // A failed cook or incompatible authored DDS leaves its layer with a different format or mip chain than earlier layers
                    const bool formatMismatch = layerFormat != GFXImageFormat::COUNT && ( image.format() != layerFormat || image.dataType() != layerDataType );
                    if ( formatMismatch || !ImageTools::HaveCompatibleMipChains( image.imageLayers() ) )
                    {
                        if ( !isPlaceholder && layerIdx < Config::Decals::MAX_ARRAY_LAYERS )
                        {
                            if ( decodedOnly )
                            {
                                Console::errorfn( LOCALE_STR( "ERROR_DECAL_DECALPOOL_DECAL_TEXTURE_HAS_INCOMPATIBLE_FORMAT" ), folder / fileName );
                            }
                            usePlaceholder.set( layerIdx );
                        }
                        return false;
                    }
                    layerFormat = image.format();
                    layerDataType = image.dataType();
                }

                return true;
            };

            bool loaded = false;
            for ( ;; )
            {
                const size_t previousPlaceholders = usePlaceholder.count();
                loaded = loadLayers( false ) || loadLayers( true );
                if ( loaded || usePlaceholder.count() == previousPlaceholders )
                {
                    break;
                }
            }
            if ( !loaded )
            {
                built = false;
                continue;
            }

            const ImageTools::ImageData& image = *storage;
            TextureDescriptor textureDescriptor{};
            textureDescriptor._texType = TextureType::TEXTURE_2D_ARRAY;
            textureDescriptor._layerCount = image.layerCount();
            textureDescriptor._packing = srgb ? GFXImagePacking::NORMALIZED_SRGB : GFXImagePacking::NORMALIZED;
            textureDescriptor._baseFormat = image.format();
            textureDescriptor._dataType = image.dataType();
            textureDescriptor._mipMappingState = MipMappingState::AUTO;
            textureDescriptor._textureOptions = options;

            // Each pool owns its arrays: a scene that loads while another is active must not replace the active scene's layers
            // A rebuild must not find the arrays it replaces in the resource cache, so each generation has its own name
            const string name = Util::StringFormat( "DECAL_{}_ARRAY_{}_{}",
                                                    Decals::Names::textureArray[i],
                                                    parentScene().getGUID(),
                                                    generation );
            ResourceDescriptor<Texture> resource( name, textureDescriptor );
            resource.waitForReady( true );
            arraysOut[i] = CreateResource( resource );
            Texture* const texture = Get( arraysOut[i] );
            if ( texture == nullptr || texture->createWithData( image, {} ) == ImageUsage::UNDEFINED )
            {
                // A failed load hands back a released handle; drop it so the destructor skips it
                if ( texture == nullptr )
                {
                    arraysOut[i] = INVALID_HANDLE<Texture>;
                }
                built = false;
            }
        }

        return built;
    }

    bool DecalPool::spawnDecal( const U32 requester, const Decals::Placement& placement, const I64 owner ) noexcept
    {
        return _acceptSpawns && placement._definition < _store->definitionCount() &&
               _spawns->push( requester, placement, owner );
    }

    void DecalPool::beginStep( const U32 gameTimeMS )
    {
        if ( enabled() )
        {
            _store->expireTransients( gameTimeMS );
            _acceptSpawns = true;
        }
    }

    void DecalPool::finishStep( const U32 gameTimeMS )
    {
        if ( !_acceptSpawns )
        {
            return;
        }
        _acceptSpawns = false;
        _spawns->apply( *_store, gameTimeMS, [this]( const I64 owner, Decals::Placement& worldInOut )
        {
            return Decals::ResolveAttachment( *parentScene().sceneGraph(), owner, worldInOut );
        } );
    }

    void DecalPool::resetTransients()
    {
        if ( enabled() )
        {
            _acceptSpawns = false;
            _spawns->clear();
            _store->clearTransients();
        }
    }

    U16 DecalPool::findDefinition( const std::string_view name ) const noexcept
    {
        for ( size_t i = 0u; i < _definitionAssets.size(); ++i )
        {
            if ( std::string_view{ _definitionAssets[i]._name } == name )
            {
                return to_U16( i );
            }
        }
        return Decals::INVALID_DEFINITION;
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
                    constexpr std::string_view FORMAT = "[DecalMetrics] frame={} active={} transient={} visible={} capped={} spawned={} evicted={}";
                    Console::printfn( FORMAT,                      //format
                                      frame,                       //frame
                                      _store->liveCount(),         //active
                                      _store->transientCount(),    //transient
                                      _lastFrameMetrics._visible,  //visible
                                      _lastFrameMetrics._capped,   //capped
                                      _store->spawnedCount(),      //spawned
                                      _store->evictedCount() );    //evicted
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
        constexpr std::array<PerFrameSlot, to_base( Decals::TextureArray::COUNT )> textureArraySlots
        {
            PerFrameSlot::DECAL_COLOUR_ARRAY,
            PerFrameSlot::DECAL_NORMAL_ARRAY,
            PerFrameSlot::DECAL_SURFACE_ARRAY
        };
        for ( U8 i = 0u; i < to_base( Decals::TextureArray::COUNT ); ++i )
        {
            // Shaders declare these slots even when they shade no decals, and Vulkan resolves every bound view.
            // An array without layers, or one that failed to build, has no image, so bind the engine's default array in its place.
            const Handle<Texture> texture = _textureArraysReady && _textureArrays[i] != INVALID_HANDLE<Texture> ? _textureArrays[i] : Texture::DefaultTexture2DArray();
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
