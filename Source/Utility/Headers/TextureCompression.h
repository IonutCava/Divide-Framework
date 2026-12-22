/*
   Copyright (c) 2026 DIVIDE-Studio

   This file is part of DIVIDE Framework.
   SPDX-License-Identifier: MIT
*/

#pragma once
#ifndef DVD_UTILITY_TEXTURE_COMPRESSION_H_
#define DVD_UTILITY_TEXTURE_COMPRESSION_H_

#include "ImageToolsFwd.h"

namespace Divide
{
    enum class GFXImageFormat : U8;
}

namespace Divide::ImageTools
{
    /// Block formats the encoder can write.
    enum class BlockFormat : U8
    {
        BC1 = 0,
        BC3,
        BC4,
        BC5,
        BC7,
        COUNT
    };

    namespace Names
    {
        static const char* blockFormat[] =
        {
            "BC1", "BC3", "BC4", "BC5", "BC7", "NONE"
        };
    }

    static_assert(std::size( Names::blockFormat ) == to_base( BlockFormat::COUNT ) + 1u);

    struct CompressionSettings
    {
        /// Polled between levels and block batches; returning true abandons the chain and CompressMipChain returns false
        bool (*_stop)() noexcept { nullptr };
        /// The alpha test cutoff that _preserveAlphaCoverage measures coverage at
        F32 _alphaCutoff{ Config::ALPHA_DISCARD_THRESHOLD };
        BlockFormat _format{ BlockFormat::BC7 };
        MipMapFilter _mipFilter{ MipMapFilter::KAISER };
        /// Filter in linear space and weight the BC7 error perceptually, unless alpha holds data
        bool _srgb{ false };
        /// Renormalise the RGB vector of every level
        bool _normalMap{ false };
        /// Weight colour by alpha while filtering, so transparent texels do not bleed into their neighbours
        bool _alphaIsOpacity{ false };
        /// Keep the share of texels at or above _alphaCutoff constant across levels
        bool _preserveAlphaCoverage{ false };
        bool _generateMips{ true };
        /// Trade quality for speed in the BC7 encoder
        bool _fast{ false };
    };

    /// Bytes per 4x4 block
    [[nodiscard]] U8 BlockBytes( BlockFormat format ) noexcept;
    [[nodiscard]] GFXImageFormat ToImageFormat( BlockFormat format ) noexcept;
    /// The encoder used for an ImageOutputFormat, and whether it had to fall back to another format
    [[nodiscard]] BlockFormat ResolveBlockFormat( ImageOutputFormat format, bool& fellBackOut ) noexcept;
    /// As above, except that AUTO keeps only X and Y of a normal map, as BC5. Shaders rebuild Z with decodeNormalMap
    [[nodiscard]] BlockFormat ResolveBlockFormat( const ImportOptions& options, bool& fellBackOut ) noexcept;
    /// The smallest alpha byte an alpha test at cutoff keeps (alpha / 255 >= cutoff). 255 when no byte reaches it
    [[nodiscard]] U8 AlphaTestThreshold( F32 cutoff = Config::ALPHA_DISCARD_THRESHOLD ) noexcept;
    /// Mip levels down to 1 x 1
    [[nodiscard]] U8 FullMipCount( U16 width, U16 height ) noexcept;

    /// Compresses tightly packed RGBA8 texels (width * height * 4 bytes, upload row order) into one block buffer per level.
    /// Returns false on bad input or when settings._stop asks to stop. Thread-safe.
    [[nodiscard]] bool CompressMipChain( std::span<const U8> rgba8, U16 width, U16 height, const CompressionSettings& settings, vector<vector<Byte>>& mipsOut );

    /// Levels 1 down to 1 x 1 as tightly packed RGBA8, filtered exactly as CompressMipChain filters them (coverage, normals,
    /// alpha weighting), so uncompressed uploads match their compressed cache copy. settings._format and _generateMips are ignored.
    [[nodiscard]] bool GenerateLowerMips( std::span<const U8> rgba8, U16 width, U16 height, const CompressionSettings& settings, vector<vector<U8>>& levelsOut );

    /// Decodes one level of blocks to tightly packed RGBA8. BC4 decodes to (r, 0, 0, 255) and BC5 to (r, g, 0, 255).
    [[nodiscard]] bool DecompressBlocks( BlockFormat format, std::span<const Byte> blocks, U16 width, U16 height, std::span<U8> rgba8Out );

    /// Writes a DDS file holding one layer and its levels. sRGB selects the sRGB DXGI format where one exists.
    [[nodiscard]] bool WriteDDS( const ResourcePath& filePath, BlockFormat format, bool srgb, U16 width, U16 height, const vector<vector<Byte>>& mips );

} // namespace Divide::ImageTools

#endif //DVD_UTILITY_TEXTURE_COMPRESSION_H_
