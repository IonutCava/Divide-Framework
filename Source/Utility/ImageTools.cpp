// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/ImageTools.h"
#include "Headers/DDSCache.h"
#include "Headers/SourceIndex.h"

#include "Utility/Headers/Localization.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Textures/Headers/Texture.h"

#include "Core/Headers/PlatformContext.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_FAILURE_USERMSG

#include "stb_image.h"
#define STB_IMAGE_RESIZE_IMPLEMENTATION

DISABLE_NON_MSVC_WARNING_PUSH("array-bounds-pointer-arithmetic")
#include "stb_image_resize2.h"
DISABLE_NON_MSVC_WARNING_POP()

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <fpng.h>

#include <glm/detail/type_half.hpp>

#include "Headers/TextureCompression.h"

#include <basisu/encoder/basisu_enc.h>
#include <basisu/transcoder/basisu_transcoder.h>

namespace Divide::ImageTools
{

#if defined(ENABLE_UNIT_TESTING)
    std::atomic_size_t s_sourceWholeFileBytes{ 0u };

    void ResetSourceWholeFileReadBytes() noexcept
    {
        s_sourceWholeFileBytes.store( 0u, std::memory_order_relaxed );
    }

    size_t SourceWholeFileReadBytes() noexcept
    {
        return s_sourceWholeFileBytes.load( std::memory_order_relaxed );
    }
#endif

namespace
{
    constexpr std::string_view TEXTURE_CACHE_VERSION_FILE = "cache.version";

    Mutex s_imageCompressionMutex;
    Mutex s_cacheVersionMutex;
    std::condition_variable s_fileLoadingCV;
    bool s_useUpperLeftOrigin = false;

    static fixed_vector<U64, 16, true> s_fileLoadingHashes;

    /// Loads images bottom row first while it lives, if asked to. The setting belongs to the thread and other code, such as
    /// CEGUI's image loader, links the same decoder, so it must not outlive the load.
    class ScopedRowFlip final : private NonCopyable
    {
    public:
        explicit ScopedRowFlip( const bool flip ) noexcept { stbi_set_flip_vertically_on_load_thread( flip ? 1 : 0 ); }
        ~ScopedRowFlip() { stbi_set_flip_vertically_on_load_thread( 0 ); }
    };

    template<typename T>
    void LowercaseASCII( T& value )
    {
        using Character = typename T::value_type;
        constexpr Character upperA = static_cast<Character>( 'A' );
        constexpr Character upperZ = static_cast<Character>( 'Z' );
        constexpr Character lowerA = static_cast<Character>( 'a' );
        for ( Character& character : value )
        {
            if ( character >= upperA && character <= upperZ )
            {
                character = static_cast<Character>( character + ( lowerA - upperA ) );
            }
        }
    }

    [[nodiscard]] std::filesystem::path LowercaseASCII( const std::filesystem::path& path )
    {
        auto nativePath = path.native();
        LowercaseASCII( nativePath );
        return std::filesystem::path{ MOV( nativePath ) };
    }

    [[nodiscard]] string TextureCacheVersionStamp()
    {
        return Util::StringFormat( "DIVIDE_TEXTURE_CACHE {}\n", Config::TextureCache::VERSION );
    }

    [[nodiscard]] FileError WriteTextureCacheVersion( const ResourcePath& root )
    {
        const string stamp = TextureCacheVersionStamp();
        const std::array<std::span<const Byte>, 1u> parts
        {
            { std::as_bytes( std::span{ stamp.data(), stamp.size() } ) }
        };
        return writeFileReplacing( root, TEXTURE_CACHE_VERSION_FILE, parts );
    }

    [[nodiscard]] FileError ClearTextureCacheFiles( const ResourcePath& root )
    {
        vector<DirectoryEntry> entries;
        const FileError listError = listDirectory( root, true, entries );
        if ( listError != FileError::NONE )
        {
            return listError;
        }

        for ( const DirectoryEntry& entry : entries )
        {
            if ( entry._type == FileSystemEntryType::FILE )
            {
                // path::extension() is empty for a file named exactly ".keep"
                if ( hasExtension( entry._path, "keep" ) ||
                     splitPathToNameAndLocation( entry._path )._fileName == ".keep" )
                {
                    continue;
                }

                const FileError deleteError = deleteFile( root / entry._path );
                if ( deleteError != FileError::NONE && deleteError != FileError::FILE_NOT_FOUND )
                {
                    return deleteError;
                }
            }
            else if ( entry._type == FileSystemEntryType::OTHER || entry._type == FileSystemEntryType::UNKNOWN )
            {
                return FileError::FILE_READ_ERROR;
            }
        }

        return FileError::NONE;
    }

    [[nodiscard]] bool ReadWholeFile( const ResourcePath& path, const std::string_view name, vector<U8>& dataOut )
    {
        U64 size = 0u;
        if ( fileSize( path / name, size ) != FileError::NONE || size == 0u )
        {
            return false;
        }
        dataOut.resize( to_size( size ) );
        size_t sizeRead = dataOut.size();
        return readFile( path, name, FileType::BINARY, reinterpret_cast<Byte*>(dataOut.data()), sizeRead ) == FileError::NONE && sizeRead == dataOut.size();
    }

    /// Full source image reads that warm cooked loads must avoid after an index hit
    [[nodiscard]] bool ReadWholeSourceFile( const ResourcePath& path, const std::string_view name, vector<U8>& dataOut )
    {
        if ( !ReadWholeFile( path, name, dataOut ) )
        {
            return false;
        }
#if defined(ENABLE_UNIT_TESTING)
        s_sourceWholeFileBytes.fetch_add( dataOut.size(), std::memory_order_relaxed );
#endif
        return true;
    }

    /// STB stream callbacks over a FileManagement-opened ifstream: probe headers without copying the whole source
    struct StbiFileUser
    {
        std::ifstream* _stream{ nullptr };
    };

    [[nodiscard]] int StbiStreamRead( void* user, char* data, int size )
    {
        auto* file = static_cast<StbiFileUser*>( user );
        file->_stream->read( data, size );
        return to_I32( file->_stream->gcount() );
    }

    void StbiStreamSkip( void* user, int n )
    {
        auto* file = static_cast<StbiFileUser*>( user );
        file->_stream->clear();
        file->_stream->seekg( n, std::ios::cur );
    }

    [[nodiscard]] int StbiStreamEof( void* user )
    {
        auto* file = static_cast<StbiFileUser*>( user );
        return ( !(*file->_stream) || file->_stream->eof() ) ? 1 : 0;
    }

    /// Mip filtering shared by the cache conversion and uncompressed loads, so both produce the same levels
    [[nodiscard]] CompressionSettings MipFilterSettings( const ImportOptions& options, const bool srgb, const bool alphaIsOpacity ) noexcept
    {
        CompressionSettings settings{};
        settings._mipFilter = options._mipFilter;
        settings._srgb = srgb;
        settings._normalMap = options._isNormalMap;
        settings._alphaIsOpacity = alphaIsOpacity && !options._isNormalMap;
        settings._preserveAlphaCoverage = settings._alphaIsOpacity;
        settings._alphaCutoff = options._alphaCutoff;
        return settings;
    }
}

namespace
{
    // Aliases of one file (separators, "." / ".." segments, relative vs absolute) must share a guard.
    // All platforms retain exact case; Windows' filesystem case-insensitivity does not make aliases valid.
    [[nodiscard]] U64 GuardKey( const ResourcePath& cacheFilePath )
    {
        ResourcePath path;
        if ( getAbsolutePath( cacheFilePath, path ) != FileError::NONE )
        {
            path = cacheFilePath;
        }

        const std::string key = path.fileSystemPath().lexically_normal().generic_string();
        return _ID( key.c_str() );
    }
}

DDSCache::PathGuard::PathGuard( const ResourcePath& cacheFilePath )
    : _pathHash( GuardKey( cacheFilePath ) )
{
    UniqueLock<Mutex> lock( s_imageCompressionMutex );
    s_fileLoadingCV.wait( lock, [this]()
    {
        return eastl::find( s_fileLoadingHashes.cbegin(), s_fileLoadingHashes.cend(), _pathHash ) == s_fileLoadingHashes.cend();
    });
    s_fileLoadingHashes.push_back( _pathHash );
}

DDSCache::PathGuard::~PathGuard()
{
    {
        UniqueLock<Mutex> lock( s_imageCompressionMutex );
        const auto it = eastl::find( s_fileLoadingHashes.begin(), s_fileLoadingHashes.end(), _pathHash );
        DIVIDE_EXPECTED_CALL( it != s_fileLoadingHashes.end() );
        s_fileLoadingHashes.erase_unsorted( it );
    }
    s_fileLoadingCV.notify_all();
}

ResourcePath DDSCache::CacheDirectory( const ResourcePath& sourceDirectory )
{
    ResourcePath resolved;
    std::filesystem::path source;
    if ( getCanonicalPath( sourceDirectory, resolved ) == FileError::NONE )
    {
        source = resolved.fileSystemPath();
    }
    else
    {
        // Do not lexically collapse ".." here: that can map distinct symlink paths onto one cache folder
        source = sourceDirectory.fileSystemPath();
    }

    // Keep cache keys relative when the source sits under the working directory (same rule as SourceIndex)
    const ResourcePath working = getWorkingDirectory();
    if ( !working.empty() && source.is_absolute() )
    {
        // The working directory can itself be a symlink or junction, so both sides must be resolved to compare them
        const std::filesystem::path relative = ResourcePath{ source }.getRelative( working ).fileSystemPath();
        if ( !relative.empty() && *relative.begin() != ".." )
        {
            source = relative;
        }
    }

    std::string rootName = source.root_name().generic_string();
    LowercaseASCII( rootName );
    std::string rootKey;
    for ( const char c : rootName )
    {
        if ( c != ':' && c != '/' && c != '\\' )
        {
            rootKey.push_back( c );
        }
    }

    // POSIX absolute paths have no drive name. Keep external sources distinct from checkout-relative paths.
    if ( source.is_absolute() && rootKey.empty() )
    {
        rootKey = "_absolute_";
    }

    std::filesystem::path key{ rootKey };
    for ( const std::filesystem::path& part : source.relative_path() )
    {
        if ( part.empty() || part == "." )
        {
            continue;
        }
        // Encode ".." instead of dropping it so symlink-crossing parents stay distinct under the cache root
        if ( part == ".." )
        {
            key /= "_dotdot_";
            continue;
        }
        key /= LowercaseASCII( part );
    }

    return Paths::Textures::g_metadataLocation / ResourcePath{ key };
}

FileError DDSCache::ValidateCacheVersion( const ResourcePath& cacheRoot )
{
    LockGuard<Mutex> lock( s_cacheVersionMutex );
    if ( !pathExists( cacheRoot ) )
    {
        const FileError createError = createDirectory( cacheRoot );
        if ( createError != FileError::NONE )
        {
            return createError;
        }
        return WriteTextureCacheVersion( cacheRoot );
    }

    string stamp;
    const FileError readError = readFile( cacheRoot, TEXTURE_CACHE_VERSION_FILE, FileType::BINARY, stamp );
    const string expectedStamp = TextureCacheVersionStamp();
    if ( readError == FileError::NONE && stamp == expectedStamp )
    {
        return FileError::NONE;
    }
    if ( readError != FileError::NONE &&
         readError != FileError::FILE_NOT_FOUND &&
         readError != FileError::FILE_EMPTY )
    {
        return readError;
    }

    const FileError clearError = ClearTextureCacheFiles( cacheRoot );
    if ( clearError != FileError::NONE && clearError != FileError::FILE_NOT_FOUND )
    {
        return clearError;
    }
    if ( clearError == FileError::FILE_NOT_FOUND )
    {
        const FileError createError = createDirectory( cacheRoot );
        if ( createError != FileError::NONE )
        {
            return createError;
        }
    }
    return WriteTextureCacheVersion( cacheRoot );
}

namespace
{
    std::atomic_bool s_cacheWritesCancelled{ false };
}

void DDSCache::CancelWrites() noexcept
{
    s_cacheWritesCancelled.store( true, std::memory_order_release );
}

void DDSCache::ResumeWrites() noexcept
{
    s_cacheWritesCancelled.store( false, std::memory_order_release );
}

bool DDSCache::WritesCancelled() noexcept
{
    return s_cacheWritesCancelled.load( std::memory_order_acquire );
}

TaskPoolType DDSCache::ConversionPool() noexcept
{
    return TaskPoolType::LOW_PRIORITY;
}

TaskPriority DDSCache::ConversionPriority() noexcept
{
    return TaskPriority::DONT_CARE_NO_IDLE;
}

DDSCache::WriteResult DDSCache::Write( const ResourcePath& cachePath, const std::string_view cacheFileName,
                                      const std::function<bool( const ResourcePath& )>& generate, const bool overwrite )
{
    if ( WritesCancelled() )
    {
        return { WriteStatus::CANCELLED, FileError::NONE };
    }

    const ResourcePath cacheFilePath = cachePath / cacheFileName;
    const PathGuard guard( cacheFilePath );
    // A writer that waited on the guard while shutdown started must not begin a conversion
    if ( WritesCancelled() )
    {
        return { WriteStatus::CANCELLED, FileError::NONE };
    }

    // Per-writer staging name claimed with exclusive create so cross-process writers cannot share a temp
    static std::atomic_uint64_t s_writeSerial{ 0u };
    string tempFileName;
    bool removeTempFile = false;
    SCOPE_EXIT
    {
        if ( removeTempFile && !tempFileName.empty() )
        {
            const FileError error = deleteFile( cachePath, tempFileName );
            if ( error != FileError::NONE && error != FileError::FILE_NOT_FOUND )
            {
                Console::errorfn( LOCALE_STR( "ERROR_IMAGE_TOOLS_DDS_DELETE_ERROR" ), cachePath / tempFileName );
            }
        }
    };

    if ( !overwrite && fileExists( cacheFilePath ) )
    {
        return { WriteStatus::ALREADY_EXISTS, FileError::NONE };
    }

    const std::string parentPath = cacheFilePath.fileSystemPath().parent_path().generic_string();
    const FileError directoryError = parentPath.empty() ? FileError::NONE : createDirectory( ResourcePath{ parentPath } );
    if ( directoryError != FileError::NONE )
    {
        return { WriteStatus::DIRECTORY_ERROR, directoryError };
    }

    // The staging file shares the entry's folder so the publish is a rename, but its name is fixed-length:
    // appending to a long entry name could pass the file system's name limit even when the entry fits
    const size_t folderEnd = cacheFileName.find_last_of( "/\\" );
    const std::string_view entryFolder = folderEnd == std::string_view::npos ? std::string_view{} : cacheFileName.substr( 0u, folderEnd + 1u );

    constexpr U32 maxStagingAttempts = 64u;
    bool claimedStaging = false;
    for ( U32 attempt = 0u; attempt < maxStagingAttempts; ++attempt )
    {
        const U64 serial = s_writeSerial.fetch_add( 1u, std::memory_order_relaxed );
        const U64 time = to_U64( std::chrono::steady_clock::now().time_since_epoch().count() );
        tempFileName = Util::StringFormat( "{}dds.{:016x}.{:016x}.tmp", entryFolder, time, serial );
        if ( createNewFile( cachePath / tempFileName ) )
        {
            claimedStaging = true;
            break;
        }
    }
    if ( !claimedStaging )
    {
        return { WriteStatus::CONVERSION_ERROR, FileError::NONE };
    }

    removeTempFile = true;
    const bool generated = generate( cachePath / tempFileName );
    // A generator stopped by cancellation may have written an incomplete file, whatever it returned
    if ( WritesCancelled() )
    {
        return { WriteStatus::CANCELLED, FileError::NONE };
    }
    if ( !generated )
    {
        return { WriteStatus::CONVERSION_ERROR, FileError::NONE };
    }

    const FileError moveError = moveFile( cachePath, tempFileName, cachePath, cacheFileName );
    if ( moveError != FileError::NONE )
    {
        return { WriteStatus::MOVE_ERROR, moveError };
    }

    removeTempFile = false;
    return { WriteStatus::CREATED, FileError::NONE };
}

void OnStartup(const bool upperLeftOrigin)
{
    s_useUpperLeftOrigin = upperLeftOrigin;
    const FileError cacheError = DDSCache::ValidateCacheVersion( Paths::Textures::g_metadataLocation );
    if ( cacheError != FileError::NONE )
    {
        Console::errorfn( LOCALE_STR( "ERROR_IMAGETOOLS_COULD_NOT_VALIDATE_TEXTURE_CACHE" ),
                          Paths::Textures::g_metadataLocation, Divide::Names::fileError[to_base( cacheError )] );
    }
    DDSCache::ResumeWrites();
}

bool UseUpperLeftOrigin() noexcept
{
    return s_useUpperLeftOrigin;
}

bool HaveCompatibleMipChains( const vector<ImageLayer>& layers ) noexcept
{
    if ( layers.empty() || layers.front().mipCount() == 0u )
    {
        return false;
    }

    const U8 mipCount = layers.front().mipCount();
    for ( const ImageLayer& layer : layers )
    {
        if ( layer.mipCount() != mipCount )
        {
            return false;
        }
    }

    vec3<U16> expectedDimensions{};
    for ( U8 m = 0u; m < mipCount; ++m )
    {
        const LayerData* reference = layers.front().getMip( m );
        if ( reference == nullptr || reference->_size == 0u || reference->data() == nullptr )
        {
            return false;
        }

        if ( m == 0u )
        {
            expectedDimensions = reference->_dimensions;
            if ( expectedDimensions.width == 0u || expectedDimensions.height == 0u || expectedDimensions.depth == 0u )
            {
                return false;
            }
        }
        else
        {
            if ( expectedDimensions.width == 1u && expectedDimensions.height == 1u && expectedDimensions.depth == 1u )
            {
                return false;
            }
            expectedDimensions.width = std::max<U16>( 1u, expectedDimensions.width / 2u );
            expectedDimensions.height = std::max<U16>( 1u, expectedDimensions.height / 2u );
            expectedDimensions.depth = std::max<U16>( 1u, expectedDimensions.depth / 2u );
        }

        for ( const ImageLayer& layer : layers )
        {
            const LayerData* mip = layer.getMip( m );
            if ( mip == nullptr || mip->data() == nullptr || mip->_size != reference->_size ||
                 mip->_dimensions.width != expectedDimensions.width ||
                 mip->_dimensions.height != expectedDimensions.height ||
                 mip->_dimensions.depth != expectedDimensions.depth )
            {
                return false;
            }
        }
    }

    return true;
}

bool ImageData::loadFromMemory( std::span<const Byte> data, const vec3<U16>& dimensions, const U16 layerCount, const U8 numComponents)
{
    _hasDummyData = data.empty();

    // A buffer holding one full image per layer is split across the layers; anything smaller is shared by every layer
    const size_t layerBytes = to_size( dimensions.x ) * dimensions.y * dimensions.z * numComponents;
    const bool perLayerData = layerCount > 1u && layerBytes > 0u && data.size() >= layerBytes * layerCount;
    for ( U16 i = 0u; i < layerCount; ++i )
    {
        const std::span<const Byte> layerData = perLayerData ? data.subspan( layerBytes * i, layerBytes ) : data;
        ImageLayer& layer = _layers.emplace_back();
        if ( layer.allocateMip( layerData.data(), layerData.size(), dimensions.x, dimensions.y, dimensions.z, numComponents ) == nullptr )
        {
            return false;
        }
    }

    return true;
}

bool ImageData::appendCompressedLayer( const std::span<const U8> rgba8, const U16 width, const U16 height, const CompressionSettings& settings )
{
    const GFXImageFormat format = ToImageFormat( settings._format );
    if ( !_layers.empty() && (_format != format || _layers.front().getMip( 0u )->_dimensions != vec3<U16>( width, height, 1u )) )
    {
        return false;
    }

    vector<vector<Byte>> mips;
    if ( !CompressMipChain( rgba8, width, height, settings, mips ) ||
         (!_layers.empty() && mips.size() != _layers.front().mipCount()) )
    {
        return false;
    }

    ImageLayer& layer = _layers.emplace_back();
    for ( size_t mip = 0u; mip < mips.size(); ++mip )
    {
        const U16 mipWidth = std::max<U16>( 1u, to_U16( width >> mip ) );
        const U16 mipHeight = std::max<U16>( 1u, to_U16( height >> mip ) );
        if ( layer.allocateMip( mips[mip].data(), mips[mip].size(), mipWidth, mipHeight, 1u, 0u ) == nullptr )
        {
            _layers.pop_back();
            return false;
        }
    }

    // The first level is decoded once for CPU inspection (getColour)
    vector<U8>& decoded = layer.decompressedData();
    decoded.resize( to_size( width ) * height * 4u );
    if ( !DecompressBlocks( settings._format, mips.front(), width, height, decoded ) )
    {
        _layers.pop_back();
        return false;
    }

    _format = format;
    _dataType = GFXDataFormat::UNSIGNED_BYTE;
    _bpp = 8u;
    _hasDummyData = false;
    ignoreAlphaChannelTransparency( !settings._alphaIsOpacity );
    return true;
}

namespace
{
    [[nodiscard]] bool FlipRows( const ImportOptions& options ) noexcept
    {
        return options._applyImageOrigin && !UseUpperLeftOrigin();
    }
}

string DDSCacheFileName( const std::string_view sourceName, const ImportOptions& options, const bool srgb, const bool sourceHasAlpha, const U64 sourceHash, const U16 refWidth, const U16 refHeight )
{
    bool fellBack = false;
    const BlockFormat format = ResolveBlockFormat( options._outputFormat, fellBack );
    const string encoding = Util::StringFormat( "{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}x{}|{:016x}",
                                                Names::blockFormat[to_base( format )],
                                                srgb,
                                                options._isNormalMap,
                                                sourceHasAlpha && options._alphaChannelTransparency,
                                                options._skipMipMaps,
                                                to_base( options._mipFilter ),
                                                options._fastCompression,
                                                FlipRows( options ),
                                                Config::TextureCache::VERSION,
                                                Config::TextureCache::PROFILE_VERSION,
                                                refWidth,
                                                refHeight,
                                                sourceHash );
    // Mips keep the coverage of the cutoff they were built for. The default cutoff leaves existing entries' names unchanged
    const bool preservesCoverage = sourceHasAlpha && options._alphaChannelTransparency && !options._isNormalMap;
    const string cutoff = preservesCoverage && options._alphaCutoff != Config::ALPHA_DISCARD_THRESHOLD
                        ? Util::StringFormat( "|cutoff={:08x}", std::bit_cast<U32>( options._alphaCutoff ) )
                        : string{};
    const string identity = encoding + cutoff;
    return Util::StringFormat( "{}.{:016x}.{}", sourceName, _ID( identity.c_str() ), Paths::Textures::g_ddsExtension );
}

ImageData::CacheLoadResult ImageData::loadDDSCache( const ResourcePath& path, const std::string_view name, const BlockFormat expectedFormat, const U32 sourceWidth, const U32 sourceHeight )
{
    vector<U8> fileData;
    if ( !ReadWholeFile( path, name, fileData ) )
    {
        return CacheLoadResult::INVALID;
    }

    basist::dds_transcoder dds;
    if ( !dds.init( fileData.data(), to_U32( fileData.size() ) ) )
    {
        return CacheLoadResult::INVALID;
    }

    BlockFormat format = BlockFormat::COUNT;
    switch ( dds.get_source_kind() )
    {
        case basist::dds_transcoder::source_kind::cBC1: format = BlockFormat::BC1; break;
        case basist::dds_transcoder::source_kind::cBC3: format = BlockFormat::BC3; break;
        case basist::dds_transcoder::source_kind::cBC4: format = BlockFormat::BC4; break;
        case basist::dds_transcoder::source_kind::cBC5: format = BlockFormat::BC5; break;
        case basist::dds_transcoder::source_kind::cBC7: format = BlockFormat::BC7; break;
        default: return CacheLoadResult::INVALID;
    }

    const GFXImageFormat imageFormat = ToImageFormat( format );
    // A cache entry written for another encoding or source size is stale
    if ( format != expectedFormat ||
         (sourceWidth != 0u && sourceHeight != 0u && (dds.get_width() != sourceWidth || dds.get_height() != sourceHeight)) )
    {
        return CacheLoadResult::INVALID;
    }
    if ( !_layers.empty() && (_format != imageFormat ||
         _layers.front().getMip( 0u )->_dimensions != vec3<U16>( to_U16( dds.get_width() ), to_U16( dds.get_height() ), 1u )) )
    {
        return CacheLoadResult::LAYER_MISMATCH;
    }

    const U32 layerCount = std::max( 1u, dds.get_layers() ) * dds.get_faces();
    const size_t firstNewLayer = _layers.size();
    for ( U32 layerIndex = 0u; layerIndex < layerCount; ++layerIndex )
    {
        const U32 arrayLayer = layerIndex / dds.get_faces();
        const U32 face = layerIndex % dds.get_faces();
        ImageLayer& layer = _layers.emplace_back();
        for ( U32 level = 0u; level < dds.get_levels(); ++level )
        {
            basist::dds_transcoder::slice_desc slice{};
            if ( !dds.get_slice_desc( slice, level, arrayLayer, face ) || slice.m_ofs + slice.m_size > fileData.size() ||
                 layer.allocateMip( fileData.data() + slice.m_ofs, slice.m_size, to_U16( slice.m_width ), to_U16( slice.m_height ), 1u, 0u ) == nullptr )
            {
                _layers.resize( firstNewLayer );
                return CacheLoadResult::INVALID;
            }
        }

        // The first level is decoded once for CPU inspection (getColour)
        const LayerData* top = layer.getMip( 0u );
        vector<U8>& decoded = layer.decompressedData();
        decoded.resize( to_size( top->_dimensions.width ) * top->_dimensions.height * 4u );
        if ( !DecompressBlocks( format, { static_cast<const Byte*>(top->data()), top->_size }, top->_dimensions.width, top->_dimensions.height, decoded ) )
        {
            _layers.resize( firstNewLayer );
            return CacheLoadResult::INVALID;
        }
    }

    _format = imageFormat;
    _dataType = GFXDataFormat::UNSIGNED_BYTE;
    _bpp = 8u;
    _decodedPath = path / name;
    return CacheLoadResult::LOADED;
}

bool ImageData::loadFromFile(PlatformContext& context, const bool srgb, const U16 refWidth, const U16 refHeight, const ResourcePath& path, const std::string_view name)
{
    ImportOptions options{};
    return loadFromFile(context, srgb, refWidth, refHeight, path, name, options);
}

namespace
{
    static stbi__uint16* stbi__hdr_to_16( float* data, int x, int y, int comp )
    {
        if ( !data ) 
        {
            return nullptr;
        }

        stbi__uint16* output = (stbi__uint16*)stbi__malloc_mad4( x, y, comp, sizeof(stbi__uint16), 0 );
        if ( output == NULL )
        {
            STBI_FREE( data );
            return nullptr;
        }

        // compute number of non-alpha components
        int n = 0;
        if ( comp & 1 )
        {
            n = comp;
        }
        else
        {
            n = comp - 1;
        }

        for (int i = 0; i < x * y; ++i )
        {
            int k = 0;
            for (; k < n; ++k )
            {
                float z = (float)pow( data[i * comp + k] * stbi__h2l_scale_i, stbi__h2l_gamma_i ) * 65536 + 0.5f;
                if ( z < 0 ) z = 0;
                if ( z > 65536 ) z = 65536;
                output[i * comp + k] = (stbi__uint16)to_I32( z );
            }
            if ( k < comp )
            {
                float z = data[i * comp + k] * 65536 + 0.5f;
                if ( z < 0 ) z = 0;
                if ( z > 65536 ) z = 65536;
                output[i * comp + k] = (stbi__uint16)to_I32( z );
            }
        }

        STBI_FREE( data );


        return output;
    }

    static glm::detail::hdata* stbi__hdr_to_half( float* data, int x, int y, int comp )
    {
        if ( !data ) 
        {
            return nullptr;
        }

        glm::detail::hdata* output = (glm::detail::hdata*)stbi__malloc_mad4( x, y, comp, sizeof(glm::detail::hdata), 0 );
        if ( output == NULL )
        {
            STBI_FREE( data );
            return nullptr;
        }

        // compute number of non-alpha components
        int n = 0;
        if ( comp & 1 ) 
        {
            n = comp;
        }
        else
        {
            n = comp - 1;
        }

        for (int i = 0; i < x * y; ++i )
        {
            int k = 0;
            for (; k < n; ++k )
            {
                output[i * comp + k] = glm::detail::toFloat16( data[i * comp + k]);
            }
            if ( k < comp )
            {
                output[i * comp + k] = glm::detail::toFloat16( data[i * comp + k] );
            }
        }

        STBI_FREE( data );
        return output;
    }

    static glm::detail::hdata* stbi__ldr_to_half( stbi_uc* data, int x, int y, int comp )
    {
        if ( !data )
        {
            return nullptr;
        }

        glm::detail::hdata* output = (glm::detail::hdata*)stbi__malloc_mad4( x, y, comp, sizeof( glm::detail::hdata ), 0 );
        if ( output == NULL )
        {
            STBI_FREE( data );
            return nullptr;
        }

        // compute number of non-alpha components
        int n = 0;
        if ( comp & 1 )
        {
            n = comp;
        }
        else
        {
            n = comp - 1;
        }

        for (int i = 0; i < x * y; ++i )
        {
            for (int k = 0; k < n; ++k )
            {
                output[i * comp + k] = glm::detail::toFloat16( (float)(pow( data[i * comp + k] / 255.0f, stbi__l2h_gamma ) * stbi__l2h_scale));
            }
        }
        if ( n < comp )
        {
            for (int i = 0; i < x * y; ++i )
            {
                output[i * comp + n] = glm::detail::toFloat16( data[i * comp + n] / 255.0f );
            }
        }

        STBI_FREE( data );
        return output;
    }

    static glm::detail::hdata* stbi__16_to_half( stbi__uint16* data, int x, int y, int comp )
    {
        if ( !data )
        {
            return nullptr;
        }

        glm::detail::hdata* output = (glm::detail::hdata*)stbi__malloc_mad4( x, y, comp, sizeof( glm::detail::hdata ), 0 );

        if ( output == NULL )
        {
            STBI_FREE( data );
            return nullptr;
        }

        // compute number of non-alpha components
        int n = 0;
        if ( comp & 1 )
        {
            n = comp;
        }
        else
        {
            n = comp - 1;
        }

        for (int i = 0; i < x * y; ++i )
        {
            for (int k = 0; k < n; ++k )
            {
                output[i * comp + k] = glm::detail::toFloat16((float)(pow( data[i * comp + k] / 65536.0f, stbi__l2h_gamma ) * stbi__l2h_scale));
            }
        }
        if ( n < comp )
        {
            for (int i = 0; i < x * y; ++i )
            {
                output[i * comp + n] = glm::detail::toFloat16( data[i * comp + n] / 65536.0f );
            }
        }

        STBI_FREE( data );
        return output;
    }

    static float* stbi__16_to_hdr( stbi__uint16* data, int x, int y, int comp )
    {
        if ( !data )
        {
            return nullptr;
        }

        float* output = (float*)stbi__malloc_mad4( x, y, comp, sizeof( float ), 0 );
        if ( output == NULL )
        {
            STBI_FREE( data );
            return nullptr;
        }

        // compute number of non-alpha components
        int n = 0;
        if ( comp & 1 )
        {
            n = comp;
        }
        else
        {
            n = comp - 1;
        }

        for (int i = 0; i < x * y; ++i )
        {
            for (int k = 0; k < n; ++k )
            {
                output[i * comp + k] = (float)(pow( data[i * comp + k] / 65536.0f, stbi__l2h_gamma ) * stbi__l2h_scale);
            }
        }
        if ( n < comp )
        {
            for (int i = 0; i < x * y; ++i )
            {
                output[i * comp + n] = data[i * comp + n] / 65536.0f;
            }
        }

        STBI_FREE( data );
        return output;
    }

    template<typename To, typename From>
    static To* stbi_convert( From* data, int x, int y, int comp )
    {
        if ( !data )
        {
            return nullptr;
        }

        To* output = (To*)stbi__malloc_mad4( x, y, comp, sizeof(To), 0 );
        if ( output == NULL )
        {
            STBI_FREE( data );
            return nullptr;
        }
        
        // compute number of non-alpha components
        int n = 0;
        if ( comp & 1 )
        {
            n = comp;
        }
        else
        {
            n = comp - 1;
        }

        for (int i = 0; i < x * y; ++i )
        {
            int k = 0;
            for (; k < n; ++k )
            {
                output[i * comp + k] = static_cast<To>( data[i * comp + k] );
            }
            if ( k < comp )
            {
                output[i * comp + k] = static_cast<To>( data[i * comp + k] );
            }
        }

        STBI_FREE( data );
        return output;
    }
}

namespace
{
    constexpr std::string_view UNCOMPRESSED_EXTENSION = "dvdtex";
    constexpr U32 UNCOMPRESSED_MAGIC = 0x58545644u; // "DVTX"
    constexpr U16 UNCOMPRESSED_VERSION = 1u;
    constexpr U16 UNCOMPRESSED_FLAG_DUMMY_ALPHA = 1u << 0u;

    struct UncompressedHeader
    {
        U64 _payloadSize;
        U32 _magic;
        U16 _version;
        U16 _flags;
        U16 _width;
        U16 _height;
        U8 _dataType;
        U8 _sourceDataType;
        U8 _bitsPerPixel;
        U8 _components;
    };
    static_assert( sizeof( UncompressedHeader ) == 24u );

    void ReportCacheWrite( const DDSCache::WriteResult& result, const string& fullPath, const ResourcePath& cacheFilePath )
    {
        switch ( result._status )
        {
            case DDSCache::WriteStatus::CREATED:
            case DDSCache::WriteStatus::ALREADY_EXISTS:
                break;
            case DDSCache::WriteStatus::CANCELLED:
                Console::printfn( LOCALE_STR( "LOG_IMAGETOOLS_ABANDONED_DDS_CACHE_CONVERSION_SHUTDOWN" ), fullPath );
                break;
            case DDSCache::WriteStatus::DIRECTORY_ERROR:
            case DDSCache::WriteStatus::MOVE_ERROR:
                Console::errorfn( LOCALE_STR( "ERROR_IMAGE_TOOLS_DDS_WRITE_ERROR" ),
                                  cacheFilePath, Divide::Names::fileError[to_base( result._error )] );
                break;
            case DDSCache::WriteStatus::CONVERSION_ERROR:
                Console::errorfn( LOCALE_STR( "ERROR_IMAGE_TOOLS_DDS_CONVERSION_ERROR" ), fullPath, cacheFilePath );
                break;
            default:
                DIVIDE_UNEXPECTED_CALL();
        }
    }
}

string UncompressedCacheFileName( const std::string_view sourceName, const bool srgb, const bool flipRows, const bool alphaChannelTransparency,
                                  const GFXDataFormat requestedFormat, const U16 refWidth, const U16 refHeight, const U64 sourceHash )
{
    const string encoding = Util::StringFormat( "raw|{}|{}|{}|{}|{}x{}|{}|{}|{:016x}",
                                                srgb,
                                                to_base( requestedFormat ),
                                                flipRows,
                                                alphaChannelTransparency,
                                                refWidth,
                                                refHeight,
                                                Config::TextureCache::VERSION,
                                                Config::TextureCache::PROFILE_VERSION,
                                                sourceHash );
    return Util::StringFormat( "{}.{:016x}.{}", sourceName, _ID( encoding.c_str() ), UNCOMPRESSED_EXTENSION );
}

bool ImageData::writeUncompressedCache( const ResourcePath& filePath, const size_t layerIndex ) const
{
    if ( layerIndex >= _layers.size() )
    {
        return false;
    }

    const LayerData* mip = _layers[layerIndex].getMip( 0u );
    if ( mip == nullptr || mip->data() == nullptr || mip->_size == 0u )
    {
        return false;
    }

    const UncompressedHeader header
    {
        ._payloadSize = mip->_size,
        ._magic = UNCOMPRESSED_MAGIC,
        ._version = UNCOMPRESSED_VERSION,
        ._flags = _hasDummyAlphaChannel ? UNCOMPRESSED_FLAG_DUMMY_ALPHA : to_U16( 0u ),
        ._width = mip->_dimensions.width,
        ._height = mip->_dimensions.height,
        ._dataType = to_base( _dataType ),
        ._sourceDataType = to_base( _sourceDataType ),
        ._bitsPerPixel = _bpp,
        ._components = to_U8( _format == GFXImageFormat::RED ? 1u : _format == GFXImageFormat::RG ? 2u : 4u )
    };

    vector<Byte> bytes( sizeof( header ) + mip->_size );
    std::memcpy( bytes.data(), &header, sizeof( header ) );
    std::memcpy( bytes.data() + sizeof( header ), mip->data(), mip->_size );

    const ResourcePath directory{ filePath.fileSystemPath().parent_path().generic_string() };
    const string name{ filePath.fileSystemPath().filename().string().c_str() };
    return writeFile( directory, name, bytes.data(), bytes.size(), FileType::BINARY ) == FileError::NONE;
}

bool ImageData::loadUncompressedCache( const ResourcePath& path, const std::string_view name, const U16 expectedWidth, const U16 expectedHeight, const GFXDataFormat expectedDataType )
{
    // Validate the header against the file length first, so a damaged entry is rejected without sizing a buffer from it
    std::ifstream stream;
    if ( readFile( path, name, FileType::BINARY, stream ) != FileError::NONE )
    {
        return false;
    }
    stream.seekg( 0, std::ios::end );
    const std::streamoff fileLength = stream.tellg();
    stream.seekg( 0, std::ios::beg );

    UncompressedHeader header;
    if ( fileLength < static_cast<std::streamoff>( sizeof( header ) ) ||
         !stream.read( reinterpret_cast<char*>( &header ), sizeof( header ) ) )
    {
        return false;
    }

    U8 bytesPerComponent = 0u;
    SourceDataType expectedSourceType = SourceDataType::BYTE;
    switch ( static_cast<GFXDataFormat>(header._dataType) )
    {
        case GFXDataFormat::UNSIGNED_BYTE:
            bytesPerComponent = 1u;
            expectedSourceType = SourceDataType::BYTE;
            break;
        case GFXDataFormat::UNSIGNED_SHORT:
            bytesPerComponent = 2u;
            expectedSourceType = SourceDataType::SHORT;
            break;
        case GFXDataFormat::FLOAT_16:
            bytesPerComponent = 2u;
            expectedSourceType = SourceDataType::HALF;
            break;
        case GFXDataFormat::UNSIGNED_INT:
            bytesPerComponent = 4u;
            expectedSourceType = SourceDataType::UINT;
            break;
        case GFXDataFormat::FLOAT_32:
            bytesPerComponent = 4u;
            expectedSourceType = SourceDataType::FLOAT;
            break;
        default: return false;
    }

    const size_t expectedBytes = to_size( header._width ) * header._height * header._bitsPerPixel / 8u;
    if ( header._magic != UNCOMPRESSED_MAGIC || header._version != UNCOMPRESSED_VERSION ||
         header._width == 0u || header._height == 0u ||
         header._width != expectedWidth || header._height != expectedHeight ||
         (expectedDataType != GFXDataFormat::COUNT && header._dataType != to_base( expectedDataType )) ||
         header._components == 0u || header._components == 3u || header._components > 4u ||
         header._bitsPerPixel != to_U32( header._components ) * bytesPerComponent * 8u ||
         header._sourceDataType != to_base( expectedSourceType ) ||
         header._payloadSize != expectedBytes || to_size( fileLength ) != sizeof( header ) + expectedBytes )
    {
        return false;
    }

    ImageLayer& layer = _layers.emplace_back();
    U8* texels = layer.allocateMip<U8>( expectedBytes, header._width, header._height, 1u, header._components );
    if ( texels == nullptr )
    {
        _layers.pop_back();
        return false;
    }
    if ( !stream.read( reinterpret_cast<char*>( texels ), static_cast<std::streamsize>( expectedBytes ) ) )
    {
        _layers.pop_back();
        return false;
    }

    _dataType = static_cast<GFXDataFormat>(header._dataType);
    _sourceDataType = expectedSourceType;
    _bpp = header._bitsPerPixel;
    _format = header._components == 1u ? GFXImageFormat::RED : header._components == 2u ? GFXImageFormat::RG : GFXImageFormat::RGBA;
    _hasDummyAlphaChannel = (header._flags & UNCOMPRESSED_FLAG_DUMMY_ALPHA) != 0u;
    if ( _hasDummyAlphaChannel )
    {
        _ignoreAlphaChannelTransparency = true;
    }
    _decodedPath = _path / _name;
    return true;
}

bool ImageData::loadUncooked( const bool srgb, const U16 refWidth, const U16 refHeight, const ResourcePath& path, const std::string_view name )
{
    ImportOptions rawOptions{};
    rawOptions._skipMipMaps = true;
    return loadUncooked( rawOptions, srgb, refWidth, refHeight, path, name );
}

bool ImageData::loadUncooked( const ImportOptions& options, const bool srgb, const U16 refWidth, const U16 refHeight, const ResourcePath& path, const std::string_view name )
{
    _path = path;
    _name = name;
    _hasDummyAlphaChannel = false;

    vector<U8> bytes;
    if ( !ReadWholeFile( path, name, bytes ) )
    {
        return false;
    }

    return decodeSource( { bytes.data(), bytes.size() }, options, srgb, FlipRows( options ), refWidth, refHeight );
}

bool ImageData::loadFromFile(PlatformContext& context, const bool srgb, const U16 refWidth, const U16 refHeight, const ResourcePath& path, const std::string_view name, ImportOptions& options, const bool isRetry)
{
    _path = path;
    _name = name;

    const bool earlierLayersHaveAlpha = !_layers.empty() && !_hasDummyAlphaChannel;
    _hasDummyAlphaChannel = false;
    ignoreAlphaChannelTransparency(!options._alphaChannelTransparency);

    // Authored DDS files are uploaded as authored, not re-encoded through the cache
    if (hasExtension(_name, Paths::Textures::g_ddsExtension))
    {
        _loadingData._loadedDDSData = loadDDS(srgb, options._alphaChannelTransparency, FlipRows( options ), refWidth, refHeight, _path, _name);
        if ( _loadingData._loadedDDSData ) [[likely]]
        {
            // The array is opaque only when every layer is
            if ( earlierLayersHaveAlpha && _hasDummyAlphaChannel )
            {
                _hasDummyAlphaChannel = false;
                ignoreAlphaChannelTransparency(!options._alphaChannelTransparency);
            }
            ++_loadingData._fileIndex;

            return true;
        }

        return false;
    }

    const ResourcePath sourceFilePath = path / name;
    const string fullPath = sourceFilePath.string();

    // The source is read at most once per load: the hash, the cook and the first-load decode share these bytes
    const auto sourceBytes = std::make_shared<vector<U8>>();
    U64 sourceHash = 0u;
    if ( !SourceIndex::ContentHash( sourceFilePath, sourceHash, sourceBytes.get() ) )
    {
        return false;
    }
#if defined(ENABLE_UNIT_TESTING)
    // Count full source reads performed by the index miss path as well as ReadWholeSourceFile
    if ( !sourceBytes->empty() )
    {
        s_sourceWholeFileBytes.fetch_add( sourceBytes->size(), std::memory_order_relaxed );
    }
#endif

    I32 sourceWidth = 0, sourceHeight = 0, sourceComponents = 0;
    SourceDataType probedType = SourceDataType::BYTE;
    // Prefer hash-filled bytes; on an index hit stream only the header through FileManagement
    const auto probeFromMemory = [&]( const U8* sourceData, const int sourceSize ) -> bool
    {
        probedType = SourceDataType::BYTE;
        if ( stbi_is_hdr_from_memory( sourceData, sourceSize ) == 1 )
        {
            probedType = SourceDataType::FLOAT;
        }
        else if ( stbi_is_16_bit_from_memory( sourceData, sourceSize ) == 1 )
        {
            probedType = SourceDataType::SHORT;
        }

        if ( stbi_info_from_memory( sourceData, sourceSize, &sourceWidth, &sourceHeight, &sourceComponents ) != 1 )
        {
            Console::errorfn( LOCALE_STR( "ERROR_IMAGETOOLS_INVALID_IMAGE_FILE" ), fullPath, stbi_failure_reason() );
            return false;
        }
        return true;
    };

    {
        if ( !sourceBytes->empty() )
        {
            if ( !probeFromMemory( sourceBytes->data(), to_I32( sourceBytes->size() ) ) )
            {
                return false;
            }
        }
        else
        {
            std::ifstream stream;
            if ( readFile( path, name, FileType::BINARY, stream ) != FileError::NONE )
            {
                return false;
            }

            StbiFileUser user{ &stream };
            const stbi_io_callbacks callbacks{ StbiStreamRead, StbiStreamSkip, StbiStreamEof };
            const auto rewind = [&]()
            {
                stream.clear();
                stream.seekg( 0, std::ios::beg );
            };

            rewind();
            if ( stbi_is_hdr_from_callbacks( &callbacks, &user ) == 1 )
            {
                probedType = SourceDataType::FLOAT;
            }
            else
            {
                rewind();
                if ( stbi_is_16_bit_from_callbacks( &callbacks, &user ) == 1 )
                {
                    probedType = SourceDataType::SHORT;
                }
            }

            rewind();
            if ( stbi_info_from_callbacks( &callbacks, &user, &sourceWidth, &sourceHeight, &sourceComponents ) != 1 )
            {
                Console::errorfn( LOCALE_STR( "ERROR_IMAGETOOLS_INVALID_IMAGE_FILE" ), fullPath, stbi_failure_reason() );
                return false;
            }
        }
    }

    // When cooking, key and format decisions must use the exact bytes that will be encoded
    const auto readSourceBytes = [&]() -> std::span<const U8>
    {
        if ( sourceBytes->empty() && !ReadWholeSourceFile( path, name, *sourceBytes ) )
        {
            return {};
        }
        return { sourceBytes->data(), sourceBytes->size() };
    };
    // The first file decides the layout of every later layer. An image smaller than one 4x4 block gains nothing from block
    // compression and basisu cannot read back its DDS, so it loads raw every time. The probe reports a top-down BMP with a
    // negative height. bindCookBytes always reselects from the full-read cook bytes; a matching index hash does not prove
    // the earlier header probe saw those same bytes.
    constexpr I32 blockSize = 4;
    const auto selectCookLayout = [&]() noexcept
    {
        if ( _loadingData._fileIndex != 0u )
        {
            return;
        }
        _loadingData._raw = std::abs( sourceWidth ) < blockSize || std::abs( sourceHeight ) < blockSize;
        _loadingData._uncompressed = probedType != SourceDataType::BYTE ||
                                     options._outputFormat == ImageOutputFormat::UNCOMPRESSED ||
                                     (_requestedDataFormat != GFXDataFormat::COUNT && _requestedDataFormat != GFXDataFormat::UNSIGNED_BYTE);
    };
    const auto bindCookBytes = [&]() -> bool
    {
        if ( readSourceBytes().empty() )
        {
            return false;
        }
        const U64 cookedHash = SourceIndex::HashBytes( sourceBytes->data(), sourceBytes->size() );
        if ( cookedHash != sourceHash )
        {
            sourceHash = cookedHash;
        }
        // Re-probe even on a hash match: the streamed header probe can have seen a different transient file
        if ( !probeFromMemory( sourceBytes->data(), to_I32( sourceBytes->size() ) ) )
        {
            return false;
        }
        selectCookLayout();
        return true;
    };
    auto sourceHasAlpha = [&]() noexcept
    {
        return sourceComponents == 2 || sourceComponents == 4;
    };

    selectCookLayout();

    // With the cache switched off every load recooks, writes the entry and uses the result
    const bool forceCook = !Texture::UseTextureDDSCache();
    const ResourcePath cachePath = DDSCache::CacheDirectory( _path );

    if ( _loadingData._raw )
    {
        const std::span<const U8> bytes = readSourceBytes();
        if ( bytes.empty() || !probeFromMemory( bytes.data(), to_I32( bytes.size() ) ) )
        {
            return false;
        }
        // The streamed probe can have seen a transient smaller file, so the full bytes decide the layout again
        sourceHash = SourceIndex::HashBytes( bytes.data(), bytes.size() );
        selectCookLayout();
        if ( _loadingData._raw )
        {
            return decodeSource( bytes, options, srgb, FlipRows( options ), refWidth, refHeight );
        }
    }

    const auto loadUncompressedEntry = [&]( const string& entryName )
    {
        const bool useReference = refWidth != 0u && refHeight != 0u;
        return loadUncompressedCache( cachePath, entryName,
                                      useReference ? refWidth : to_U16( std::abs( sourceWidth ) ),
                                      useReference ? refHeight : to_U16( std::abs( sourceHeight ) ),
                                      _requestedDataFormat );
    };

    // The uncompressed cache stores one level. 8-bit opacity cutouts rebuild their coverage-preserving lower levels from it,
    // as a decode does, so the GPU never box-filters their alpha. Later array layers follow the first layer's mip count.
    const auto addCoverageMips = [&]() -> bool
    {
        ImageLayer& layer = _layers.back();
        const LayerData* top = layer.getMip( 0u );
        if ( top == nullptr || options._skipMipMaps || _dataType != GFXDataFormat::UNSIGNED_BYTE || _format != GFXImageFormat::RGBA )
        {
            return true;
        }
        const bool alphaIsOpacity = !_hasDummyAlphaChannel && options._alphaChannelTransparency && !options._isNormalMap;
        const bool firstLayer = _layers.size() == 1u;
        if ( !(firstLayer ? alphaIsOpacity : _layers.front().mipCount() > 1u) )
        {
            return true;
        }

        const U16 width = top->_dimensions.width;
        const U16 height = top->_dimensions.height;
        vector<vector<U8>> levels;
        if ( !GenerateLowerMips( { static_cast<const U8*>( top->data() ), top->_size }, width, height, MipFilterSettings( options, srgb, alphaIsOpacity ), levels ) )
        {
            return false;
        }
        for ( size_t level = 0u; level < levels.size(); ++level )
        {
            const U16 levelWidth = std::max<U16>( 1u, to_U16( width >> (level + 1u) ) );
            const U16 levelHeight = std::max<U16>( 1u, to_U16( height >> (level + 1u) ) );
            if ( layer.allocateMip( levels[level].data(), levels[level].size(), levelWidth, levelHeight, 1u, to_U8( 4u ) ) == nullptr )
            {
                return false;
            }
        }
        return true;
    };

    // A failed call must not leave a layer behind, or the texture loader would skip its placeholder for it
    const auto acceptCachedLayer = [&]() -> bool
    {
        if ( !addCoverageMips() )
        {
            _layers.pop_back();
            return false;
        }
        ++_loadingData._fileIndex;
        return true;
    };

    // Warm uncompressed hit uses the index hash and avoids a full source read
    if ( _loadingData._uncompressed )
    {
        const bool flipRows = FlipRows( options );
        const string warmName = UncompressedCacheFileName( _name, srgb, flipRows, options._alphaChannelTransparency, _requestedDataFormat, refWidth, refHeight, sourceHash );
        if ( !forceCook && fileExists( cachePath / warmName ) )
        {
            if ( loadUncompressedEntry( warmName ) )
            {
                return acceptCachedLayer();
            }

            Console::errorfn( LOCALE_STR( "ERROR_IMAGE_TOOLS_DDS_LOAD_ERROR" ), cachePath / warmName );
        }
    }

    // Cook path: bind the exact bytes first so a TOCTOU replace can reselect uncompressed vs DDS
    const auto cookUncompressed = [&]() -> bool
    {
        const bool flipRows = FlipRows( options );
        bool replaceEntry = forceCook;
        const string cacheFileName = UncompressedCacheFileName( _name, srgb, flipRows, options._alphaChannelTransparency, _requestedDataFormat, refWidth, refHeight, sourceHash );
        if ( !forceCook && fileExists( cachePath / cacheFileName ) )
        {
            if ( loadUncompressedEntry( cacheFileName ) )
            {
                return acceptCachedLayer();
            }
            Console::errorfn( LOCALE_STR( "ERROR_IMAGE_TOOLS_DDS_LOAD_ERROR" ), cachePath / cacheFileName );
            replaceEntry = true;
        }

        const std::span<const U8> bytes{ sourceBytes->data(), sourceBytes->size() };
        const size_t layerCount = _layers.size();
        ImportOptions singleLevelOptions = options;
        singleLevelOptions._skipMipMaps = true;
        if ( !decodeSource( bytes, singleLevelOptions, srgb, flipRows, refWidth, refHeight ) )
        {
            return false;
        }
        // Publish only a layer whose lower levels could be built, so a later hit cannot repeat the failure
        if ( !addCoverageMips() )
        {
            _layers.pop_back();
            --_loadingData._fileIndex;
            return false;
        }

        const DDSCache::WriteResult result = DDSCache::Write( cachePath, cacheFileName, [this, layerCount]( const ResourcePath& cacheFilePathTemp )
        {
            return writeUncompressedCache( cacheFilePathTemp, layerCount );
        }, replaceEntry );
        ReportCacheWrite( result, fullPath, cachePath / cacheFileName );
        return true;
    };

    if ( _loadingData._uncompressed )
    {
        if ( !bindCookBytes() )
        {
            return false;
        }
        if ( _loadingData._raw )
        {
            return decodeSource( { sourceBytes->data(), sourceBytes->size() }, options, srgb, FlipRows( options ), refWidth, refHeight );
        }
        if ( _loadingData._uncompressed )
        {
            return cookUncompressed();
        }
        // Fall through to compressed cook after a BYTE→DDS reselection
    }

    // Layers after the first follow the first: they wait for their cook only when it was loaded as cooked data
    bool useCache = true;
    if ( _loadingData._fileIndex > 0u )
    {
        useCache = _loadingData._loadedDDSData;
    }
    const bool waitForConversion = forceCook || (_loadingData._fileIndex > 0u ? useCache : options._waitForDDSConversion);

    {
        _loadingData._createdDDSData = true;

        string cacheFileName = DDSCacheFileName( _name, options, srgb, sourceHasAlpha(), sourceHash, refWidth, refHeight );
        ResourcePath cacheFilePath = cachePath / cacheFileName;
        bool cacheFormatFellBack = false;
        const BlockFormat cacheFormat = ResolveBlockFormat( options._outputFormat, cacheFormatFellBack );
        auto effectiveCookSize = [&]() noexcept -> std::pair<U32, U32>
        {
            if ( refWidth != 0u && refHeight != 0u )
            {
                return { to_U32( refWidth ), to_U32( refHeight ) };
            }
            return { to_U32( std::abs( sourceWidth ) ), to_U32( std::abs( sourceHeight ) ) };
        };

        TaskPool& conversionPool = context.taskPool( DDSCache::ConversionPool() );
        Task* ddsConversionTask = nullptr;
        const auto writeResult = std::make_shared<DDSCache::WriteResult>( DDSCache::WriteResult{ DDSCache::WriteStatus::ALREADY_EXISTS, FileError::NONE } );
        bool startedCook = false;
        if ( forceCook || !fileExists( cacheFilePath ) )
        {
            if ( !bindCookBytes() )
            {
                return false;
            }
            if ( _loadingData._raw )
            {
                return decodeSource( { sourceBytes->data(), sourceBytes->size() }, options, srgb, FlipRows( options ), refWidth, refHeight );
            }
            if ( _loadingData._uncompressed )
            {
                return cookUncompressed();
            }
            cacheFileName = DDSCacheFileName( _name, options, srgb, sourceHasAlpha(), sourceHash, refWidth, refHeight );
            cacheFilePath = cachePath / cacheFileName;
            // The bytes hashed for the cook may differ from the index hit; only cook when that key is missing too
            if ( forceCook || !fileExists( cacheFilePath ) )
            {
            startedCook = true;

            const bool flip = FlipRows( options );
            const bool hasAlpha = sourceHasAlpha();
            const auto [cookWidth, cookHeight] = effectiveCookSize();
            const U16 encodeWidth = to_U16( cookWidth );
            const U16 encodeHeight = to_U16( cookHeight );
            ddsConversionTask = CreateTask( [sourceBytes, fullPath, cacheFilePath, cachePath, cacheFileName, options, srgb, hasAlpha, flip, forceCook, encodeWidth, encodeHeight, writeResult]( const Task& )
            {
                *writeResult = DDSCache::Write( cachePath, cacheFileName, [&]( const ResourcePath& cacheFilePathTemp )
                {
                    // Decoded in upload row order, so the cache is stored the way it is uploaded and never flipped on load
                    const ScopedRowFlip rowFlip( flip );
                    I32 width = 0, height = 0, components = 0;
                    stbi_uc* texels = stbi_load_from_memory( sourceBytes->data(), to_I32( sourceBytes->size() ), &width, &height, &components, STBI_rgb_alpha );
                    if ( texels == nullptr )
                    {
                        return false;
                    }
                    SCOPE_EXIT
                    {
                        stbi_image_free( texels );
                    };
                    if ( width <= 0 || height <= 0 || width > U16_MAX || height > U16_MAX )
                    {
                        return false;
                    }

                    vector<U8> resizedStorage;
                    const U8* encodeTexels = texels;
                    U16 levelWidth = to_U16( width );
                    U16 levelHeight = to_U16( height );
                    if ( encodeWidth != levelWidth || encodeHeight != levelHeight )
                    {
                        resizedStorage.resize( to_size( encodeWidth ) * encodeHeight * 4u );
                        // Only opacity weights colour by alpha. Data alpha stays linear, as STBIR_4CHANNEL would sRGB-convert it
                        const stbir_pixel_layout layout = hasAlpha && options._alphaChannelTransparency ? STBIR_RGBA : STBIR_RGBA_NO_AW;
                        const bool resizedOk = srgb ? stbir_resize_uint8_srgb( texels, width, height, 0, resizedStorage.data(), encodeWidth, encodeHeight, 0, layout ) != nullptr
                                                    : stbir_resize_uint8_linear( texels, width, height, 0, resizedStorage.data(), encodeWidth, encodeHeight, 0, layout ) != nullptr;
                        if ( !resizedOk )
                        {
                            return false;
                        }
                        encodeTexels = resizedStorage.data();
                        levelWidth = encodeWidth;
                        levelHeight = encodeHeight;
                    }

                    bool fellBack = false;
                    CompressionSettings settings = MipFilterSettings( options, srgb, hasAlpha && options._alphaChannelTransparency );
                    settings._format = ResolveBlockFormat( options._outputFormat, fellBack );
                    if ( fellBack )
                    {
                        Console::warnfn( LOCALE_STR( "WARN_IMAGE_TOOLS_OUTPUT_FORMAT_FALLBACK" ), fullPath, Names::blockFormat[to_base( settings._format )] );
                    }
                    settings._generateMips = !options._skipMipMaps;
                    settings._fast = options._fastCompression;
                    settings._stop = &DDSCache::WritesCancelled;

                    vector<vector<Byte>> mips;
                    return CompressMipChain( { encodeTexels, to_size( levelWidth ) * levelHeight * 4u }, levelWidth, levelHeight, settings, mips ) &&
                           WriteDDS( cacheFilePathTemp, settings._format, srgb, levelWidth, levelHeight, mips );
                }, forceCook );

                ReportCacheWrite( *writeResult, fullPath, cacheFilePath );
            });

            conversionPool.enqueue
            (
                *ddsConversionTask,
                waitForConversion ? TaskPriority::REALTIME
                                  : DDSCache::ConversionPriority()
            );
            }
        }

        // We want to load a DDS cached file if available
        if ( useCache )
        {
            // We are either creating it now ...
            if ( ddsConversionTask != nullptr )
            {
                // ... in which case, see if we need to wait for it
                if ( waitForConversion || _loadingData._loadedDDSData )
                {
                    conversionPool.wait( *ddsConversionTask );
                    ddsConversionTask = nullptr;
                }
            }
            // Forced cook: only the write result of this cook may be loaded. Keep the previous entry for ordinary loads.
            const bool allowExistingEntry = !forceCook || !startedCook ||
                                            writeResult->_status == DDSCache::WriteStatus::CREATED ||
                                            writeResult->_status == DDSCache::WriteStatus::ALREADY_EXISTS;
            // A completed conversion must be loaded just like an existing cache entry.
            if ( allowExistingEntry && ddsConversionTask == nullptr && fileExists( cacheFilePath ) )
            {
                const auto [cookWidth, cookHeight] = effectiveCookSize();
                // Try and load it normally...
                const CacheLoadResult cacheLoad = loadDDSCache( cachePath, cacheFileName, cacheFormat, cookWidth, cookHeight );
                if ( cacheLoad == CacheLoadResult::LOADED )
                {
                    _loadingData._loadedDDSData = true;
                    ++_loadingData._fileIndex;
                    return true;
                }
                // A valid entry that does not fit the array is kept; converting it again would produce the same file
                if ( cacheLoad == CacheLoadResult::LAYER_MISMATCH )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_IMAGE_TOOLS_DDS_LAYER_MISMATCH" ), cachePath / cacheFileName );
                    return false;
                }
                // But if we fail, maybe the file is corrupt since it passed the existence check?
                {
                    // Warn about it and retry only once
                    Console::errorfn(LOCALE_STR("ERROR_IMAGE_TOOLS_DDS_LOAD_ERROR"), cachePath / cacheFileName );
                    if (!isRetry && !forceCook)
                    {
                        // Delete whatever we tried to load and fail
                        if (deleteFile( cachePath, cacheFileName ) != FileError::NONE)
                        {
                            Console::errorfn(LOCALE_STR("ERROR_IMAGE_TOOLS_DDS_DELETE_ERROR"), cachePath / cacheFileName );
                        }

                        // And try again
                        return loadFromFile( context, srgb, refWidth, refHeight, path, name, options, true );
                    }
                }
            }

            if ( ddsConversionTask == nullptr && _loadingData._loadedDDSData )
            {
                if ( !DDSCache::WritesCancelled() )
                {
                    Console::errorfn( LOCALE_STR( "ERROR_IMAGE_TOOLS_DDS_LAYER_REQUIRED" ), cacheFilePath );
                }
                return false;
            }
        }
    }

    // The cook is still running, or it failed: use the processed but uncompressed source until the cooked file is ready
    const std::span<const U8> bytes = readSourceBytes();
    return !bytes.empty() && decodeSource( bytes, options, srgb, FlipRows( options ), refWidth, refHeight );
}

bool ImageData::loadDataMap( PlatformContext& context, const ResourcePath& path, const std::string_view name )
{
    ImportOptions options{};
    options._alphaChannelTransparency = false;
    options._outputFormat             = ImageOutputFormat::UNCOMPRESSED;
    return loadFromFile( context,   //context
                         false,     //srgb
                         0u,        //refWidth
                         0u,        //refHeight
                         path,      //path
                         name,      //name
                         options ); //options
}

bool ImageData::decodeSource( const std::span<const U8> source, const ImportOptions& options, const bool srgb, const bool flipRows, const U16 refWidth, const U16 refHeight )
{
    const string fullPath = (_path / _name).string();
    const stbi_uc* sourceData = source.data();
    const I32 sourceSize = to_I32( source.size() );

    I32 width = 0, height = 0, comp = 0;

    stbi_uc* dataLDR = nullptr;
    stbi__uint16* data16Bit = nullptr;
    F32* dataHDR = nullptr;
    U32* dataUINT = nullptr;
    glm::detail::hdata* dataHalf = nullptr;

    _sourceDataType = SourceDataType::BYTE;
    if ( stbi_is_hdr_from_memory( sourceData, sourceSize ) == 1 )
    {
        _sourceDataType = SourceDataType::FLOAT;
    }
    else if ( stbi_is_16_bit_from_memory( sourceData, sourceSize ) == 1 )
    {
        _sourceDataType = SourceDataType::SHORT;
    }

    const ScopedRowFlip rowFlip( flipRows );

    _hasDummyAlphaChannel = false;
    bool expandGreyAlpha = false;
    {
        I32 x, y, n;
        if (stbi_info_from_memory( sourceData, sourceSize, &x, &y, &n ))
        {
            if (n == 3)
            {
                _hasDummyAlphaChannel = true;
                _ignoreAlphaChannelTransparency = true;
                Console::warnfn(LOCALE_STR("WARN_IMAGETOOLS_RGB_FORMAT"), fullPath);
            }
            else if (srgb && n == 1)
            {
                // There is no single-channel sRGB format: a greyscale colour image becomes RGBA
                _hasDummyAlphaChannel = true;
                _ignoreAlphaChannelTransparency = true;
            }
            // Grey-plus-alpha loads as grey, grey, grey, alpha: the layout of its DDS cache copy
            expandGreyAlpha = n == 2;
        }
    }

    const auto req_comp = (_hasDummyAlphaChannel || expandGreyAlpha) ? STBI_rgb_alpha : STBI_default;
    switch ( _sourceDataType )
    {
        case SourceDataType::FLOAT:
        {
            dataHDR = stbi_loadf_from_memory( sourceData, sourceSize, &width, &height, &comp, req_comp );
            _dataType = GFXDataFormat::FLOAT_32;
        } break;
        case SourceDataType::SHORT:
        {
            data16Bit = stbi_load_16_from_memory( sourceData, sourceSize, &width, &height, &comp, req_comp );
            _dataType = GFXDataFormat::UNSIGNED_SHORT;
        } break;
        case SourceDataType::BYTE:
        {
            dataLDR = stbi_load_from_memory( sourceData, sourceSize, &width, &height, &comp, req_comp );
            _dataType = GFXDataFormat::UNSIGNED_BYTE;
        } break;
        default: break;
    }

    if (dataHDR == nullptr && data16Bit == nullptr && dataLDR == nullptr)
    {
        Console::errorfn(LOCALE_STR("ERROR_IMAGETOOLS_INVALID_IMAGE_FILE"), fullPath, stbi_failure_reason() );
        return false;
    }

    if (_hasDummyAlphaChannel || expandGreyAlpha)
    {
        comp = req_comp;
    }

    // Half-float and uint payloads have no resizer, so those requests resize the decoded pixels before converting.
    // A level that cannot reach the reference size is never published under it.
    bool resized = false;
    const auto resizeToReference = [&]() -> bool
    {
        if ( resized || refWidth == 0 || refHeight == 0 || (refWidth == width && refHeight == height) )
        {
            return true;
        }
        resized = true;
        stbir_pixel_layout pixelLayout = STBIR_4CHANNEL;
        switch (comp)
        {
            default:
            case STBI_default    : pixelLayout = STBIR_BGR;      break;
            case STBI_grey       : pixelLayout = STBIR_1CHANNEL; break;
            case STBI_grey_alpha : pixelLayout = STBIR_2CHANNEL; break;
            case STBI_rgb        : pixelLayout = STBIR_RGB;      break;
            case STBI_rgb_alpha  : pixelLayout = STBIR_RGBA;     break;
        };

        // Data alpha filters without alpha weighting; unlike STBIR_4CHANNEL, sRGB resizes keep it linear
        if ( (expandGreyAlpha || comp == STBI_rgb_alpha) && !options._alphaChannelTransparency )
        {
            pixelLayout = STBIR_RGBA_NO_AW;
        }

        if ( data16Bit != nullptr)
        {
            U16* resizedData16 = reinterpret_cast<U16*>(stbir_resize( data16Bit, width, height, 0, nullptr,  refWidth, refHeight, 0, pixelLayout,
                                                                      STBIR_TYPE_UINT16, STBIR_EDGE_CLAMP, STBIR_FILTER_DEFAULT ));
            if (resizedData16 != nullptr)
            {
                width = refWidth;
                height = refHeight;
                stbi_image_free(data16Bit);
                data16Bit = resizedData16;
            }
        }
        else if ( dataHDR != nullptr )
        {
            F32* resizedDataHDR = stbir_resize_float_linear( dataHDR, width, height, 0, nullptr, refWidth, refHeight, 0, pixelLayout );
            if (resizedDataHDR != nullptr)
            {
                width = refWidth;
                height = refHeight;
                stbi_image_free(dataHDR);
                dataHDR = resizedDataHDR;
            }
        }
        else if ( dataLDR != nullptr )
        {
            U8* resizedDataLDR = srgb ? stbir_resize_uint8_srgb(   dataLDR, width, height, 0, nullptr, refWidth, refHeight, 0, pixelLayout )
                                      : stbir_resize_uint8_linear( dataLDR, width, height, 0, nullptr, refWidth, refHeight, 0, pixelLayout );
            if (resizedDataLDR != nullptr)
            {
                width = refWidth;
                height = refHeight;
                stbi_image_free(dataLDR);
                dataLDR = resizedDataLDR;
            }
        }
        return width == refWidth && height == refHeight;
    };
    const auto failResize = [&]()
    {
        Console::errorfn( LOCALE_STR( "ERROR_IMAGETOOLS_RESIZE_FAILED" ), fullPath, refWidth, refHeight );
        stbi_image_free( dataLDR );
        stbi_image_free( data16Bit );
        stbi_image_free( dataHDR );
        stbi_image_free( dataUINT );
        stbi_image_free( dataHalf );
    };

    const bool convertsToUnresizable = _requestedDataFormat != _dataType &&
                                       (_requestedDataFormat == GFXDataFormat::FLOAT_16 || _requestedDataFormat == GFXDataFormat::UNSIGNED_INT);
    if ( convertsToUnresizable && !resizeToReference() )
    {
        failResize();
        return false;
    }

    ImageLayer& layer = _layers.emplace_back();

    if (_requestedDataFormat != GFXDataFormat::COUNT && _requestedDataFormat != _dataType)
    {
        stbi_ldr_to_hdr_scale( 1.f );
        stbi_ldr_to_hdr_gamma( 1.f );

        switch (_requestedDataFormat)
        {
            case GFXDataFormat::UNSIGNED_BYTE:
            {
                switch ( _sourceDataType )
                {
                    case SourceDataType::BYTE: break;
                    case SourceDataType::SHORT:
                    {
                        dataLDR = stbi__convert_16_to_8( data16Bit, width, height, comp );
                        data16Bit = nullptr;
                    } break;
                    case SourceDataType::FLOAT:
                    {
                        dataLDR = stbi__hdr_to_ldr( dataHDR, width, height, comp );
                        dataHDR = nullptr;
                    } break;
                    default:
                        DIVIDE_UNEXPECTED_CALL();
                };
                _sourceDataType = SourceDataType::BYTE;
            } break;
            case GFXDataFormat::UNSIGNED_SHORT:
            {
                switch ( _sourceDataType )
                {
                    case SourceDataType::BYTE:
                    {
                        data16Bit = stbi__convert_8_to_16( dataLDR, width, height, comp );
                        dataLDR = nullptr;
                    } break;
                    case SourceDataType::SHORT: break;
                    case SourceDataType::FLOAT:
                    {
                        data16Bit = stbi__hdr_to_16( dataHDR, width, height, comp );
                        dataHDR = nullptr;
                    } break;
                    default:
                        DIVIDE_UNEXPECTED_CALL();
                };
                _sourceDataType = SourceDataType::SHORT;
            } break;
            case GFXDataFormat::UNSIGNED_INT: 
            {
                switch ( _sourceDataType )
                {
                    case SourceDataType::BYTE:
                    {
                        dataUINT = stbi_convert<U32, stbi_uc>(dataLDR, width, height, comp);
                        dataLDR = nullptr;
                    } break;
                    case SourceDataType::SHORT:
                    {
                        dataUINT = stbi_convert<U32, stbi__uint16>( data16Bit, width, height, comp );
                        data16Bit = nullptr;
                    } break;
                    case SourceDataType::FLOAT:
                    {
                        data16Bit = stbi__hdr_to_16( dataHDR, width, height, comp );
                        dataHDR = nullptr;
                        dataUINT = stbi_convert<U32, stbi__uint16>( data16Bit, width, height, comp );
                        data16Bit = nullptr;
                    } break;
                    default:
                        DIVIDE_UNEXPECTED_CALL();
                };
                _sourceDataType = SourceDataType::UINT;
            } break;
            case GFXDataFormat::SIGNED_BYTE:
            case GFXDataFormat::SIGNED_SHORT:
            case GFXDataFormat::SIGNED_INT:
            {
                DIVIDE_UNEXPECTED_CALL_MSG("Signed data types not supported when loading from file!");
            }
            case GFXDataFormat::FLOAT_16:
            {
                switch ( _sourceDataType )
                {
                    case SourceDataType::BYTE:
                    {
                        dataHalf = stbi__ldr_to_half( dataLDR, width, height, comp );
                        dataLDR = nullptr;
                    }break;
                    case SourceDataType::SHORT:
                    {
                        dataHalf = stbi__16_to_half( data16Bit, width, height, comp );
                        data16Bit = nullptr;
                    }break;
                    case SourceDataType::FLOAT:
                    {
                        dataHalf = stbi__hdr_to_half( dataHDR, width, height, comp );
                        dataHDR = nullptr;
                    }break;
                    default:
                        DIVIDE_UNEXPECTED_CALL();
                };
                _sourceDataType = SourceDataType::HALF;
            } break;
            case GFXDataFormat::FLOAT_32:
            {
                switch ( _sourceDataType )
                {
                    case SourceDataType::BYTE:
                    {
                        dataHDR = stbi__ldr_to_hdr( dataLDR, width, height, comp );
                        dataLDR = nullptr;
                    }break;
                    case SourceDataType::SHORT:
                    {
                        dataHDR = stbi__16_to_hdr( data16Bit, width, height, comp );
                        data16Bit = nullptr;
                    }break;
                    case SourceDataType::FLOAT: break;
                    default:
                        DIVIDE_UNEXPECTED_CALL();
                }
                _sourceDataType = SourceDataType::FLOAT;
            } break;
            default: DIVIDE_UNEXPECTED_CALL_MSG("Invalid requested texture format!");
        }

        _dataType = _requestedDataFormat;
    }

    DIVIDE_ASSERT(comp != 3, "RGB textures (e.g. 24bit) not supported due to Vulkan limitations");

    switch (comp)
    {
        case 1 : _format = GFXImageFormat::RED;  break;
        case 2 : _format = GFXImageFormat::RG;   break;
        case 4 : _format = GFXImageFormat::RGBA; break;
        default: DIVIDE_UNEXPECTED_CALL();
    }

    if ( !resizeToReference() )
    {
        failResize();
        _layers.pop_back();
        return false;
    }

    _bpp = to_U8( ((dataUINT != nullptr || dataHDR != nullptr) ? 32u : (data16Bit != nullptr || dataHalf != nullptr) ? 16u : 8u) * comp );

    bool ret = false;
    const size_t dataSize = to_size(width) * height * comp;
    if (dataHDR != nullptr)
    {
        ret = layer.allocateMip(dataHDR, dataSize, to_U16(width), to_U16(height), 1u, to_U8(comp));
        stbi_image_free(dataHDR);
    }
    else if ( dataUINT != nullptr)
    {
        ret = layer.allocateMip( dataUINT, dataSize, to_U16(width), to_U16(height), 1u, to_U8(comp));
        stbi_image_free( dataUINT );
    }
    else if (data16Bit != nullptr)
    {
        ret = layer.allocateMip(data16Bit, dataSize, to_U16(width), to_U16(height), 1u, to_U8(comp));
        stbi_image_free(data16Bit);
    }
    else if ( dataHalf != nullptr)
    {
        ret = layer.allocateMip( dataHalf, dataSize, to_U16(width), to_U16(height), 1u, to_U8(comp));
        stbi_image_free( dataHalf );
    }
    else if (dataLDR != nullptr)
    {
        ret = layer.allocateMip(dataLDR, dataSize, to_U16(width), to_U16(height), 1u, to_U8(comp));

        // Alpha-tested textures keep their coverage on every level, matching their DDS cache copy. Later array layers follow
        // the first layer so every layer has the same mip count.
        const bool alphaIsOpacity = comp == 4 && !_hasDummyAlphaChannel && options._alphaChannelTransparency && !options._isNormalMap;
        const bool firstLayer = _layers.size() == 1u;
        if ( ret && comp == 4 && !options._skipMipMaps && (firstLayer ? alphaIsOpacity : _layers.front().mipCount() > 1u) )
        {
            vector<vector<U8>> levels;
            ret = GenerateLowerMips( { dataLDR, dataSize }, to_U16( width ), to_U16( height ), MipFilterSettings( options, srgb, alphaIsOpacity ), levels );
            for ( size_t level = 0u; ret && level < levels.size(); ++level )
            {
                const U16 levelWidth = std::max<U16>( 1u, to_U16( width >> (level + 1u) ) );
                const U16 levelHeight = std::max<U16>( 1u, to_U16( height >> (level + 1u) ) );
                ret = layer.allocateMip( levels[level].data(), levels[level].size(), levelWidth, levelHeight, 1u, to_U8( comp ) ) != nullptr;
            }
        }
        stbi_image_free(dataLDR);
    }
    else
    {
        DIVIDE_UNEXPECTED_CALL();
    }

    if ( !ret )
    {
        _layers.pop_back();
        return false;
    }
    _decodedPath = _path / _name;
    ++_loadingData._fileIndex;
    return true;
}

namespace
{
    using DDSSourceKind = basist::dds_transcoder::source_kind;

    /// Reverses the order of the first rowCount rows, each rowBits wide, packed from bit 0
    [[nodiscard]] U64 FlipPackedRows( const U64 bits, const U32 rowBits, const U32 rowCount ) noexcept
    {
        const U64 rowMask = (1ull << rowBits) - 1ull;
        U64 result = bits;
        for ( U32 row = 0u; row < rowCount; ++row )
        {
            const U32 source = rowCount - 1u - row;
            result &= ~(rowMask << (row * rowBits));
            result |= ((bits >> (source * rowBits)) & rowMask) << (row * rowBits);
        }
        return result;
    }

    void FlipPackedBytes( U8* data, const U32 byteCount, const U32 rowBits, const U32 rowCount ) noexcept
    {
        U64 bits = 0u;
        std::memcpy( &bits, data, byteCount );
        bits = FlipPackedRows( bits, rowBits, rowCount );
        std::memcpy( data, &bits, byteCount );
    }

    /// BC1 colour block: two endpoints, then one byte of 2-bit indices per row
    void FlipColourBlock( U8* block, const U32 rowCount ) noexcept
    {
        FlipPackedBytes( block + 4u, 4u, 8u, rowCount );
    }

    /// BC3 alpha and BC4 block: two endpoints, then 12 bits of 3-bit indices per row
    void FlipAlphaBlock( U8* block, const U32 rowCount ) noexcept
    {
        FlipPackedBytes( block + 2u, 6u, 12u, rowCount );
    }

    [[nodiscard]] bool CanFlipBlocks( const DDSSourceKind kind ) noexcept
    {
        switch ( kind )
        {
            case DDSSourceKind::cBC1:
            case DDSSourceKind::cBC2:
            case DDSSourceKind::cBC3:
            case DDSSourceKind::cBC4:
            case DDSSourceKind::cBC5: return true;
            default: break;
        }
        return false;
    }

    /// Flips one level of BC1 to BC5 blocks vertically. Every row of a level shorter than a block is valid, so
    /// only levels whose height is a multiple of 4 or below 4 can be flipped without decoding.
    void FlipBlocksVertically( const DDSSourceKind kind, const std::span<U8> blocks, const U32 width, const U32 height ) noexcept
    {
        const size_t blockBytes = kind == DDSSourceKind::cBC1 || kind == DDSSourceKind::cBC4 ? 8u : 16u;
        const U32 blocksX = std::max( 1u, (width + 3u) / 4u );
        const U32 blocksY = std::max( 1u, (height + 3u) / 4u );
        const size_t rowBytes = blocksX * blockBytes;
        const U32 rowCount = std::min( height, 4u );

        for ( U32 row = 0u; row < blocksY / 2u; ++row )
        {
            eastl::swap_ranges( blocks.data() + row * rowBytes, blocks.data() + (row + 1u) * rowBytes, blocks.data() + (blocksY - 1u - row) * rowBytes );
        }

        for ( size_t offset = 0u; offset + blockBytes <= blocksY * rowBytes; offset += blockBytes )
        {
            U8* block = blocks.data() + offset;
            switch ( kind )
            {
                case DDSSourceKind::cBC1: FlipColourBlock( block, rowCount ); break;
                case DDSSourceKind::cBC2: FlipPackedBytes( block, 8u, 16u, rowCount ); FlipColourBlock( block + 8u, rowCount ); break;
                case DDSSourceKind::cBC3: FlipAlphaBlock( block, rowCount ); FlipColourBlock( block + 8u, rowCount ); break;
                case DDSSourceKind::cBC4: FlipAlphaBlock( block, rowCount ); break;
                case DDSSourceKind::cBC5: FlipAlphaBlock( block, rowCount ); FlipAlphaBlock( block + 8u, rowCount ); break;
                default: break;
            }
        }
    }

    void FlipRowsVertically( const std::span<U8> texels, const size_t rowBytes, const U32 height ) noexcept
    {
        for ( U32 row = 0u; row < height / 2u; ++row )
        {
            U8* first = texels.data() + row * rowBytes;
            eastl::swap_ranges( first, first + rowBytes, texels.data() + (height - 1u - row) * rowBytes );
        }
    }

    /// A BC1 block is transparent where its first endpoint is not above its second and a texel uses index 3.
    /// Headers do not reliably flag this, so the first level of every layer and face is scanned.
    [[nodiscard]] bool HasPunchThroughAlpha( const basist::dds_transcoder& dds ) noexcept
    {
        for ( U32 layer = 0u; layer < std::max( 1u, dds.get_layers() ); ++layer )
        {
            for ( U32 face = 0u; face < dds.get_faces(); ++face )
            {
                basist::dds_transcoder::slice_desc slice{};
                if ( !dds.get_slice_desc( slice, 0u, layer, face ) )
                {
                    continue;
                }
                const U8* blocks = dds.get_data() + slice.m_ofs;
                for ( size_t offset = 0u; offset + 8u <= slice.m_size; offset += 8u )
                {
                    const U8* block = blocks + offset;
                    const U16 colour0 = to_U16( block[0] | (block[1] << 8u) );
                    const U16 colour1 = to_U16( block[2] | (block[3] << 8u) );
                    if ( colour0 > colour1 )
                    {
                        continue;
                    }
                    for ( U32 i = 4u; i < 8u; ++i )
                    {
                        const U8 indices = block[i];
                        if ( (indices & 0x03u) == 0x03u || (indices & 0x0Cu) == 0x0Cu || (indices & 0x30u) == 0x30u || (indices & 0xC0u) == 0xC0u )
                        {
                            return true;
                        }
                    }
                }
            }
        }
        return false;
    }

    [[nodiscard]] GFXImageFormat CompressedImageFormat( const DDSSourceKind kind ) noexcept
    {
        switch ( kind )
        {
            case DDSSourceKind::cBC1: return GFXImageFormat::DXT1_RGBA;
            case DDSSourceKind::cBC2: return GFXImageFormat::DXT3_RGBA;
            case DDSSourceKind::cBC3: return GFXImageFormat::DXT5_RGBA;
            case DDSSourceKind::cBC4: return GFXImageFormat::BC4u;
            case DDSSourceKind::cBC5: return GFXImageFormat::BC5u;
            case DDSSourceKind::cBC7: return GFXImageFormat::BC7;
            default: break;
        }
        return GFXImageFormat::RGBA;
    }

    [[nodiscard]] bool DecodeDDSLevel( basist::dds_transcoder& dds, const U32 level, const U32 layer, const U32 face, const U32 width, const U32 height, vector<U8>& rgba8Out )
    {
        rgba8Out.resize( to_size( width ) * height * 4u );
        return dds.transcode_image_level( level, layer, face, rgba8Out.data(), width * height, basist::transcoder_texture_format::cTFRGBA32 );
    }
}

bool ImageData::loadDDS( const bool srgb, const bool alphaIsOpacity, const bool flipRows, const U16 refWidth, const U16 refHeight, const ResourcePath& path, const std::string_view name )
{
    const ResourcePath filePath = path / name;
    const auto fail = [&filePath]( const char* reason )
    {
        Console::errorfn( LOCALE_STR( "ERROR_IMAGETOOLS_INVALID_IMAGE_FILE" ), filePath, reason );
        return false;
    };

    vector<U8> fileData;
    if ( !ReadWholeFile( path, name, fileData ) )
    {
        return fail( LOCALE_STR( "ERROR_UNKNOWN" ) );
    }

    basist::dds_transcoder dds;
    if ( !dds.init( fileData.data(), to_U32( fileData.size() ) ) || !dds.start_transcoding() )
    {
        return fail( "unsupported or malformed DDS" );
    }

    const DDSSourceKind kind = dds.get_source_kind();
    const bool flip = flipRows;
    const bool resize = refWidth != 0u && refHeight != 0u && (refWidth != dds.get_width() || refHeight != dds.get_height());

    // Block rows only flip cleanly when every level is a whole number of blocks tall, or shorter than one block
    bool blockFlipValid = CanFlipBlocks( kind );
    for ( U32 level = 0u; level < dds.get_levels() && blockFlipValid; ++level )
    {
        const U32 levelHeight = std::max( 1u, dds.get_height() >> level );
        blockFlipValid = levelHeight < 4u || levelHeight % 4u == 0u;
    }

    enum class Route : U8
    {
        COPY_BLOCKS,
        ENCODE_BC7,
        DECODE_RGBA8
    };

    // There is no sRGB format with fewer than three channels: such a colour image becomes RGBA
    const bool addsChannels = srgb && (kind == DDSSourceKind::cBC4 || kind == DDSSourceKind::cBC5);

    Route route = Route::DECODE_RGBA8;
    if ( !resize && !addsChannels && kind != DDSSourceKind::cUncompressed )
    {
        if ( !flip || blockFlipValid )
        {
            route = Route::COPY_BLOCKS;
        }
        else if ( kind == DDSSourceKind::cBC7 )
        {
            route = Route::ENCODE_BC7;
        }
    }

    const bool alphaPixels = kind == DDSSourceKind::cBC1 ? HasPunchThroughAlpha( dds ) : dds.get_has_alpha() != 0u;
    const GFXImageFormat format = route == Route::DECODE_RGBA8 ? GFXImageFormat::RGBA : CompressedImageFormat( kind );
    if ( !_layers.empty() && _format != format )
    {
        return fail( "every layer must share one format" );
    }

    const U32 layerCount = std::max( 1u, dds.get_layers() ) * dds.get_faces();
    const U32 levelCount = resize ? 1u : dds.get_levels();
    const size_t firstNewLayer = _layers.size();
    const auto failLayers = [&]( const char* reason )
    {
        _layers.resize( firstNewLayer );
        return fail( reason );
    };

    vector<U8> decoded;
    for ( U32 layerIndex = 0u; layerIndex < layerCount; ++layerIndex )
    {
        const U32 arrayLayer = layerIndex / dds.get_faces();
        const U32 face = layerIndex % dds.get_faces();
        ImageLayer& layer = _layers.emplace_back();

        for ( U32 level = 0u; level < levelCount; ++level )
        {
            basist::dds_transcoder::slice_desc slice{};
            if ( !dds.get_slice_desc( slice, level, arrayLayer, face ) )
            {
                return failLayers( "missing level" );
            }

            if ( route == Route::COPY_BLOCKS )
            {
                U8* blocks = layer.allocateMip( fileData.data() + slice.m_ofs, slice.m_size, to_U16( slice.m_width ), to_U16( slice.m_height ), 1u, 0u );
                if ( blocks == nullptr )
                {
                    return failLayers( "level allocation failed" );
                }
                if ( flip )
                {
                    FlipBlocksVertically( kind, { blocks, slice.m_size }, slice.m_width, slice.m_height );
                }
                continue;
            }

            if ( !DecodeDDSLevel( dds, level, arrayLayer, face, slice.m_width, slice.m_height, decoded ) )
            {
                return failLayers( "level decode failed" );
            }
            if ( srgb && kind == DDSSourceKind::cBC4 )
            {
                // Only red is decoded, but a single-channel colour image is grey
                for ( size_t i = 0u; i < decoded.size(); i += 4u )
                {
                    decoded[i + 1u] = decoded[i];
                    decoded[i + 2u] = decoded[i];
                }
            }
            if ( flip )
            {
                FlipRowsVertically( decoded, to_size( slice.m_width ) * 4u, slice.m_height );
            }

            U16 width = to_U16( slice.m_width );
            U16 height = to_U16( slice.m_height );
            if ( resize )
            {
                vector<U8> resized( to_size( refWidth ) * refHeight * 4u );
                // STBIR_RGBA weights colour by alpha; alpha that holds data must neither erase the colour under it nor be sRGB-converted
                const stbir_pixel_layout layout = alphaIsOpacity ? STBIR_RGBA : STBIR_RGBA_NO_AW;
                const bool resizedOk = srgb ? stbir_resize_uint8_srgb( decoded.data(), width, height, 0, resized.data(), refWidth, refHeight, 0, layout ) != nullptr
                                            : stbir_resize_uint8_linear( decoded.data(), width, height, 0, resized.data(), refWidth, refHeight, 0, layout ) != nullptr;
                if ( !resizedOk )
                {
                    return failLayers( "resize failed" );
                }
                decoded = eastl::move( resized );
                width = refWidth;
                height = refHeight;
            }

            if ( route == Route::ENCODE_BC7 )
            {
                CompressionSettings settings{};
                settings._format = BlockFormat::BC7;
                settings._srgb = srgb;
                settings._alphaIsOpacity = alphaIsOpacity;
                settings._generateMips = false;
                // This result is not cached, so every load pays for it
                settings._fast = true;
                vector<vector<Byte>> encoded;
                if ( !CompressMipChain( decoded, width, height, settings, encoded ) ||
                     layer.allocateMip( encoded.front().data(), encoded.front().size(), width, height, 1u, 0u ) == nullptr )
                {
                    return failLayers( "BC7 encode failed" );
                }
            }
            else if ( layer.allocateMip( decoded.data(), decoded.size(), width, height, 1u, 4u ) == nullptr )
            {
                return failLayers( "level allocation failed" );
            }
        }

        if ( route == Route::DECODE_RGBA8 )
        {
            continue;
        }
        // The first level is decoded once for CPU inspection (getColour)
        vector<U8>& inspection = layer.decompressedData();
        if ( !DecodeDDSLevel( dds, 0u, arrayLayer, face, dds.get_width(), dds.get_height(), inspection ) )
        {
            return failLayers( "level decode failed" );
        }
        if ( flip )
        {
            FlipRowsVertically( inspection, to_size( dds.get_width() ) * 4u, dds.get_height() );
        }
    }

    _format = format;
    _dataType = GFXDataFormat::UNSIGNED_BYTE;
    _sourceDataType = SourceDataType::BYTE;
    _bpp = 32u;
    if ( !alphaPixels )
    {
        _hasDummyAlphaChannel = true;
        _ignoreAlphaChannelTransparency = true;
    }
    _decodedPath = filePath;
    return true;
}

UColour4 ImageData::getColour(const I32 x, const I32 y, const U32 layer, const U8 mipLevel, const U16 slice) const
{
    UColour4 returnColour;
    getColour(x, y, returnColour.r, returnColour.g, returnColour.b, returnColour.a, layer, mipLevel, slice);
    return returnColour;
}

namespace
{
    [[nodiscard]] FORCE_INLINE U8 F32ToU8Colour(const F32 val) noexcept { return to_U8(std::clamp(val, 0.f, 1.f) * 255.f); }
    [[nodiscard]] FORCE_INLINE U8 U32ToU8Colour(const U32 val) noexcept { return to_U8(CLAMPED(val, 0u, 255u)); }
    [[nodiscard]] FORCE_INLINE U8 U16ToU8Colour(const U16 val) noexcept { return to_U8((val / ( U16_MAX * 1.f )) * 255); }
    [[nodiscard]] FORCE_INLINE U8 HalfToU8Colour(const glm::detail::hdata val) noexcept { return F32ToU8Colour(glm::detail::toFloat32(val)); }
    [[nodiscard]] FORCE_INLINE U8 U8ToU8Colour(const U8 val) noexcept { return val; }

    template<typename T>
    [[nodiscard]] T ReadImageComponent( const LayerData& mip, const size_t index ) noexcept
    {
        const size_t offset = index * sizeof( T );
        DIVIDE_ASSERT( offset <= mip._size && sizeof( T ) <= mip._size - offset );
        T value{};
        std::memcpy( &value, static_cast<const U8*>( mip.data() ) + offset, sizeof( T ) );
        return value;
    }
};

void ImageData::getColourComponent(const I32 x, const I32 y, const U8 comp, U8& c, const U32 layer, const U8 mipLevel, const U16 slice) const
{
    DIVIDE_ASSERT(comp < 4);
    DIVIDE_ASSERT(!IsCompressed(_format) || mipLevel == 0);
    DIVIDE_ASSERT(_layers.size() > layer);

    if (!HasAlphaChannel(_format) && comp == 3)
    {
        c = U8_MAX;
        return;
    }

    const LayerData* mip = _layers[layer].getMip(mipLevel);
    DIVIDE_ASSERT(mip != nullptr);
    DIVIDE_ASSERT(x >= 0 && x < mip->_dimensions.width && y >= 0 && y < mip->_dimensions.height && slice < mip->_dimensions.depth);

    const U8 channelCount = IsCompressed(_format) ? 4u : NumChannels(_format);
    if (comp >= channelCount)
    {
        c = 0u;
        return;
    }
    const U8 channel = IsBGRTexture(_format) && comp < 3u ? to_U8(2u - comp) : comp;
    const size_t pixel = (to_size(slice) * mip->_dimensions.height + to_size(y)) * mip->_dimensions.width + to_size(x);
    const size_t idx = pixel * channelCount + channel;
    if (IsCompressed(_format))
    {
        const vector<U8>& decoded = _layers[layer].decompressedData();
        DIVIDE_ASSERT(idx < decoded.size());
        c = decoded[idx];
    }
    else
    {
        switch(_sourceDataType )
        {
            case SourceDataType::BYTE : 
            {
                c = U8ToU8Colour( ReadImageComponent<U8>( *mip, idx ) );
            } break;
            case SourceDataType::SHORT:
            {
                c = U16ToU8Colour( ReadImageComponent<U16>( *mip, idx ) );
            } break;
            case SourceDataType::HALF:
            {
                c = HalfToU8Colour( ReadImageComponent<glm::detail::hdata>( *mip, idx ) );
            } break;
            case SourceDataType::FLOAT:
            {
                c = F32ToU8Colour( ReadImageComponent<F32>( *mip, idx ) );
            } break;
            case SourceDataType::UINT:
            {
                c = U32ToU8Colour( ReadImageComponent<U32>( *mip, idx ) );
            } break;
            default: DIVIDE_UNEXPECTED_CALL();
        }
    }
}

void ImageData::getColour(const I32 x, const I32 y, U8& r, U8& g, U8& b, U8& a, const U32 layer, const U8 mipLevel, const U16 slice) const
{
    getColourComponent(x, y, 0u, r, layer, mipLevel, slice);
    getColourComponent(x, y, 1u, g, layer, mipLevel, slice);
    getColourComponent(x, y, 2u, b, layer, mipLevel, slice);
    getColourComponent(x, y, 3u, a, layer, mipLevel, slice);
}

namespace 
{
    template<size_t src_comp_num, bool source_is_BGR>
    void flipAndConvertToRGB8( const Byte* sourceBuffer, Byte* destBuffer, const U16 width, const U16 height, const U8 bytesPerPixel )
    {
        // The only reason this templated function exist is to collapse conversion to a single loop while also avoiding expensive if checks on the number of components in the middle of it.
        // The template allows us to use the compile-time constexpr check for number of source components.

        for ( I32 j = height - 1; j >= 0; --j )
        {
            const Byte* src = sourceBuffer + (to_size( bytesPerPixel ) * width * to_size( j ));
                  Byte* dst = destBuffer   + (to_size( width ) * 3u * to_size( height - 1 - j ));

            for (U16 i = 0u; i < width; ++i)
            {
                *dst++ = *(src + (source_is_BGR ? 2 : 0));

                if constexpr ( src_comp_num > 1 )
                {
                    *dst++ = *(src + 1);

                    if constexpr (src_comp_num > 2 )
                    {
                        *dst++ = *(src + (source_is_BGR ? 0 : 2));
                    }
                }

                src += bytesPerPixel;
            }
        }
    }
}

namespace
{
    [[nodiscard]] bool ConvertToRGB8( const U16 width, const U16 height, const U8 numberOfComponents, const U8 bytesPerPixel, const bool sourceIsBGR, const Byte* imageData, vector<Byte>& pixelsOut )
    {
        if ( width == 0u || height == 0u || numberOfComponents == 0u || imageData == nullptr )
        {
            return false;
        }

        pixelsOut.resize( to_size( width ) * height * 3u );
        Byte* dest = pixelsOut.data();

        switch ( numberOfComponents )
        {
            //Granted, this is not pretty, but we have:
            //    A) a limited number of components to handle (R/RG/RGB/RGBA)
            //    B) way faster&cleaner to use the template than an if-check or switch and copy-pasting the loop a few times.

            case 1: sourceIsBGR ? flipAndConvertToRGB8<1, true>( imageData, dest, width, height, bytesPerPixel ) : flipAndConvertToRGB8<1, false>( imageData, dest, width, height, bytesPerPixel ); break;
            case 2: sourceIsBGR ? flipAndConvertToRGB8<2, true>( imageData, dest, width, height, bytesPerPixel ) : flipAndConvertToRGB8<2, false>( imageData, dest, width, height, bytesPerPixel ); break;
            case 3: sourceIsBGR ? flipAndConvertToRGB8<3, true>( imageData, dest, width, height, bytesPerPixel ) : flipAndConvertToRGB8<3, false>( imageData, dest, width, height, bytesPerPixel ); break;
            case 4: sourceIsBGR ? flipAndConvertToRGB8<4, true>( imageData, dest, width, height, bytesPerPixel ) : flipAndConvertToRGB8<4, false>( imageData, dest, width, height, bytesPerPixel ); break;
            default: DIVIDE_ASSERT( false ); return false;
        }
        return true;
    }
}

bool EncodePNG( const U16 width, const U16 height, const U8 numberOfComponents, const U8 bytesPerPixel, const bool sourceIsBGR, const Byte* imageData, vector<Byte>& pngOut )
{
    if ( ( to_size( width ) * 3u + 1u ) * height > to_size( I32_MAX ) ) // fpng uses 32-bit sizes
    {
        return false;
    }

    vector<Byte> pixels{};
    if ( !ConvertToRGB8( width, height, numberOfComponents, bytesPerPixel, sourceIsBGR, imageData, pixels ) )
    {
        return false;
    }

    static std::once_flag s_isInitialised;
    std::call_once( s_isInitialised, fpng::fpng_init );

    std::vector<U8> encoded{};
    if ( !fpng::fpng_encode_image_to_memory( pixels.data(), width, height, 3u, encoded ) )
    {
        return false;
    }

    const Byte* begin = reinterpret_cast<const Byte*>( encoded.data() );
    pngOut.assign( begin, begin + encoded.size() );
    return true;
}

bool SaveImage(const ResourcePath& filename, const U16 width, const U16 height, const U8 numberOfComponents, const U8 bytesPerPixel, const bool sourceIsBGR, const Byte* imageData, const SaveImageFormat format) {
    if ( format == SaveImageFormat::PNG )
    {
        vector<Byte> png{};
        if ( !EncodePNG( width, height, numberOfComponents, bytesPerPixel, sourceIsBGR, imageData, png ) )
        {
            return false;
        }
        const FileNameAndPath file = splitPathToNameAndLocation( filename );
        return writeFile( file._path.empty() ? ResourcePath{ "." } : file._path, //filePath
                          file._fileName,                                        //fileName
                          reinterpret_cast<const char*>( png.data() ),           //content
                          png.size(),                                            //length
                          FileType::BINARY ) == FileError::NONE;                 //fileType
    }

    vector<Byte> pix{};
    if ( !ConvertToRGB8( width, height, numberOfComponents, bytesPerPixel, sourceIsBGR, imageData, pix ) )
    {
        return false;
    }

    switch (format)
    {
        case SaveImageFormat::BMP: return stbi_write_bmp(filename.string().c_str(), width, height, 3, pix.data())                           == 1;
        case SaveImageFormat::TGA: return stbi_write_tga(filename.string().c_str(), width, height, 3, pix.data())                           == 1;
        case SaveImageFormat::JPG: return stbi_write_jpg(filename.string().c_str(), width, height, 3, pix.data(), 85)                       == 1;
        default: DIVIDE_ASSERT(false); break;
    }

    return false;
}

bool SaveImageHDR(const ResourcePath& filename, const U16 width, const U16 height, const U8 numberOfComponents, [[maybe_unused]] const U8 bytesPerPixel, [[maybe_unused]] const bool sourceIsBGR, const F32* imageData)
{
    return stbi_write_hdr(filename.string().c_str(), width, height, numberOfComponents, imageData) == 1;
}

bool AverageColour( const ResourcePath& path, const std::string_view name, FColour3& averageOut )
{
    string content;
    if ( readFile( path, name, FileType::BINARY, content ) != FileError::NONE )
    {
        return false;
    }
    return AverageColour( reinterpret_cast<const U8*>(content.data()), content.size(), averageOut );
}

bool AverageColour( const U8* fileData, const size_t fileSize, FColour3& averageOut )
{
    if ( fileData == nullptr || fileSize == 0u )
    {
        return false;
    }

    I32 width = 0, height = 0, components = 0;
    stbi_uc* pixels = stbi_load_from_memory( fileData, to_I32( fileSize ), &width, &height, &components, 3 );
    if ( pixels == nullptr )
    {
        return false;
    }
    SCOPE_EXIT
    {
        stbi_image_free( pixels );
    };

    const size_t pixelCount = to_size( width ) * to_size( height );
    if ( pixelCount == 0u )
    {
        return false;
    }

    U64 sum[3] = { 0u, 0u, 0u };
    for ( size_t i = 0u; i < pixelCount; ++i )
    {
        sum[0] += pixels[i * 3u + 0u];
        sum[1] += pixels[i * 3u + 1u];
        sum[2] += pixels[i * 3u + 2u];
    }

    const D64 scale = 1.0 / (255.0 * to_D64( pixelCount ));
    averageOut.set( to_F32( to_D64( sum[0] ) * scale ), to_F32( to_D64( sum[1] ) * scale ), to_F32( to_D64( sum[2] ) * scale ) );
    return true;
}

namespace
{
    /// The decoder counts bytes in 32 bits, so larger files are refused before they are read
    [[nodiscard]] bool ReadImageFile( const ResourcePath& path, const std::string_view name, string& contentOut )
    {
        U64 size = 0u;
        return fileSize( path / name, size ) == FileError::NONE &&
               size <= to_U64( I32_MAX ) &&
               readFile( path, name, FileType::BINARY, contentOut ) == FileError::NONE &&
               contentOut.size() <= to_size( I32_MAX );
    }
}

bool LoadRGBA8( const ResourcePath& path, const std::string_view name, vector<U8>& pixelsOut, U16& widthOut, U16& heightOut, U8* sourceChannelsOut )
{
    string content;
    if ( !ReadImageFile( path, name, content ) )
    {
        return false;
    }

    I32 width = 0, height = 0, components = 0;
    stbi_uc* pixels = stbi_load_from_memory( reinterpret_cast<const stbi_uc*>(content.data()), to_I32( content.size() ), &width, &height, &components, STBI_rgb_alpha );
    if ( pixels == nullptr )
    {
        return false;
    }
    SCOPE_EXIT
    {
        stbi_image_free( pixels );
    };

    if ( width <= 0 || height <= 0 || width > U16_MAX || height > U16_MAX )
    {
        return false;
    }

    widthOut = to_U16( width );
    heightOut = to_U16( height );
    pixelsOut.assign( pixels, pixels + to_size( width ) * to_size( height ) * 4u );
    if ( sourceChannelsOut != nullptr )
    {
        *sourceChannelsOut = to_U8( components );
    }
    return true;
}

bool LoadGrey16( const ResourcePath& file, vector<U16>& pixelsOut, U16& widthOut, U16& heightOut )
{
    const FileNameAndPath source = splitPathToNameAndLocation( file );
    string                content;
    if ( !ReadImageFile( source._path, source._fileName, content ) )
    {
        return false;
    }

    I32 width = 0, height = 0, components = 0;
    stbi_set_flip_vertically_on_load_thread( 0 );
    stbi_us* pixels = stbi_load_16_from_memory( reinterpret_cast<const stbi_uc*>( content.data() ), //buffer
                                                to_I32( content.size() ),                          //len
                                                &width,                                            //x
                                                &height,                                           //y
                                                &components,                                       //channels_in_file
                                                STBI_grey );                                       //desired_channels
    if ( pixels == nullptr )
    {
        return false;
    }
    SCOPE_EXIT
    {
        stbi_image_free( pixels );
    };

    if ( width <= 0 || height <= 0 || width > U16_MAX || height > U16_MAX )
    {
        return false;
    }

    widthOut  = to_U16( width );
    heightOut = to_U16( height );
    pixelsOut.assign( pixels, pixels + to_size( width ) * to_size( height ) );
    return true;
}

namespace
{
    template<typename T>
    [[nodiscard]] vector<T> Resize( const std::span<const T> pixels,
                                    const vec2<U16> size,
                                    const vec2<U16> newSize,
                                    const stbir_pixel_layout layout,
                                    const stbir_datatype type,
                                    const stbir_edge edge )
    {
        const size_t pixelCount = to_size( size.width ) * size.height;
        DIVIDE_ASSERT( pixelCount > 0u && pixels.size() % pixelCount == 0u );
        vector<T> resized( to_size( newSize.width ) * newSize.height * ( pixels.size() / pixelCount ), T{ 0 } );
        const void* output = stbir_resize( pixels.data(),          //input_pixels
                                           size.width,             //input_w
                                           size.height,            //input_h
                                           0,                      //input_stride_in_bytes
                                           resized.data(),         //output_pixels
                                           newSize.width,          //output_w
                                           newSize.height,         //output_h
                                           0,                      //output_stride_in_bytes
                                           layout,                 //pixel_layout
                                           type,                   //data_type
                                           edge,                   //edge
                                           STBIR_FILTER_DEFAULT ); //filter
        if ( output == nullptr )
        {
            resized.clear();
        }
        return resized;
    }
}

vector<U16> ResizeGrey16( const std::span<const U16> pixels, const U16 width, const U16 height, const U16 newWidth, const U16 newHeight )
{
    DIVIDE_ASSERT( pixels.size() == to_size( width ) * height );
    return Resize( pixels,                  //pixels
                   { width, height },       //size
                   { newWidth, newHeight }, //newSize
                   STBIR_1CHANNEL,          //layout
                   STBIR_TYPE_UINT16,       //type
                   STBIR_EDGE_CLAMP );      //edge
}

vector<U8> ResizeRGBA8( const std::span<const U8> pixels, const U16 width, const U16 height, const U16 newWidth, const U16 newHeight )
{
    DIVIDE_ASSERT( pixels.size() == to_size( width ) * height * 4u );
    return Resize( pixels,                  //pixels
                   { width, height },       //size
                   { newWidth, newHeight }, //newSize
                   STBIR_4CHANNEL,          //layout
                   STBIR_TYPE_UINT8,        //type
                   STBIR_EDGE_CLAMP );      //edge
}

vector<U16> ResizeTileGrey16( const std::span<const U16> pixels, const U16 side, const U16 newSide )
{
    DIVIDE_ASSERT( pixels.size() == to_size( side ) * side );
    return Resize( pixels,               //pixels
                   { side, side },       //size
                   { newSide, newSide }, //newSize
                   STBIR_1CHANNEL,       //layout
                   STBIR_TYPE_UINT16,    //type
                   STBIR_EDGE_WRAP );    //edge
}

vector<U8> ResizeTileRGBA8( const std::span<const U8> pixels, const U16 side, const U16 newSide, const bool isSRGB )
{
    DIVIDE_ASSERT( pixels.size() == to_size( side ) * side * 4u );
    return Resize( pixels,                                            //pixels
                   { side, side },                                    //size
                   { newSide, newSide },                              //newSize
                   STBIR_RGBA_NO_AW,                                  //layout
                   isSRGB ? STBIR_TYPE_UINT8_SRGB : STBIR_TYPE_UINT8, //type
                   STBIR_EDGE_WRAP );                                 //edge
}

namespace
{
    [[nodiscard]] vector<Byte> EncodePNG( const U8* pixels, const U16 width, const U16 height, const I32 channels )
    {
        I32 size = 0;
        unsigned char* png = stbi_write_png_to_mem( pixels,           //pixels
                                                    width * channels, //stride_bytes
                                                    width,            //x
                                                    height,           //y
                                                    channels,         //n
                                                    &size );          //out_len
        if ( png == nullptr )
        {
            return {};
        }
        vector<Byte> content( to_size( size ) );
        std::memcpy( content.data(), png, content.size() );
        STBIW_FREE( png );
        return content;
    }
}

vector<Byte> EncodeRGBA8PNG( const std::span<const U8> pixels, const U16 width, const U16 height )
{
    return pixels.size() == to_size( width ) * height * 4u ? EncodePNG( pixels.data(), width, height, 4 ) : vector<Byte>{};
}

vector<Byte> EncodeGrey8PNG( const std::span<const U8> pixels, const U16 width, const U16 height )
{
    return pixels.size() == to_size( width ) * height ? EncodePNG( pixels.data(), width, height, 1 ) : vector<Byte>{};
}

vector<Byte> EncodeRGBA8JPG( const std::span<const U8> pixels, const U16 width, const U16 height )
{
    if ( pixels.size() != to_size( width ) * height * 4u )
    {
        return {};
    }

    constexpr I32 JPG_QUALITY = 95; // Above 90 the encoder keeps the colours at full resolution
    const auto append = []( void* context, void* data, const I32 size )
    {
        const Byte*   bytes   = static_cast<const Byte*>( data );
        vector<Byte>& content = *static_cast<vector<Byte>*>( context );
        content.insert( content.end(), bytes, bytes + size );
    };
    vector<Byte> content;
    const I32 result = stbi_write_jpg_to_func( append,        //func
                                               &content,      //context
                                               width,         //x
                                               height,        //y
                                               4,             //comp
                                               pixels.data(), //data
                                               JPG_QUALITY ); //quality
    return result == 1 ? content : vector<Byte>{};
}

vector<Byte> EncodeGrey16PNG( const std::span<const U16> pixels, const U16 width, const U16 height )
{
    if ( pixels.size() != to_size( width ) * height )
    {
        return {};
    }

    vector<U8> bigEndian( pixels.size() * 2u );
    for ( size_t i = 0u; i < pixels.size(); ++i )
    {
        bigEndian[i * 2u] = to_U8( pixels[i] >> 8u );
        bigEndian[i * 2u + 1u] = to_U8( pixels[i] & 0xFFu );
    }

    // The encoder only knows 8-bit channels. Two of them hold the same bytes as one 16-bit channel, so only the header differs.
    vector<Byte> content = EncodePNG( bigEndian.data(), width, height, 2 );
    if ( content.empty() )
    {
        return content;
    }

    constexpr size_t HEADER_CHUNK      = 12u;
    constexpr size_t HEADER_CHUNK_SIZE = 17u;
    U8*              header            = reinterpret_cast<U8*>( content.data() + HEADER_CHUNK );
    header[12] = 16u; // Bits per channel
    header[13] = 0u;  // Greyscale
    const U32 checksum = stbiw__crc32( header, to_I32( HEADER_CHUNK_SIZE ) );
    for ( U32 i = 0u; i < 4u; ++i )
    {
        header[HEADER_CHUNK_SIZE + i] = to_U8( ( checksum >> ( 24u - i * 8u ) ) & 0xFFu );
    }
    return content;
}
}  // namespace Divide::ImageTools
