// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/Texture.h"
#include "Core/Headers/RenderSmokeTest.h"

#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/DisplayManager.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Utility/Headers/DDSCache.h"
#include "Utility/Headers/Localization.h"
#include "Utility/Headers/SourceIndex.h"

namespace Divide
{

    namespace
    {
        constexpr U16 TRANSPARENCY_CACHE_VERSION = 4u;
        constexpr size_t TRANSPARENCY_CACHE_SIZE = sizeof(U16) + sizeof(U64) * 3u + sizeof(U8) * 2u;
    }

    [[nodiscard]] bool IsEmpty( const TextureLayoutChanges& changes ) noexcept
    {
        for ( const TextureLayoutChange& it : changes )
        {
            if ( it._targetView._srcTexture != nullptr &&
                 it._targetLayout != ImageUsage::COUNT &&
                 it._sourceLayout != it._targetLayout )
            {
                return false;
            }
        }

        return true;
    }

    Str<64> Texture::s_missingTextureFileName( "missing_texture.jpg" );

    SamplerDescriptor Texture::s_defaultSampler;
    Handle<Texture> Texture::s_defaultTexture2D = INVALID_HANDLE<Texture>;
    Handle<Texture> Texture::s_defaultTexture2DArray = INVALID_HANDLE<Texture>;
    std::array<Handle<Texture>, to_base( TextureType::COUNT ) * 4u> Texture::s_defaultTextures = create_array<to_base( TextureType::COUNT ) * 4u>( INVALID_HANDLE<Texture> );
    bool Texture::s_useDDSCache = true;

    void Texture::OnStartup()
    {
        ImageTools::OnStartup( false );

        s_defaultTextures.fill( INVALID_HANDLE<Texture> );
        for ( U8 type = 0u; type < to_base( TextureType::COUNT ); ++type )
        {
            for ( U8 format = 0u; format < 4u; ++format )
            {
                if ( format == 3u && static_cast<TextureType>(type) == TextureType::TEXTURE_3D )
                {
                    // GLSL has no sampler3DShadow.
                    continue;
                }
                const GFXDataFormat sampledDataType = format == 1u ? GFXDataFormat::SIGNED_INT
                                                   : format == 2u ? GFXDataFormat::UNSIGNED_INT : GFXDataFormat::UNSIGNED_BYTE;
                const TextureDescriptor descriptor = DefaultTextureDescriptor( static_cast<TextureType>(type), sampledDataType, format == 3u );
                const size_t index = type * 4u + format;
                s_defaultTextures[index] = CreateResource( ResourceDescriptor<Texture>(
                    Util::StringFormat("defaultEmptyTexture_{}_{}", type, format).c_str(), descriptor ) );
                Get(s_defaultTextures[index])->createDefaultData();
            }
        }
        s_defaultTexture2D = DefaultTexture( TextureType::TEXTURE_2D, GFXDataFormat::UNSIGNED_BYTE, false );
        s_defaultTexture2DArray = DefaultTexture( TextureType::TEXTURE_2D_ARRAY, GFXDataFormat::UNSIGNED_BYTE, false );

        s_defaultSampler._wrapU = TextureWrap::CLAMP_TO_EDGE;
        s_defaultSampler._wrapV = TextureWrap::CLAMP_TO_EDGE;
        s_defaultSampler._wrapW = TextureWrap::CLAMP_TO_EDGE;
        s_defaultSampler._minFilter = TextureFilter::NEAREST;
        s_defaultSampler._magFilter = TextureFilter::NEAREST;
        s_defaultSampler._mipSampling = TextureMipSampling::NONE;
        s_defaultSampler._anisotropyLevel = 0u;
    }

    void Texture::OnShutdown() noexcept
    {
        SourceIndex::Flush();

        for ( Handle<Texture>& texture : s_defaultTextures )
        {
            if ( texture != INVALID_HANDLE<Texture> )
            {
                DestroyResource(texture);
            }
        }
        s_defaultTexture2D = s_defaultTexture2DArray = INVALID_HANDLE<Texture>;
    }

    bool Texture::UseTextureDDSCache() noexcept
    {
        return s_useDDSCache;
    }

    Handle<Texture> Texture::DefaultTexture2D() noexcept
    {
        return s_defaultTexture2D;
    }
    
    Handle<Texture> Texture::DefaultTexture2DArray() noexcept
    {
        return s_defaultTexture2DArray;
    }

    Handle<Texture> Texture::DefaultTexture( const TextureType type, const GFXDataFormat sampledDataType, const bool depth ) noexcept
    {
        DIVIDE_ASSERT( type < TextureType::COUNT );
        const U8 format = depth ? 3u : sampledDataType == GFXDataFormat::SIGNED_INT ? 1u
                                    : sampledDataType == GFXDataFormat::UNSIGNED_INT ? 2u : 0u;
        const Handle<Texture> texture = s_defaultTextures[to_base(type) * 4u + format];
        DIVIDE_ASSERT( texture != INVALID_HANDLE<Texture> );
        return texture;
    }

    TextureDescriptor Texture::DefaultTextureDescriptor( const TextureType type, const GFXDataFormat sampledDataType, const bool depth ) noexcept
    {
        DIVIDE_ASSERT( type < TextureType::COUNT );
        DIVIDE_ASSERT( !depth || type != TextureType::TEXTURE_3D );
        TextureDescriptor descriptor{};
        descriptor._texType = type;
        descriptor._layerCount = 1u;
        descriptor._mipMappingState = MipMappingState::OFF;
        if ( depth )
        {
            descriptor._dataType = GFXDataFormat::FLOAT_32;
            descriptor._baseFormat = GFXImageFormat::RED;
            descriptor._packing = GFXImagePacking::DEPTH;
        }
        else if ( sampledDataType == GFXDataFormat::SIGNED_INT || sampledDataType == GFXDataFormat::UNSIGNED_INT )
        {
            descriptor._dataType = sampledDataType;
            descriptor._packing = GFXImagePacking::UNNORMALIZED;
        }
        return descriptor;
    }

    void Texture::createDefaultData()
    {
        const U16 faces = IsCubeTexture(_descriptor._texType) ? 6u : 1u;
        const U8 bytesPerPixel = GetBytesPerPixel( _descriptor._dataType, _descriptor._baseFormat, _descriptor._packing );
        vector<Byte> data(bytesPerPixel, to_byte(0u));
        if ( _descriptor._packing == GFXImagePacking::NORMALIZED )
        {
            data[3u] = to_byte(1u);
        }
        else if ( _descriptor._packing == GFXImagePacking::UNNORMALIZED )
        {
            const U32 alpha = 1u;
            std::memcpy( data.data() + 3u * sizeof(U32), &alpha, sizeof(alpha) );
        }
        ImageTools::ImageData image{};
        DIVIDE_EXPECTED_CALL( image.loadFromMemory( data, vec3<U16>(1u), faces, numChannels() ) );
        ImageUsage usage = prepareTextureData( vec3<U16>(1u), 1u, true );
        loadDataInternal( image, {._alignment = 1u} );
        usage = ImageUsage::SHADER_READ;
        submitTextureData(usage);
    }

    const SamplerDescriptor Texture::DefaultSampler() noexcept
    {
        return s_defaultSampler;
    }

    U8 Texture::GetBytesPerPixel( const GFXDataFormat format, const GFXImageFormat baseFormat, const GFXImagePacking packing ) noexcept
    {
        if ( packing == GFXImagePacking::RGB_565 || packing == GFXImagePacking::RGBA_4444 )
        {
            return 2u;
        }

        U8 bytesPerChannel = 1u;
        switch ( format )
        {
            case GFXDataFormat::UNSIGNED_SHORT:
            case GFXDataFormat::SIGNED_SHORT:
            case GFXDataFormat::FLOAT_16: bytesPerChannel = 2u; break;

            case GFXDataFormat::UNSIGNED_INT:
            case GFXDataFormat::SIGNED_INT:
            case GFXDataFormat::FLOAT_32: bytesPerChannel = 4u; break;
            default: break;
        };

        return NumChannels( baseFormat ) * bytesPerChannel;
    }

    Texture::Texture( PlatformContext& context, const ResourceDescriptor<Texture>& descriptor )
       : CachedResource( descriptor, "Texture" )
       , GraphicsResource( context.gfx(), Type::TEXTURE, getGUID(), _ID( resourceName() ) )
       , _descriptor( descriptor._propertyDescriptor )
    {
        if ( HasUsageFlagSet(_descriptor, ImageUsage::SHADER_READ_WRITE) )
        {
            AddImageUsageFlag(_descriptor, ImageUsage::SHADER_READ);
        }

        DIVIDE_ASSERT( descriptor.enumValue() < to_base( TextureType::COUNT ) );
        DIVIDE_ASSERT(_descriptor._packing != GFXImagePacking::COUNT &&
                      _descriptor._baseFormat != GFXImageFormat::COUNT &&
                      _descriptor._dataType != GFXDataFormat::COUNT);

        _loadedFromFile = !descriptor.assetName().empty();

        if ( _loadedFromFile )
        {
            if ( assetLocation().empty() )
            {
                assetLocation( Paths::g_texturesLocation );
            }

            DIVIDE_ASSERT( assetLocation().string().find(',' ) == string::npos, "TextureLoaderImpl error: All textures for a single array must be loaded from the same location!" );

            const bool isCubeMap = IsCubeTexture( _descriptor._texType );

            const U16 numCommas = to_U16( std::count( std::cbegin( descriptor.assetName() ), std::cend( descriptor.assetName() ), ',' ) );
            if ( numCommas > 0u )
            {
                const U16 targetLayers = numCommas + 1u;

                if ( isCubeMap )
                {
                    // Each layer needs 6 images
                    DIVIDE_ASSERT( targetLayers >= 6u && targetLayers % 6u == 0u, "TextureLoaderImpl error: Invalid number of source textures specified for cube map!" );

                    if ( _descriptor._layerCount == 0u )
                    {
                        _descriptor._layerCount = TextureLayersForImageLayers( _descriptor._texType, targetLayers );
                    }

                    DIVIDE_ASSERT( _descriptor._layerCount == TextureLayersForImageLayers( _descriptor._texType, targetLayers ) );

                    // We only use cube arrays to simplify some logic in the texturing code
                    if ( _descriptor._texType == TextureType::TEXTURE_CUBE_MAP )
                    {
                        _descriptor._texType = TextureType::TEXTURE_CUBE_ARRAY;
                    }
                }
                else
                {
                    if ( _descriptor._layerCount == 0u )
                    {
                        _descriptor._layerCount = targetLayers;
                    }

                    DIVIDE_ASSERT( _descriptor._layerCount == targetLayers, "TextureLoaderImpl error: Invalid number of source textures specified for texture array!" );
                }
            }

        }

        if ( _descriptor._layerCount == 0u )
        {
            _descriptor._layerCount = 1u;
        }
    }

    Texture::~Texture()
    {
    }

    bool Texture::load( PlatformContext& context )
    {
        if ( !loadInternal() )
        {
            // prepareTextureData sets the width before upload. A backend failure must still fail the load.
            const bool canUsePlaceholder = _width == 0u && _descriptor._texType == TextureType::TEXTURE_2D_ARRAY && _descriptor._layerCount > 1u &&
                                           _descriptor._usageMask == (1u << to_base( ImageUsage::SHADER_READ )) &&
                                           !_descriptor._allowRegionUpdates && _descriptor._msaaSamples == 0u &&
                                           (_descriptor._packing == GFXImagePacking::NORMALIZED || _descriptor._packing == GFXImagePacking::NORMALIZED_SRGB);
            if ( !canUsePlaceholder )
            {
                Console::errorfn( LOCALE_STR( "ERROR_TEXTURE_LOADER_FILE" ), assetLocation(), assetName(), resourceName() );
                return false;
            }

            // A single missing image cannot be mixed with the other layers. Repeat one opaque magenta texel per layer.
            constexpr std::array magenta{ Byte{ 255u }, Byte{ 0u }, Byte{ 255u }, Byte{ 255u } };
            _descriptor._baseFormat = GFXImageFormat::RGBA;
            _descriptor._dataType = GFXDataFormat::UNSIGNED_BYTE;
            _hasTransparency = false;
            _hasTranslucency = false;
            if ( createWithData( magenta, vec3<U16>( 1u ), {} ) != ImageUsage::SHADER_READ )
            {
                return false;
            }
            Console::printfn( LOCALE_STR( "TEXTURE_ARRAY_PLACEHOLDER" ), resourceName(), assetName() );
        }

        return CachedResource::load( context );
    }

    bool Texture::postLoad()
    {
        return CachedResource::postLoad();
    }

    bool Texture::HasValidFileLayerCount( const TextureDescriptor& descriptor, const U16 imageLayers ) noexcept
    {
        if ( IsCubeTexture( descriptor._texType ) )
        {
            return imageLayers > 0u && imageLayers % 6u == 0u;
        }

        return IsArrayTexture( descriptor._texType ) ? imageLayers == descriptor._layerCount : imageLayers == 1u;
    }

    U16 Texture::TextureLayersForImageLayers( const TextureType type, const U16 imageLayers ) noexcept
    {
        return IsCubeTexture( type ) ? to_U16( imageLayers / 6u ) : imageLayers;
    }

    U16 Texture::ResolveMipCount( const vec3<U16>& dimensions, const MipMappingState state, const U16 suppliedMipCount ) noexcept
    {
        if ( state == MipMappingState::OFF )
        {
            return 1u;
        }

        const U16 longestSide = std::max( { dimensions.width, dimensions.height, dimensions.depth } );
        const U16 fullMipCount = MipCount( longestSide, U16{ 1u } );
        return state == MipMappingState::MANUAL && suppliedMipCount > 0u
             ? std::min( suppliedMipCount, fullMipCount )
             : fullMipCount;
    }

    bool Texture::GetViewLayerRange( const TextureType sourceType, TextureType targetType, const U16 textureLayers, const SubRange requested, SubRange& rangeOut ) noexcept
    {
        if ( targetType == TextureType::COUNT )
        {
            targetType = sourceType;
        }

        U32 availableLayers = sourceType == TextureType::TEXTURE_3D ? 1u : textureLayers;
        if ( IsCubeTexture( sourceType ) && !IsCubeTexture( targetType ) )
        {
            availableLayers *= 6u;
        }

        if ( availableLayers >= ALL_LAYERS || requested._offset >= availableLayers || requested._count == 0u )
        {
            return false;
        }

        const bool arrayView = IsArrayTexture( targetType );
        const U32 selectedCount = requested._count == ALL_LAYERS
                                ? (arrayView ? availableLayers - requested._offset : 1u)
                                : requested._count;
        if ( selectedCount > availableLayers - requested._offset || (!arrayView && selectedCount != 1u) )
        {
            return false;
        }

        rangeOut = { requested._offset, to_U16( selectedCount ) };
        return true;
    }

    bool Texture::CoversAllLayers( const U16 textureLayers, const SubRange requested ) noexcept
    {
        return requested._offset == 0u && requested._count >= textureLayers;
    }

    bool Texture::loadInternal()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Streaming );

        if ( _loadedFromFile )
        {
            const GFXDataFormat requestedFormat = _descriptor._dataType;
            DIVIDE_ASSERT( requestedFormat == GFXDataFormat::UNSIGNED_BYTE ||  // Regular image format
                    requestedFormat == GFXDataFormat::UNSIGNED_SHORT || // 16Bit
                    requestedFormat == GFXDataFormat::FLOAT_16 ||       // 16Bit
                    requestedFormat == GFXDataFormat::FLOAT_32 ||       // HDR
                    requestedFormat == GFXDataFormat::COUNT );          // Auto

            // Each texture face/layer must be in a comma separated list
            istringstream textureFileList( assetName().c_str() );

            std::optional<ImageTools::ImageData> storage;
            TextureTransparencyInfo transparency{};
            bool hasValidEntries = false;
            // We loop over every texture in the above list and store it in this temporary string
            const ResourcePath currentTextureFullPath = assetLocation().empty() ? Paths::g_texturesLocation : assetLocation();

            bool laterLayerFailed = false;
            const auto loadLayers = [&]( const bool decodedOnly ) -> bool
            {
                // Drop earlier layers before decoding again, so a retry never holds both copies
                storage.reset();
                ImageTools::ImageData& dataStorage = storage.emplace();
                dataStorage.requestedFormat( requestedFormat );
                transparency = {};
                hasValidEntries = false;
                laterLayerFailed = false;
                _isPlaceholder = false;
                GFXImageFormat layerFormat = GFXImageFormat::COUNT;
                GFXDataFormat layerDataType = GFXDataFormat::COUNT;

                textureFileList.clear();
                textureFileList.seekg( 0 );
                string currentTextureFile;
                while ( Util::GetLine( textureFileList, currentTextureFile, ',' ) )
                {
                    if ( currentTextureFile.empty() )
                    {
                        continue;
                    }

                    const U16 loadedLayers = dataStorage.layerCount();
                    if ( !loadFile( currentTextureFullPath, Util::Trim(currentTextureFile), dataStorage, transparency, decodedOnly ) )
                    {
                        laterLayerFailed = loadedLayers > 0u;
                        return false;
                    }

                    if ( hasValidEntries && (dataStorage.format() != layerFormat || dataStorage.dataType() != layerDataType) )
                    {
                        // A cook failure on an earlier layer leaves it decoded next to cooked layers, so the decoded retry may still match
                        laterLayerFailed = !decodedOnly;
                        Console::errorfn( LOCALE_STR( "ERROR_TEXTURE_LOADER_LAYER_FORMAT" ), resourceName().c_str(), currentTextureFile );
                        return false;
                    }
                    layerFormat = dataStorage.format();
                    layerDataType = dataStorage.dataType();
                    hasValidEntries = true;
                }
                return hasValidEntries;
            };

            if ( !loadLayers( false ) )
            {
                // A failed cook cannot mix decoded and block-compressed layers, so decode the whole list instead
                if ( !laterLayerFailed || !loadLayers( true ) )
                {
                    return false;
                }
            }
            ImageTools::ImageData& dataStorage = *storage;

            if ( !HasValidFileLayerCount( _descriptor, dataStorage.layerCount() ) )
            {
                Console::errorfn( LOCALE_STR( IsCubeTexture( _descriptor._texType ) ?
                                             "ERROR_TEXTURE_LOADER_CUBMAP_INIT_COUNT" :
                                             "ERROR_TEXTURE_LOADER_ARRAY_INIT_COUNT" ), resourceName().c_str() );
                return false;
            }

            _hasTransparency = transparency.hasTransparency();
            _hasTranslucency = transparency.hasTranslucency();
            _descriptor._baseFormat = dataStorage.format();
            _descriptor._dataType = dataStorage.dataType();
            if ( createWithData( dataStorage, {} ) != ImageUsage::SHADER_READ )
            {
                return false;
            }
        }

        return true;
    }

    U8 Texture::numChannels() const noexcept
    {
        // Block-compressed and BGR formats count too. A texture served from the DDS cache is block-compressed,
        // and reporting no channels for it made materials stop treating a packed metallic-roughness map as packed.
        return _descriptor._baseFormat == GFXImageFormat::COUNT ? U8_ZERO : NumChannels( _descriptor._baseFormat );
    }

    bool Texture::loadFile( const ResourcePath& path, const std::string_view name, ImageTools::ImageData& fileData,
                            TextureTransparencyInfo& transparency, const bool decodedOnly )
    {
        const bool srgb = _descriptor._packing == GFXImagePacking::NORMALIZED_SRGB;
        const U16 firstLayer = fileData.layerCount();

        const auto loadLayer = [&]( const ResourcePath& layerPath, const std::string_view layerName )
        {
            return decodedOnly ? fileData.loadUncooked( _descriptor._textureOptions, srgb, _width, _height, layerPath, layerName )
                               : fileData.loadFromFile( _context.context(), srgb, _width, _height, layerPath, layerName, _descriptor._textureOptions );
        };

        const bool exists = fileExists( path / name );
        if ( !exists || !loadLayer( path, name ) )
        {
            if ( _descriptor._textureOptions._outputFormat == ImageTools::ImageOutputFormat::BC4 )
            {
                RenderSmokeTest::RecordBC4LoadFailure();
            }
            if ( fileData.layerCount() > 0 )
            {
                if ( !exists )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_TEXTURE_LAYER_LOAD" ), name );
                }
                return false;
            }

            Console::errorfn( LOCALE_STR( "ERROR_TEXTURE_LOAD" ), name );
            if ( !loadLayer( Paths::g_texturesLocation, s_missingTextureFileName ) )
            {
                return false;
            }
            _isPlaceholder = true;
        }

        return CheckTextureTransparency( _context.context(), _descriptor._textureOptions._alphaChannelTransparency,
                                         path, name, fileData, firstLayer, transparency );
    }

    ImageUsage Texture::prepareTextureData( const vec3<U16>& dimensions, const U16 layers, const bool makeImmutable, const U16 suppliedMipCount )
    {
        _width  = dimensions.x;
        _height = dimensions.y;
        _depth  = dimensions.z;
        _layerCount = layers;

        DIVIDE_ASSERT( _width > 0u && _height > 0u && _depth > 0u && _layerCount > 0u, "Texture error: Invalid texture dimensions!" );

        validateDescriptor( makeImmutable, suppliedMipCount );
        return ImageUsage::UNDEFINED;
    }

    void Texture::submitTextureData(ImageUsage& crtUsageInOut)
    {
        DIVIDE_ASSERT(crtUsageInOut != ImageUsage::UNDEFINED);
    }

    ImageUsage Texture::createWithData(const ImageTools::ImageData& imageData, const PixelAlignment& pixelUnpackAlignment)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);

        if ( !ImageTools::HaveCompatibleMipChains( imageData.imageLayers() ) ||
             (IsCubeTexture( _descriptor._texType ) && imageData.layerCount() % 6u != 0u) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TEXTURE_LOADER_MIP_CHAINS" ), resourceName().c_str() );
            return ImageUsage::UNDEFINED;
        }

        const bool uploadsImageData = !IsRenderTargetAttachment( descriptor() );
        const vec3<U16> dimensions = imageData.dimensions( 0u, 0u );
        const bool compressed = IsCompressed( _descriptor._baseFormat );
        const bool autoCompressed = uploadsImageData && compressed && _descriptor._mipMappingState == MipMappingState::AUTO;
        if ( autoCompressed )
        {
            const U16 fullMipCount = ResolveMipCount( dimensions, MipMappingState::AUTO, 0u );
            if ( imageData.mipCount() < fullMipCount && !_descriptor._textureOptions._skipMipMaps )
            {
                Console::warnfn( LOCALE_STR( "WARN_TEXTURE_COMPRESSED_TEXTURE_SUPPLIES_MIP_LEVELS_SAMPLING" ),
                                 resourceName().c_str(), imageData.mipCount(), fullMipCount );
            }
            _descriptor._mipMappingState = MipMappingState::MANUAL;
        }

        const bool writableMips = _descriptor._allowRegionUpdates ||
                                  HasUsageFlagSet( _descriptor, ImageUsage::SHADER_WRITE ) ||
                                  HasUsageFlagSet( _descriptor, ImageUsage::SHADER_READ_WRITE );
        const bool useSuppliedMipCount = uploadsImageData && !imageData.hasDummyData() &&
                                         (autoCompressed || (!writableMips && (_loadedFromFile || compressed)));
        const U16 textureLayers = TextureLayersForImageLayers( _descriptor._texType, imageData.layerCount() );
        ImageUsage ret = prepareTextureData( dimensions, textureLayers, true, useSuppliedMipCount ? imageData.mipCount() : 0u );
        DIVIDE_UNUSED(ret);

        if ( uploadsImageData )
        {
            loadDataInternal(imageData, pixelUnpackAlignment);

            ret = ImageUsage::SHADER_READ;
        }

        submitTextureData(ret);

        return ret;
    }

    ImageUsage Texture::createWithData( const std::span<const Byte> data, const vec3<U16>& dimensions, const PixelAlignment& pixelUnpackAlignment )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        // This should never be called for compressed textures
        DIVIDE_ASSERT( !IsCompressed( _descriptor._baseFormat ) );
        // We can't manually specify data for msaa textures.
        DIVIDE_ASSERT( _descriptor._msaaSamples == 0u || data.empty());
        DIVIDE_ASSERT(dimensions.depth > 0u && _descriptor._layerCount > 0u);

        // ImageData uses a layer per cube face so we need to adjust the layer count accordingly
        const U16 faces = _descriptor._layerCount * (IsCubeTexture(_descriptor._texType) ? 6u : 1u);

        // Attachments never upload texels, so a full-size CPU copy would only cost RAM and time
        if ( IsRenderTargetAttachment( descriptor() ) )
        {
            ImageUsage ret = prepareTextureData( dimensions, TextureLayersForImageLayers( _descriptor._texType, faces ), true, 0u );
            submitTextureData( ret );
            return ret;
        }

        ImageTools::ImageData imgData{};
        if ( imgData.loadFromMemory(data, vec3<U16>(dimensions.width, dimensions.height, dimensions.depth), faces, GetBytesPerPixel(_descriptor._dataType, _descriptor._baseFormat, _descriptor._packing)))
        {
            return createWithData(imgData, pixelUnpackAlignment);
        }

        return ImageUsage::UNDEFINED;
    }

    bool Texture::IsValidUpdateRegion( const TextureType type, const vec3<U16>& dimensions, const U16 layers, const U16 mipCount,
                                       const U16 targetMip, const vec3<U16>& offset, const vec3<U16>& range ) noexcept
    {
        if ( type >= TextureType::COUNT || targetMip == ALL_MIPS || targetMip >= mipCount || targetMip >= 16u ||
             range.x == 0u || range.y == 0u || range.z == 0u )
        {
            return false;
        }

        const U32 width = std::max<U32>( 1u, dimensions.x >> targetMip );
        const U32 height = Is1DTexture( type ) ? 1u : std::max<U32>( 1u, dimensions.y >> targetMip );
        const U32 depth = Is3DTexture( type ) ? std::max<U32>( 1u, dimensions.z >> targetMip )
                        : SupportsZOffsetTexture( type ) ? U32( layers ) * (IsCubeTexture( type ) ? 6u : 1u) : 1u;
        return dimensions.x > 0u && dimensions.y > 0u && dimensions.z > 0u &&
               U32( offset.x ) + range.x <= width &&
               U32( offset.y ) + range.y <= height &&
               U32( offset.z ) + range.z <= depth;
    }

    bool Texture::GetUpdateLayout( const TextureDescriptor& descriptor, const vec3<U16>& range,
                                  const PixelAlignment& alignment, TextureUpdateLayout& layout ) noexcept
    {
        layout = {};
        if ( range.x == 0u || range.y == 0u || range.z == 0u ||
             (alignment._alignment != 1u && alignment._alignment != 2u &&
              alignment._alignment != 4u && alignment._alignment != 8u) )
        {
            return false;
        }

        size_t rowBytes = 0u;
        size_t rowCount = range.y;
        size_t rowStride = 0u;
        size_t sourceOffset = 0u;
        if ( IsCompressed( descriptor._baseFormat ) )
        {
            // OpenGL's compressed sub-image calls consume tightly packed blocks, not pixel-store strides.
            if ( Is1DTexture( descriptor._texType ) || alignment._rowLength != 0u ||
                 alignment._skipPixels != 0u || alignment._skipRows != 0u )
            {
                return false;
            }
            const GFXImageFormat format = descriptor._baseFormat;
            const size_t blockBytes = format == GFXImageFormat::BC1 || format == GFXImageFormat::BC1a ||
                                      format == GFXImageFormat::BC4s || format == GFXImageFormat::BC4u ? 8u : 16u;
            rowBytes = ((size_t( range.x ) + 3u) / 4u) * blockBytes;
            rowCount = (rowCount + 3u) / 4u;
            rowStride = rowBytes;
        }
        else
        {
            const size_t bytesPerPixel = GetBytesPerPixel( descriptor._dataType, descriptor._baseFormat, descriptor._packing );
            const size_t rowLength = alignment._rowLength == 0u ? range.x : alignment._rowLength;
            // Pixel-store parameters must also fit OpenGL's signed integer API.
            constexpr size_t maxPixelStore = std::numeric_limits<I32>::max();
            if ( bytesPerPixel == 0u || rowLength > maxPixelStore ||
                 alignment._skipPixels > maxPixelStore || alignment._skipRows > maxPixelStore ||
                 alignment._skipPixels + range.x > rowLength ||
                 rowLength > (SIZE_MAX - (alignment._alignment - 1u)) / bytesPerPixel )
            {
                return false;
            }
            rowBytes = size_t( range.x ) * bytesPerPixel;
            rowStride = (rowLength * bytesPerPixel + alignment._alignment - 1u) & ~(alignment._alignment - 1u);
            const size_t pixelSkip = alignment._skipPixels * bytesPerPixel;
            const size_t skipRows = descriptor._texType == TextureType::TEXTURE_1D ? 0u : alignment._skipRows;
            if ( skipRows > (SIZE_MAX - pixelSkip) / rowStride )
            {
                return false;
            }
            sourceOffset = skipRows * rowStride + pixelSkip;
        }

        if ( rowCount > SIZE_MAX / rowStride )
        {
            return false;
        }
        const size_t sliceStride = rowCount * rowStride;
        if ( size_t( range.z ) > (SIZE_MAX - sourceOffset) / sliceStride )
        {
            return false;
        }
        layout._rowBytes = rowBytes;
        layout._rowStride = rowStride;
        layout._sliceStride = sliceStride;
        layout._sourceOffset = sourceOffset;
        layout._rowCount = rowCount;
        layout._stagingSize = rowBytes * rowCount * range.z;
        layout._requiredSize = sourceOffset + sliceStride * (range.z - 1u) + rowStride * (rowCount - 1u) + rowBytes;
        return true;
    }

    void Texture::replaceData( const std::span<const Byte> data, const vec3<U16>& offset, const vec3<U16>& range, const U16 targetMipLevel, const PixelAlignment& pixelUnpackAlignment )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( data.empty() || range.x == 0u || range.y == 0u || range.z == 0u )
        {
            return;
        }

        if ( targetMipLevel == ALL_MIPS && offset.x == 0u && offset.y == 0u && offset.z == 0u &&
             (range.x > _width || range.y > _height || range.z > _depth) )
        {
            DIVIDE_ASSERT(targetMipLevel == ALL_MIPS, "Texture::replaceData: ALL_MIPS must be used when replacing the entire texture data!");
            _descriptor._layerCount = range.z;
            createWithData(data, range, pixelUnpackAlignment);
        }
        else
        {
            TextureUpdateLayout layout;
            const bool valid = _descriptor._allowRegionUpdates && _descriptor._msaaSamples == 0u &&
                               IsValidUpdateRegion( _descriptor._texType, {_width, _height, _depth}, _layerCount, _mipCount, targetMipLevel, offset, range ) &&
                               GetUpdateLayout( _descriptor, range, pixelUnpackAlignment, layout ) && data.size() >= layout._requiredSize;
            DIVIDE_ASSERT( valid, "Texture::replaceData: invalid region or insufficient source data!" );
            if ( !valid )
            {
                return;
            }
            if ( IsCompressed( _descriptor._baseFormat ) )
            {
                const U32 mipWidth = std::max<U32>( 1u, _width >> targetMipLevel );
                const U32 mipHeight = std::max<U32>( 1u, _height >> targetMipLevel );
                const bool blockAligned = offset.x % 4u == 0u && offset.y % 4u == 0u &&
                                          (range.x % 4u == 0u || U32( offset.x ) + range.x == mipWidth) &&
                                          (range.y % 4u == 0u || U32( offset.y ) + range.y == mipHeight);
                DIVIDE_ASSERT( blockAligned, "Texture::replaceData: compressed regions must align to blocks or mip edges!" );
                if ( !blockAligned )
                {
                    return;
                }
            }

            loadDataInternal( IsCompressed( _descriptor._baseFormat ) ? data.first( layout._stagingSize ) : data,
                              targetMipLevel, offset, range, pixelUnpackAlignment );
        }
    }

    bool CheckTextureTransparency( PlatformContext& context, const bool inspectAlpha, const ResourcePath& path,
                                   const std::string_view name, const ImageTools::ImageData& fileData,
                                   const U16 firstLayer, TextureTransparencyInfo& transparency )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( !inspectAlpha )
        {
            return true;
        }

        if ( firstLayer >= fileData.layerCount() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_TEXTURE_DID_NOT_PROVIDE_IMAGE_LAYER" ), name );
            return false;
        }

        TextureTransparencyInfo fileTransparency{};
        if ( fileData.hasDummyAlphaChannel() || !HasAlphaChannel( fileData.format() ) )
        {
            // Every texel is opaque and visible, so a merge with an alpha layer weighs this layer by its size
            for ( U32 layer = firstLayer; layer < fileData.layerCount(); ++layer )
            {
                const vec3<U16>& dimensions = fileData.dimensions( layer, 0u );
                fileTransparency._visiblePixels += to_U64( dimensions.width ) * dimensions.height * dimensions.depth;
            }
            transparency.merge( fileTransparency );
            return true;
        }

        const ResourcePath cachePath = ImageTools::DDSCache::CacheDirectory( path );
        ByteBuffer metadataCache;
        I64 sourceTime = 0;
        U64 sourceSize = 0u;
        FileError fileError = pathLastWriteTimeMicroseconds( fileData.decodedPath(), sourceTime );
        if ( fileError == FileError::NONE )
        {
            fileError = fileSize( fileData.decodedPath(), sourceSize );
        }
        const bool cacheAvailable = fileError == FileError::NONE;
        U64 sourceFingerprint = 0u;
        string cacheName;
        bool cacheHit = false;
        if ( cacheAvailable )
        {
            const vec3<U16>& dimensions = fileData.dimensions( firstLayer, 0u );
            const string signature = Util::StringFormat( "{}|{}|{}|{}|{}|{}|{}|{}|{}|{}",
                                                         fileData.decodedPath(), sourceTime, sourceSize,
                                                         to_base( fileData.format() ), to_base( fileData.dataType() ),
                                                         dimensions.width, dimensions.height, dimensions.depth,
                                                         fileData.layerCount() - firstLayer,
                                                         Config::TextureCache::VERSION );
            sourceFingerprint = _ID( signature.c_str() );
            cacheName = Util::StringFormat( "{}.alpha-{}-{}.cache", name, TRANSPARENCY_CACHE_VERSION, sourceFingerprint );

            {
                // Keeps an invalid-entry delete from racing a writer of the same file.
                const ImageTools::DDSCache::PathGuard guard( cachePath / cacheName );
                if ( fileExists( cachePath / cacheName ) )
                {
                    if ( metadataCache.loadFromFile( cachePath, cacheName ) &&
                         metadataCache.storageSize() == TRANSPARENCY_CACHE_SIZE )
                    {
                        U16 version = 0u;
                        U64 fingerprint = 0u;
                        metadataCache >> version >> fingerprint >> fileTransparency._nonOpaquePixels
                                      >> fileTransparency._visiblePixels >> fileTransparency._partialPixels;
                        cacheHit = version == TRANSPARENCY_CACHE_VERSION && fingerprint == sourceFingerprint &&
                                   fileTransparency._nonOpaquePixels <= TextureTransparencyInfo::PIXEL_THRESHOLD &&
                                   fileTransparency._partialPixels <= fileTransparency._visiblePixels;
                    }
                    if ( !cacheHit )
                    {
                        Console::warnfn( LOCALE_STR( "WARN_TEXTURE_IGNORING_INVALID_TRANSPARENCY_METADATA" ), cachePath / cacheName );
                        const FileError error = deleteFile( cachePath, cacheName );
                        if ( error != FileError::NONE && error != FileError::FILE_NOT_FOUND )
                        {
                            Console::warnfn( LOCALE_STR( "WARN_TEXTURE_COULD_NOT_REMOVE_INVALID_TRANSPARENCY_METADATA" ), cachePath / cacheName );
                        }
                    }
                }
            }
        }
        else
        {
            Console::warnfn( LOCALE_STR( "WARN_TEXTURE_COULD_NOT_INSPECT_TEXTURE_SOURCE_TRANSPARENCY" ),
                             fileData.decodedPath(), Names::fileError[to_base( fileError )] );
        }

        if ( !cacheHit )
        {
            fileTransparency = {};
            // Every texel is counted: the share of partial alpha decides between a cutout and a blend
            for ( U32 layer = firstLayer; layer < fileData.layerCount(); ++layer )
            {
                const vec3<U16>& dimensions = fileData.dimensions( layer, 0u );
                if ( dimensions.width == 0u || dimensions.height == 0u || dimensions.depth == 0u )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_TEXTURE_HAS_EMPTY_IMAGE_LAYER_ALPHA" ), name );
                    return false;
                }
                const U32 partitionSize = std::max( 16u, to_U32( dimensions.width / 10u ) );
                std::array<TextureTransparencyInfo, 11> partitions{};

                Parallel_For
                (
                    context.taskPool( TaskPoolType::HIGH_PRIORITY ),
                    ParallelForDescriptor
                    {
                        ._iterCount = dimensions.width,
                        ._partitionSize = partitionSize
                    },
                    [&]( const U32 start, const U32 end )
                    {
                        TextureTransparencyInfo local{};
                        for ( U32 x = start; x < end; ++x )
                        {
                            for ( U16 slice = 0u; slice < dimensions.depth; ++slice )
                            {
                                for ( I32 y = 0; y < dimensions.height; ++y )
                                {
                                    U8 alpha = 0u;
                                    fileData.getAlpha( to_I32( x ), y, alpha, layer, 0u, slice );
                                    local.add( alpha );
                                }
                            }
                        }
                        partitions[start / partitionSize] = local;
                    }
                );

                for ( const TextureTransparencyInfo& partition : partitions )
                {
                    fileTransparency.merge( partition );
                }
            }

            if ( cacheAvailable )
            {
                metadataCache.clear();
                metadataCache << TRANSPARENCY_CACHE_VERSION << sourceFingerprint << fileTransparency._nonOpaquePixels
                              << fileTransparency._visiblePixels << fileTransparency._partialPixels;
                const ImageTools::DDSCache::WriteResult result = ImageTools::DDSCache::Write
                (
                    cachePath, cacheName, [&]( const ResourcePath& tempPath )
                    {
                        const FileNameAndPath temp = splitPathToNameAndLocation( tempPath );
                        return metadataCache.dumpToFile( temp._path, temp._fileName );
                    }
                );
                if ( result._status != ImageTools::DDSCache::WriteStatus::CREATED &&
                     result._status != ImageTools::DDSCache::WriteStatus::ALREADY_EXISTS &&
                     result._status != ImageTools::DDSCache::WriteStatus::CANCELLED )
                {
                    Console::warnfn( LOCALE_STR( "WARN_TEXTURE_COULD_NOT_WRITE_TRANSPARENCY_METADATA_STATUS" ),
                                     cachePath / cacheName, to_base( result._status ), to_base( result._error ) );
                }
            }
        }

        transparency.merge( fileTransparency );
        Console::printfn( LOCALE_STR( "TEXTURE_HAS_TRANSPARENCY_TRANSLUCENCY" ),
                          name,
                          transparency.hasTransparency() ? "yes" : "no",
                          transparency.hasTranslucency() ? "yes" : "no" );

        return true;
    }

    void Texture::setSampleCount( U8 newSampleCount )
    {
        CLAMP( newSampleCount, U8_ZERO, DisplayManager::MaxMSAASamples() );
        if ( _descriptor._msaaSamples != newSampleCount )
        {
            _descriptor._msaaSamples = newSampleCount;
            createWithData( {}, { width(), height(), depth() }, {});
        }
    }

    void Texture::validateDescriptor( const bool makeImmutable, const U16 suppliedMipCount )
    {
        DIVIDE_UNUSED(makeImmutable);

        if ( _descriptor._packing == GFXImagePacking::NORMALIZED_SRGB )
        {
            bool valid = false;
            switch ( _descriptor._baseFormat )
            {
                case GFXImageFormat::RGB:
                case GFXImageFormat::BGR:
                case GFXImageFormat::RGBA:
                case GFXImageFormat::BGRA:
                case GFXImageFormat::BC1:
                case GFXImageFormat::BC1a:
                case GFXImageFormat::BC2:
                case GFXImageFormat::BC3:
                case GFXImageFormat::BC7:
                    valid = _descriptor._dataType == GFXDataFormat::UNSIGNED_BYTE;
                    break;

                case GFXImageFormat::RED: 
                case GFXImageFormat::RG: 
                case GFXImageFormat::BC3n: 
                case GFXImageFormat::BC4s: 
                case GFXImageFormat::BC4u: 
                case GFXImageFormat::BC5s: 
                case GFXImageFormat::BC5u: 
                case GFXImageFormat::BC6s: 
                case GFXImageFormat::BC6u:
                    break;

                case GFXImageFormat::COUNT:
                default:
                    DIVIDE_UNEXPECTED_CALL();
            }

            DIVIDE_GPU_ASSERT(valid, "SRGB textures are only supported for RGB/BGR(A) normalized formats!" );
        }
        else if ( IsDepthTexture( _descriptor._packing) )
        {
            DIVIDE_ASSERT( _descriptor._baseFormat == GFXImageFormat::RED, "Depth textures only supported for single channel formats");
        }

        // We may have a 1D texture
        DIVIDE_ASSERT( _width > 0u && _height > 0u );
        _mipCount = ResolveMipCount( {_width, _height, _depth}, _descriptor._mipMappingState, suppliedMipCount );
    }

    namespace
    {
        SubRange ResolveViewLayers( const Texture& texture, const TextureType targetType, const SubRange requested )
        {
            SubRange range{};
            if ( !Texture::GetViewLayerRange( texture.descriptor()._texType, targetType, texture.layerCount(), requested, range ) )
            {
                DIVIDE_UNEXPECTED_CALL_MSG
                (
                    Divide::Util::StringFormat("Invalid texture view layers for '{}': offset {}, count {}, available {}",
                                               texture.resourceName().c_str(),
                                               requested._offset,
                                               requested._count,
                                               texture.layerCount() )
                );
            }
            return range;
        }
    }

    ImageView Texture::getView() const noexcept
    {
        const ImageViewDescriptor descriptor
        {
            ._msaaSamples = _descriptor._msaaSamples,
            ._dataType    = _descriptor._dataType,
            ._baseFormat  = _descriptor._baseFormat,
            ._packing     = _descriptor._packing,
        };

        if ( _defaultViewCacheValid &&
             _defaultViewCacheState._descriptor == descriptor &&
             _defaultViewCacheState._texType == _descriptor._texType &&
             _defaultViewCacheState._mipCount == _mipCount &&
             _defaultViewCacheState._layerCount == _layerCount )
        {
            return _defaultViewCache;
        }

        const SubRange layerRange = ResolveViewLayers( *this, _descriptor._texType, { 0u, ALL_LAYERS } );

        _defaultViewCache = ImageView
        {
            ._descriptor = descriptor,
            ._srcTexture = this,
            ._subRange =
            {
                ._mipLevels =
                {
                    ._count = _mipCount
                },
                ._layerRange = layerRange
            }
        };

        _defaultViewCacheState._descriptor = descriptor;
        _defaultViewCacheState._texType = _descriptor._texType;
        _defaultViewCacheState._mipCount = _mipCount;
        _defaultViewCacheState._layerCount = _layerCount;
        _defaultViewCacheValid = true;

        return _defaultViewCache;
    }

    ImageView Texture::getView( const TextureType targetType ) const noexcept
    {
        ImageView ret = getView();
        ret._targetType = targetType;
        ret._subRange._layerRange = ResolveViewLayers( *this, targetType, { 0u, ALL_LAYERS } );
        return ret;
    }

    ImageView Texture::getView( const SubRange mipRange ) const noexcept
    {
        ImageView ret = getView();
        ret._subRange._mipLevels = { mipRange._offset, std::min( mipRange._count, ret._subRange._mipLevels._count) };
        return ret;
    }

    ImageView Texture::getView( const SubRange mipRange, const SubRange layerRange ) const noexcept
    {
        ImageView ret = getView( mipRange );
        ret._subRange._layerRange = ResolveViewLayers( *this, _descriptor._texType, layerRange );
        return ret;
    }

    ImageView Texture::getView( const TextureType targetType, const SubRange mipRange ) const noexcept
    {
        ImageView ret = getView( targetType );
        ret._subRange._mipLevels = { mipRange._offset, std::min( mipRange._count, ret._subRange._mipLevels._count ) };
        return ret;
    }

    ImageView Texture::getView( const TextureType targetType, const SubRange mipRange, const SubRange layerRange ) const noexcept
    {
        ImageView ret = getView( targetType, mipRange );
        ret._subRange._layerRange = ResolveViewLayers( *this, targetType, layerRange );
        return ret;
    }
};
