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
#ifndef DVD_TEXTURE_H_
#define DVD_TEXTURE_H_

#include "Core/Resources/Headers/Resource.h"
#include "Platform/Video/Headers/TextureData.h"
#include "Platform/Video/Headers/CommandMemory.h"
#include "Platform/Video/Headers/DescriptorSets.h"

#include "Platform/Video/Headers/GraphicsResource.h"
#include "Platform/Video/Textures/Headers/TextureDescriptor.h"

#include "Utility/Headers/ImageTools.h"

namespace Divide
{

class Kernel;
class ResourceCache;
class PlatformContext;

namespace Attorney
{
    class TextureKernel;
    class TextureCacheTestAccess;
};

namespace TypeUtil
{
    [[nodiscard]] const char* WrapModeToString( TextureWrap wrapMode ) noexcept;
    [[nodiscard]] TextureWrap StringToWrapMode( const string& wrapMode );

    [[nodiscard]] const char* TextureFilterToString( TextureFilter filter ) noexcept;
    [[nodiscard]] TextureFilter StringToTextureFilter( const string& filter );

    [[nodiscard]] const char* TextureMipSamplingToString( TextureMipSampling sampling ) noexcept;
    [[nodiscard]] TextureMipSampling StringToTextureMipSampling( const string& sampling );
};

class Texture;

struct TextureLayoutChange
{
    ImageView _targetView;
    ImageUsage _sourceLayout{ ImageUsage::COUNT };
    ImageUsage _targetLayout{ ImageUsage::COUNT };
};

using TextureLayoutChanges = GFX::CommandPayloadVector<TextureLayoutChange, 6>;

[[nodiscard]] bool IsEmpty( const TextureLayoutChanges& changes ) noexcept;

struct TextureUpdateLayout
{
    size_t _rowBytes{ 0u };
    size_t _rowStride{ 0u };
    size_t _sliceStride{ 0u };
    size_t _sourceOffset{ 0u };
    size_t _rowCount{ 0u };
    size_t _stagingSize{ 0u };
    size_t _requiredSize{ 0u };
};

struct TextureTransparencyInfo
{
    static constexpr U8 PIXEL_THRESHOLD = 5u;
    /// Alpha at or below this is not opaque
    static constexpr U8 NON_OPAQUE_ALPHA_MAX = 250u;
    /// Alpha in [PARTIAL_ALPHA_MIN, PARTIAL_ALPHA_MAX] (0.1 to 0.98) is neither close to cut away nor opaque. The band
    /// reaches the non-opaque limit so that a uniform near-opaque alpha blends instead of failing a high cutoff everywhere
    static constexpr U8 PARTIAL_ALPHA_MIN = 26u;
    static constexpr U8 PARTIAL_ALPHA_MAX = NON_OPAQUE_ALPHA_MAX;
    /// The share of visible texels that may hold partial alpha in a cutout: the antialiased rim of a leaf or a fence
    static constexpr F32 CUTOUT_PARTIAL_SHARE = 0.1f;

    void add( const U8 alpha ) noexcept
    {
        if ( alpha <= NON_OPAQUE_ALPHA_MAX && _nonOpaquePixels < PIXEL_THRESHOLD )
        {
            ++_nonOpaquePixels;
        }
        if ( alpha > 1u )
        {
            ++_visiblePixels;
            if ( alpha >= PARTIAL_ALPHA_MIN && alpha <= PARTIAL_ALPHA_MAX )
            {
                ++_partialPixels;
            }
        }
    }

    void merge( const TextureTransparencyInfo& other ) noexcept
    {
        _nonOpaquePixels = to_U8( std::min<U32>( PIXEL_THRESHOLD, to_U32( _nonOpaquePixels ) + other._nonOpaquePixels ) );
        _visiblePixels += other._visiblePixels;
        _partialPixels += other._partialPixels;
    }

    [[nodiscard]] bool hasTransparency() const noexcept { return _nonOpaquePixels >= PIXEL_THRESHOLD && _visiblePixels > 0u; }
    /// Transparent with more partial alpha than an antialiased cutout edge: the texture is meant to be blended
    [[nodiscard]] bool hasTranslucency() const noexcept
    {
        return hasTransparency() && to_D64( _partialPixels ) > to_D64( _visiblePixels ) * CUTOUT_PARTIAL_SHARE;
    }

    U64 _visiblePixels{ 0u };
    U64 _partialPixels{ 0u };
    U8 _nonOpaquePixels{ 0u };
};

[[nodiscard]] bool CheckTextureTransparency( PlatformContext& context, bool inspectAlpha, const ResourcePath& path,
                                             std::string_view name, const ImageTools::ImageData& fileData,
                                             U16 firstLayer, TextureTransparencyInfo& transparency );

/// An API-independent representation of a texture
NOINITVTABLE_CLASS(Texture) : public CachedResource, public GraphicsResource
{
    friend class ResourceCache;
    friend struct ResourceLoader;
    template <typename T>
    friend class ImplResourceLoader;
    friend class Attorney::TextureKernel;
    friend class Attorney::TextureCacheTestAccess;

    public:
        explicit Texture( PlatformContext& context, const ResourceDescriptor<Texture>& descriptor );

        virtual ~Texture() override;

        static void OnStartup();
        static void OnShutdown() noexcept;
        [[nodiscard]] static bool UseTextureDDSCache() noexcept;
        [[nodiscard]] static Handle<Texture> DefaultTexture2D() noexcept;
        [[nodiscard]] static Handle<Texture> DefaultTexture2DArray() noexcept;
        /// The image in Paths::g_texturesLocation that replaces a missing or unreadable texture file
        [[nodiscard]] static const Str<64>& MissingTextureFileName() noexcept { return s_missingTextureFileName; }
        [[nodiscard]] static Handle<Texture> DefaultTexture( TextureType type, GFXDataFormat sampledDataType, bool depth ) noexcept;
        [[nodiscard]] static TextureDescriptor DefaultTextureDescriptor( TextureType type, GFXDataFormat sampledDataType, bool depth ) noexcept;
        [[nodiscard]] static const SamplerDescriptor DefaultSampler() noexcept;
        [[nodiscard]] static U8 GetBytesPerPixel( GFXDataFormat format, GFXImageFormat baseFormat, GFXImagePacking packing ) noexcept;
        [[nodiscard]] static bool HasValidFileLayerCount( const TextureDescriptor& descriptor, U16 imageLayers ) noexcept;
        [[nodiscard]] static U16 TextureLayersForImageLayers( TextureType type, U16 imageLayers ) noexcept;
        [[nodiscard]] static U16 ResolveMipCount( const vec3<U16>& dimensions, MipMappingState state, U16 suppliedMipCount ) noexcept;
        [[nodiscard]] static bool GetViewLayerRange( TextureType sourceType, TextureType targetType, U16 textureLayers,
                                                     SubRange requested, SubRange& rangeOut ) noexcept;
        /// textureLayers counts whole cubes for cube arrays, like the layer ranges of the texture commands.
        [[nodiscard]] static bool CoversAllLayers( U16 textureLayers, SubRange requested ) noexcept;

        /// API-dependent loading function that uploads ptr data to the GPU using the specified parameters
        ImageUsage createWithData( const ImageTools::ImageData& imageData, const PixelAlignment& pixelUnpackAlignment );
        ImageUsage createWithData( std::span<const Byte> data, const vec3<U16>& dimensions, const PixelAlignment& pixelUnpackAlignment);

        /// Update one mip of an initialized, shader-readable texture with _allowRegionUpdates enabled.
        /// Coordinates are local to targetMipLevel; z selects slices (3D) or layers/faces (arrays/cubes).
        /// 1D textures use y = 0 and range.y = 1, including arrays whose layers are selected with z.
        /// PixelAlignment describes the source buffer, not the destination: rowLength/skipPixels are in
        /// texels, skipRows is in rows. The span must include all addressed bytes, including skips/padding.
        /// BC updates require block-aligned offsets/extents (except at mip edges) and tightly packed blocks.
        /// Vulkan CPU uploads support colour textures, not multisampled or depth/stencil images.
        /// Other mips/layers and pixels outside the region are preserved; mipmaps are not regenerated.
        /// Call before recording draws that sample the texture; empty data or zero extents are no-ops.
        void replaceData( std::span<const Byte> data, const vec3<U16>& offset, const vec3<U16>& range, const U16 targetMipLevel, const PixelAlignment& pixelUnpackAlignment );

        [[nodiscard]] static bool IsValidUpdateRegion( TextureType type, const vec3<U16>& dimensions, U16 layers, U16 mipCount, U16 targetMip,
                                                      const vec3<U16>& offset, const vec3<U16>& range ) noexcept;
        [[nodiscard]] static bool GetUpdateLayout( const TextureDescriptor& descriptor, const vec3<U16>& range,
                                                  const PixelAlignment& alignment, TextureUpdateLayout& layout ) noexcept;

        void setSampleCount( U8 newSampleCount );

        [[nodiscard]] ImageView getView() const noexcept;
        [[nodiscard]] ImageView getView( TextureType targetType ) const noexcept;
        [[nodiscard]] ImageView getView( SubRange mipRange ) const noexcept;
        [[nodiscard]] ImageView getView( SubRange mipRange, SubRange layerRange ) const noexcept;
        [[nodiscard]] ImageView getView( TextureType targetType, SubRange mipRange ) const noexcept;
        [[nodiscard]] ImageView getView( TextureType targetType, SubRange mipRange, SubRange layerRange/*offset, count*/ ) const noexcept;

        ///Requires an exact mip level. ALL_MIPS will not work here! It will return an empty result if ALL_MIPS is used.
        [[nodiscard]] virtual ImageReadbackData readData(U16 mipLevel, const PixelAlignment& pixelPackAlignment) const = 0;

        PROPERTY_R( TextureDescriptor, descriptor );
        PROPERTY_R( U16, mipCount, 1u );
        /// Texture width as returned by STB/DDS loader
        PROPERTY_R( U16, width, 0u );
        /// Texture height as returned by STB/DDS loader
        PROPERTY_R( U16, height, 0u );
        /// Depth for TEXTURE_3D
        PROPERTY_R( U16, depth, 1u );
        /// Layer count for array textures and cubemaps
        PROPERTY_R( U16, layerCount, 1u );
        /// True when the inspected alpha contains a meaningful partially transparent value.
        PROPERTY_R( bool, hasTranslucency, false );
        /// True when the inspected alpha contains a meaningful non-opaque region.
        PROPERTY_R( bool, hasTransparency, false );
        PROPERTY_R( bool, loadedFromFile, false );
        /// True if the file couldn't be read, so that the texture shows MissingTextureFileName() instead
        PROPERTY_R( bool, isPlaceholder, false );
        [[nodiscard]] U8 numChannels() const noexcept;

        bool load( PlatformContext& context ) override;
        bool postLoad() override;
     protected:
        bool loadFile( const ResourcePath& path, std::string_view name, ImageTools::ImageData& fileData, TextureTransparencyInfo& transparency, bool decodedOnly );
        virtual bool loadInternal();

        void validateDescriptor( bool makeImmutable, U16 suppliedMipCount );

        virtual void loadDataInternal( const ImageTools::ImageData& imageData, const PixelAlignment& pixelUnpackAlignment ) = 0;
        virtual void loadDataInternal( std::span<const Byte> data, U16 targetMip, const vec3<U16>& offset, const vec3<U16>& dimensions, const PixelAlignment& pixelUnpackAlignment ) = 0;
        virtual ImageUsage prepareTextureData( const vec3<U16>& dimensions, U16 layers, bool makeImmutable, U16 suppliedMipCount = 0u );
        virtual void submitTextureData(ImageUsage& crtUsageInOut);

    protected:
        void createDefaultData();

        struct DefaultViewCacheState
        {
            ImageViewDescriptor _descriptor{};
            TextureType _texType{ TextureType::COUNT };
            U16 _mipCount{ U16_MAX };
            U16 _layerCount{ U16_MAX };
        };

        mutable ImageView _defaultViewCache{};
        mutable DefaultViewCacheState _defaultViewCacheState{};
        mutable bool _defaultViewCacheValid{ false };

        static bool s_useDDSCache;
        static SamplerDescriptor s_defaultSampler;
        static Handle<Texture> s_defaultTexture2D;
        static Handle<Texture> s_defaultTexture2DArray;
        static std::array<Handle<Texture>, to_base( TextureType::COUNT ) * 4u> s_defaultTextures;
        static Str<64> s_missingTextureFileName;
};

namespace Attorney
{
    class TextureKernel
    {
        protected:
        static void UseTextureDDSCache( const bool state ) noexcept
        {
            Texture::s_useDDSCache = state;
        }

        friend class Divide::Kernel;
    };
}

};  // namespace Divide
#endif // DVD_TEXTURE_H_
