// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TextureCompression.h"

#include "Platform/Video/Headers/RenderAPIEnums.h"

#include <basisu/encoder/basisu_enc.h>
#include <basisu/encoder/basisu_gpu_texture.h>
#include <basisu/encoder/basisu_bc15_spmd.h>
#include <basisu/encoder/basisu_bc7e_scalar.h>

namespace Divide::ImageTools
{
    namespace
    {
        std::once_flag s_encoderInitFlag;

        void InitEncoders()
        {
            std::call_once( s_encoderInitFlag, []()
            {
                basisu::basisu_encoder_init();
                basisu::bc_spmd::init();
                bc7e_scalar::bc7e_compress_block_init();
            });
        }

        [[nodiscard]] basisu::texture_format ToBasisFormat( const BlockFormat format ) noexcept
        {
            switch ( format )
            {
                case BlockFormat::BC1: return basisu::texture_format::cBC1;
                case BlockFormat::BC3: return basisu::texture_format::cBC3;
                case BlockFormat::BC4: return basisu::texture_format::cBC4;
                case BlockFormat::BC5: return basisu::texture_format::cBC5;
                case BlockFormat::BC7: return basisu::texture_format::cBC7;
                case BlockFormat::COUNT:
                default: break;
            }
            return basisu::texture_format::cInvalidTextureFormat;
        }

        [[nodiscard]] const char* FilterName( const MipMapFilter filter ) noexcept
        {
            switch ( filter )
            {
                case MipMapFilter::BOX: return "box";
                case MipMapFilter::TRIANGLE: return "tent";
                case MipMapFilter::KAISER:
                case MipMapFilter::COUNT:
                default: break;
            }
            return "kaiser";
        }

        [[nodiscard]] F32 AlphaCoverage( const basisu::image& image, const F32 alphaScale, const U32 threshold ) noexcept
        {
            size_t covered = 0u;
            for ( const basisu::color_rgba& texel : image.get_pixels() )
            {
                covered += std::min( to_U32( texel.a * alphaScale + 0.5f ), 255u ) >= threshold ? 1u : 0u;
            }
            return to_F32( covered ) / to_F32( std::max<size_t>( 1u, image.get_total_pixels() ) );
        }

        /// Scales alpha so the level keeps the coverage of the top level (Castaño, "Computing alpha mipmaps").
        /// Coverage only grows with the scale, so the search moves alpha no further from 1 than the target needs.
        void ScaleAlphaToCoverage( basisu::image& image, const F32 targetCoverage, const U32 threshold )
        {
            const F32 unscaledCoverage = AlphaCoverage( image, 1.f, threshold );
            if ( unscaledCoverage == targetCoverage )
            {
                return;
            }

            const bool raise = unscaledCoverage < targetCoverage;
            F32 low = raise ? 1.f : 0.f;
            F32 high = raise ? 4.f : 1.f;
            for ( U8 step = 0u; step < 12u; ++step )
            {
                const F32 middle = 0.5f * (low + high);
                const F32 coverage = AlphaCoverage( image, middle, threshold );
                if ( raise ? coverage < targetCoverage : coverage <= targetCoverage )
                {
                    low = middle;
                }
                else
                {
                    high = middle;
                }
            }
            // Raising keeps the smallest scale that reaches the target; lowering keeps the largest that does not exceed it
            const F32 scale = raise ? high : low;
            for ( basisu::color_rgba& texel : image.get_pixels() )
            {
                texel.a = to_U8( std::min( to_U32( texel.a * scale + 0.5f ), 255u ) );
            }
        }

        void Renormalise( basisu::image& image ) noexcept
        {
            for ( basisu::color_rgba& texel : image.get_pixels() )
            {
                float3 normal( texel.r / 127.5f - 1.f, texel.g / 127.5f - 1.f, texel.b / 127.5f - 1.f );
                const F32 length = normal.length();
                if ( length <= EPSILON_F32 )
                {
                    normal.set( 0.f, 0.f, 1.f );
                }
                else
                {
                    normal /= length;
                }
                texel.r = to_U8( CLAMPED( normal.x * 127.5f + 128.f, 0.f, 255.f ) );
                texel.g = to_U8( CLAMPED( normal.y * 127.5f + 128.f, 0.f, 255.f ) );
                texel.b = to_U8( CLAMPED( normal.z * 127.5f + 128.f, 0.f, 255.f ) );
            }
        }

        /// Linear colour multiplied by alpha, so filtering weights each texel by its opacity
        [[nodiscard]] basisu::imagef PremultipliedLinear( const basisu::image& image, const bool srgb )
        {
            basisu::imagef result( image.get_width(), image.get_height() );
            for ( U32 y = 0u; y < image.get_height(); ++y )
            {
                for ( U32 x = 0u; x < image.get_width(); ++x )
                {
                    const basisu::color_rgba& texel = image( x, y );
                    const F32 alpha = texel.a / 255.f;
                    basisu::vec4F& out = result( x, y );
                    for ( U32 c = 0u; c < 3u; ++c )
                    {
                        out[c] = (srgb ? basisu::g_srgb_to_linear_table[texel[c]] : texel[c] / 255.f) * alpha;
                    }
                    out[3] = alpha;
                }
            }
            return result;
        }

        void Unpremultiply( const basisu::imagef& filtered, const bool srgb, basisu::image& levelOut )
        {
            levelOut.resize( filtered.get_width(), filtered.get_height() );
            for ( U32 y = 0u; y < filtered.get_height(); ++y )
            {
                for ( U32 x = 0u; x < filtered.get_width(); ++x )
                {
                    const basisu::vec4F& texel = filtered( x, y );
                    const F32 alpha = CLAMPED( texel[3], 0.f, 1.f );
                    basisu::color_rgba& out = levelOut( x, y );
                    for ( U32 c = 0u; c < 3u; ++c )
                    {
                        const F32 linear = alpha > 0.f ? CLAMPED( texel[c] / alpha, 0.f, 1.f ) : 0.f;
                        out[c] = to_U8( std::min( (srgb ? basisu::linear_to_srgb( linear ) : linear) * 255.f + 0.5f, 255.f ) );
                    }
                    out.a = to_U8( std::min( alpha * 255.f + 0.5f, 255.f ) );
                }
            }
        }

        /// Block-contiguous texels (16 per block, texel index y * 4 + x); edge texels repeat past the image bounds
        void GatherBlocks( const basisu::image& image, vector<basisu::color_rgba>& texelsOut )
        {
            const U32 width = image.get_width();
            const U32 height = image.get_height();
            const U32 blocksX = (width + 3u) / 4u;
            const U32 blocksY = (height + 3u) / 4u;
            texelsOut.resize( to_size( blocksX ) * blocksY * 16u );

            size_t texel = 0u;
            for ( U32 blockY = 0u; blockY < blocksY; ++blockY )
            {
                for ( U32 blockX = 0u; blockX < blocksX; ++blockX )
                {
                    for ( U32 y = 0u; y < 4u; ++y )
                    {
                        for ( U32 x = 0u; x < 4u; ++x )
                        {
                            texelsOut[texel++] = image( std::min( blockX * 4u + x, width - 1u ), std::min( blockY * 4u + y, height - 1u ) );
                        }
                    }
                }
            }
        }

        [[nodiscard]] bool StopRequested( const CompressionSettings& settings ) noexcept
        {
            return settings._stop != nullptr && settings._stop();
        }

        /// Alpha that is not opacity and not constantly opaque
        [[nodiscard]] bool HasDataAlpha( const std::span<const U8> rgba8, const CompressionSettings& settings ) noexcept
        {
            if ( settings._alphaIsOpacity )
            {
                return false;
            }
            for ( size_t alpha = 3u; alpha < rgba8.size(); alpha += 4u )
            {
                if ( rgba8[alpha] != 255u )
                {
                    return true;
                }
            }
            return false;
        }

        /// Encodes in batches of Config::TextureCache::ENCODE_BATCH_BLOCKS and returns false once settings._stop asks to stop
        [[nodiscard]] bool EncodeLevel( const basisu::image& image, const CompressionSettings& settings, const bool dataAlpha, vector<basisu::color_rgba>& scratch, vector<Byte>& blocksOut )
        {
            GatherBlocks( image, scratch );
            const U32 blockCount = to_U32( scratch.size() / 16u );
            const U8 blockBytes = BlockBytes( settings._format );
            blocksOut.resize( to_size( blockCount ) * blockBytes );

            bc7e_scalar::bc7e_compress_block_params params{};
            if ( settings._format == BlockFormat::BC7 )
            {
                // Perceptual weights favour luma. Data alpha competes with colour for the same bits, which would leave visible hue noise
                const bool perceptual = settings._srgb && !settings._normalMap && !dataAlpha;
                if ( settings._fast )
                {
                    bc7e_scalar::bc7e_compress_block_params_init_ultrafast( &params, perceptual );
                }
                else
                {
                    bc7e_scalar::bc7e_compress_block_params_init_basic( &params, perceptual );
                }
            }

            vector<U64> bc7Blocks;
            for ( U32 first = 0u; first < blockCount; first += Config::TextureCache::ENCODE_BATCH_BLOCKS )
            {
                if ( StopRequested( settings ) )
                {
                    return false;
                }

                const U32 count = std::min( Config::TextureCache::ENCODE_BATCH_BLOCKS, blockCount - first );
                Byte* destination = blocksOut.data() + to_size( first ) * blockBytes;
                const basisu::color_rgba* texels = scratch.data() + to_size( first ) * 16u;
                switch ( settings._format )
                {
                    case BlockFormat::BC1: basisu::bc_spmd::encode_bc1( destination, texels, count ); break;
                    case BlockFormat::BC3: basisu::bc_spmd::encode_bc3( destination, texels, count ); break;
                    case BlockFormat::BC4: basisu::bc_spmd::encode_bc4( destination, texels, count ); break;
                    case BlockFormat::BC5: basisu::bc_spmd::encode_bc5( destination, texels, count ); break;
                    case BlockFormat::BC7:
                    {
                        bc7Blocks.resize( to_size( count ) * 2u );
                        bc7e_scalar::bc7e_compress_blocks( count, bc7Blocks.data(), reinterpret_cast<const uint32_t*>(texels), &params );
                        std::memcpy( destination, bc7Blocks.data(), to_size( count ) * blockBytes );
                    } break;
                    case BlockFormat::COUNT:
                    default: DIVIDE_UNEXPECTED_CALL();
                }
            }
            return true;
        }
    }

    U8 AlphaTestThreshold( const F32 cutoff ) noexcept
    {
        U32 alpha = 0u;
        while ( alpha < 255u && to_F32( alpha ) / 255.f < cutoff )
        {
            ++alpha;
        }
        return to_U8( alpha );
    }

    U8 BlockBytes( const BlockFormat format ) noexcept
    {
        return format == BlockFormat::BC1 || format == BlockFormat::BC4 ? 8u : 16u;
    }

    GFXImageFormat ToImageFormat( const BlockFormat format ) noexcept
    {
        switch ( format )
        {
            case BlockFormat::BC1: return GFXImageFormat::BC1;
            case BlockFormat::BC3: return GFXImageFormat::BC3;
            case BlockFormat::BC4: return GFXImageFormat::BC4u;
            case BlockFormat::BC5: return GFXImageFormat::BC5u;
            case BlockFormat::BC7:
            case BlockFormat::COUNT:
            default: break;
        }
        return GFXImageFormat::BC7;
    }

    BlockFormat ResolveBlockFormat( const ImageOutputFormat format, bool& fellBackOut ) noexcept
    {
        fellBackOut = false;
        switch ( format )
        {
            case ImageOutputFormat::BC1: return BlockFormat::BC1;
            case ImageOutputFormat::BC3: return BlockFormat::BC3;
            case ImageOutputFormat::BC4: return BlockFormat::BC4;
            case ImageOutputFormat::BC5: return BlockFormat::BC5;
            case ImageOutputFormat::BC7:
            case ImageOutputFormat::AUTO: return BlockFormat::BC7;
            case ImageOutputFormat::BC1a:
                fellBackOut = true;
                return BlockFormat::BC3;
            case ImageOutputFormat::BC2:
            case ImageOutputFormat::BC6:
            case ImageOutputFormat::BC3_RGBM:
            case ImageOutputFormat::UNCOMPRESSED:
            case ImageOutputFormat::COUNT:
            default: break;
        }
        fellBackOut = true;
        return BlockFormat::BC7;
    }

    BlockFormat ResolveBlockFormat( const ImportOptions& options, bool& fellBackOut ) noexcept
    {
        if ( options._isNormalMap && options._outputFormat == ImageOutputFormat::AUTO )
        {
            fellBackOut = false;
            return BlockFormat::BC5;
        }
        return ResolveBlockFormat( options._outputFormat, fellBackOut );
    }

    U8 FullMipCount( const U16 width, const U16 height ) noexcept
    {
        U8 count = 1u;
        for ( U16 size = std::max( width, height ); size > 1u; size /= 2u )
        {
            ++count;
        }
        return count;
    }

    namespace
    {
        /// Filters every level from the original texels (never from a renormalised or rescaled level) and hands each
        /// level from firstLevel onward to visitLevel( mip, level ). Returns false on a resample failure, when
        /// settings._stop asks to stop, or when visitLevel returns false.
        template<typename Visitor>
        [[nodiscard]] bool FilterMipChain( const std::span<const U8> rgba8, const U16 width, const U16 height, const CompressionSettings& settings, const U8 firstLevel, Visitor&& visitLevel )
        {
            InitEncoders();

            const basisu::image source( rgba8.data(), width, height, 4u );
            const bool filterSrgb = settings._srgb && !settings._normalMap;
            const U8 levelCount = settings._generateMips ? FullMipCount( width, height ) : 1u;
            basisu::imagef premultiplied;
            // Only the levels below the first are filtered
            if ( settings._alphaIsOpacity && levelCount > 1u )
            {
                premultiplied = PremultipliedLinear( source, filterSrgb );
            }

            const U32 coverageThreshold = AlphaTestThreshold( settings._alphaCutoff );
            const F32 targetCoverage = settings._preserveAlphaCoverage ? AlphaCoverage( source, 1.f, coverageThreshold ) : 0.f;

            basisu::image level;
            basisu::imagef filtered;
            for ( U8 mip = firstLevel; mip < levelCount; ++mip )
            {
                if ( StopRequested( settings ) )
                {
                    return false;
                }

                const U32 levelWidth = std::max<U32>( 1u, width >> mip );
                const U32 levelHeight = std::max<U32>( 1u, height >> mip );
                bool resampled = true;
                if ( mip == 0u )
                {
                    level = source;
                }
                else if ( settings._alphaIsOpacity )
                {
                    filtered.resize( levelWidth, levelHeight );
                    resampled = basisu::image_resample( premultiplied, filtered, FilterName( settings._mipFilter ) );
                    Unpremultiply( filtered, filterSrgb, level );
                }
                else
                {
                    level.resize( levelWidth, levelHeight );
                    resampled = basisu::image_resample( source, level, filterSrgb, FilterName( settings._mipFilter ) );
                }
                if ( !resampled )
                {
                    return false;
                }

                if ( settings._normalMap )
                {
                    Renormalise( level );
                }
                if ( settings._preserveAlphaCoverage && mip > 0u )
                {
                    ScaleAlphaToCoverage( level, targetCoverage, coverageThreshold );
                }

                if ( !visitLevel( mip, level ) )
                {
                    return false;
                }
            }
            return true;
        }
    }

    bool CompressMipChain( const std::span<const U8> rgba8, const U16 width, const U16 height, const CompressionSettings& settings, vector<vector<Byte>>& mipsOut )
    {
        mipsOut.clear();
        if ( width == 0u || height == 0u || settings._format >= BlockFormat::COUNT || rgba8.size() < to_size( width ) * height * 4u )
        {
            return false;
        }

        mipsOut.resize( settings._generateMips ? FullMipCount( width, height ) : 1u );
        const bool dataAlpha = HasDataAlpha( rgba8.first( to_size( width ) * height * 4u ), settings );
        vector<basisu::color_rgba> scratch;
        const bool encoded = FilterMipChain( rgba8, width, height, settings, 0u, [&]( const U8 mip, const basisu::image& level )
        {
            return EncodeLevel( level, settings, dataAlpha, scratch, mipsOut[mip] );
        } );
        if ( !encoded )
        {
            mipsOut.clear();
        }
        return encoded;
    }

    bool GenerateLowerMips( const std::span<const U8> rgba8, const U16 width, const U16 height, const CompressionSettings& settings, vector<vector<U8>>& levelsOut )
    {
        levelsOut.clear();
        if ( width == 0u || height == 0u || rgba8.size() < to_size( width ) * height * 4u )
        {
            return false;
        }

        CompressionSettings fullChain = settings;
        fullChain._generateMips = true;
        levelsOut.reserve( FullMipCount( width, height ) - 1u );
        const bool generated = FilterMipChain( rgba8, width, height, fullChain, 1u, [&]( const U8, const basisu::image& level )
        {
            vector<U8>& texels = levelsOut.emplace_back( to_size( level.get_total_pixels() ) * 4u );
            std::memcpy( texels.data(), level.get_ptr(), texels.size() );
            return true;
        } );
        if ( !generated )
        {
            levelsOut.clear();
        }
        return generated;
    }

    bool DecompressBlocks( const BlockFormat format, const std::span<const Byte> blocks, const U16 width, const U16 height, const std::span<U8> rgba8Out )
    {
        if ( format >= BlockFormat::COUNT || width == 0u || height == 0u || rgba8Out.size() < to_size( width ) * height * 4u )
        {
            return false;
        }

        InitEncoders();

        basisu::gpu_image image( ToBasisFormat( format ), width, height );
        if ( blocks.size() < image.get_size_in_bytes() )
        {
            return false;
        }
        std::memcpy( image.get_ptr(), blocks.data(), image.get_size_in_bytes() );

        basisu::image decoded;
        if ( !image.unpack( decoded, false ) )
        {
            return false;
        }

        for ( U16 y = 0u; y < height; ++y )
        {
            for ( U16 x = 0u; x < width; ++x )
            {
                const basisu::color_rgba& texel = decoded( x, y );
                U8* target = rgba8Out.data() + (to_size( y ) * width + x) * 4u;
                target[0] = texel.r;
                target[1] = texel.g;
                target[2] = texel.b;
                target[3] = texel.a;
            }
        }
        return true;
    }

    bool WriteDDS( const ResourcePath& filePath, const BlockFormat format, const bool srgb, const U16 width, const U16 height, const vector<vector<Byte>>& mips )
    {
        if ( format >= BlockFormat::COUNT || width == 0u || height == 0u || mips.empty() || mips.size() > FullMipCount( width, height ) )
        {
            return false;
        }

        InitEncoders();

        basisu::vector<basisu::gpu_image_vec> layers( 1u );
        basisu::gpu_image_vec& levels = layers[0];
        levels.resize( mips.size() );
        for ( size_t mip = 0u; mip < mips.size(); ++mip )
        {
            basisu::gpu_image& level = levels[mip];
            level.init( ToBasisFormat( format ), std::max( 1u, to_U32( width ) >> mip ), std::max( 1u, to_U32( height ) >> mip ) );
            if ( mips[mip].size() != level.get_size_in_bytes() )
            {
                return false;
            }
            std::memcpy( level.get_ptr(), mips[mip].data(), mips[mip].size() );
        }

        return basisu::write_dds_file( filePath.string().c_str(), layers, false, srgb );
    }

} // namespace Divide::ImageTools
