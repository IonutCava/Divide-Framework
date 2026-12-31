/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_UTILITY_IMAGETOOLS_H
#define DVD_UTILITY_IMAGETOOLS_H

#include "ImageToolsFwd.h"

namespace Divide {
namespace ImageTools {

struct LayerData {
    virtual ~LayerData() = default;
    [[nodiscard]] virtual bufferPtr data() const = 0;

    /// Storage size in bytes, including any zero-initialized padding.
    size_t _size = 0u;
    /// width, height and depth
    vec3<U16> _dimensions = { 0, 0, 1 };
};

template<typename T>
struct ImageMip final : LayerData {

    explicit ImageMip(const T* data, size_t len, const U16 width, const U16 height, const U16 depth, const U8 numComponents)
    {
        const size_t requiredElements = to_size(width) * height * depth * numComponents;
        const size_t actualElements = std::max(len, requiredElements);
        const size_t initializedBytes = (len == 0u ? requiredElements : len) * sizeof( T );

        _data.resize(actualElements, T{ 0u });

        if ( data != nullptr )
        {
            std::memcpy( _data.data(), data, initializedBytes );
        }
        else
        {
            std::memset( _data.data(), 0u, initializedBytes );
        }

        _size = actualElements * sizeof( T );
        _dimensions.set(width, height, depth);
    }

    [[nodiscard]] bufferPtr data() const noexcept override { return (bufferPtr)_data.data(); }

protected:
    vector<T> _data;
};

struct ImageLayer {
    template<typename T>
    [[nodiscard]] T* allocateMip(const T* data, size_t len, U16 width, U16 height, U16 depth, const U8 numComponents) {
        DIVIDE_ASSERT(_mips.size() < U8_MAX - 1);

        _mips.emplace_back(std::make_unique<ImageMip<T>>(data, len, width, height, depth, numComponents));
        return static_cast<T*>(_mips.back()->data());
    }

    template<typename T>
    [[nodiscard]] T* allocateMip(const size_t len, const U16 width, const U16 height, const U16 depth, const U8 numComponents) {
        return allocateMip<T>(nullptr, len, width, height, depth, numComponents);
    }

    [[nodiscard]] bufferPtr data(const U8 mip) const {
        if (_mips.size() <= mip) {
            return nullptr;
        }

        return _mips[mip]->data();
    }

    [[nodiscard]] LayerData* getMip(const U8 mip) const {
        if (mip < _mips.size()) {
            return _mips[mip].get();
        }

        return nullptr;
    }

    [[nodiscard]] U8 mipCount() const noexcept {
        return to_U8(_mips.size());
    }

    [[nodiscard]] vector<U8>& decompressedData() noexcept { return _decompressedData; }
    [[nodiscard]] const vector<U8>& decompressedData() const noexcept { return _decompressedData; }

private:
    vector<LayerData_uptr> _mips;
    vector<U8> _decompressedData;
};

[[nodiscard]] bool HaveCompatibleMipChains( const vector<ImageLayer>& layers ) noexcept;

struct CompressionSettings;
enum class BlockFormat : U8;

/// The DDS cache file for a source image: "<source name>.<encoding key>.dds". The key covers the cache and profile versions,
/// cook settings, reference size and the source's content hash (SourceIndex::ContentHash).
[[nodiscard]] string DDSCacheFileName( std::string_view sourceName, const ImportOptions& options, bool srgb, bool sourceHasAlpha, U64 sourceHash, U16 refWidth = 0u, U16 refHeight = 0u );
/// The cache file of an uncompressed cook (16-bit, HDR and requested non-byte formats): "<source name>.<encoding key>.dvdtex".
/// The key includes `_alphaChannelTransparency` because grey-plus-alpha resize filtering depends on it.
[[nodiscard]] string UncompressedCacheFileName( std::string_view sourceName, bool srgb, bool flipRows, bool alphaChannelTransparency, GFXDataFormat requestedFormat, U16 refWidth, U16 refHeight, U64 sourceHash );

struct ImageData final : NonCopyable
{
    void requestedFormat(const GFXDataFormat format) noexcept { _requestedDataFormat = format; }

    [[nodiscard]] bufferPtr data(const U32 layer, const U8 mipLevel) const
    {
        if (layer < _layers.size() &&  mipLevel < mipCount())
        {
            return _layers[layer].data(mipLevel);
        }

        return nullptr;
    }

    [[nodiscard]] const vector<ImageLayer>& imageLayers() const noexcept
    {
        return _layers;
    }

    [[nodiscard]] const vec3<U16>& dimensions(const U32 layer, const U8 mipLevel = 0u) const
    {
        DIVIDE_ASSERT(mipLevel < mipCount());
        DIVIDE_ASSERT(layer < _layers.size());

        return _layers[layer].getMip(mipLevel)->_dimensions;
    }

    /// get the number of pre-loaded mip maps (same number for each layer)
    [[nodiscard]] U8 mipCount() const { return _layers.empty() ? 0u : _layers.front().mipCount(); }
    [[nodiscard]] U16 layerCount() const noexcept { return to_U16(_layers.size()); }
    [[nodiscard]] U8 bpp() const noexcept { return _bpp; }
    [[nodiscard]] const std::string_view name() const noexcept { return _name; }
    [[nodiscard]] GFXImageFormat format() const noexcept { return _format; }

    [[nodiscard]] GFXDataFormat dataType() const noexcept { return _dataType; }
    /// get the texel colour at the specified offset from the origin
    [[nodiscard]] UColour4 getColour(I32 x, I32 y, U32 layer = 0u, U8 mipLevel = 0u, U16 slice = 0u) const;
    void getColour(I32 x, I32 y, U8& r, U8& g, U8& b, U8& a, U32 layer = 0u, U8 mipLevel = 0u, U16 slice = 0u) const;

    void getColourComponent(I32 x, I32 y, U8 comp, U8& c, U32 layer, U8 mipLevel = 0u, U16 slice = 0u) const;
    FORCE_INLINE void getRed(const I32 x, const I32 y, U8& r, const U32 layer, const U8 mipLevel = 0) const { getColourComponent(x, y, 0, r, layer, mipLevel); }
    FORCE_INLINE void getGreen(const I32 x, const I32 y, U8& g, const U32 layer, const U8 mipLevel = 0) const { getColourComponent(x, y, 1, g, layer, mipLevel); }
    FORCE_INLINE void getBlue(const I32 x, const I32 y, U8& b, const U32 layer, const U8 mipLevel = 0) const { getColourComponent(x, y, 2, b, layer, mipLevel); }
    FORCE_INLINE void getAlpha(const I32 x, const I32 y, U8& a, const U32 layer, const U8 mipLevel = 0, const U16 slice = 0u) const { getColourComponent(x, y, 3, a, layer, mipLevel, slice); }

    [[nodiscard]] bool loadFromMemory( std::span<const Byte> data, const vec3<U16>& dimensions, U16 layerCount, U8 numComponents);
    /// Compresses tightly packed RGBA8 texels (width * height * 4 bytes, upload row order) with CompressMipChain and appends them as a new layer.
    /// Every layer must share the first layer's size and block format. Returns false on bad input.
    [[nodiscard]] bool appendCompressedLayer( std::span<const U8> rgba8, U16 width, U16 height, const CompressionSettings& settings );
    /// Decodes a source image as authored, without cooking it. For the cook itself, tools and tests; runtime resources use loadFromFile.
    [[nodiscard]] bool loadUncooked( bool srgb, U16 refWidth, U16 refHeight, const ResourcePath& path, std::string_view name );
    /// Decodes like the first-load upload before a cook finishes, including the mips the options request
    [[nodiscard]] bool loadUncooked( const ImportOptions& options, bool srgb, U16 refWidth, U16 refHeight, const ResourcePath& path, std::string_view name );
    [[nodiscard]] bool loadFromFile(PlatformContext& context, bool srgb, U16 refWidth, U16 refHeight, const ResourcePath& path, std::string_view name);
    [[nodiscard]] bool loadFromFile( PlatformContext& context, bool srgb, U16 refWidth, U16 refHeight, const ResourcePath& path, std::string_view name, ImportOptions& options, bool isRetry = false);
    /// Loads an image that the CPU samples as data, such as a density map. The texels are the same with and without a cache entry:
    /// the entry is uncompressed, and a block-compressed one cooked from the same file for the GPU is ignored.
    [[nodiscard]] bool loadDataMap( PlatformContext& context, const ResourcePath& path, std::string_view name );

    [[nodiscard]] FORCE_INLINE ResourcePath fullPath() const noexcept { return _path / _name; }
    [[nodiscard]] const ResourcePath& decodedPath() const noexcept { return _decodedPath; }

    /// If true, then the source image's alpha channel is used for data and not opacity (so skip mip-filtering for example)
    PROPERTY_RW(bool, ignoreAlphaChannelTransparency, false);
    /// If true, then the source image was probably RGB and we loaded it as RGBA
    PROPERTY_R(bool, hasDummyAlphaChannel, false);
    /// If true, the initial passed in data was either null or the size was 0
    PROPERTY_R(bool, hasDummyData, false);

  protected:
    friend class ImageDataInterface;
    enum class CacheLoadResult : U8
    {
        LOADED,
        /// Unreadable, or written for another encoding or source size: delete it and convert again
        INVALID,
        /// A valid entry whose format or size differs from the layers already loaded; converting again cannot fix it
        LAYER_MISMATCH
    };

    /// Reads a DDS cache file written by WriteDDS. The blocks are already in upload row order.
    [[nodiscard]] CacheLoadResult loadDDSCache(const ResourcePath& path, std::string_view name, BlockFormat expectedFormat, U32 sourceWidth, U32 sourceHeight);
    /// Reads an authored DDS file. BC1 to BC5 blocks keep their compression and levels unless the file must be resized, or
    /// flipped with a level that ends in a partial block row; those decode to RGBA8, and a resize keeps only the first level.
    /// BC7 files that must be flipped are re-encoded.
    /// alphaIsOpacity selects alpha-weighted resizing; data in alpha is resized as an independent channel.
    [[nodiscard]] bool loadDDS(bool srgb, bool alphaIsOpacity, bool flipRows, U16 refWidth, U16 refHeight, const ResourcePath& path, std::string_view name);
    /// Reads an uncompressed cook written by writeUncompressedCache. The entry must hold the expected size and,
    /// unless expectedDataType is COUNT, the expected data type.
    [[nodiscard]] bool loadUncompressedCache( const ResourcePath& path, std::string_view name, U16 expectedWidth, U16 expectedHeight, GFXDataFormat expectedDataType );
    [[nodiscard]] bool writeUncompressedCache( const ResourcePath& filePath, size_t layerIndex ) const;

   private:
    struct LoadingData
    {
        U16 _fileIndex = 0u;
        bool _loadedDDSData = false;
        bool _createdDDSData = false;
        bool _uncompressed = false;
        bool _raw = false;
    };

    /// Decodes and converts source file bytes into a new layer. This is the processed but uncompressed form of a cook
    [[nodiscard]] bool decodeSource( std::span<const U8> source, const ImportOptions& options, bool srgb, bool flipRows, U16 refWidth, U16 refHeight );

    // One entry per array layer; each layer holds its own mip chain.
    vector<ImageLayer> _layers{};
    LoadingData _loadingData{};
    ResourcePath _path{};
    ResourcePath _decodedPath{};
    Str<256> _name{};
    GFXImageFormat _format = GFXImageFormat::COUNT;
    GFXDataFormat _dataType = GFXDataFormat::COUNT;
    /// the image requested data type. COUNT == AUTO
    GFXDataFormat _requestedDataFormat = GFXDataFormat::COUNT;
    U8 _bpp = 0;

    enum class SourceDataType : U8
    {
        BYTE,
        SHORT,
        HALF,
        FLOAT,
        UINT
    } _sourceDataType;
};

/// The mean of an 8-bit image's stored RGB values, in [0, 1] and not decoded from sRGB.
/// Returns false for files stb_image cannot decode, DDS included.
[[nodiscard]] bool AverageColour( const ResourcePath& path, std::string_view name, FColour3& averageOut );
[[nodiscard]] bool AverageColour( const U8* fileData, size_t fileSize, FColour3& averageOut );

/// Decodes an 8-bit image file into tightly packed RGBA8 rows.
/// Returns false for files stb_image cannot decode, DDS included.
[[nodiscard]] bool LoadRGBA8( const ResourcePath& path, std::string_view name, vector<U8>& pixelsOut, U16& widthOut, U16& heightOut, U8* sourceChannelsOut = nullptr );
/// The image's brightness as tightly packed rows. 8-bit images are widened to the full range.
[[nodiscard]] bool LoadGrey16( const ResourcePath& file, vector<U16>& pixelsOut, U16& widthOut, U16& heightOut );

/// Empty if it fails, like the next ones
[[nodiscard]] vector<U16> ResizeGrey16( std::span<const U16> pixels, U16 width, U16 height, U16 newWidth, U16 newHeight );
/// Resizes every channel on its own, alpha included
[[nodiscard]] vector<U8> ResizeRGBA8( std::span<const U8> pixels, U16 width, U16 height, U16 newWidth, U16 newHeight );

/// Resizes a square image that repeats, so its borders still meet
[[nodiscard]] vector<U16> ResizeTileGrey16( std::span<const U16> pixels, U16 side, U16 newSide );
/// Alpha is always linear and on its own
[[nodiscard]] vector<U8> ResizeTileRGBA8( std::span<const U8> pixels, U16 side, U16 newSide, bool isSRGB );

/// The content of an image file. Empty if it fails, or for pixels that don't match the size
[[nodiscard]] vector<Byte> EncodeGrey8PNG( std::span<const U8> pixels, U16 width, U16 height );
[[nodiscard]] vector<Byte> EncodeGrey16PNG( std::span<const U16> pixels, U16 width, U16 height );
[[nodiscard]] vector<Byte> EncodeRGBA8PNG( std::span<const U8> pixels, U16 width, U16 height );
/// Drops alpha
[[nodiscard]] vector<Byte> EncodeRGBA8JPG( std::span<const U8> pixels, U16 width, U16 height );

}  // namespace ImageTools
}  // namespace Divide

#endif //DVD_UTILITY_IMAGETOOLS_H
