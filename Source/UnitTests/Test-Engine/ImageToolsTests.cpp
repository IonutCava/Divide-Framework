// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Platform/TemporaryDirectory.h"
#include "Core/Headers/Application.h"
#include "Geometry/Material/Headers/SurfaceHeight.h"
#include "Core/Headers/PlatformContext.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Textures/Headers/Texture.h"
#include "Utility/Headers/DDSCache.h"
#include "Utility/Headers/ImageTools.h"
#include "Utility/Headers/SourceIndex.h"
#include "Utility/Headers/TextureCompression.h"

#include <random>
#include <stb_image.h>

namespace Divide::Attorney
{
    class TextureCacheTestAccess
    {
    public:
        static void UseTextureDDSCache( const bool state ) noexcept
        {
            Texture::s_useDDSCache = state;
        }
    };
}

namespace Divide
{
    namespace
    {
        [[nodiscard]] U64 FileSizeOf( const std::filesystem::path& path )
        {
            U64 size = 0u;
            REQUIRE( fileSize( ResourcePath{ path }, size ) == FileError::NONE );
            return size;
        }
    }

    namespace
    {
        [[nodiscard]] std::vector<U8> MakeBitmap( const U16 bitsPerPixel, const bool topDown, const U32 padding )
        {
            constexpr U32 width = 8u;
            constexpr U32 height = 8u;
            const bool alpha = bitsPerPixel == 32u;
            const U32 headerSize = alpha ? 108u : 40u;
            const U32 maskSize = bitsPerPixel == 16u ? 12u : 0u;
            const U32 bytesPerPixel = bitsPerPixel / 8u;
            const U32 offset = 14u + headerSize + maskSize + padding;
            std::vector<U8> bytes( offset + width * height * bytesPerPixel, 0u );
            const auto put16 = [&]( const size_t index, const U16 value )
            {
                bytes[index] = to_U8( value & 0xFFu );
                bytes[index + 1u] = to_U8( value >> 8u );
            };
            const auto put32 = [&]( const size_t index, const U32 value )
            {
                for ( U32 i = 0u; i < 4u; ++i )
                {
                    bytes[index + i] = to_U8( ( value >> ( i * 8u ) ) & 0xFFu );
                }
            };

            bytes[0] = 'B';
            bytes[1] = 'M';
            put32( 2u, to_U32( bytes.size() ) );
            put32( 10u, offset );
            put32( 14u, headerSize );
            put32( 18u, width );
            put32( 22u, topDown ? 0xFFFFFFF8u : height );
            put16( 26u, 1u );
            put16( 28u, bitsPerPixel );
            put32( 30u, bitsPerPixel == 24u ? 0u : 3u );
            put32( 34u, width * height * bytesPerPixel );
            if ( bitsPerPixel == 16u )
            {
                put32( 54u, 0x0000F800u );
                put32( 58u, 0x000007E0u );
                put32( 62u, 0x0000001Fu );
            }
            else if ( alpha )
            {
                put32( 54u, 0x00FF0000u );
                put32( 58u, 0x0000FF00u );
                put32( 62u, 0x000000FFu );
                put32( 66u, 0xFF000000u );
            }

            for ( U32 y = 0u; y < height; ++y )
            {
                const bool red = ( topDown ? y : height - 1u - y ) < height / 2u;
                for ( U32 x = 0u; x < width; ++x )
                {
                    const size_t index = offset + ( y * width + x ) * bytesPerPixel;
                    if ( bitsPerPixel == 16u )
                    {
                        put16( index, red ? 0xF800u : 0x001Fu );
                    }
                    else
                    {
                        bytes[index] = red ? 0u : 255u;
                        bytes[index + 2u] = red ? 255u : 0u;
                        if ( alpha )
                        {
                            bytes[index + 3u] = red ? 128u : 64u;
                        }
                    }
                }
            }
            return bytes;
        }

        [[nodiscard]] bool WriteBitmap( const std::filesystem::path& path, const std::vector<U8>& bytes )
        {
            std::ofstream output{ path, std::ios::binary };
            output.write( reinterpret_cast<const char*>( bytes.data() ), to_I64( bytes.size() ) );
            output.close();
            return output.good();
        }

        /// The bitmaps are red on top and blue below; with a bottom-left origin, row 0 of the loaded image is the bottom row
        void CheckBitmapPixels( const ImageTools::ImageData& image, const bool alpha, const I32 margin )
        {
            REQUIRE( image.dimensions( 0u ).width == 8u );
            REQUIRE( image.dimensions( 0u ).height == 8u );
            const I32 topRow = ImageTools::UseUpperLeftOrigin() ? 0 : 7;
            const I32 bottomRow = 7 - topRow;
            const UColour4 top = image.getColour( 0, topRow );
            const UColour4 bottom = image.getColour( 0, bottomRow );
            CHECK( to_I32( top.r ) == Catch::Approx( 255 ).margin( margin ) );
            CHECK( to_I32( top.g ) == Catch::Approx( 0 ).margin( margin ) );
            CHECK( to_I32( top.b ) == Catch::Approx( 0 ).margin( margin ) );
            CHECK( to_I32( bottom.r ) == Catch::Approx( 0 ).margin( margin ) );
            CHECK( to_I32( bottom.g ) == Catch::Approx( 0 ).margin( margin ) );
            CHECK( to_I32( bottom.b ) == Catch::Approx( 255 ).margin( margin ) );
            if ( alpha )
            {
                CHECK( to_I32( top.a ) == Catch::Approx( 128 ).margin( margin ) );
                CHECK( to_I32( bottom.a ) == Catch::Approx( 64 ).margin( margin ) );
            }
        }
    }

    TEST_CASE( "BC7 keeps the hue of colour stored next to data alpha", "[image_data][texture_compression]" )
    {
        // Near-grey colour with unrelated roughness in alpha, as the terrain layers pack it
        constexpr U16 size = 64u;
        std::vector<U8> rgba( to_size( size ) * size * 4u );
        std::mt19937 random( 7u );
        const auto noise = [&random]( const U32 range ) { return random() % range; };
        for ( size_t i = 0u; i < rgba.size(); i += 4u )
        {
            const U32 grey = 90u + noise( 50u );
            rgba[i + 0u] = to_U8( grey + noise( 5u ) );
            rgba[i + 1u] = to_U8( grey + noise( 5u ) );
            rgba[i + 2u] = to_U8( grey + noise( 5u ) );
            rgba[i + 3u] = to_U8( 120u + noise( 80u ) );
        }

        const auto hueError = [&]( const bool alphaIsOpacity )
        {
            ImageTools::CompressionSettings settings{};
            settings._srgb = true;
            settings._alphaIsOpacity = alphaIsOpacity;
            settings._generateMips = false;
            vector<vector<Byte>> mips;
            REQUIRE( ImageTools::CompressMipChain( rgba, size, size, settings, mips ) );
            std::vector<U8> decoded( rgba.size() );
            REQUIRE( ImageTools::DecompressBlocks( settings._format, mips.front(), size, size, decoded ) );

            const auto greenMagenta = []( const U8* texel ) { return texel[1] - 0.5 * (texel[0] + texel[2]); };
            D64 sum = 0.0;
            for ( size_t i = 0u; i < rgba.size(); i += 4u )
            {
                const D64 error = greenMagenta( &decoded[i] ) - greenMagenta( &rgba[i] );
                sum += error * error;
            }
            return std::sqrt( sum / (to_size( size ) * size) );
        };

        const D64 dataAlpha = hueError( false );
        const D64 opacity = hueError( true );
        INFO( "data alpha " << dataAlpha << ", opacity " << opacity );
        CHECK( dataAlpha < opacity );
    }

    TEST_CASE( "Concurrent compression produces the same flat-colour blocks", "[image_data][texture_compression][dds_cache]" )
    {
        // One flat 4x4 block per 8-bit value, so every entry of the encoders' single-colour tables is read
        constexpr U16 blocksPerSide = 16u;
        constexpr U16 size = blocksPerSide * 4u;
        std::vector<U8> rgba( to_size( size ) * size * 4u );
        for ( U16 y = 0u; y < size; ++y )
        {
            for ( U16 x = 0u; x < size; ++x )
            {
                const U8 value = to_U8( (y / 4u) * blocksPerSide + x / 4u );
                U8* texel = &rgba[(to_size( y ) * size + x) * 4u];
                texel[0] = to_U8( 255u - value );
                texel[1] = value;
                texel[2] = value;
                texel[3] = 255u;
            }
        }

        for ( const ImageTools::BlockFormat format : { ImageTools::BlockFormat::BC1, ImageTools::BlockFormat::BC7 } )
        {
            INFO( ImageTools::Names::blockFormat[to_base( format )] );
            ImageTools::CompressionSettings settings{};
            settings._format = format;
            settings._generateMips = false;
            settings._fast = true;
            const auto compress = [&]()
            {
                vector<vector<Byte>> mips;
                return ImageTools::CompressMipChain( rgba, size, size, settings, mips ) ? mips.front() : vector<Byte>{};
            };

            const vector<Byte> reference = compress();
            REQUIRE( reference.size() == to_size( blocksPerSide ) * blocksPerSide * ImageTools::BlockBytes( format ) );

            constexpr U32 threadCount = 4u;
            constexpr U32 iterations = 6u;
            std::atomic<U32> mismatches{ 0u };
            std::vector<std::thread> threads;
            for ( U32 t = 0u; t < threadCount; ++t )
            {
                threads.emplace_back( [&]()
                {
                    for ( U32 i = 0u; i < iterations; ++i )
                    {
                        if ( compress() != reference )
                        {
                            mismatches.fetch_add( 1u );
                        }
                    }
                } );
            }
            for ( std::thread& thread : threads )
            {
                thread.join();
            }
            CHECK( mismatches.load() == 0u );
        }
    }

    TEST_CASE( "DDS conversion preserves BMP colour, alpha, and orientation", "[image_data][render_smoke][dds_cache]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        ImageTools::OnStartup( false );
        SCOPE_EXIT
        {
            ImageTools::OnStartup( false );
        };

        const TemporaryDirectory temporary{ "divide-bmp-cache" };
        const std::filesystem::path directory = temporary._path.fileSystemPath();

        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( ImageTools::DDSCache::ConversionPool() );
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        const auto check = [&]( const std::vector<U8>& bitmap, const bool alpha )
        {
            REQUIRE( WriteBitmap( directory / "source.bmp", bitmap ) );
            const ResourcePath path{ directory.string() };

            const auto loadAsStored = [&path]()
            {
                U16 width = 0u, height = 0u;
                vector<U8> pixels;
                REQUIRE( ImageTools::LoadRGBA8( path, "source.bmp", pixels, width, height ) );
                return pixels;
            };
            const vector<U8> asStored = loadAsStored();

            ImageTools::ImageData source;
            REQUIRE( source.loadUncooked( false, 0u, 0u, path, "source.bmp" ) );
            CheckBitmapPixels( source, alpha, 1 );

            // Loading a texture bottom row first must not turn over what the thread decodes next
            CHECK( loadAsStored() == asStored );

            ImageTools::ImportOptions options{};
            options._waitForDDSConversion = true;
            ImageTools::ImageData cached;
            REQUIRE( cached.loadFromFile( context, false, 0u, 0u, path, "source.bmp", options ) );
            CHECK( cached.format() == GFXImageFormat::BC7 );
            CHECK( cached.mipCount() == 4u );
            CheckBitmapPixels( cached, alpha, 6 );
        };

        SECTION( "16-bit BMP with bitfield masks and padding" )
        {
            check( MakeBitmap( 16u, false, 8u ), false );
        }

        SECTION( "24-bit bottom-up BMP" )
        {
            check( MakeBitmap( 24u, false, 0u ), false );
        }

        SECTION( "32-bit padded BMP" )
        {
            check( MakeBitmap( 32u, false, 16u ), true );
        }

        SECTION( "32-bit top-down BMP" )
        {
            check( MakeBitmap( 32u, true, 0u ), true );
        }
    }

    TEST_CASE( "DDS texture layers load completed conversions consistently", "[image_data][render_smoke][dds_cache]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        ImageTools::OnStartup( false );
        SCOPE_EXIT
        {
            ImageTools::OnStartup( false );
        };

        const TemporaryDirectory temporary{ "divide-dds-layers" };
        const std::filesystem::path directory = temporary._path.fileSystemPath();
        REQUIRE( WriteBitmap( directory / "first.bmp", MakeBitmap( 32u, false, 16u ) ) );
        REQUIRE( WriteBitmap( directory / "second.bmp", MakeBitmap( 32u, false, 16u ) ) );
        REQUIRE( Texture::UseTextureDDSCache() );

        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( ImageTools::DDSCache::ConversionPool() );
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        const ResourcePath path{ directory.string() };
        const std::filesystem::path cacheDirectory = ImageTools::DDSCache::CacheDirectory( path ).fileSystemPath();
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ cacheDirectory } );
            DIVIDE_UNUSED( removeError );
        };
        const auto load = [&]( ImageTools::ImageData& data, ImageTools::ImportOptions& options, const char* name )
        {
            return data.loadFromFile( context, false, 0u, 0u, path, name, options );
        };
        ImageTools::ImportOptions options{};
        options._fastCompression = true;
        const auto cacheFile = [&]( const char* name )
        {
            U64 sourceHash = 0u;
            REQUIRE( SourceIndex::ContentHash( path / name, sourceHash ) );
            return cacheDirectory / ImageTools::DDSCacheFileName( name, options, false, true, sourceHash ).c_str();
        };

        SECTION( "Surface height cooks linear red separately from colour and reuses BC4 layers" )
        {
            options._waitForDDSConversion = true;
            options._alphaChannelTransparency = false;
            ImageTools::ImageData colour;
            REQUIRE( load( colour, options, "first.bmp" ) );
            const auto colourFile = cacheFile( "first.bmp" );
            const TextureDescriptor height = SurfaceHeightDescriptor( 2u );
            REQUIRE( height._packing == GFXImagePacking::NORMALIZED );
            options = height._textureOptions;
            options._waitForDDSConversion = true;
            options._fastCompression = true;
            ImageTools::ImageData cooked;
            REQUIRE( load( cooked, options, "first.bmp" ) );
            REQUIRE( cooked.format() == GFXImageFormat::BC4u );
            const auto heightFile = cacheFile( "first.bmp" );
            CHECK( heightFile != colourFile );
            CHECK( FileSizeOf( heightFile ) < FileSizeOf( colourFile ) );
            REQUIRE( load( cooked, options, "second.bmp" ) );
            CHECK( cooked.layerCount() == 2u );
            CHECK( ImageTools::HaveCompatibleMipChains( cooked.imageLayers() ) );
            options._waitForDDSConversion = false;
            ImageTools::ImageData warm;
            REQUIRE( load( warm, options, "first.bmp" ) );
            REQUIRE( warm.format() == GFXImageFormat::BC4u );
            REQUIRE( warm.mipCount() == 4u );
            ImageTools::ImageData source;
            REQUIRE( source.loadUncooked( false, 0u, 0u, path, "first.bmp" ) );
            for ( const I32 y : { 0, 7 } )
            {
                CHECK( warm.getColour( 0, y ).r == source.getColour( 0, y ).r );
            }
            // Compare against the same linear filter with opacity weighting disabled.
            REQUIRE( source.format() == GFXImageFormat::RGBA );
            const auto* top = source.imageLayers().front().getMip( 0u );
            vector<vector<U8>> reference;
            ImageTools::CompressionSettings filter{};
            filter._alphaIsOpacity = false;
            REQUIRE( ImageTools::GenerateLowerMips( { static_cast<const U8*>( top->data() ), top->_size },
                                                   8u,
                                                   8u,
                                                   filter,
                                                   reference ) );
            REQUIRE( reference.size() == 3u );
            const auto* last = warm.imageLayers().front().getMip( 3u );
            REQUIRE( last != nullptr );
            std::array<U8, 4> decoded{};
            REQUIRE( ImageTools::DecompressBlocks( ImageTools::BlockFormat::BC4,
                                                   { static_cast<const Byte*>( last->data() ), last->_size },
                                                   1u,
                                                   1u,
                                                   decoded ) );
            CHECK( decoded[0] == reference.back()[0] );
        }

        SECTION( "A requested synchronous conversion loads the newly created DDS" )
        {
            options._waitForDDSConversion = true;
            ImageTools::ImageData data;
            REQUIRE( load( data, options, "first.bmp" ) );
            CHECK( fileExists( ResourcePath{ cacheFile( "first.bmp" ) } ) );
            CHECK( data.format() == GFXImageFormat::BC7 );
            CHECK( data.mipCount() == 4u );
            REQUIRE( load( data, options, "second.bmp" ) );
            CHECK( data.layerCount() == 2u );
            CHECK( ImageTools::HaveCompatibleMipChains( data.imageLayers() ) );
        }

        SECTION( "A warm first layer waits for a missing second cache entry" )
        {
            options._waitForDDSConversion = true;
            ImageTools::ImageData warmup;
            REQUIRE( load( warmup, options, "first.bmp" ) );
            options._waitForDDSConversion = false;
            ImageTools::ImageData data;
            REQUIRE( load( data, options, "first.bmp" ) );
            REQUIRE( data.mipCount() == 4u );
            REQUIRE( load( data, options, "second.bmp" ) );
            CHECK( fileExists( ResourcePath{ cacheFile( "second.bmp" ) } ) );
            CHECK( data.format() == GFXImageFormat::BC7 );
            CHECK( data.layerCount() == 2u );
            CHECK( ImageTools::HaveCompatibleMipChains( data.imageLayers() ) );
        }

        SECTION( "A cold asynchronous load keeps every layer in the source format" )
        {
            ImageTools::ImageData data;
            REQUIRE( load( data, options, "first.bmp" ) );
            REQUIRE( load( data, options, "second.bmp" ) );
            CHECK( data.format() == GFXImageFormat::RGBA );
            // Images whose alpha is opacity carry their coverage-preserving chain even before the cache exists
            CHECK( data.mipCount() == 4u );
            CHECK( data.layerCount() == 2u );
            CHECK( ImageTools::HaveCompatibleMipChains( data.imageLayers() ) );
            for ( U32 i = 0u; i < 500u &&
                  !(fileExists( ResourcePath{ cacheFile( "first.bmp" ) } ) &&
                    fileExists( ResourcePath{ cacheFile( "second.bmp" ) } )); ++i )
            {
                std::this_thread::sleep_for( std::chrono::milliseconds{ 10 } );
            }
            REQUIRE( fileExists( ResourcePath{ cacheFile( "first.bmp" ) } ) );
            REQUIRE( fileExists( ResourcePath{ cacheFile( "second.bmp" ) } ) );
        }

        SECTION( "A failed later DDS conversion cannot fall back to source data" )
        {
            options._waitForDDSConversion = true;
            ImageTools::ImageData data;
            REQUIRE( load( data, options, "first.bmp" ) );
            REQUIRE( createDirectory( ResourcePath{ cacheFile( "second.bmp" ) } ) == FileError::NONE );
            CHECK_FALSE( load( data, options, "second.bmp" ) );
            CHECK( data.layerCount() == 1u );
            CHECK( data.mipCount() == 4u );
        }

        SECTION( "A cache entry written for another source size is converted again" )
        {
            options._waitForDDSConversion = true;
            ImageTools::ImageData warmup;
            REQUIRE( load( warmup, options, "first.bmp" ) );
            REQUIRE( warmup.dimensions( 0u, 0u ).width == 8u );

            constexpr U16 staleSize = 4u;
            const std::vector<U8> staleTexels( to_size( staleSize ) * staleSize * 4u, U8{ 255u } );
            ImageTools::CompressionSettings settings{};
            settings._fast = true;
            vector<vector<Byte>> mips;
            REQUIRE( ImageTools::CompressMipChain( staleTexels, staleSize, staleSize, settings, mips ) );
            REQUIRE( ImageTools::WriteDDS( ResourcePath{ cacheFile( "first.bmp" ).string() }, settings._format, false, staleSize, staleSize, mips ) );

            ImageTools::ImageData data;
            REQUIRE( load( data, options, "first.bmp" ) );
            CHECK( data.format() == GFXImageFormat::BC7 );
            CHECK( data.dimensions( 0u, 0u ).width == 8u );
            CHECK( data.dimensions( 0u, 0u ).height == 8u );
            CHECK( data.mipCount() == 4u );
        }

        SECTION( "A cache entry written in another encoding is converted again" )
        {
            constexpr U16 size = 8u;
            const std::vector<U8> staleTexels( to_size( size ) * size * 4u, U8{ 255u } );
            ImageTools::CompressionSettings settings{};
            settings._format = ImageTools::BlockFormat::BC1;
            settings._fast = true;
            vector<vector<Byte>> mips;
            REQUIRE( ImageTools::CompressMipChain( staleTexels, size, size, settings, mips ) );
            REQUIRE( createDirectory( ResourcePath{ cacheDirectory } ) == FileError::NONE );
            REQUIRE( ImageTools::WriteDDS( ResourcePath{ cacheFile( "first.bmp" ).string() }, settings._format, false, size, size, mips ) );

            options._waitForDDSConversion = true;
            ImageTools::ImageData data;
            REQUIRE( load( data, options, "first.bmp" ) );
            CHECK( data.format() == GFXImageFormat::BC7 );
            CHECK( data.mipCount() == 4u );
        }

        SECTION( "A cache entry that does not fit the other layers is kept and reported" )
        {
            options._waitForDDSConversion = true;
            ImageTools::ImageData data;
            REQUIRE( load( data, options, "first.bmp" ) );
            REQUIRE( data.format() == GFXImageFormat::BC7 );

            ImageTools::ImportOptions bc1Options = options;
            bc1Options._outputFormat = ImageTools::ImageOutputFormat::BC1;
            U64 secondHash = 0u;
            REQUIRE( SourceIndex::ContentHash( path / "second.bmp", secondHash ) );
            const std::filesystem::path bc1Cache = cacheDirectory / ImageTools::DDSCacheFileName( "second.bmp", bc1Options, false, true, secondHash ).c_str();
            for ( U8 attempt = 0u; attempt < 2u; ++attempt )
            {
                INFO( "attempt " << to_U32( attempt ) );
                CHECK_FALSE( load( data, bc1Options, "second.bmp" ) );
                CHECK( fileExists( ResourcePath{ bc1Cache } ) );
                CHECK( data.layerCount() == 1u );
            }
        }

        SECTION( "Alpha-tested textures keep their coverage per level on raw and cached loads" )
        {
            // A cutout with scattered alpha: averaging it into lower levels drops most texels below the alpha-test threshold
            auto bytes = MakeBitmap( 32u, false, 0u );
            const size_t pixelOffset = bytes.size() - 8u * 8u * 4u;
            for ( size_t i = pixelOffset; i < bytes.size(); i += 4u )
            {
                const size_t texel = (i - pixelOffset) / 4u;
                const U32 scattered = (to_U32( texel ) * 97u + 31u) & 0xFFu;
                bytes[i + 3u] = scattered >= 128u ? 255u : to_U8( scattered );
            }
            REQUIRE( WriteBitmap( directory / "cutout.bmp", bytes ) );

            options._waitForDDSConversion = true;
            ImageTools::ImageData cached;
            REQUIRE( load( cached, options, "cutout.bmp" ) );
            REQUIRE( cached.format() == GFXImageFormat::BC7 );
            REQUIRE( cached.mipCount() == 4u );

            ImageTools::ImageData raw;
            REQUIRE( raw.loadUncooked( options, false, 0u, 0u, path, "cutout.bmp" ) );
            REQUIRE( raw.format() == GFXImageFormat::RGBA );
            REQUIRE( raw.mipCount() == cached.mipCount() );

            const U8 threshold = ImageTools::AlphaTestThreshold();
            const auto coverage = []( const std::span<const U8> rgba8, const U8 cutoff )
            {
                size_t covered = 0u;
                for ( size_t i = 3u; i < rgba8.size(); i += 4u )
                {
                    covered += rgba8[i] >= cutoff ? 1u : 0u;
                }
                return to_F32( covered ) / to_F32( rgba8.size() / 4u );
            };
            const ImageTools::LayerData* rawBase = raw.imageLayers()[0].getMip( 0u );
            const F32 baseCoverage = coverage( { static_cast<const U8*>(rawBase->data()), rawBase->_size }, threshold );
            REQUIRE( baseCoverage >= 0.4f );
            for ( U8 mip = 0u; mip < raw.mipCount(); ++mip )
            {
                INFO( "mip " << to_U32( mip ) );
                const ImageTools::LayerData* rawLevel = raw.imageLayers()[0].getMip( mip );
                const ImageTools::LayerData* cachedLevel = cached.imageLayers()[0].getMip( mip );
                const U16 width = rawLevel->_dimensions.width;
                const U16 height = rawLevel->_dimensions.height;
                REQUIRE( rawLevel->_size == to_size( width ) * height * 4u );
                std::vector<U8> decoded( rawLevel->_size );
                REQUIRE( ImageTools::DecompressBlocks( ImageTools::BlockFormat::BC7, { static_cast<const Byte*>(cachedLevel->data()), cachedLevel->_size }, width, height, decoded ) );

                // Both paths filter the same level; the cached copy differs only by BC7 error
                const U8* rawTexels = static_cast<const U8*>(rawLevel->data());
                I32 largestAlphaError = 0;
                for ( size_t i = 3u; i < decoded.size(); i += 4u )
                {
                    largestAlphaError = std::max( largestAlphaError, std::abs( to_I32( rawTexels[i] ) - to_I32( decoded[i] ) ) );
                }
                CHECK( largestAlphaError <= 32 );

                // Levels smaller than 4 x 4 cannot express the source coverage closely enough to compare
                if ( width >= 4u )
                {
                    const F32 texelShare = 1.f / to_F32( to_U32( width ) * height );
                    CHECK( coverage( { rawTexels, rawLevel->_size }, threshold ) == Catch::Approx( baseCoverage ).margin( texelShare + 0.001f ) );
                }
            }
        }

        SECTION( "Images smaller than one block skip the cache and load raw every time" )
        {
            const auto writeTga = [&]( const char* name, const U16 width, const U16 height )
            {
                std::vector<U8> bytes( 18u + to_size( width ) * height * 4u, 0u );
                bytes[2] = 2u;
                bytes[12] = to_U8( width & 0xFFu );
                bytes[13] = to_U8( width >> 8u );
                bytes[14] = to_U8( height & 0xFFu );
                bytes[15] = to_U8( height >> 8u );
                bytes[16] = 32u;
                bytes[17] = 0x28u;
                for ( size_t i = 18u; i < bytes.size(); i += 4u )
                {
                    bytes[i + 0u] = 40u;
                    bytes[i + 1u] = 80u;
                    bytes[i + 2u] = 120u;
                    bytes[i + 3u] = 255u;
                }
                return writeFile( path, name, bytes.data(), bytes.size(), FileType::BINARY ) == FileError::NONE;
            };

            for ( const auto& [name, width, height] : { std::tuple{ "dot.tga", 1u, 1u }, std::tuple{ "row.tga", 16u, 1u },
                                                        std::tuple{ "column.tga", 1u, 16u }, std::tuple{ "small.tga", 2u, 2u },
                                                        std::tuple{ "block.tga", 4u, 4u } } )
            {
                INFO( name );
                ImageTools::ImportOptions imageOptions = options;
                REQUIRE( writeTga( name, to_U16( width ), to_U16( height ) ) );
                imageOptions._waitForDDSConversion = true;
                ImageTools::ImageData cold;
                REQUIRE( load( cold, imageOptions, name ) );
                const bool blockSized = width >= 4u && height >= 4u;
                CHECK( fileExists( ResourcePath{ cacheFile( name ) } ) == blockSized );
                CHECK( cold.format() == (blockSized ? GFXImageFormat::BC7 : GFXImageFormat::RGBA) );

                imageOptions._waitForDDSConversion = false;
                ImageTools::ImageData warm;
                REQUIRE( load( warm, imageOptions, name ) );
                CHECK( fileExists( ResourcePath{ cacheFile( name ) } ) == blockSized );
                CHECK( warm.format() == cold.format() );
                CHECK( warm.mipCount() == cold.mipCount() );
                CHECK( warm.dimensions( 0u, 0u ) == vec3<U16>( to_U16( width ), to_U16( height ), 1u ) );
                const UColour4 texel = warm.getColour( 0, 0, 0u, 0u );
                CHECK( texel.r == 120u );
                CHECK( texel.a == 255u );
            }
        }

        SECTION( "Raw grey-plus-alpha loads match their cached copy" )
        {
            constexpr U8 grey = 90u;
            std::vector<U8> bytes( 18u + 2u * 2u * 2u, 0u );
            bytes[2] = 3u;
            bytes[12] = 2u;
            bytes[14] = 2u;
            bytes[16] = 16u;
            bytes[17] = 0x28u;
            for ( size_t i = 18u; i < bytes.size(); i += 2u )
            {
                bytes[i + 0u] = grey;
                // Column 0 is opaque and column 1 transparent, so the checks hold for either row origin
                bytes[i + 1u] = ((i - 18u) / 2u) % 2u == 0u ? 255u : 0u;
            }
            REQUIRE( writeFile( path, "mask.tga", bytes.data(), bytes.size(), FileType::BINARY ) == FileError::NONE );

            ImageTools::ImportOptions opacityOptions = options;
            opacityOptions._alphaChannelTransparency = true;
            ImageTools::ImageData opacity;
            REQUIRE( load( opacity, opacityOptions, "mask.tga" ) );
            CHECK( opacity.format() == GFXImageFormat::RGBA );
            CHECK( opacity.mipCount() == 2u );
            const UColour4 opaque = opacity.getColour( 0, 0, 0u, 0u );
            CHECK( opaque.r == grey );
            CHECK( opaque.g == grey );
            CHECK( opaque.b == grey );
            CHECK( opaque.a == 255u );
            CHECK( opacity.getColour( 0, 1, 0u, 0u ).a == 255u );
            CHECK( opacity.getColour( 1, 0, 0u, 0u ).a == 0u );

            // Alpha that holds data loads with the same channels raw as from the cache
            std::vector<U8> dataBytes( 18u + 4u * 4u * 2u, 0u );
            std::copy_n( bytes.begin(), 18u, dataBytes.begin() );
            dataBytes[12] = 4u;
            dataBytes[14] = 4u;
            for ( size_t i = 18u; i < dataBytes.size(); i += 2u )
            {
                dataBytes[i + 0u] = 64u;
                dataBytes[i + 1u] = 192u;
            }
            REQUIRE( writeFile( path, "data.tga", dataBytes.data(), dataBytes.size(), FileType::BINARY ) == FileError::NONE );

            ImageTools::ImportOptions rawOptions = options;
            rawOptions._alphaChannelTransparency = false;
            ImageTools::ImageData raw;
            REQUIRE( raw.loadUncooked( rawOptions, false, 0u, 0u, path, "data.tga" ) );
            CHECK( raw.format() == GFXImageFormat::RGBA );

            ImageTools::ImportOptions cachedOptions = options;
            cachedOptions._alphaChannelTransparency = false;
            cachedOptions._waitForDDSConversion = true;
            ImageTools::ImageData cached;
            REQUIRE( load( cached, cachedOptions, "data.tga" ) );
            U64 dataHash = 0u;
            REQUIRE( SourceIndex::ContentHash( path / "data.tga", dataHash ) );
            REQUIRE( fileExists( ResourcePath{ cacheDirectory / ImageTools::DDSCacheFileName( "data.tga", cachedOptions, false, true, dataHash ).c_str() } ) );
            CHECK( cached.format() == GFXImageFormat::BC7 );

            const UColour4 rawTexel = raw.getColour( 1, 1, 0u, 0u );
            const UColour4 cachedTexel = cached.getColour( 1, 1, 0u, 0u );
            CHECK( rawTexel == UColour4( 64u, 64u, 64u, 192u ) );
            CHECK( std::abs( to_I32( cachedTexel.r ) - to_I32( rawTexel.r ) ) <= 2 );
            CHECK( std::abs( to_I32( cachedTexel.g ) - to_I32( rawTexel.g ) ) <= 2 );
            CHECK( std::abs( to_I32( cachedTexel.b ) - to_I32( rawTexel.b ) ) <= 2 );
            CHECK( std::abs( to_I32( cachedTexel.a ) - to_I32( rawTexel.a ) ) <= 2 );
        }

        SECTION( "Uncompressed grey-plus-alpha entries expand to RGBA whatever the alpha means" )
        {
            constexpr U16 extent = 4u;
            std::vector<U8> bytes( 18u + to_size( extent ) * extent * 2u, 0u );
            bytes[2] = 3u;
            bytes[12] = to_U8( extent );
            bytes[14] = to_U8( extent );
            bytes[16] = 16u;
            bytes[17] = 0x28u;
            for ( size_t i = 18u; i < bytes.size(); i += 2u )
            {
                bytes[i + 0u] = 90u;
                bytes[i + 1u] = 128u;
            }
            REQUIRE( writeFile( path, "uncompressed-mask.tga", bytes.data(), bytes.size(), FileType::BINARY ) == FileError::NONE );

            for ( const bool alphaIsOpacity : { true, false, true } )
            {
                INFO( alphaIsOpacity );
                ImageTools::ImportOptions maskOptions = options;
                maskOptions._outputFormat = ImageTools::ImageOutputFormat::UNCOMPRESSED;
                maskOptions._alphaChannelTransparency = alphaIsOpacity;
                ImageTools::ImageData mask;
                REQUIRE( load( mask, maskOptions, "uncompressed-mask.tga" ) );
                CHECK( mask.format() == GFXImageFormat::RGBA );
            }
        }

        SECTION( "Uncompressed cache keys differ by alpha transparency, in both load orders" )
        {
            constexpr U16 extent = 16u;
            constexpr U16 halfExtent = extent / 2u;
            std::vector<U8> bytes( 18u + to_size( extent ) * extent * 2u, 0u );
            bytes[2] = 3u;
            bytes[12] = to_U8( extent );
            bytes[14] = to_U8( extent );
            bytes[16] = 16u;
            bytes[17] = 0x28u;
            for ( size_t i = 18u; i < bytes.size(); i += 2u )
            {
                const bool evenColumn = ((i - 18u) / 2u) % 2u == 0u;
                bytes[i + 0u] = evenColumn ? 200u : 50u;
                bytes[i + 1u] = evenColumn ? 0u : 128u;
            }
            REQUIRE( writeFile( path, "grey_alpha_key.tga", bytes.data(), bytes.size(), FileType::BINARY ) == FileError::NONE );

            U64 sourceHash = 0u;
            REQUIRE( SourceIndex::ContentHash( path / "grey_alpha_key.tga", sourceHash ) );

            const bool flipRows = options._applyImageOrigin && !ImageTools::UseUpperLeftOrigin();
            const auto cacheNameFor = [&]( const bool alphaIsOpacity )
            {
                return ImageTools::UncompressedCacheFileName( "grey_alpha_key.tga",
                                                              true,
                                                              flipRows,
                                                              alphaIsOpacity,
                                                              GFXDataFormat::COUNT,
                                                              halfExtent,
                                                              halfExtent,
                                                              sourceHash );
            };

            const string opacityKey = cacheNameFor( true );
            const string dataKey = cacheNameFor( false );
            REQUIRE( opacityKey != dataKey );

            for ( const bool firstOpacity : { true, false } )
            {
                INFO( firstOpacity );
                for ( const bool alphaIsOpacity : { firstOpacity, !firstOpacity } )
                {
                    ImageTools::ImportOptions policy = options;
                    policy._outputFormat = ImageTools::ImageOutputFormat::UNCOMPRESSED;
                    policy._alphaChannelTransparency = alphaIsOpacity;
                    policy._skipMipMaps = true;
                    ImageTools::ImageData cooked;
                    REQUIRE( cooked.loadFromFile( context, true, halfExtent, halfExtent, path, "grey_alpha_key.tga", policy ) );
                    CHECK( cooked.format() == GFXImageFormat::RGBA );
                    REQUIRE( fileExists( ResourcePath{ cacheDirectory / cacheNameFor( alphaIsOpacity ).c_str() } ) );
                }
                REQUIRE( fileExists( ResourcePath{ cacheDirectory / opacityKey.c_str() } ) );
                REQUIRE( fileExists( ResourcePath{ cacheDirectory / dataKey.c_str() } ) );
            }
        }

        SECTION( "Skipped mipmaps produce a single-level DDS" )
        {
            options._waitForDDSConversion = true;
            options._skipMipMaps = true;
            ImageTools::ImageData data;
            REQUIRE( load( data, options, "first.bmp" ) );
            CHECK( data.format() == GFXImageFormat::BC7 );
            CHECK( data.mipCount() == 1u );
            CHECK( ImageTools::HaveCompatibleMipChains( data.imageLayers() ) );
        }

        SECTION( "DDS inspection pixels match source row orientation" )
        {
            SECTION( "Bottom-left origin" )
            {
                CHECK_FALSE( ImageTools::UseUpperLeftOrigin() );
            }
            SECTION( "Top-left origin" )
            {
                ImageTools::OnStartup( true );
            }
            options._waitForDDSConversion = true;
            ImageTools::ImageData cached;
            REQUIRE( load( cached, options, "first.bmp" ) );
            REQUIRE( cached.format() == GFXImageFormat::BC7 );
            ImageTools::ImageData source;
            REQUIRE( source.loadUncooked( false, 0u, 0u, path, "first.bmp" ) );
            for ( const I32 y : { 0, 7 } )
            {
                const UColour4 expected = source.getColour( 0, y );
                const UColour4 actual = cached.getColour( 0, y );
                for ( U8 channel = 0u; channel < 4u; ++channel )
                {
                    CHECK( to_I32( actual[channel] ) == Catch::Approx( to_I32( expected[channel] ) ).margin( 6 ) );
                }
            }
        }

        SECTION( "Normal-map caches preserve RGB vectors on cold and warm loads" )
        {
            auto bytes = MakeBitmap( 32u, false, 16u );
            const size_t pixelOffset = bytes.size() - 8u * 8u * 4u;
            for ( size_t i = pixelOffset; i < bytes.size(); i += 4u )
            {
                const bool flat = (i - pixelOffset) / (8u * 4u) < 4u;
                bytes[i] = flat ? 255u : 230u;
                bytes[i + 1u] = 128u;
                bytes[i + 2u] = flat ? 128u : 204u;
                bytes[i + 3u] = 255u;
            }
            REQUIRE( WriteBitmap( directory / "normal.bmp", bytes ) );
            options._waitForDDSConversion = true;
            options._isNormalMap = true;
            for ( U32 attempt = 0u; attempt < 2u; ++attempt )
            {
                ImageTools::ImageData cached;
                REQUIRE( load( cached, options, "normal.bmp" ) );
                CHECK( fileExists( ResourcePath{ cacheFile( "normal.bmp" ) } ) );
                CHECK( cached.format() == GFXImageFormat::BC7 );
                CHECK( cached.mipCount() == 4u );
                for ( const I32 y : { 0, 7 } )
                {
                    const UColour4 colour = cached.getColour( 0, y );
                    const float3 actual = Normalized( float3{ to_F32( colour.r ), to_F32( colour.g ), to_F32( colour.b ) } * (2.f / 255.f) - float3{ 1.f } );
                    const float3 expected = Normalized( y == 0 ? float3{ 1.f, 1.f, 255.f } : float3{ 153.f, 1.f, 205.f } );
                    CHECK( actual.dot( expected ) > 0.995f );
                }
            }
        }
    }

    TEST_CASE( "Texture cache entries follow the source contents and the cache switch", "[image_data][texture][dds_cache][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        ImageTools::OnStartup( true );
        SCOPE_EXIT
        {
            ImageTools::OnStartup( false );
            Attorney::TextureCacheTestAccess::UseTextureDDSCache( true );
        };

        const TemporaryDirectory temporary{ "divide-cache-identity" };
        const std::filesystem::path directory = temporary._path.fileSystemPath();

        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( ImageTools::DDSCache::ConversionPool() );
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        const ResourcePath path{ directory.string() };
        const std::filesystem::path cacheDirectory = ImageTools::DDSCache::CacheDirectory( path ).fileSystemPath();
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ cacheDirectory } );
            DIVIDE_UNUSED( removeError );
        };

        const auto findEntries = [&]( const char* extension )
        {
            vector<std::filesystem::path> found;
            vector<DirectoryEntry> entries;
            if ( listDirectory( ResourcePath{ cacheDirectory }, false, entries ) == FileError::NONE )
            {
                for ( const DirectoryEntry& entry : entries )
                {
                    if ( entry._path.fileSystemPath().extension() == extension )
                    {
                        found.push_back( cacheDirectory / entry._path.fileSystemPath() );
                    }
                }
            }
            return found;
        };
        const auto countEntries = [&]( const char* extension )
        {
            return findEntries( extension ).size();
        };
        const auto writeTime = [&]( const std::filesystem::path& file )
        {
            I64 time = 0;
            REQUIRE( pathLastWriteTimeMicroseconds( ResourcePath{ file }, time ) == FileError::NONE );
            return time;
        };
        ImageTools::ImportOptions options{};
        options._waitForDDSConversion = true;
        options._fastCompression = true;
        const auto cacheFile = [&]( const char* name, const bool sourceHasAlpha )
        {
            U64 sourceHash = 0u;
            REQUIRE( SourceIndex::ContentHash( path / name, sourceHash ) );
            return cacheDirectory / ImageTools::DDSCacheFileName( name, options, false, sourceHasAlpha, sourceHash ).c_str();
        };
        const auto load = [&]( ImageTools::ImageData& data, const char* name )
        {
            return data.loadFromFile( context, false, 0u, 0u, path, name, options );
        };

        SECTION( "A changed source produces a new cache entry and an unchanged one reuses its entry" )
        {
            REQUIRE( WriteBitmap( directory / "source.bmp", MakeBitmap( 32u, false, 16u ) ) );
            const std::filesystem::path firstEntry = cacheFile( "source.bmp", true );

            ImageTools::ImageData first;
            REQUIRE( load( first, "source.bmp" ) );
            REQUIRE( fileExists( ResourcePath{ firstEntry } ) );
            const I64 firstWriteTime = writeTime( firstEntry );
            CHECK( cacheFile( "source.bmp", true ) == firstEntry );

            ImageTools::ImageData reused;
            REQUIRE( load( reused, "source.bmp" ) );
            CHECK( writeTime( firstEntry ) == firstWriteTime );
            CHECK( countEntries( ".dds" ) == 1u );

            REQUIRE( WriteBitmap( directory / "source.bmp", MakeBitmap( 24u, false, 0u ) ) );
            const std::filesystem::path secondEntry = cacheFile( "source.bmp", false );
            CHECK( secondEntry != firstEntry );

            ImageTools::ImageData changed;
            REQUIRE( load( changed, "source.bmp" ) );
            CHECK( fileExists( ResourcePath{ secondEntry } ) );
            CHECK( changed.format() == GFXImageFormat::BC7 );
            CHECK( countEntries( ".dds" ) == 2u );
        }

        SECTION( "A warm cooked load does not fully re-read the source image" )
        {
            REQUIRE( WriteBitmap( directory / "warm.bmp", MakeBitmap( 32u, false, 16u ) ) );
            REQUIRE( setPathLastWriteTime( path / "warm.bmp", fileSystemTimeNow() - 3600 ) == FileError::NONE );

            ImageTools::ResetSourceWholeFileReadBytes();
            ImageTools::ImageData cold;
            REQUIRE( load( cold, "warm.bmp" ) );
            REQUIRE( cold.format() == GFXImageFormat::BC7 );
            U64 coldBytes = 0u;
            REQUIRE( fileSize( path / "warm.bmp", coldBytes ) == FileError::NONE );
            CHECK( ImageTools::SourceWholeFileReadBytes() == to_size( coldBytes ) );
            SourceIndex::Flush();
            SourceIndex::Reset();

            vector<U8> bytesOut;
            U64 hash = 0u;
            REQUIRE( SourceIndex::ContentHash( path / "warm.bmp", hash, &bytesOut ) );
            CHECK( hash != 0u );
            CHECK( bytesOut.empty() );

            ImageTools::ResetSourceWholeFileReadBytes();
            ImageTools::ImageData warm;
            REQUIRE( load( warm, "warm.bmp" ) );
            CHECK( warm.format() == GFXImageFormat::BC7 );
            CHECK( warm.dimensions( 0u, 0u ) == cold.dimensions( 0u, 0u ) );
            // Index hit + header probe only: loadFromFile must not call ReadWholeSourceFile
            CHECK( ImageTools::SourceWholeFileReadBytes() == 0u );
        }

        SECTION( "With the cache switched off every load cooks again, writes the entry and uses it" )
        {
            REQUIRE( WriteBitmap( directory / "source.bmp", MakeBitmap( 32u, false, 16u ) ) );
            const std::filesystem::path entry = cacheFile( "source.bmp", true );

            ImageTools::ImageData warm;
            REQUIRE( load( warm, "source.bmp" ) );
            REQUIRE( fileExists( ResourcePath{ entry } ) );
            const U64 validSize = FileSizeOf( entry );
            REQUIRE( WriteBitmap( entry, std::vector<U8>( 64u, 0xABu ) ) );

            Attorney::TextureCacheTestAccess::UseTextureDDSCache( false );
            options._waitForDDSConversion = false;
            ImageTools::ImageData cooked;
            REQUIRE( load( cooked, "source.bmp" ) );
            CHECK( cooked.format() == GFXImageFormat::BC7 );
            CHECK( cooked.mipCount() == 4u );
            CHECK( FileSizeOf( entry ) == validSize );

            Attorney::TextureCacheTestAccess::UseTextureDDSCache( true );
            ImageTools::ImageData reloaded;
            REQUIRE( load( reloaded, "source.bmp" ) );
            CHECK( reloaded.format() == GFXImageFormat::BC7 );
        }

        SECTION( "A 16-bit source cooks to an uncompressed entry that keeps its precision" )
        {
            // The terrain heightfield: 2048 x 2048, one 16-bit channel
            REQUIRE( copyFile( ResourcePath{ "Assets/Terrain/main" }, "heightfield.png", path, "height.png", false ) == FileError::NONE );
            options._skipMipMaps = true;

            ImageTools::ImageData reference;
            reference.requestedFormat( GFXDataFormat::UNSIGNED_SHORT );
            REQUIRE( reference.loadUncooked( false, 0u, 0u, path, "height.png" ) );
            REQUIRE( reference.dataType() == GFXDataFormat::UNSIGNED_SHORT );
            const U16* referenceTexels = static_cast<const U16*>( reference.data( 0u, 0u ) );
            const size_t texelCount = to_size( reference.dimensions( 0u ).width ) * reference.dimensions( 0u ).height;
            REQUIRE( std::any_of( referenceTexels, referenceTexels + texelCount, []( const U16 value ) { return value > U8_MAX; } ) );

            const auto check = [&]( const ImageTools::ImageData& image )
            {
                REQUIRE( image.layerCount() == 1u );
                CHECK( image.dataType() == GFXDataFormat::UNSIGNED_SHORT );
                CHECK( image.format() == GFXImageFormat::RED );
                REQUIRE( image.dimensions( 0u ) == reference.dimensions( 0u ) );
                CHECK( std::memcmp( image.data( 0u, 0u ), referenceTexels, texelCount * sizeof( U16 ) ) == 0 );
            };

            ImageTools::ImageData cold;
            cold.requestedFormat( GFXDataFormat::UNSIGNED_SHORT );
            REQUIRE( load( cold, "height.png" ) );
            check( cold );
            CHECK( countEntries( ".dvdtex" ) == 1u );
            CHECK( countEntries( ".dds" ) == 0u );

            ImageTools::ImageData warm;
            warm.requestedFormat( GFXDataFormat::UNSIGNED_SHORT );
            REQUIRE( load( warm, "height.png" ) );
            check( warm );

            const vector<std::filesystem::path> uncompressedEntries = findEntries( ".dvdtex" );
            REQUIRE( uncompressedEntries.size() == 1u );
            const std::filesystem::path& uncompressedEntry = uncompressedEntries.front();
            const U64 validEntrySize = FileSizeOf( uncompressedEntry );
            {
                std::ofstream corrupt{ uncompressedEntry, std::ios::binary | std::ios::trunc };
                corrupt.write( "corrupt", 7 );
                REQUIRE( corrupt.good() );
            }
            ImageTools::ImageData repaired;
            repaired.requestedFormat( GFXDataFormat::UNSIGNED_SHORT );
            REQUIRE( load( repaired, "height.png" ) );
            check( repaired );
            CHECK( FileSizeOf( uncompressedEntry ) == validEntrySize );

            Attorney::TextureCacheTestAccess::UseTextureDDSCache( false );
            ImageTools::ImageData recooked;
            recooked.requestedFormat( GFXDataFormat::UNSIGNED_SHORT );
            REQUIRE( load( recooked, "height.png" ) );
            check( recooked );
            CHECK( countEntries( ".dvdtex" ) == 1u );
        }
    }

    TEST_CASE( "Data maps keep the source texels whatever the texture cache holds", "[image_data][dds_cache][terrain][vegetation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        const bool upperLeftOrigin = GENERATE( false, true );
        INFO( "Upper left origin: " << upperLeftOrigin );
        ImageTools::OnStartup( upperLeftOrigin );
        SCOPE_EXIT
        {
            ImageTools::OnStartup( false );
        };

        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::filesystem::path directory = getTemporaryDirectory().fileSystemPath() /
                                                ( "divide-data-map-" + std::to_string( suffix ) );
        REQUIRE( createDirectory( ResourcePath{ directory } ) == FileError::NONE );
        const ResourcePath path{ directory.string() };
        const ResourcePath cacheDirectory = ImageTools::DDSCache::CacheDirectory( path );
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( path );
            DIVIDE_UNUSED( removeError );
            const FileError removeCacheError = removeDirectory( cacheDirectory );
            DIVIDE_UNUSED( removeCacheError );
        };

        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( ImageTools::DDSCache::ConversionPool() );
        REQUIRE( pool.init( 1u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };

        // A top-down 32-bit TGA. Every channel holds unrelated noise, which block compression cannot keep
        constexpr U16 extent = 16u;
        constexpr size_t headerSize = 18u;
        std::vector<U8> file( headerSize + to_size( extent ) * extent * 4u, 0u );
        file[2]  = 2u;
        file[12] = to_U8( extent );
        file[14] = to_U8( extent );
        file[16] = 32u;
        file[17] = 0x28u;
        std::vector<U8> expected( file.size() - headerSize, 0u );
        std::mt19937 generator{ 7u };
        for ( U16 y = 0u; y < extent; ++y )
        {
            const U16 row = upperLeftOrigin ? y : to_U16( extent - 1u - y );
            for ( U16 x = 0u; x < extent; ++x )
            {
                U8* bgra = &file[headerSize + (to_size( y ) * extent + x) * 4u];
                U8* rgba = &expected[(to_size( row ) * extent + x) * 4u];
                for ( U8 channel = 0u; channel < 4u; ++channel )
                {
                    rgba[channel] = to_U8( generator() & 0xFFu );
                }
                bgra[0] = rgba[2];
                bgra[1] = rgba[1];
                bgra[2] = rgba[0];
                bgra[3] = rgba[3];
            }
        }
        REQUIRE( writeFile( path, "map.tga", file.data(), file.size(), FileType::BINARY ) == FileError::NONE );

        const auto checkLoad = [&]()
        {
            ImageTools::ImageData map;
            REQUIRE( map.loadDataMap( context, path, "map.tga" ) );
            REQUIRE( map.layerCount() == 1u );
            CHECK( map.format() == GFXImageFormat::RGBA );
            CHECK( map.dataType() == GFXDataFormat::UNSIGNED_BYTE );
            REQUIRE( map.dimensions( 0u ) == vec3<U16>( extent, extent, 1u ) );
            REQUIRE( map.imageLayers().front().getMip( 0u )->_size == expected.size() );
            CHECK( std::memcmp( map.data( 0u, 0u ), expected.data(), expected.size() ) == 0 );
        };

        SECTION( "Without an entry, then from the entry that load wrote" )
        {
            U64 sourceHash = 0u;
            REQUIRE( SourceIndex::ContentHash( path / "map.tga", sourceHash ) );
            const string entryName = ImageTools::UncompressedCacheFileName( "map.tga",            //sourceName
                                                                            false,                //srgb
                                                                            !upperLeftOrigin,     //flipRows
                                                                            false,                //alphaChannelTransparency
                                                                            GFXDataFormat::COUNT, //requestedFormat
                                                                            0u,                   //refWidth
                                                                            0u,                   //refHeight
                                                                            sourceHash );         //sourceHash
            REQUIRE_FALSE( fileExists( cacheDirectory / entryName ) );
            checkLoad();
            REQUIRE( fileExists( cacheDirectory / entryName ) );
            checkLoad();
        }

        SECTION( "With the lossy entry of the same source as a texture" )
        {
            ImageTools::ImportOptions options{};
            options._alphaChannelTransparency = false;
            options._waitForDDSConversion     = true;
            ImageTools::ImageData texture;
            REQUIRE( texture.loadFromFile( context,     //context
                                           false,       //srgb
                                           0u,          //refWidth
                                           0u,          //refHeight
                                           path,        //path
                                           "map.tga",   //name
                                           options ) ); //options
            REQUIRE( texture.format() == GFXImageFormat::BC7 );
            const vector<U8>& lossyTexels = texture.imageLayers().front().decompressedData();
            REQUIRE( lossyTexels.size() == expected.size() );
            REQUIRE( std::memcmp( lossyTexels.data(), expected.data(), expected.size() ) != 0 );

            checkLoad();
            checkLoad();
        }
    }

    TEST_CASE( "Texture alpha inspection combines layers and validates cached source data", "[image_data][texture][render_smoke]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        ImageTools::OnStartup( false );
        SCOPE_EXIT
        {
            ImageTools::OnStartup( false );
        };

        const TemporaryDirectory temporary{ "divide-alpha-layers" };
        const std::filesystem::path directory = temporary._path.fileSystemPath();
        const ResourcePath path{ directory.string() };
        const std::filesystem::path cacheDirectory = ImageTools::DDSCache::CacheDirectory( path ).fileSystemPath();
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( ResourcePath{ cacheDirectory } );
            DIVIDE_UNUSED( removeError );
        };

        constexpr U16 width = 80u;
        constexpr U16 height = 2u;
        constexpr size_t pixelCount = width * height;
        using Alpha = std::array<U8, pixelCount>;
        const auto writeTga = [&]( const char* name, const Alpha& alpha, const bool addTrailingByte = false )
        {
            std::array<U8, 18> header{};
            header[2] = 2u;
            header[12] = to_U8( width & 0xFFu );
            header[13] = to_U8( width >> 8u );
            header[14] = to_U8( height & 0xFFu );
            header[15] = to_U8( height >> 8u );
            header[16] = 32u;
            header[17] = 0x28u;
            std::ofstream output{ directory / name, std::ios::binary };
            output.write( reinterpret_cast<const char*>( header.data() ), to_I64( header.size() ) );
            for ( const U8 value : alpha )
            {
                const std::array<U8, 4> pixel{{ 40u, 80u, 120u, value }};
                output.write( reinterpret_cast<const char*>( pixel.data() ), to_I64( pixel.size() ) );
            }
            if ( addTrailingByte )
            {
                output.put( '\0' );
            }
            output.close();
            return output.good();
        };

        Alpha opaque{};
        opaque.fill( 255u );
        Alpha early = opaque;
        for ( const size_t x : { 1u, 17u, 33u, 49u } )
        {
            early[x] = 0u;
        }
        Alpha late = opaque;
        late[65u] = 128u;
        Alpha invisible{};
        REQUIRE( writeTga( "early.tga", early ) );
        REQUIRE( writeTga( "late.tga", late ) );
        REQUIRE( writeTga( "invisible.tga", invisible ) );
        REQUIRE( writeTga( "opaque.tga", opaque ) );

        Application app;
        PlatformContext context{ app };
        TaskPool& pool = context.taskPool( ImageTools::DDSCache::ConversionPool() );
        REQUIRE( pool.init( 2u ) );
        SCOPE_EXIT
        {
            pool.shutdown();
        };
        // Raw loads keep every entry keyed on the source; a background cook finishing mid-test would switch later loads to the DDS
        const auto load = [&]( ImageTools::ImageData& data, const char* name )
        {
            return data.loadUncooked( false, 0u, 0u, path, name );
        };
        const auto check = [&]( const ImageTools::ImageData& data, const char* name, const U16 firstLayer,
                                TextureTransparencyInfo& info )
        {
            return CheckTextureTransparency( context, true, path, name, data, firstLayer, info );
        };
        const auto findCache = [&]( const std::string_view name )
        {
            const std::string prefix = std::string{ name } + ".alpha-4-";
            vector<DirectoryEntry> entries;
            if ( listDirectory( ResourcePath{ cacheDirectory }, false, entries ) == FileError::NONE )
            {
                for ( const DirectoryEntry& entry : entries )
                {
                    if ( entry._path.fileSystemPath().string().starts_with( prefix ) )
                    {
                        return cacheDirectory / entry._path.fileSystemPath();
                    }
                }
            }
            return std::filesystem::path{};
        };

        SECTION( "Non-opaque pixels accumulate across partitions and source layers" )
        {
            ImageTools::ImageData data;
            TextureTransparencyInfo info{};
            REQUIRE( load( data, "early.tga" ) );
            REQUIRE( data.format() == GFXImageFormat::RGBA );
            REQUIRE( check( data, "early.tga", 0u, info ) );
            CHECK( info._nonOpaquePixels == 4u );
            CHECK_FALSE( info.hasTransparency() );
            CHECK_FALSE( info.hasTranslucency() );

            const U16 firstLayer = data.layerCount();
            REQUIRE( load( data, "late.tga" ) );
            REQUIRE( data.layerCount() == 2u );
            TextureTransparencyInfo lateOnly{};
            REQUIRE( check( data, "late.tga", firstLayer, lateOnly ) );
            CHECK( lateOnly._nonOpaquePixels == 1u );
            CHECK_FALSE( lateOnly.hasTransparency() );
            REQUIRE( check( data, "late.tga", firstLayer, info ) );
            CHECK( info._nonOpaquePixels == TextureTransparencyInfo::PIXEL_THRESHOLD );
            CHECK( info._visiblePixels == 2u * pixelCount - 4u );
            CHECK( info._partialPixels == 1u );
            CHECK( info.hasTransparency() );
            // One partial texel among hundreds of visible ones is a cutout edge, not a blend
            CHECK_FALSE( info.hasTranslucency() );
            CHECK_FALSE( findCache( "early.tga" ).empty() );
            CHECK_FALSE( findCache( "late.tga" ).empty() );
        }

        SECTION( "Invisible alpha is meaningful only when another layer is visible" )
        {
            ImageTools::ImageData data;
            TextureTransparencyInfo info{};
            REQUIRE( load( data, "invisible.tga" ) );
            REQUIRE( check( data, "invisible.tga", 0u, info ) );
            CHECK_FALSE( info.hasTransparency() );
            CHECK_FALSE( info.hasTranslucency() );

            const U16 firstLayer = data.layerCount();
            REQUIRE( load( data, "opaque.tga" ) );
            REQUIRE( check( data, "opaque.tga", firstLayer, info ) );
            CHECK( info.hasTransparency() );
            CHECK_FALSE( info.hasTranslucency() );
        }

        SECTION( "Cache hits, corrupt entries and changed sources retain correct classifications" )
        {
            ImageTools::ImageData cold;
            TextureTransparencyInfo coldInfo{};
            REQUIRE( load( cold, "late.tga" ) );
            REQUIRE( check( cold, "late.tga", 0u, coldInfo ) );
            REQUIRE( coldInfo._nonOpaquePixels == 1u );
            const std::filesystem::path cache = findCache( "late.tga" );
            REQUIRE_FALSE( cache.empty() );

            ImageTools::ImageData warm;
            REQUIRE( load( warm, "late.tga" ) );
            auto* decoded = static_cast<U8*>( warm.data( 0u, 0u ) );
            REQUIRE( decoded != nullptr );
            for ( size_t pixel = 0u; pixel < pixelCount; ++pixel )
            {
                decoded[pixel * 4u + 3u] = 255u;
            }
            TextureTransparencyInfo warmInfo{};
            REQUIRE( check( warm, "late.tga", 0u, warmInfo ) );
            CHECK( warmInfo._nonOpaquePixels == 1u );
            CHECK( warmInfo._partialPixels == 1u );

            {
                std::ofstream corrupt{ cache, std::ios::binary | std::ios::trunc };
                corrupt.put( '\0' );
                REQUIRE( corrupt.good() );
            }
            ImageTools::ImageData repaired;
            TextureTransparencyInfo repairedInfo{};
            REQUIRE( load( repaired, "late.tga" ) );
            REQUIRE( check( repaired, "late.tga", 0u, repairedInfo ) );
            CHECK( repairedInfo._nonOpaquePixels == 1u );
            CHECK( repairedInfo._partialPixels == 1u );
            CHECK( FileSizeOf( cache ) == sizeof( U16 ) + sizeof( U64 ) * 3u + sizeof( U8 ) * 2u );

            const auto originalSize = FileSizeOf( directory / "late.tga" );
            REQUIRE( writeTga( "late.tga", opaque, true ) );
            REQUIRE( FileSizeOf( directory / "late.tga" ) > originalSize );
            ImageTools::ImageData changed;
            TextureTransparencyInfo changedInfo{};
            REQUIRE( load( changed, "late.tga" ) );
            REQUIRE( check( changed, "late.tga", 0u, changedInfo ) );
            CHECK( changedInfo._nonOpaquePixels == 0u );
            CHECK_FALSE( changedInfo.hasTransparency() );
            CHECK_FALSE( changedInfo.hasTranslucency() );
        }

        SECTION( "Alpha inspection can be disabled for data textures" )
        {
            ImageTools::ImageData empty;
            TextureTransparencyInfo info{};
            CHECK( CheckTextureTransparency( context, false, path, "unused", empty, 0u, info ) );
            CHECK_FALSE( info.hasTransparency() );
        }
    }

    TEST_CASE( "Texture alpha summaries preserve threshold and visibility boundaries", "[image_data][texture]" )
    {
        TextureTransparencyInfo summary{};
        for ( U8 i = 0u; i < 4u; ++i )
        {
            summary.add( 0u );
        }
        summary.add( 251u );
        CHECK( summary._nonOpaquePixels == 4u );
        CHECK_FALSE( summary.hasTransparency() );
        summary.add( TextureTransparencyInfo::NON_OPAQUE_ALPHA_MAX );
        CHECK( summary.hasTransparency() );
        CHECK( summary._partialPixels == 1u );

        TextureTransparencyInfo invisible{};
        for ( U8 i = 0u; i < 5u; ++i )
        {
            invisible.add( 1u );
        }
        CHECK_FALSE( invisible.hasTransparency() );
        TextureTransparencyInfo visible{};
        visible.add( 2u );
        invisible.merge( visible );
        CHECK( invisible._nonOpaquePixels == TextureTransparencyInfo::PIXEL_THRESHOLD );
        CHECK( invisible.hasTransparency() );
        CHECK_FALSE( invisible.hasTranslucency() );
    }

    TEST_CASE( "Texture alpha summaries tell a cutout from a blend by the share of partial alpha", "[image_data][texture]" )
    {
        const auto summarise = []( const U32 opaque, const U32 partial, const U8 partialAlpha )
        {
            TextureTransparencyInfo info{};
            for ( U8 i = 0u; i < TextureTransparencyInfo::PIXEL_THRESHOLD; ++i )
            {
                info.add( 0u );
            }
            for ( U32 i = 0u; i < opaque; ++i )
            {
                info.add( 255u );
            }
            for ( U32 i = 0u; i < partial; ++i )
            {
                info.add( partialAlpha );
            }
            return info;
        };

        SECTION( "The partial band is inclusive at both ends" )
        {
            TextureTransparencyInfo info{};
            info.add( TextureTransparencyInfo::PARTIAL_ALPHA_MIN - 1u );
            info.add( TextureTransparencyInfo::PARTIAL_ALPHA_MIN );
            info.add( TextureTransparencyInfo::PARTIAL_ALPHA_MAX );
            info.add( TextureTransparencyInfo::PARTIAL_ALPHA_MAX + 1u );
            CHECK( info._visiblePixels == 4u );
            CHECK( info._partialPixels == 2u );
        }

        SECTION( "An antialiased rim up to the cutout share stays a cutout" )
        {
            const TextureTransparencyInfo rim = summarise( 90u, 10u, 128u );
            CHECK( rim.hasTransparency() );
            CHECK_FALSE( rim.hasTranslucency() );
        }

        SECTION( "More partial alpha than the cutout share blends" )
        {
            const TextureTransparencyInfo glass = summarise( 89u, 11u, 128u );
            CHECK( glass.hasTransparency() );
            CHECK( glass.hasTranslucency() );
        }

        SECTION( "Alpha that is only cut away or opaque is a cutout" )
        {
            const TextureTransparencyInfo binary = summarise( 100u, 0u, 0u );
            CHECK( binary.hasTransparency() );
            CHECK_FALSE( binary.hasTranslucency() );
        }

        SECTION( "A uniform near-opaque alpha blends" )
        {
            const TextureTransparencyInfo tinted = summarise( 0u, 100u, 240u );
            CHECK( tinted.hasTransparency() );
            CHECK( tinted.hasTranslucency() );
        }

        SECTION( "Opaque textures are neither" )
        {
            TextureTransparencyInfo opaque{};
            opaque.add( 255u );
            CHECK_FALSE( opaque.hasTransparency() );
            CHECK_FALSE( opaque.hasTranslucency() );
        }

        SECTION( "Counts add up across partitions" )
        {
            TextureTransparencyInfo merged = summarise( 45u, 5u, 128u );
            merged.merge( summarise( 44u, 6u, 128u ) );
            CHECK( merged._visiblePixels == 100u );
            CHECK( merged._partialPixels == 11u );
            CHECK( merged.hasTranslucency() );
        }
    }

    TEST_CASE( "Image averages are the mean of the stored RGB values", "[image_data][materials]" )
    {
        const TemporaryDirectory temporary{ "divide-image-average" };
        const ResourcePath& directory = temporary._path;

        constexpr std::array<Byte, 16u> texels{ {
            Byte{ 0u },   Byte{ 51u },  Byte{ 255u }, Byte{ 255u },
            Byte{ 255u }, Byte{ 51u },  Byte{ 255u }, Byte{ 255u },
            Byte{ 0u },   Byte{ 153u }, Byte{ 255u }, Byte{ 255u },
            Byte{ 255u }, Byte{ 153u }, Byte{ 0u },   Byte{ 255u } } };
        REQUIRE( ImageTools::SaveImage( directory / "known_mean.png", 2u, 2u, 4u, 4u, false, texels.data(), ImageTools::SaveImageFormat::PNG ) );

        FColour3 average{ -1.f };
        REQUIRE( ImageTools::AverageColour( directory, "known_mean.png", average ) );
        CHECK( average.r == Catch::Approx( 0.5f ) );
        CHECK( average.g == Catch::Approx( 0.4f ) );
        CHECK( average.b == Catch::Approx( 0.75f ) );

        CHECK_FALSE( ImageTools::AverageColour( directory, "missing_texture.png", average ) );
    }

    TEST_CASE( "Encoded PNG files decode to the source pixels, top row first", "[image_data][render_smoke][frame_capture]" )
    {
        struct Case
        {
            U16  _width;
            U16  _height;
            U8   _components;
            bool _isBGR;
        };
        const Case test = GENERATE( Case{ 1u, 1u, 3u, false },
                                    Case{ 1u, 7u, 4u, true },
                                    Case{ 61u, 1u, 4u, false },
                                    Case{ 64u, 64u, 4u, true },
                                    Case{ 157u, 43u, 3u, true },
                                    Case{ 257u, 129u, 4u, false } );
        const U32 pattern = GENERATE( 0u, 1u, 2u ); // flat, gradient, noise
        CAPTURE( test._width, test._height, test._components, test._isBGR, pattern );

        std::mt19937 random( 1234u );
        const size_t rowSize = to_size( test._width ) * test._components;
        vector<Byte> pixels( rowSize * test._height );
        for ( size_t i = 0u; i < pixels.size(); ++i )
        {
            pixels[i] = pattern == 0u ? Byte{ 77u } : pattern == 1u ? static_cast<Byte>( ( i / test._components + i / rowSize ) & 0xFFu ) : static_cast<Byte>( random() & 0xFFu );
        }

        vector<Byte> png{};
        REQUIRE( ImageTools::EncodePNG( test._width,      //width
                                        test._height,     //height
                                        test._components, //numberOfComponents
                                        test._components, //bytesPerPixel
                                        test._isBGR,      //sourceIsBGR
                                        pixels.data(),    //imageData
                                        png ) );          //pngOut

        stbi_set_flip_vertically_on_load_thread( 0 );
        I32 width = 0, height = 0, components = 0;
        U8* decoded = stbi_load_from_memory( reinterpret_cast<const U8*>( png.data() ), to_I32( png.size() ), &width, &height, &components, 0 );
        REQUIRE( decoded != nullptr );
        SCOPE_EXIT
        {
            stbi_image_free( decoded );
        };
        REQUIRE( width == test._width );
        REQUIRE( height == test._height );
        REQUIRE( components == 3 );

        size_t mismatches = 0u;
        for ( size_t y = 0u; y < test._height; ++y )
        {
            const Byte* source = pixels.data() + rowSize * ( test._height - 1u - y );
            const U8*   target = decoded + y * test._width * 3u;
            for ( size_t x = 0u; x < test._width; ++x, source += test._components, target += 3 )
            {
                mismatches += std::to_integer<U8>( source[test._isBGR ? 2 : 0] ) != target[0] ||
                              std::to_integer<U8>( source[1] ) != target[1] ||
                              std::to_integer<U8>( source[test._isBGR ? 0 : 2] ) != target[2] ? 1u : 0u;
            }
        }
        CHECK( mismatches == 0u );
    }

    TEST_CASE( "A PNG saved without a folder goes to the working directory", "[image_data]" )
    {
        const ResourcePath file{ "divide-png-bare-" + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) + ".png" };
        REQUIRE_FALSE( fileExists( file ) );
        const std::array<Byte, 3> pixel{ { Byte{ 1u }, Byte{ 2u }, Byte{ 3u } } };
        REQUIRE( ImageTools::SaveImage( file,                               //filename
                                        1u,                                 //width
                                        1u,                                 //height
                                        3u,                                 //numberOfComponents
                                        3u,                                 //bytesPerPixel
                                        false,                              //sourceIsBGR
                                        pixel.data(),                       //imageData
                                        ImageTools::SaveImageFormat::PNG ) ); //format
        CHECK( fileExists( file ) );
        CHECK( deleteFile( file ) == FileError::NONE );
    }

    TEST_CASE( "Image layers require compatible, complete mip chains", "[image_data][render_smoke]" )
    {
        vector<ImageTools::ImageLayer> layers( 2u );
        const auto addMip = []( ImageTools::ImageLayer& layer, const size_t size, const U16 width,
                                const U16 height, const U16 depth )
        {
            REQUIRE( layer.allocateMip<Byte>( size, width, height, depth, 0u ) != nullptr );
        };

        SECTION( "Matching 3D mip chains are accepted" )
        {
            for ( auto& layer : layers )
            {
                addMip( layer, 64u, 8u, 4u, 2u );
                addMip( layer, 8u, 4u, 2u, 1u );
                addMip( layer, 2u, 2u, 1u, 1u );
                addMip( layer, 1u, 1u, 1u, 1u );
            }
            CHECK( ImageTools::HaveCompatibleMipChains( layers ) );
        }

        SECTION( "Missing layers or mip levels are rejected" )
        {
            CHECK_FALSE( ImageTools::HaveCompatibleMipChains( {} ) );
            CHECK_FALSE( ImageTools::HaveCompatibleMipChains( layers ) );
            addMip( layers[0], 16u, 4u, 4u, 1u );
            addMip( layers[0], 4u, 2u, 2u, 1u );
            addMip( layers[1], 16u, 4u, 4u, 1u );
            CHECK_FALSE( ImageTools::HaveCompatibleMipChains( layers ) );
        }

        SECTION( "Different payload sizes are rejected" )
        {
            addMip( layers[0], 16u, 4u, 4u, 1u );
            addMip( layers[1], 8u, 4u, 4u, 1u );
            CHECK_FALSE( ImageTools::HaveCompatibleMipChains( layers ) );
        }

        SECTION( "Different layer dimensions are rejected" )
        {
            addMip( layers[0], 16u, 4u, 4u, 1u );
            addMip( layers[1], 16u, 8u, 2u, 1u );
            CHECK_FALSE( ImageTools::HaveCompatibleMipChains( layers ) );
        }

        SECTION( "A mip must halve the previous dimensions" )
        {
            for ( auto& layer : layers )
            {
                addMip( layer, 16u, 4u, 4u, 1u );
                addMip( layer, 8u, 4u, 2u, 1u );
            }
            CHECK_FALSE( ImageTools::HaveCompatibleMipChains( layers ) );
        }

        SECTION( "Zero extents and extra levels after 1x1x1 are rejected" )
        {
            addMip( layers[0], 1u, 0u, 1u, 1u );
            addMip( layers[1], 1u, 0u, 1u, 1u );
            CHECK_FALSE( ImageTools::HaveCompatibleMipChains( layers ) );
            vector<ImageTools::ImageLayer> tooMany( 1u );
            addMip( tooMany[0], 1u, 1u, 1u, 1u );
            addMip( tooMany[0], 1u, 1u, 1u, 1u );
            CHECK_FALSE( ImageTools::HaveCompatibleMipChains( tooMany ) );
        }
    }

    TEST_CASE( "Image data from memory splits per-layer buffers and shares single-layer ones", "[image_data]" )
    {
        constexpr U8 bytesPerPixel = 4u;
        constexpr size_t layerBytes = 2u * 2u * bytesPerPixel;

        SECTION( "One full image per layer gives each layer its own texels" )
        {
            std::array<Byte, layerBytes * 3u> texels{};
            for ( size_t i = 0u; i < texels.size(); ++i )
            {
                texels[i] = to_byte( i / layerBytes + 1u );
            }

            ImageTools::ImageData image{};
            REQUIRE( image.loadFromMemory( texels, vec3<U16>( 2u, 2u, 1u ), 3u, bytesPerPixel ) );
            REQUIRE( image.layerCount() == 3u );
            for ( U16 layer = 0u; layer < 3u; ++layer )
            {
                INFO( "layer " << layer );
                const ImageTools::LayerData* mip = image.imageLayers()[layer].getMip( 0u );
                REQUIRE( mip != nullptr );
                CHECK( mip->_size == layerBytes );
                const Byte* data = static_cast<const Byte*>( mip->data() );
                CHECK( std::all_of( data, data + layerBytes, [layer]( const Byte value ) { return value == to_byte( layer + 1u ); } ) );
            }
        }

        SECTION( "A single image is copied into every layer" )
        {
            std::array<Byte, bytesPerPixel> texel{{ Byte{ 9 }, Byte{ 8 }, Byte{ 7 }, Byte{ 6 } }};
            ImageTools::ImageData image{};
            REQUIRE( image.loadFromMemory( texel, vec3<U16>( 1u ), 6u, bytesPerPixel ) );
            REQUIRE( image.layerCount() == 6u );
            for ( const ImageTools::ImageLayer& layer : image.imageLayers() )
            {
                const Byte* data = static_cast<const Byte*>( layer.getMip( 0u )->data() );
                CHECK( std::equal( texel.begin(), texel.end(), data ) );
            }
        }
    }

    TEST_CASE( "Compressed layers carry a full mip chain and decode back to their texels", "[image_data][texture_compression]" )
    {
        constexpr U16 size = 64u;
        std::vector<U8> texels( to_size( size ) * size * 4u );
        for ( size_t i = 0u; i < texels.size(); i += 4u )
        {
            const bool left = (i / 4u) % size < size / 2u;
            texels[i + 0u] = left ? 200u : 20u;
            texels[i + 1u] = left ? 40u : 180u;
            texels[i + 2u] = 90u;
            texels[i + 3u] = left ? 255u : 64u;
        }

        for ( U8 f = 0u; f < to_base( ImageTools::BlockFormat::COUNT ); ++f )
        {
            const ImageTools::BlockFormat format = static_cast<ImageTools::BlockFormat>( f );
            for ( const bool srgb : { false, true } )
            {
                INFO( ImageTools::Names::blockFormat[f] << " srgb " << srgb );
                ImageTools::CompressionSettings settings{};
                settings._format = format;
                settings._srgb = srgb;
                settings._alphaIsOpacity = true;

                ImageTools::ImageData image{};
                REQUIRE( image.appendCompressedLayer( texels, size, size, settings ) );
                REQUIRE( image.appendCompressedLayer( texels, size, size, settings ) );
                CHECK( image.format() == ImageTools::ToImageFormat( format ) );
                CHECK( image.layerCount() == 2u );
                REQUIRE( image.mipCount() == 7u );
                CHECK( ImageTools::HaveCompatibleMipChains( image.imageLayers() ) );
                for ( U8 mip = 0u; mip < image.mipCount(); ++mip )
                {
                    const size_t blocks = std::max<size_t>( 1u, (std::max<U16>( 1u, size >> mip ) + 3u) / 4u );
                    CHECK( image.imageLayers()[0].getMip( mip )->_size == blocks * blocks * ImageTools::BlockBytes( format ) );
                }

                const ImageTools::LayerData* top = image.imageLayers()[1].getMip( 0u );
                std::vector<U8> decoded( texels.size() );
                REQUIRE( ImageTools::DecompressBlocks( format, { static_cast<const Byte*>(top->data()), top->_size }, size, size, decoded ) );
                const size_t left = (to_size( size ) * 10u + 5u) * 4u;
                const size_t right = (to_size( size ) * 10u + size - 5u) * 4u;
                CHECK( to_I32( decoded[left] ) == Catch::Approx( 200 ).margin( 8 ) );
                CHECK( to_I32( decoded[right] ) == Catch::Approx( 20 ).margin( 8 ) );
                REQUIRE( image.imageLayers()[1].decompressedData().size() == texels.size() );
                CHECK( to_I32( image.getColour( 5, 10, 1u ).r ) == Catch::Approx( 200 ).margin( 8 ) );
                CHECK( to_I32( image.getColour( size - 5, 10, 1u ).r ) == Catch::Approx( 20 ).margin( 8 ) );
                if ( format == ImageTools::BlockFormat::BC3 || format == ImageTools::BlockFormat::BC7 )
                {
                    CHECK( to_I32( decoded[left + 3u] ) == Catch::Approx( 255 ).margin( 8 ) );
                    CHECK( to_I32( decoded[right + 3u] ) == Catch::Approx( 64 ).margin( 8 ) );
                }
            }
        }

        ImageTools::CompressionSettings settings{};
        ImageTools::ImageData image{};
        CHECK_FALSE( image.appendCompressedLayer( std::span<const U8>{ texels.data(), 16u }, size, size, settings ) );
        REQUIRE( image.appendCompressedLayer( texels, size, size, settings ) );
        CHECK_FALSE( image.appendCompressedLayer( texels, size / 2u, size / 2u, settings ) );
        settings._format = ImageTools::BlockFormat::BC1;
        CHECK_FALSE( image.appendCompressedLayer( texels, size, size, settings ) );
        settings = {};
        settings._generateMips = false;
        CHECK_FALSE( image.appendCompressedLayer( texels, size, size, settings ) );
        CHECK( image.layerCount() == 1u );
        CHECK( ImageTools::HaveCompatibleMipChains( image.imageLayers() ) );
    }

    TEST_CASE( "Compressed mip chains renormalise normal maps and keep alpha-test coverage", "[image_data][texture_compression]" )
    {
        constexpr U16 size = 32u;
        std::vector<U8> texels( to_size( size ) * size * 4u );
        for ( size_t i = 0u; i < texels.size(); i += 4u )
        {
            const size_t x = (i / 4u) % size;
            const size_t y = (i / 4u) / size;
            // Alternating tilted normals average to a short vector in the lower levels
            texels[i + 0u] = (x + y) % 2u == 0u ? 230u : 26u;
            texels[i + 1u] = 128u;
            texels[i + 2u] = 200u;
            // A sparse alpha-tested pattern: a quarter of the texels are opaque
            texels[i + 3u] = x % 2u == 0u && y % 2u == 0u ? 255u : 0u;
        }

        ImageTools::CompressionSettings settings{};
        settings._format = ImageTools::BlockFormat::BC7;
        settings._normalMap = true;
        vector<vector<Byte>> mips;
        REQUIRE( ImageTools::CompressMipChain( texels, size, size, settings, mips ) );
        std::vector<U8> decoded( 8u * 8u * 4u );
        REQUIRE( ImageTools::DecompressBlocks( settings._format, mips[2], 8u, 8u, decoded ) );
        const float3 normal = float3( decoded[0] / 127.5f - 1.f, decoded[1] / 127.5f - 1.f, decoded[2] / 127.5f - 1.f );
        CHECK( normal.length() == Catch::Approx( 1.f ).margin( 0.05f ) );

        settings = {};
        settings._preserveAlphaCoverage = true;
        REQUIRE( ImageTools::CompressMipChain( texels, size, size, settings, mips ) );
        REQUIRE( ImageTools::DecompressBlocks( settings._format, mips[2], 8u, 8u, decoded ) );
        // The alpha test keeps alpha / 255 >= ALPHA_DISCARD_THRESHOLD
        const U8 threshold = ImageTools::AlphaTestThreshold();
        CHECK( to_F32( threshold ) / 255.f >= Config::ALPHA_DISCARD_THRESHOLD );
        CHECK( to_F32( threshold - 1u ) / 255.f < Config::ALPHA_DISCARD_THRESHOLD );
        size_t covered = 0u;
        for ( size_t i = 3u; i < decoded.size(); i += 4u )
        {
            covered += decoded[i] >= threshold ? 1u : 0u;
        }
        CHECK( to_F32( covered ) / 64.f == Catch::Approx( 0.25f ).margin( 0.1f ) );

        // Uniform half-transparent alpha has no coverage at the cutoff on any level, so its opacity must not change
        for ( size_t i = 3u; i < texels.size(); i += 4u )
        {
            texels[i] = 128u;
        }
        settings = {};
        settings._alphaIsOpacity = true;
        settings._preserveAlphaCoverage = true;
        REQUIRE( ImageTools::CompressMipChain( texels, size, size, settings, mips ) );
        for ( const U8 mip : { U8{ 1u }, U8{ 2u } } )
        {
            const U16 levelSize = size >> mip;
            std::vector<U8> level( to_size( levelSize ) * levelSize * 4u );
            REQUIRE( ImageTools::DecompressBlocks( settings._format, mips[mip], levelSize, levelSize, level ) );
            CHECK( to_I32( level[3] ) == Catch::Approx( 128 ).margin( 4 ) );
        }
    }

    TEST_CASE( "Mip coverage is kept at the material's alpha cutoff", "[image_data][texture_compression]" )
    {
        CHECK( ImageTools::AlphaTestThreshold( 0.5f ) == 128u );
        CHECK( ImageTools::AlphaTestThreshold( 0.f ) == 0u );
        CHECK( ImageTools::AlphaTestThreshold( 1.f ) == 255u );
        CHECK( ImageTools::AlphaTestThreshold() == ImageTools::AlphaTestThreshold( Config::ALPHA_DISCARD_THRESHOLD ) );

        // Every texel at 0.6: fully kept by a 0.5 cutoff, fully cut by the default one
        constexpr U16 size = 32u;
        std::vector<U8> texels( to_size( size ) * size * 4u, 255u );
        for ( size_t i = 3u; i < texels.size(); i += 4u )
        {
            texels[i] = 153u;
        }

        ImageTools::CompressionSettings settings{};
        settings._alphaIsOpacity = true;
        settings._preserveAlphaCoverage = true;
        settings._alphaCutoff = 0.5f;
        vector<vector<Byte>> mips;
        REQUIRE( ImageTools::CompressMipChain( texels, size, size, settings, mips ) );
        const U8 threshold = ImageTools::AlphaTestThreshold( settings._alphaCutoff );
        for ( const U8 mip : { U8{ 1u }, U8{ 2u }, U8{ 3u } } )
        {
            CAPTURE( mip );
            const U16 levelSize = size >> mip;
            std::vector<U8> level( to_size( levelSize ) * levelSize * 4u );
            REQUIRE( ImageTools::DecompressBlocks( settings._format, mips[mip], levelSize, levelSize, level ) );
            size_t covered = 0u;
            for ( size_t i = 3u; i < level.size(); i += 4u )
            {
                covered += level[i] >= threshold ? 1u : 0u;
            }
            CHECK( covered == level.size() / 4u );
        }
    }

    TEST_CASE( "A texture cached for a non-default alpha cutoff gets its own cache file", "[image_data][texture_compression]" )
    {
        ImageTools::ImportOptions options{};
        options._alphaChannelTransparency = true;
        const ImageTools::ImportOptions defaultOptions = options;
        const string defaultName = ImageTools::DDSCacheFileName( "leaf.png", options, false, true, 1u );

        options._alphaCutoff = 0.5f;
        const string cutoffName = ImageTools::DDSCacheFileName( "leaf.png", options, false, true, 1u );
        CHECK( cutoffName != defaultName );
        CHECK( ImageTools::DDSCacheFileName( "leaf.png", options, false, false, 1u ) ==
               ImageTools::DDSCacheFileName( "leaf.png", defaultOptions, false, false, 1u ) );

        options._alphaChannelTransparency = false;
        ImageTools::ImportOptions opaque{};
        opaque._alphaChannelTransparency = false;
        CHECK( ImageTools::DDSCacheFileName( "leaf.png", options, false, true, 1u ) ==
               ImageTools::DDSCacheFileName( "leaf.png", opaque, false, true, 1u ) );
    }

    TEST_CASE( "DDS writes reject chains longer than the full mip chain", "[image_data][texture_compression]" )
    {
        const TemporaryDirectory temporary{ "divide-dds-write" };
        const std::filesystem::path directory = temporary._path.fileSystemPath();
        const ResourcePath path{ directory.string() };

        const vector<vector<Byte>> overlong( 33u, vector<Byte>( 8u, Byte{ 0u } ) );
        CHECK_FALSE( ImageTools::WriteDDS( path / "overlong.dds", ImageTools::BlockFormat::BC1, false, 1u, 1u, overlong ) );
        const vector<vector<Byte>> twoLevels( 2u, vector<Byte>( 8u, Byte{ 0u } ) );
        CHECK_FALSE( ImageTools::WriteDDS( path / "two_levels.dds", ImageTools::BlockFormat::BC1, false, 1u, 1u, twoLevels ) );
        CHECK_FALSE( ImageTools::WriteDDS( path / "empty.dds", ImageTools::BlockFormat::BC1, false, 0u, 4u, twoLevels ) );
        const vector<vector<Byte>> single( 1u, vector<Byte>( 8u, Byte{ 0u } ) );
        CHECK( ImageTools::WriteDDS( path / "single.dds", ImageTools::BlockFormat::BC1, false, 1u, 1u, single ) );
        const vector<vector<Byte>> partialChain{ vector<Byte>( 32u, Byte{ 0u } ), vector<Byte>( 8u, Byte{ 0u } ) };
        CHECK( ImageTools::WriteDDS( path / "partial.dds", ImageTools::BlockFormat::BC1, false, 8u, 8u, partialChain ) );
    }

    namespace
    {
        std::atomic_uint g_stopPolls{ 0u };
        std::atomic_uint g_stopAfterPolls{ 0u };

        [[nodiscard]] bool StopAfterPolls() noexcept
        {
            return ++g_stopPolls > g_stopAfterPolls.load();
        }
    }

    TEST_CASE( "Compression stops when asked and encodes levels larger than one batch", "[image_data][texture_compression]" )
    {
        // Two batches on the first level, so the stop callback is polled inside a level as well as between levels
        constexpr U16 width = 512u;
        constexpr U16 height = 256u;
        STATIC_REQUIRE( (width / 4u) * (height / 4u) == 2u * Config::TextureCache::ENCODE_BATCH_BLOCKS );
        std::vector<U8> texels( to_size( width ) * height * 4u );
        for ( size_t i = 0u; i < texels.size(); i += 4u )
        {
            const bool top = (i / 4u) / width < height / 2u;
            texels[i + 0u] = top ? 220u : 30u;
            texels[i + 1u] = 100u;
            texels[i + 2u] = top ? 40u : 200u;
            texels[i + 3u] = 255u;
        }

        ImageTools::CompressionSettings settings{};
        settings._format = ImageTools::BlockFormat::BC1;
        settings._stop = &StopAfterPolls;
        vector<vector<Byte>> mips;

        g_stopPolls = 0u;
        g_stopAfterPolls = U32_MAX;
        REQUIRE( ImageTools::CompressMipChain( texels, width, height, settings, mips ) );
        REQUIRE( mips.size() == ImageTools::FullMipCount( width, height ) );
        // Every level is polled once, plus once per batch
        CHECK( g_stopPolls.load() == 2u * mips.size() + 1u );
        std::vector<U8> decoded( texels.size() );
        REQUIRE( ImageTools::DecompressBlocks( settings._format, mips[0], width, height, decoded ) );
        for ( const size_t row : { size_t{ 10u }, size_t{ height - 10u } } )
        {
            const size_t texel = (row * width + width / 2u) * 4u;
            CHECK( to_I32( decoded[texel] ) == Catch::Approx( to_I32( texels[texel] ) ).margin( 8 ) );
            CHECK( to_I32( decoded[texel + 2u] ) == Catch::Approx( to_I32( texels[texel + 2u] ) ).margin( 8 ) );
        }

        for ( const U32 pollsBeforeStop : { 0u, 1u, 2u, 3u } )
        {
            INFO( "polls before stop " << pollsBeforeStop );
            g_stopPolls = 0u;
            g_stopAfterPolls = pollsBeforeStop;
            CHECK_FALSE( ImageTools::CompressMipChain( texels, width, height, settings, mips ) );
            CHECK( mips.empty() );
        }
    }

    TEST_CASE( "Authored DDS files keep their blocks and flip to the upload origin", "[image_data][texture_compression][dds_authored]" )
    {
        platformInitRunListener::PlatformInit();
        platformInitRunListener::LocalizationScope localization;
        ImageTools::OnStartup( false );
        SCOPE_EXIT
        {
            ImageTools::OnStartup( false );
        };

        const TemporaryDirectory temporary{ "divide-dds-authored" };
        const std::filesystem::path directory = temporary._path.fileSystemPath();

        Application app;
        PlatformContext context{ app };
        const ResourcePath path{ directory.string() };

        // File row 0 is the top of a DDS image: a bright band over a dark field
        const auto makeTexels = []( const U16 width, const U16 height )
        {
            std::vector<U8> texels( to_size( width ) * height * 4u );
            for ( size_t i = 0u; i < texels.size(); i += 4u )
            {
                const bool top = (i / 4u) / width < 4u;
                texels[i + 0u] = top ? 240u : 16u;
                texels[i + 1u] = top ? 200u : 40u;
                texels[i + 2u] = 90u;
                texels[i + 3u] = 255u;
            }
            return texels;
        };
        const auto red = []( const std::span<const U8> rgba8, const U16 width, const U16 row )
        {
            return to_I32( rgba8[to_size( row ) * width * 4u] );
        };

        constexpr U16 size = 16u;
        const std::vector<U8> texels = makeTexels( size, size );
        for ( U8 f = 0u; f < to_base( ImageTools::BlockFormat::COUNT ); ++f )
        {
            const ImageTools::BlockFormat format = static_cast<ImageTools::BlockFormat>( f );
            ImageTools::CompressionSettings settings{};
            settings._format = format;
            settings._fast = true;
            vector<vector<Byte>> mips;
            REQUIRE( ImageTools::CompressMipChain( texels, size, size, settings, mips ) );
            const string name = Util::StringFormat( "authored_{}.dds", ImageTools::Names::blockFormat[f] );
            REQUIRE( ImageTools::WriteDDS( path / name, format, false, size, size, mips ) );

            for ( const bool upperLeft : { false, true } )
            {
                INFO( ImageTools::Names::blockFormat[f] << " upper-left origin " << upperLeft );
                ImageTools::OnStartup( upperLeft );
                ImageTools::ImportOptions options{};
                ImageTools::ImageData data;
                REQUIRE( data.loadFromFile( context, false, 0u, 0u, path, name, options ) );
                CHECK( data.format() == (format == ImageTools::BlockFormat::BC1 ? GFXImageFormat::DXT1_RGBA : ImageTools::ToImageFormat( format )) );
                REQUIRE( data.mipCount() == mips.size() );

                const ImageTools::ImageLayer& layer = data.imageLayers()[0];
                const ImageTools::LayerData* top = layer.getMip( 0u );
                REQUIRE( top->_size == mips[0].size() );
                if ( upperLeft )
                {
                    CHECK( std::memcmp( top->data(), mips[0].data(), mips[0].size() ) == 0 );
                }

                const std::span<const U8> inspection = layer.decompressedData();
                REQUIRE( inspection.size() == texels.size() );
                const U16 brightRow = upperLeft ? 0u : size - 1u;
                const U16 darkRow = upperLeft ? size - 1u : 0u;
                CHECK( red( inspection, size, brightRow ) == Catch::Approx( 240 ).margin( 12 ) );
                CHECK( red( inspection, size, darkRow ) == Catch::Approx( 16 ).margin( 12 ) );

                // The uploaded blocks must decode to the same orientation as the inspection copy
                std::vector<U8> uploaded( texels.size() );
                REQUIRE( ImageTools::DecompressBlocks( format, { static_cast<const Byte*>(top->data()), top->_size }, size, size, uploaded ) );
                CHECK( red( uploaded, size, brightRow ) == Catch::Approx( 240 ).margin( 12 ) );
                CHECK( red( uploaded, size, darkRow ) == Catch::Approx( 16 ).margin( 12 ) );
            }
        }
        ImageTools::OnStartup( false );

        SECTION( "Levels that are not whole blocks tall decode to RGBA8 when flipped" )
        {
            constexpr U16 width = 8u;
            constexpr U16 height = 6u;
            ImageTools::CompressionSettings settings{};
            settings._format = ImageTools::BlockFormat::BC3;
            vector<vector<Byte>> mips;
            REQUIRE( ImageTools::CompressMipChain( makeTexels( width, height ), width, height, settings, mips ) );
            REQUIRE( ImageTools::WriteDDS( path / "authored_partial.dds", settings._format, false, width, height, mips ) );

            ImageTools::ImportOptions options{};
            ImageTools::ImageData data;
            REQUIRE( data.loadFromFile( context, false, 0u, 0u, path, "authored_partial.dds", options ) );
            CHECK( data.format() == GFXImageFormat::RGBA );
            REQUIRE( data.mipCount() == mips.size() );
            const ImageTools::LayerData* top = data.imageLayers()[0].getMip( 0u );
            const std::span<const U8> texelsOut{ static_cast<const U8*>(top->data()), top->_size };
            CHECK( red( texelsOut, width, height - 1u ) == Catch::Approx( 240 ).margin( 12 ) );
            CHECK( red( texelsOut, width, 0u ) == Catch::Approx( 16 ).margin( 12 ) );
        }

        SECTION( "BC1 blocks with punch-through texels keep their alpha" )
        {
            // First endpoint not above the second and every texel on index 3: a fully transparent block
            vector<vector<Byte>> mips( 1u );
            mips[0].resize( 8u );
            const std::array<U8, 8u> block{ 0x00u, 0x00u, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };
            std::memcpy( mips[0].data(), block.data(), block.size() );
            REQUIRE( ImageTools::WriteDDS( path / "authored_cutout.dds", ImageTools::BlockFormat::BC1, false, 4u, 4u, mips ) );

            ImageTools::ImportOptions options{};
            ImageTools::ImageData data;
            REQUIRE( data.loadFromFile( context, false, 0u, 0u, path, "authored_cutout.dds", options ) );
            CHECK( data.format() == GFXImageFormat::DXT1_RGBA );
            CHECK_FALSE( data.hasDummyAlphaChannel() );
            CHECK( data.imageLayers()[0].decompressedData()[3] == 0u );
        }

        SECTION( "Opaque and punch-through BC1 files share one array format" )
        {
            // Every level filled with fully transparent blocks, matching authored_BC1.dds level for level
            vector<vector<Byte>> mips;
            const std::array<U8, 8u> block{ 0x00u, 0x00u, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu };
            for ( U8 mip = 0u; mip < ImageTools::FullMipCount( size, size ); ++mip )
            {
                const size_t blocks = std::max<size_t>( 1u, (std::max<U16>( 1u, size >> mip ) + 3u) / 4u );
                vector<Byte>& level = mips.emplace_back( blocks * blocks * block.size() );
                for ( size_t i = 0u; i < blocks * blocks; ++i )
                {
                    std::memcpy( level.data() + i * block.size(), block.data(), block.size() );
                }
            }
            REQUIRE( ImageTools::WriteDDS( path / "authored_cutout_full.dds", ImageTools::BlockFormat::BC1, false, size, size, mips ) );

            for ( const bool opaqueFirst : { true, false } )
            {
                INFO( "opaque layer first " << opaqueFirst );
                ImageTools::ImportOptions options{};
                ImageTools::ImageData data;
                REQUIRE( data.loadFromFile( context, false, 0u, 0u, path, opaqueFirst ? "authored_BC1.dds" : "authored_cutout_full.dds", options ) );
                REQUIRE( data.loadFromFile( context, false, 0u, 0u, path, opaqueFirst ? "authored_cutout_full.dds" : "authored_BC1.dds", options ) );
                CHECK( data.format() == GFXImageFormat::DXT1_RGBA );
                CHECK( data.layerCount() == 2u );
                CHECK_FALSE( data.hasDummyAlphaChannel() );
                CHECK_FALSE( data.ignoreAlphaChannelTransparency() );
                CHECK( ImageTools::HaveCompatibleMipChains( data.imageLayers() ) );
                const U32 cutoutLayer = opaqueFirst ? 1u : 0u;
                CHECK( data.getColour( 0, 0, cutoutLayer ).a == 0u );
                CHECK( data.getColour( 0, 0, 1u - cutoutLayer ).a == 255u );
            }
        }

        SECTION( "Resizing keeps colour under alpha that holds data" )
        {
            std::vector<U8> dataTexels( to_size( size ) * size * 4u );
            for ( size_t i = 0u; i < dataTexels.size(); i += 4u )
            {
                dataTexels[i + 0u] = 200u;
                dataTexels[i + 1u] = 100u;
                dataTexels[i + 2u] = 50u;
                dataTexels[i + 3u] = 0u;
            }
            ImageTools::CompressionSettings settings{};
            settings._format = ImageTools::BlockFormat::BC3;
            vector<vector<Byte>> mips;
            REQUIRE( ImageTools::CompressMipChain( dataTexels, size, size, settings, mips ) );
            REQUIRE( ImageTools::WriteDDS( path / "authored_alpha_data.dds", settings._format, false, size, size, mips ) );

            ImageTools::ImportOptions options{};
            options._alphaChannelTransparency = false;
            ImageTools::ImageData data;
            REQUIRE( data.loadFromFile( context, false, 8u, 8u, path, "authored_alpha_data.dds", options ) );
            REQUIRE( data.format() == GFXImageFormat::RGBA );
            const UColour4 colour = data.getColour( 4, 4 );
            CHECK( to_I32( colour.r ) == Catch::Approx( 200 ).margin( 8 ) );
            CHECK( to_I32( colour.g ) == Catch::Approx( 100 ).margin( 8 ) );
            CHECK( to_I32( colour.b ) == Catch::Approx( 50 ).margin( 8 ) );
            CHECK( to_I32( colour.a ) == 0 );
        }

        SECTION( "Resizing sRGB grey-plus-alpha data keeps alpha linear and unweighted" )
        {
            // Alternating columns: grey 200 with data alpha 0, grey 50 with data alpha 128
            std::vector<U8> bytes( 18u + to_size( size ) * size * 2u, 0u );
            bytes[2] = 3u;
            bytes[12] = to_U8( size );
            bytes[14] = to_U8( size );
            bytes[16] = 16u;
            bytes[17] = 0x28u;
            for ( size_t i = 18u; i < bytes.size(); i += 2u )
            {
                const bool evenColumn = ((i - 18u) / 2u) % 2u == 0u;
                bytes[i + 0u] = evenColumn ? 200u : 50u;
                bytes[i + 1u] = evenColumn ? 0u : 128u;
            }
            REQUIRE( writeFile( path, "grey_alpha_data.tga", bytes.data(), bytes.size(), FileType::BINARY ) == FileError::NONE );

            ImageTools::ImportOptions options{};
            options._alphaChannelTransparency = false;
            ImageTools::ImageData data;
            constexpr U16 halfSize = size / 2u;
            // Decode and resize only: cooking would need the conversion TaskPool, which this case does not start
            REQUIRE( data.loadUncooked( options, true, halfSize, halfSize, path, "grey_alpha_data.tga" ) );
            REQUIRE( data.format() == GFXImageFormat::RGBA );
            REQUIRE( data.dimensions( 0u, 0u ).width == halfSize );
            const UColour4 colour = data.getColour( 1, 1 );
            // The linear mean of 0 and 128; an sRGB-filtered alpha would be about 92
            CHECK( to_I32( colour.a ) == Catch::Approx( 64 ).margin( 4 ) );
            // The sRGB-correct mean of 200 and 50, unweighted; weighting by alpha would give 50
            CHECK( to_I32( colour.r ) == Catch::Approx( 150 ).margin( 8 ) );
            CHECK( colour.g == colour.r );
            CHECK( colour.b == colour.r );
        }

        SECTION( "Resizing sRGB RGBA data keeps alpha linear and unweighted" )
        {
            // Alternating columns: grey 200 with data alpha 0, grey 50 with data alpha 128
            std::vector<U8> bytes( 18u + to_size( size ) * size * 4u, 0u );
            bytes[2] = 2u;
            bytes[12] = to_U8( size );
            bytes[14] = to_U8( size );
            bytes[16] = 32u;
            bytes[17] = 0x28u;
            for ( size_t i = 18u; i < bytes.size(); i += 4u )
            {
                const bool evenColumn = ((i - 18u) / 4u) % 2u == 0u;
                const U8 grey = evenColumn ? 200u : 50u;
                bytes[i + 0u] = grey;
                bytes[i + 1u] = grey;
                bytes[i + 2u] = grey;
                bytes[i + 3u] = evenColumn ? 0u : 128u;
            }
            REQUIRE( writeFile( path, "rgba_alpha_data.tga", bytes.data(), bytes.size(), FileType::BINARY ) == FileError::NONE );

            ImageTools::ImportOptions options{};
            options._alphaChannelTransparency = false;
            ImageTools::ImageData data;
            constexpr U16 halfSize = size / 2u;
            REQUIRE( data.loadUncooked( options, true, halfSize, halfSize, path, "rgba_alpha_data.tga" ) );
            REQUIRE( data.format() == GFXImageFormat::RGBA );
            REQUIRE( data.dimensions( 0u, 0u ).width == halfSize );
            const UColour4 colour = data.getColour( 1, 1 );
            CHECK( to_I32( colour.a ) == Catch::Approx( 64 ).margin( 4 ) );
            CHECK( to_I32( colour.r ) == Catch::Approx( 150 ).margin( 8 ) );
        }

        SECTION( "A layer whose coverage levels cannot be built is not kept" )
        {
            // Wider than the mip resampler accepts, with opacity alpha so the decode builds coverage levels
            constexpr U16 wideWidth = 16385u;
            constexpr U16 wideHeight = 4u;
            std::vector<U8> bytes( 18u + to_size( wideWidth ) * wideHeight * 4u, 255u );
            std::fill_n( bytes.begin(), 18u, to_U8( 0u ) );
            bytes[2] = 2u;
            bytes[12] = to_U8( wideWidth & 0xFFu );
            bytes[13] = to_U8( wideWidth >> 8u );
            bytes[14] = to_U8( wideHeight );
            bytes[16] = 32u;
            bytes[17] = 0x28u;
            for ( size_t i = 18u + 3u; i < bytes.size(); i += 8u )
            {
                bytes[i] = 0u;
            }
            REQUIRE( writeFile( path, "too_wide_cutout.tga", bytes.data(), bytes.size(), FileType::BINARY ) == FileError::NONE );

            ImageTools::ImportOptions options{};
            options._alphaChannelTransparency = true;
            ImageTools::ImageData data;
            CHECK_FALSE( data.loadUncooked( options, false, 0u, 0u, path, "too_wide_cutout.tga" ) );
            CHECK( data.layerCount() == 0u );
        }

        SECTION( "A reference size resizes the first level" )
        {
            ImageTools::ImportOptions options{};
            ImageTools::ImageData data;
            REQUIRE( data.loadFromFile( context, true, 8u, 8u, path, "authored_BC3.dds", options ) );
            CHECK( data.format() == GFXImageFormat::RGBA );
            CHECK( data.mipCount() == 1u );
            CHECK( data.dimensions( 0u, 0u ).width == 8u );
        }

        SECTION( "A colour image with one or two channels becomes RGBA" )
        {
            for ( const bool isGrey : { true, false } )
            {
                INFO( "one channel " << isGrey );
                ImageTools::ImportOptions options{};
                ImageTools::ImageData data;
                REQUIRE( data.loadFromFile( context,                                          //context
                                            true,                                             //srgb
                                            0u,                                               //refWidth
                                            0u,                                               //refHeight
                                            path,                                             //path
                                            isGrey ? "authored_BC4.dds" : "authored_BC5.dds", //name
                                            options ) );                                      //options
                CHECK( data.format() == GFXImageFormat::RGBA );
                CHECK( data.mipCount() == 5u );
                const UColour4 dark = data.getColour( 0, 0 );
                CHECK( to_I32( dark.r ) == Catch::Approx( 16 ).margin( 12 ) );
                CHECK( to_I32( dark.g ) == Catch::Approx( isGrey ? dark.r : 40 ).margin( isGrey ? 0 : 12 ) );
                CHECK( dark.b == ( isGrey ? dark.r : 0u ) );
                CHECK( dark.a == 255u );
            }
        }
    }

    TEST_CASE( "Alpha-weighted mips keep the colour of the opaque texels", "[image_data][texture_compression]" )
    {
        // Opaque mid-grey red columns next to transparent black ones: only the opaque colour may reach the next level
        constexpr U16 size = 8u;
        std::vector<U8> texels( to_size( size ) * size * 4u, 0u );
        for ( size_t i = 0u; i < texels.size(); i += 4u )
        {
            if ( (i / 4u) % 2u == 0u )
            {
                texels[i + 0u] = 128u;
                texels[i + 3u] = 255u;
            }
        }

        ImageTools::CompressionSettings settings{};
        settings._srgb = true;
        settings._alphaIsOpacity = true;
        settings._mipFilter = ImageTools::MipMapFilter::BOX;
        vector<vector<Byte>> mips;
        REQUIRE( ImageTools::CompressMipChain( texels, size, size, settings, mips ) );
        std::vector<U8> decoded( 4u * 4u * 4u );
        REQUIRE( ImageTools::DecompressBlocks( settings._format, mips[1], 4u, 4u, decoded ) );
        CHECK( to_I32( decoded[0] ) == Catch::Approx( 128 ).margin( 6 ) );
        CHECK( to_I32( decoded[3] ) == Catch::Approx( 128 ).margin( 6 ) );
        decoded.resize( texels.size() );
        REQUIRE( ImageTools::DecompressBlocks( settings._format, mips[0], size, size, decoded ) );
        CHECK( to_I32( decoded[0] ) == Catch::Approx( 128 ).margin( 6 ) );
    }

    TEST_CASE( "Image mip storage sizes and copies are measured in bytes", "[image_data][render_smoke]" )
    {
        SECTION( "16-bit pixels with an explicit element count" )
        {
            constexpr std::array<U16, 4> pixels{{ 0x1234u, 0x2345u, 0x3456u, 0x4567u }};
            ImageTools::ImageLayer layer;
            const U16* const data = layer.allocateMip( pixels.data(), pixels.size(), 2u, 2u, 1u, 1u );
            REQUIRE( data != nullptr );
            CHECK( layer.getMip( 0u )->_size == pixels.size() * sizeof( U16 ) );
            CHECK( std::equal( pixels.begin(), pixels.end(), data ) );
        }

        SECTION( "An implicit element count copies the entire image" )
        {
            constexpr std::array<U16, 4> pixels{{ 0x1234u, 0x2345u, 0x3456u, 0x4567u }};
            ImageTools::ImageLayer layer;
            const U16* const data = layer.allocateMip( pixels.data(), 0u, 2u, 2u, 1u, 1u );
            REQUIRE( data != nullptr );
            CHECK( layer.getMip( 0u )->_size == pixels.size() * sizeof( U16 ) );
            CHECK( std::equal( pixels.begin(), pixels.end(), data ) );
        }

        SECTION( "32-bit data retains zero-initialized padding" )
        {
            constexpr std::array<F32, 2> pixels{{ 1.0f, 2.0f }};
            ImageTools::ImageLayer layer;
            const F32* const data = layer.allocateMip( pixels.data(), pixels.size(), 2u, 2u, 1u, 1u );
            REQUIRE( data != nullptr );
            CHECK( layer.getMip( 0u )->_size == 4u * sizeof( F32 ) );
            CHECK( data[0] == pixels[0] );
            CHECK( data[1] == pixels[1] );
            CHECK( data[2] == 0.0f );
            CHECK( data[3] == 0.0f );
        }

        SECTION( "Compressed byte payloads keep their exact size" )
        {
            constexpr std::array<Byte, 8> bytes{{ Byte{ 1 }, Byte{ 2 }, Byte{ 3 }, Byte{ 4 },
                                                  Byte{ 5 }, Byte{ 6 }, Byte{ 7 }, Byte{ 8 } }};
            ImageTools::ImageLayer layer;
            const Byte* const data = layer.allocateMip( bytes.data(), bytes.size(), 8u, 8u, 1u, 0u );
            REQUIRE( data != nullptr );
            CHECK( layer.getMip( 0u )->_size == bytes.size() );
            CHECK( std::equal( bytes.begin(), bytes.end(), data ) );
        }
    }

    TEST_CASE( "DDS cache writes handle nested paths, competing writers, and failures", "[image_data][render_smoke][dds_cache]" )
    {
        using namespace ImageTools::DDSCache;

        const TemporaryDirectory temporary{ "divide-dds-cache" };
        const std::filesystem::path directory = temporary._path.fileSystemPath();

        const ResourcePath cachePath{ directory.string() };
        const string cacheName = "nested/image.jpg.dds";
        const std::filesystem::path target = directory / "nested" / "image.jpg.dds";
        const std::filesystem::path temp = directory / "nested" / "image.jpg.dds.tmp";
        std::atomic_uint conversionCount{ 0u };
        const auto writeData = [&]( const ResourcePath& path )
        {
            ++conversionCount;
            std::ofstream stream{ path.fileSystemPath(), std::ios::binary };
            stream << "cache-data";
            stream.close();
            return stream.good();
        };

        SECTION( "Nested entries are published and existing entries are not regenerated" )
        {
            const WriteResult first = Write( cachePath, cacheName, writeData );
            CHECK( first._status == WriteStatus::CREATED );
            CHECK( first._error == FileError::NONE );
            CHECK( fileExists( ResourcePath{ target } ) );
            CHECK_FALSE( entryExists( ResourcePath{ temp } ) );
            std::ifstream input{ target, std::ios::binary };
            std::string contents;
            input >> contents;
            CHECK( contents == "cache-data" );
            input.close();

            const WriteResult second = Write( cachePath, cacheName, writeData );
            CHECK( second._status == WriteStatus::ALREADY_EXISTS );
            CHECK( conversionCount.load() == 1u );
        }

        SECTION( "Competing writers publish only one completed cache file" )
        {
            std::atomic_uint ready{ 0u };
            std::atomic_bool start{ false };
            std::array<WriteResult, 2> results
            {
                WriteResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE },
                WriteResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE }
            };
            const auto worker = [&]( const size_t index )
            {
                ++ready;
                while ( !start.load() )
                {
                    std::this_thread::yield();
                }
                results[index] = Write( cachePath, cacheName, [&]( const ResourcePath& path )
                {
                    std::this_thread::sleep_for( std::chrono::milliseconds{ 30 } );
                    return writeData( path );
                } );
            };

            std::thread first{ worker, 0u };
            std::thread second{ worker, 1u };
            while ( ready.load() != 2u )
            {
                std::this_thread::yield();
            }
            start.store( true );
            first.join();
            second.join();

            CHECK( conversionCount.load() == 1u );
            CHECK( ( ( results[0]._status == WriteStatus::CREATED && results[1]._status == WriteStatus::ALREADY_EXISTS ) ||
                     ( results[1]._status == WriteStatus::CREATED && results[0]._status == WriteStatus::ALREADY_EXISTS ) ) );
            CHECK( fileExists( ResourcePath{ target } ) );
            CHECK_FALSE( entryExists( ResourcePath{ temp } ) );
        }

        SECTION( "A writer for a path that is being generated waits for it instead of generating again" )
        {
            std::atomic_bool generating{ false };
            std::atomic_bool releaseGenerator{ false };
            std::atomic_bool waiterDone{ false };
            WriteResult generatorResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE };
            WriteResult waiterResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE };

            std::thread generator{ [&]()
            {
                generatorResult = Write( cachePath, cacheName, [&]( const ResourcePath& path )
                {
                    generating.store( true );
                    while ( !releaseGenerator.load() )
                    {
                        std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
                    }
                    return writeData( path );
                } );
            } };
            while ( !generating.load() )
            {
                std::this_thread::yield();
            }

            std::thread waiter{ [&]()
            {
                waiterResult = Write( cachePath, cacheName, writeData );
                waiterDone.store( true );
            } };
            std::this_thread::sleep_for( std::chrono::milliseconds{ 50 } );
            CHECK_FALSE( waiterDone.load() );

            releaseGenerator.store( true );
            generator.join();
            waiter.join();

            CHECK( conversionCount.load() == 1u );
            CHECK( generatorResult._status == WriteStatus::CREATED );
            CHECK( waiterResult._status == WriteStatus::ALREADY_EXISTS );
        }

        SECTION( "Writers for different paths generate concurrently" )
        {
            std::atomic_uint inside{ 0u };
            std::atomic_bool overlapped{ false };
            const auto overlappingWrite = [&]( const ResourcePath& path )
            {
                ++inside;
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{ 5 };
                while ( inside.load() < 2u && std::chrono::steady_clock::now() < deadline )
                {
                    std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
                }
                if ( inside.load() == 2u )
                {
                    overlapped.store( true );
                }
                return writeData( path );
            };

            std::array<WriteResult, 2> results
            {
                WriteResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE },
                WriteResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE }
            };
            std::thread first{ [&]() { results[0] = Write( cachePath, "first.dds", overlappingWrite ); } };
            std::thread second{ [&]() { results[1] = Write( cachePath, "second.dds", overlappingWrite ); } };
            first.join();
            second.join();

            CHECK( overlapped.load() );
            CHECK( results[0]._status == WriteStatus::CREATED );
            CHECK( results[1]._status == WriteStatus::CREATED );
        }

        SECTION( "Cancelled writes never generate or publish, and writing resumes afterwards" )
        {
            CancelWrites();
            SCOPE_EXIT
            {
                ResumeWrites();
            };
            CHECK( Write( cachePath, cacheName, writeData )._status == WriteStatus::CANCELLED );
            CHECK( conversionCount.load() == 0u );

            ResumeWrites();
            const WriteResult cancelledDuringGeneration = Write( cachePath, cacheName, [&]( const ResourcePath& path )
            {
                const bool written = writeData( path );
                CancelWrites();
                return written;
            } );
            CHECK( cancelledDuringGeneration._status == WriteStatus::CANCELLED );
            CHECK_FALSE( entryExists( ResourcePath{ target } ) );
            CHECK_FALSE( entryExists( ResourcePath{ temp } ) );

            ResumeWrites();
            CHECK( Write( cachePath, cacheName, writeData )._status == WriteStatus::CREATED );
            CHECK( conversionCount.load() == 2u );
        }

        SECTION( "A writer waiting on the same entry does not convert once writes are cancelled" )
        {
            SCOPE_EXIT
            {
                ResumeWrites();
            };
            std::atomic_bool firstInside{ false };
            std::atomic_bool waiterStarted{ false };
            std::atomic_uint waiterConversions{ 0u };
            WriteResult waiterResult{ WriteStatus::CREATED, FileError::NONE };
            std::thread waiter;
            const WriteResult first = Write( cachePath, cacheName, [&]( const ResourcePath& path )
            {
                firstInside.store( true );
                waiter = std::thread{ [&]()
                {
                    waiterStarted.store( true );
                    waiterResult = Write( cachePath, cacheName, [&]( const ResourcePath& waiterPath )
                    {
                        ++waiterConversions;
                        return writeData( waiterPath );
                    } );
                } };
                while ( !waiterStarted.load() )
                {
                    std::this_thread::yield();
                }
                // Give the waiter time to pass the first cancellation check and block on the entry's guard
                std::this_thread::sleep_for( std::chrono::milliseconds{ 100 } );
                CancelWrites();
                return writeData( path );
            } );
            waiter.join();

            REQUIRE( firstInside.load() );
            CHECK( first._status == WriteStatus::CANCELLED );
            CHECK( waiterResult._status == WriteStatus::CANCELLED );
            CHECK( waiterConversions.load() == 0u );
            CHECK_FALSE( entryExists( ResourcePath{ target } ) );
        }

        SECTION( "Failed conversions remove their partial file and allow a retry" )
        {
            bool wrotePartial = false;
            const WriteResult failed = Write( cachePath, cacheName, [&]( const ResourcePath& path )
            {
                wrotePartial = writeData( path );
                return false;
            } );
            REQUIRE( wrotePartial );
            CHECK( failed._status == WriteStatus::CONVERSION_ERROR );
            CHECK_FALSE( entryExists( ResourcePath{ target } ) );
            CHECK_FALSE( entryExists( ResourcePath{ temp } ) );
            CHECK( Write( cachePath, cacheName, writeData )._status == WriteStatus::CREATED );
            CHECK( conversionCount.load() == 2u );
        }

        SECTION( "An unwritable parent is reported without invoking the converter" )
        {
            std::ofstream blocker{ directory / "nested" };
            blocker << "not a directory";
            blocker.close();
            REQUIRE( blocker.good() );

            const WriteResult failed = Write( cachePath, cacheName, writeData );
            CHECK( failed._status == WriteStatus::DIRECTORY_ERROR );
            CHECK( failed._error == FileError::FILE_CREATE_ERROR );
            CHECK( conversionCount.load() == 0u );
            CHECK( fileExists( ResourcePath{ directory / "nested" } ) );
        }

        SECTION( "Writers using aliases of the same cache path serialise" )
        {
            std::vector<ResourcePath> aliases;
            aliases.emplace_back( ( directory / "nested" / ".." ).string() );
            for ( const ResourcePath& alias : aliases )
            {
                conversionCount.store( 0u );
                std::atomic_bool generating{ false };
                std::atomic_bool releaseGenerator{ false };
                std::atomic_bool waiterDone{ false };
                WriteResult generatorResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE };
                WriteResult waiterResult{ WriteStatus::CONVERSION_ERROR, FileError::NONE };

                std::thread generator{ [&]()
                {
                    generatorResult = Write( cachePath, cacheName, [&]( const ResourcePath& path )
                    {
                        generating.store( true );
                        while ( !releaseGenerator.load() )
                        {
                            std::this_thread::sleep_for( std::chrono::milliseconds{ 1 } );
                        }
                        return writeData( path );
                    } );
                } };
                while ( !generating.load() )
                {
                    std::this_thread::yield();
                }

                std::thread waiter{ [&]()
                {
                    waiterResult = Write( alias, cacheName, writeData );
                    waiterDone.store( true );
                } };
                std::this_thread::sleep_for( std::chrono::milliseconds{ 50 } );
                const bool waiterFinishedEarly = waiterDone.load();

                releaseGenerator.store( true );
                generator.join();
                waiter.join();

                CHECK_FALSE( waiterFinishedEarly );
                CHECK( conversionCount.load() == 1u );
                CHECK( generatorResult._status == WriteStatus::CREATED );
                CHECK( waiterResult._status == WriteStatus::ALREADY_EXISTS );
                CHECK_FALSE( entryExists( ResourcePath{ temp } ) );
                REQUIRE( deleteFile( ResourcePath{ target } ) == FileError::NONE );
            }
        }

        SECTION( "Failed publication removes only the incomplete temporary file" )
        {
            const WriteResult failed = Write( cachePath, cacheName, [&]( const ResourcePath& path )
            {
                return writeData( path ) && ( createDirectory( ResourcePath{ target } ) == FileError::NONE );
            } );
            CHECK( failed._status == WriteStatus::MOVE_ERROR );
            CHECK( failed._error == FileError::FILE_MOVE_ERROR );
            CHECK( pathExists( ResourcePath{ target } ) );
            CHECK_FALSE( entryExists( ResourcePath{ temp } ) );
        }
    }

    TEST_CASE( "Texture cache folders are lowercase and stay inside the cache root", "[image_data][dds_cache]" )
    {
        platformInitRunListener::PlatformInit();
        const std::filesystem::path root = Paths::Textures::g_metadataLocation.fileSystemPath().lexically_normal();
        const auto cacheFolder = []( const std::filesystem::path& source )
        {
            return ImageTools::DDSCache::CacheDirectory( ResourcePath{ source.string() } ).fileSystemPath().lexically_normal();
        };
        const auto isInsideRoot = [&root]( const std::filesystem::path& folder )
        {
            const std::filesystem::path relative = folder.lexically_relative( root );
            return !relative.empty() && *relative.begin() != "..";
        };

        CHECK( root.filename() == Util::StringFormat( "texturedata_v{}", Config::TextureCache::VERSION ) );
        CHECK( Paths::g_geometryCacheLocation.fileSystemPath().filename() == "geometry" );
        CHECK( Paths::g_terrainCacheLocation.fileSystemPath().filename() == "terrain" );
        CHECK( Paths::g_collisionMeshCacheLocation.fileSystemPath().filename() == "collisionmeshes" );
        const std::filesystem::path skyboxes = "Assets/MiscImages/skyboxes";
        CHECK( cacheFolder( skyboxes ) == ( root / "assets/miscimages/skyboxes" ).lexically_normal() );
        CHECK( cacheFolder( getWorkingDirectory().fileSystemPath() / skyboxes ) == cacheFolder( skyboxes ) );

        const std::filesystem::path absolute = getTemporaryDirectory().fileSystemPath() / "textures";
        REQUIRE( absolute.is_absolute() );
        CHECK( isInsideRoot( cacheFolder( absolute ) ) );
        CHECK( cacheFolder( absolute ) != cacheFolder( "textures" ) );
        CHECK( cacheFolder( absolute ) != cacheFolder( absolute.relative_path() ) );

        CHECK( isInsideRoot( cacheFolder( "../../outside/textures" ) ) );
        // Encoded ".." parents must not collapse onto a sibling under the cache root
        CHECK( cacheFolder( "../../outside/textures" ) != cacheFolder( "outside/textures" ) );
        CHECK( cacheFolder( "../../outside/textures" ) != cacheFolder( "../outside/textures" ) );
    }

    TEST_CASE( "Texture cache version stamps invalidate only unrecognized cache roots", "[image_data][dds_cache]" )
    {
        const auto suffix = std::chrono::steady_clock::now().time_since_epoch().count();
        const ResourcePath cacheRoot{ getTemporaryDirectory().fileSystemPath() / ( "divide-texture-cache-" + std::to_string( suffix ) ) };
        SCOPE_EXIT
        {
            const FileError removeError = removeDirectory( cacheRoot );
            DIVIDE_UNUSED( removeError );
        };

        REQUIRE( writeFile( cacheRoot, "stale.dds", "stale", 5u, FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( cacheRoot, "cache.keep", "keep", 4u, FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( cacheRoot, ".keep", "keep", 4u, FileType::BINARY ) == FileError::NONE );
        REQUIRE( ImageTools::DDSCache::ValidateCacheVersion( cacheRoot ) == FileError::NONE );
        CHECK_FALSE( fileExists( cacheRoot, "stale.dds" ) );
        CHECK( fileExists( cacheRoot, "cache.keep" ) );
        CHECK( fileExists( cacheRoot, ".keep" ) );

        string stamp;
        REQUIRE( readFile( cacheRoot, "cache.version", FileType::BINARY, stamp ) == FileError::NONE );
        CHECK( stamp == Util::StringFormat( "DIVIDE_TEXTURE_CACHE {}\n", Config::TextureCache::VERSION ) );

        REQUIRE( writeFile( cacheRoot, "preserved.dds", "valid", 5u, FileType::BINARY ) == FileError::NONE );
        REQUIRE( ImageTools::DDSCache::ValidateCacheVersion( cacheRoot ) == FileError::NONE );
        CHECK( fileExists( cacheRoot, "preserved.dds" ) );

        const string staleStamp = Util::StringFormat( "DIVIDE_TEXTURE_CACHE {}\n", Config::TextureCache::VERSION - 1u );
        REQUIRE( writeFile( cacheRoot, "cache.version", staleStamp.data(), staleStamp.size(), FileType::BINARY ) == FileError::NONE );
        REQUIRE( writeFile( cacheRoot, "stale.dds", "stale", 5u, FileType::BINARY ) == FileError::NONE );
        REQUIRE( ImageTools::DDSCache::ValidateCacheVersion( cacheRoot ) == FileError::NONE );
        CHECK_FALSE( fileExists( cacheRoot, "preserved.dds" ) );
        CHECK_FALSE( fileExists( cacheRoot, "stale.dds" ) );
        CHECK( fileExists( cacheRoot, "cache.keep" ) );
        CHECK( fileExists( cacheRoot, ".keep" ) );
    }
    TEST_CASE( "Source hashes change with any single bit of the input", "[image_data][cooked_assets]" )
    {
        std::array<U8, 33> bytes{};
        for ( size_t i = 0u; i < bytes.size(); ++i )
        {
            bytes[i] = to_U8( i * 7u + 3u );
        }
        const U64 original = SourceIndex::HashBytes( bytes.data(), bytes.size() );

        eastl::set<U64> seen;
        seen.insert( original );
        for ( size_t bit = 0u; bit < bytes.size() * 8u; ++bit )
        {
            bytes[bit / 8u] ^= to_U8( 1u << (bit % 8u) );
            const U64 flipped = SourceIndex::HashBytes( bytes.data(), bytes.size() );
            CHECK( flipped != original );
            CHECK( seen.insert( flipped ).second );
            bytes[bit / 8u] ^= to_U8( 1u << (bit % 8u) );
        }

        std::array<U64, 2> words{ 0x0123456789ABCDEFull, 0xFEDCBA9876543210ull };
        const U64 wordsHash = SourceIndex::HashBytes( reinterpret_cast<const U8*>( words.data() ), sizeof( words ) );
        words[0] ^= 1ull << 63u;
        words[1] ^= 1ull << 63u;
        CHECK( SourceIndex::HashBytes( reinterpret_cast<const U8*>( words.data() ), sizeof( words ) ) != wordsHash );
        CHECK( SourceIndex::HashBytes( bytes.data(), 8u ) != SourceIndex::HashBytes( bytes.data(), 9u ) );
    }

    TEST_CASE( "Source index flush coordinates concurrent writers and reloads", "[image_data][cooked_assets]" )
    {
        platformInitRunListener::PlatformInit();
        SourceIndex::Reset();
        SCOPE_EXIT
        {
            SourceIndex::Reset();
        };

        const TemporaryDirectory temporary{ "divide-source-index-flush" };
        const ResourcePath& directory = temporary._path;

        constexpr U32 fileCount = Config::SourceIndex::FLUSH_INTERVAL + 8u;
        std::atomic_uint failures{ 0u };
        std::vector<std::thread> threads;
        threads.reserve( fileCount );
        for ( U32 i = 0u; i < fileCount; ++i )
        {
            threads.emplace_back( [&, i]()
            {
                const string name = Util::StringFormat( "source-{}.txt", i );
                const string body = Util::StringFormat( "body-{}", i );
                if ( writeFile( directory, name, body.data(), body.size(), FileType::BINARY ) != FileError::NONE )
                {
                    ++failures;
                    return;
                }
                // Old enough to be recorded
                if ( setPathLastWriteTime( directory / name, fileSystemTimeNow() - 3600 ) != FileError::NONE )
                {
                    ++failures;
                    return;
                }
                U64 hash = 0u;
                if ( !SourceIndex::ContentHash( directory / name, hash ) || hash == 0u )
                {
                    ++failures;
                }
            } );
        }
        for ( std::thread& thread : threads )
        {
            thread.join();
        }
        CHECK( failures.load() == 0u );
        SourceIndex::Flush();

        SourceIndex::Reset();
        for ( U32 i = 0u; i < fileCount; ++i )
        {
            const string name = Util::StringFormat( "source-{}.txt", i );
            const string body = Util::StringFormat( "body-{}", i );
            U64 expected = SourceIndex::HashBytes( reinterpret_cast<const U8*>( body.data() ), body.size() );
            U64 hash = 0u;
            vector<U8> bytesOut;
            REQUIRE( SourceIndex::ContentHash( directory / name, hash, &bytesOut ) );
            CHECK( hash == expected );
            // Persisted hit: ContentHash must not re-read the source into bytesOut
            CHECK( bytesOut.empty() );
        }
    }

    TEST_CASE( "Source hashes of recently written files are never reused", "[image_data][cooked_assets]" )
    {
        const TemporaryDirectory temporary{ "divide-source-index" };
        const ResourcePath& directory = temporary._path;
        const ResourcePath file = directory / "source.txt";
        // Same size, same write time: what a file system with a coarse timestamp reports for two quick edits
        const auto writeAt = [&]( const std::string_view text, const I64 timeSeconds )
        {
            REQUIRE( writeFile( directory, "source.txt", text.data(), text.size(), FileType::BINARY ) == FileError::NONE );
            REQUIRE( setPathLastWriteTime( file, timeSeconds ) == FileError::NONE );
        };

        const I64 now = fileSystemTimeNow();
        writeAt( "first", now );
        U64 first = 0u;
        REQUIRE( SourceIndex::ContentHash( file, first ) );
        writeAt( "other", now );
        U64 edited = 0u;
        REQUIRE( SourceIndex::ContentHash( file, edited ) );
        CHECK( edited != first );

        // Older files are recorded and reused while their size and write time match
        const I64 anHourAgo = now - 3600;
        writeAt( "first", anHourAgo );
        U64 recorded = 0u;
        REQUIRE( SourceIndex::ContentHash( file, recorded ) );
        CHECK( recorded == first );
        writeAt( "other", anHourAgo );
        U64 reused = 0u;
        REQUIRE( SourceIndex::ContentHash( file, reused ) );
        CHECK( reused == first );
    }
}
