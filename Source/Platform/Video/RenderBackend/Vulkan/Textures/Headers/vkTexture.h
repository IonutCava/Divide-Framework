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
#ifndef VK_TEXTURE_H
#define VK_TEXTURE_H

#include "Platform/Video/Textures/Headers/Texture.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkMemAllocatorInclude.h"

namespace Divide
{
    struct AllocatedImage : private NonCopyable
    {
        ~AllocatedImage();

        VkImage _image{ VK_NULL_HANDLE };
        VmaAllocation _allocation{ VK_NULL_HANDLE };
        VmaAllocationInfo _allocInfo{};
    };

    FWD_DECLARE_MANAGED_STRUCT( AllocatedImage );
    FWD_DECLARE_MANAGED_STRUCT( VMABuffer );

    /// Vulkan objects reused by repeated smoke frame captures, so a capture does not recreate them or reallocate pixels
    struct VKSmokeReadback : private NonCopyable
    {
        ~VKSmokeReadback();
        void destroy( VkDevice device ) noexcept;

        VMABuffer_uptr _staging;
        size_t _byteCount{ 0u };
        VkCommandPool _pool{ VK_NULL_HANDLE };
        VkCommandBuffer _commandBuffer{ VK_NULL_HANDLE };
        VkFence _fence{ VK_NULL_HANDLE };
    };

    class vkTexture final : public Texture
    {
    public:
        /// The only accesses an image barrier may name on the side whose layout is VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL
        static constexpr VkAccessFlags2 READ_ONLY_LAYOUT_ACCESS_MASK = VK_ACCESS_2_INPUT_ATTACHMENT_READ_BIT
                                                                     | VK_ACCESS_2_SHADER_READ_BIT
                                                                     | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT
                                                                     | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                                                                     | VK_ACCESS_2_SHADER_SAMPLED_READ_BIT
                                                                     | VK_ACCESS_2_SHADER_STORAGE_READ_BIT;

        enum class TransitionType : U8
        {
            UNDEFINED_TO_COLOUR_ATTACHMENT = 0,
            UNDEFINED_TO_DEPTH_ATTACHMENT,
            SHADER_READ_TO_COLOUR_ATTACHMENT,
            SHADER_READ_TO_DEPTH_ATTACHMENT,
            COLOUR_ATTACHMENT_TO_SHADER_READ,
            DEPTH_ATTACHMENT_TO_SHADER_READ,
            COLOUR_ATTACHMENT_TO_SHADER_WRITE,
            DEPTH_ATTACHMENT_TO_SHADER_WRITE,
            COLOUR_ATTACHMENT_TO_SHADER_READ_WRITE,
            DEPTH_ATTACHMENT_TO_SHADER_READ_WRITE,
            UNDEFINED_TO_SHADER_READ,
            UNDEFINED_TO_SHADER_READ_WRITE,
            SHADER_WRITE_TO_SHADER_READ,
            UNDEFINED_TO_SHADER_WRITE,
            SHADER_READ_TO_SHADER_WRITE,
            SHADER_READ_TO_SHADER_READ_WRITE,
            SHADER_READ_WRITE_TO_SHADER_READ,
            SHADER_READ_TO_BLIT_READ,
            SHADER_READ_TO_BLIT_WRITE,
            BLIT_READ_TO_SHADER_READ,
            BLIT_WRITE_TO_SHADER_READ,
            UNDEFINED_TO_COPY_WRITE,
            SHADER_READ_TO_COPY_WRITE,
            SHADER_READ_WRITE_TO_COPY_WRITE,
            SHADER_READ_TO_COPY_READ,
            COPY_READ_TO_SHADER_READ,
            COPY_READ_TO_SHADER_READ_WRITE,
            COPY_WRITE_TO_SHADER_READ,
            COPY_WRITE_TO_SHADER_READ_WRITE,
            SHADER_READ_WRITE_TO_COPY_READ,
            COPY_WRITE_TO_COPY_READ,
            COPY_READ_TO_COPY_WRITE,
            ATTACHMENT_TO_BLIT_READ_COLOUR,
            ATTACHMENT_TO_BLIT_READ_DEPTH,
            ATTACHMENT_TO_BLIT_WRITE_COLOUR,
            ATTACHMENT_TO_BLIT_WRITE_DEPTH,
            BLIT_READ_TO_ATTACHMENT_COLOUR,
            BLIT_READ_TO_ATTACHMENT_DEPTH,
            BLIT_WRITE_TO_ATTACHMENT_COLOUR,
            BLIT_WRITE_TO_ATTACHMENT_DEPTH,
            COUNT
        };

        struct Names {
            static constexpr const char* transitionType[] = {
                "UNDEFINED_TO_COLOUR_ATTACHMENT",
                "UNDEFINED_TO_DEPTH_ATTACHMENT",
                "SHADER_READ_TO_COLOUR_ATTACHMENT",
                "SHADER_READ_TO_DEPTH_ATTACHMENT",
                "COLOUR_ATTACHMENT_TO_SHADER_READ",
                "DEPTH_ATTACHMENT_TO_SHADER_READ",
                "COLOUR_ATTACHMENT_TO_SHADER_WRITE",
                "DEPTH_ATTACHMENT_TO_SHADER_WRITE",
                "COLOUR_ATTACHMENT_TO_SHADER_READ_WRITE",
                "DEPTH_ATTACHMENT_TO_SHADER_READ_WRITE",
                "UNDEFINED_TO_SHADER_READ",
                "UNDEFINED_TO_SHADER_READ_WRITE",
                "SHADER_WRITE_TO_SHADER_READ",
                "UNDEFINED_TO_SHADER_WRITE",
                "SHADER_READ_TO_SHADER_WRITE",
                "SHADER_READ_TO_SHADER_READ_WRITE",
                "SHADER_READ_WRITE_TO_SHADER_READ",
                "SHADER_READ_TO_BLIT_READ",
                "SHADER_READ_TO_BLIT_WRITE",
                "BLIT_READ_TO_SHADER_READ",
                "BLIT_WRITE_TO_SHADER_READ",
                "UNDEFINED_TO_COPY_WRITE",
                "SHADER_READ_TO_COPY_WRITE",
                "SHADER_READ_WRITE_TO_COPY_WRITE",
                "SHADER_READ_TO_COPY_READ",
                "COPY_READ_TO_SHADER_READ",
                "COPY_READ_TO_SHADER_READ_WRITE",
                "COPY_WRITE_TO_SHADER_READ",
                "COPY_WRITE_TO_SHADER_READ_WRITE",
                "SHADER_READ_WRITE_TO_COPY_READ",
                "COPY_WRITE_TO_COPY_READ",
                "COPY_READ_TO_COPY_WRITE",
                "ATTACHMENT_TO_BLIT_READ_COLOUR",
                "ATTACHMENT_TO_BLIT_READ_DEPTH",
                "ATTACHMENT_TO_BLIT_WRITE_COLOUR",
                "ATTACHMENT_TO_BLIT_WRITE_DEPTH",
                "BLIT_READ_TO_ATTACHMENT_COLOUR",
                "BLIT_READ_TO_ATTACHMENT_DEPTH",
                "BLIT_WRITE_TO_ATTACHMENT_COLOUR",
                "BLIT_WRITE_TO_ATTACHMENT_DEPTH",
                "UNKNOWN"
            };

            static_assert(std::size(transitionType) == to_base(TransitionType::COUNT) + 1u, "TransitionType name array out of sync!");
        };

        struct CachedImageView
        {
            struct Descriptor final : Hashable
            {
                ImageSubRange _subRange{};
                VkFormat _format{ VK_FORMAT_MAX_ENUM };
                TextureType _type{ TextureType::COUNT };
                ImageUsage _usage{ ImageUsage::COUNT };
                bool _resolveTarget{false};
                [[nodiscard]] size_t getHash() const noexcept override;

            } _descriptor;
            VkImageView _view{VK_NULL_HANDLE};
        };

        struct InitialClearPlan
        {
            VkImageSubresourceRange _range{};
            VkClearColorValue _colour{};
            VkClearDepthStencilValue _depthStencil{ 1.f, 0u };
            bool _isDepthStencil{ false };
        };

        vkTexture( PlatformContext& context, const ResourceDescriptor<Texture>& descriptor );
        virtual ~vkTexture() override;

        bool unload() override;

        void clearData( VkCommandBuffer cmdBuffer, const UColour4& clearColour, SubRange layerRange, U16 mipLevel ) const noexcept;
        void generateMipmaps( VkCommandBuffer cmdBuffer, U16 baseLevel, U16 baseLayer, U16 layerCount, ImageUsage crtUsage );

        PROPERTY_R( AllocatedImage_uptr, image, nullptr );
        PROPERTY_R_IW( VkImageType, vkType, VK_IMAGE_TYPE_MAX_ENUM );
        PROPERTY_R_IW( VkFormat, vkFormat, VK_FORMAT_MAX_ENUM );
        PROPERTY_R_IW( VkSampleCountFlagBits, sampleFlagBits, VK_SAMPLE_COUNT_1_BIT );

        [[nodiscard]] static constexpr VmaAllocationCreateInfo ImageAllocationInfo() noexcept
        {
            VmaAllocationCreateInfo info{};
            info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
            info.priority = 1.f;
            return info;
        }

        [[nodiscard]] static constexpr bool SupportsSmokeReadback( const VkFormat format,
                                                                   const VkSampleCountFlagBits samples,
                                                                   const U32 layers,
                                                                   const U32 depth ) noexcept
        {
            return samples == VK_SAMPLE_COUNT_1_BIT && layers == 1u && depth == 1u &&
                   ( format == VK_FORMAT_R8G8B8A8_UNORM || format == VK_FORMAT_R8G8B8A8_SRGB ||
                     format == VK_FORMAT_B8G8R8A8_UNORM || format == VK_FORMAT_B8G8R8A8_SRGB );
        }

        [[nodiscard]] ImageReadbackData readData(U16 mipLevel, const PixelAlignment& pixelPackAlignment) const noexcept override;
        /// Records a copy of one mip level into a host-visible buffer and describes it in layoutOut. Pass both to ResolveReadback
        /// once the command buffer has completed on the GPU.
        [[nodiscard]] VMABuffer_uptr recordReadback( VkCommandBuffer cmdBuffer, U16 mipLevel, ImageReadbackData& layoutOut ) const;
        static void ResolveReadback( const VMABuffer& staging, ImageReadbackData& dataInOut );
        [[nodiscard]] ImageReadbackData readDataForSmoke() const noexcept;
        /// Reads the colour image into dataInOut, creating readback's objects on first use and reusing them while the size is unchanged
        void readDataForSmoke( VKSmokeReadback& readback, ImageReadbackData& dataInOut ) const noexcept;
        [[nodiscard]] VkImageView getImageView( const CachedImageView::Descriptor& descriptor ) const;

        [[nodiscard]] static VkImageAspectFlags GetAspectFlags( const TextureDescriptor& descriptor ) noexcept;
        /// Attachment views of depth-stencil images cover both aspects; every other view (sampling, storage) reads depth only.
        [[nodiscard]] static VkImageAspectFlags GetViewAspectFlags( const TextureDescriptor& descriptor, ImageUsage viewUsage ) noexcept;
        [[nodiscard]] static VkImageSubresourceRange GetViewSubresourceRange( TextureType targetType, const ImageSubRange& range,
                                                                             VkImageAspectFlags aspect ) noexcept;
        [[nodiscard]] static ImageUsage InitialUsage( const TextureDescriptor& descriptor ) noexcept;
        [[nodiscard]] static InitialClearPlan MakeInitialClearPlan( const TextureDescriptor& descriptor, bool reverseDepth = Config::Depth::REVERSE_Z ) noexcept;

        static void Copy( VkCommandBuffer cmdBuffer, const vkTexture* source, const U8 sourceSamples, const vkTexture* destination, const U8 destinationSamples, CopyTexParams params );

        struct StagingRegion
        {
            size_t _batch{ 0u };
            size_t _offset{ 0u };
        };

        struct StagingPlan
        {
            vector<StagingRegion> _regions;
            vector<size_t> _batchSizes;
        };

        /// Gives every region its own aligned byte range in a staging batch, starting a new batch when the next region would
        /// push the current one past maxBatchSize. A region larger than maxBatchSize gets a batch of its own.
        [[nodiscard]] static StagingPlan PlanStagingBatches( std::span<const size_t> regionSizes, size_t maxBatchSize, size_t offsetAlignment );

        /// Staging offset alignment for vkCmdCopyBufferToImage: a multiple of both the texel size and 4 bytes.
        [[nodiscard]] static size_t StagingOffsetAlignment( size_t bytesPerTexel ) noexcept;

        [[nodiscard]] bool usesDepthSliceBarriers() const noexcept;

        [[nodiscard]] static constexpr U32 MipDimension( const U32 baseDimension, const U32 mipLevel ) noexcept
        {
            return std::max( 1u, baseDimension >> mipLevel );
        }

        /// Narrows `layers` to the one mip level a barrier transitions. With maintenance9 the layers of a 3D image
        /// created 2D-array compatible are its depth slices (`barriersNameDepthSlices`), and a mip level has fewer of
        /// them than the base level. Those barriers name the level's own slice count instead of
        /// VK_REMAINING_ARRAY_LAYERS: synchronisation validation sizes the remaining layers by the base depth, so the
        /// range it tracks for a smaller level would run past the image into the next one.
        [[nodiscard]] static constexpr VkImageSubresourceRange MipBarrierRange( VkImageSubresourceRange layers,
                                                                                const U32 mipLevel,
                                                                                const bool barriersNameDepthSlices,
                                                                                const U32 baseDepth ) noexcept
        {
            layers.baseMipLevel = mipLevel;
            layers.levelCount   = 1u;
            if ( barriersNameDepthSlices )
            {
                layers.baseArrayLayer = 0u;
                layers.layerCount     = MipDimension( baseDepth, mipLevel );
            }
            return layers;
        }

        /// Copy and blit regions of a 3D image always name its one array layer. The region's Z coordinates select slices.
        [[nodiscard]] static constexpr VkImageSubresourceLayers TransferSubresource( const VkImageSubresourceRange range,
                                                                                     const bool is3D ) noexcept
        {
            return { range.aspectMask, range.baseMipLevel, is3D ? 0u : range.baseArrayLayer, is3D ? 1u : range.layerCount };
        }

        /// Transition the slices touched by a copy when barriers name depth slices, or else the copy's array layers.
        /// Without maintenance9 a 3D image's one layer is named as VK_REMAINING_ARRAY_LAYERS: the validation layer
        /// warns that a count of 1 would mean a single slice once maintenance9 is enabled.
        [[nodiscard]] static constexpr VkImageSubresourceRange CopyBarrierRange( const VkImageSubresourceLayers subresource,
                                                                                 const bool is3D,
                                                                                 const bool barriersNameDepthSlices,
                                                                                 const U32 firstSlice,
                                                                                 const U32 sliceCount ) noexcept
        {
            VkImageSubresourceRange range
            {
                .aspectMask     = subresource.aspectMask,
                .baseMipLevel   = subresource.mipLevel,
                .levelCount     = 1u,
                .baseArrayLayer = subresource.baseArrayLayer,
                .layerCount     = subresource.layerCount
            };
            if ( barriersNameDepthSlices )
            {
                range.baseArrayLayer = firstSlice;
                range.layerCount     = sliceCount;
            }
            else if ( is3D )
            {
                range.baseArrayLayer = 0u;
                range.layerCount     = VK_REMAINING_ARRAY_LAYERS;
            }
            return range;
        }

        /// Clear commands address ordinary array layers and clear the full depth of each 3D mip, so a 3D image's
        /// barrier covers every slice: its one layer as VK_REMAINING_ARRAY_LAYERS across the cleared mips, narrowed to
        /// one cleared mip's own slices when barriers name depth slices.
        [[nodiscard]] static constexpr VkImageSubresourceRange ClearBarrierRange( VkImageSubresourceRange clearRange,
                                                                                  const bool is3D,
                                                                                  const bool barriersNameDepthSlices,
                                                                                  const U32 baseDepth ) noexcept
        {
            if ( is3D )
            {
                clearRange.baseArrayLayer = 0u;
                clearRange.layerCount     = VK_REMAINING_ARRAY_LAYERS;
            }
            return clearRange.levelCount == 1u
                ? MipBarrierRange( clearRange, clearRange.baseMipLevel, barriersNameDepthSlices, baseDepth )
                : clearRange;
        }

        struct NamedVKImage
        {
            VkImage _image{VK_NULL_HANDLE};
            std::string_view _name{};
            const bool _isResolveImage{false};
        };

        static void TransitionTexture( TransitionType type, const VkImageSubresourceRange& subresourceRange, NamedVKImage image, VkImageMemoryBarrier2& memBarrier );
        static void FlushPipelineBarrier(VkCommandBuffer cmdBuffer, TransitionType type, const VkImageSubresourceRange& subresourceRange, NamedVKImage image );
        static void FlushPipelineBarriers(VkCommandBuffer cmdBuffer, VkDependencyInfo& pDependencyInfo);

    private:
        void loadDataInternal( const ImageTools::ImageData& imageData, const PixelAlignment& pixelUnpackAlignment ) override;
        void loadDataInternal( const std::span<const Byte> data, U16 targetMip, const vec3<U16>& offset, const vec3<U16>& dimensions, const PixelAlignment& pixelUnpackAlignment ) override;
        ImageUsage prepareTextureData( const vec3<U16>& dimensions, U16 layers, bool makeImmutable, U16 suppliedMipCount ) override;
        void clearDataInternal( const UColour4& clearColour, U16 level, bool clearRect, const int4& rectToClear, int2 depthRange ) const;
        void clearImageViewCache();
        void submitTextureData(ImageUsage& crtUsageInOut) override;

        void loadDataInternal( const Byte* data, size_t size, U16 targetMip, const vec3<U16>& offset, const vec3<U16>& dimensions, const PixelAlignment& pixelUnpackAlignment );
    private:
        struct Mip
        {
            vec3<U16> _dimensions{};
            size_t _size{0u};
        };

        mutable hashMap<size_t, CachedImageView> _imageViewCache;
        vector<vector<Mip>> _mipData;
        VkImageUsageFlags _createdImageUsageMask{ VK_IMAGE_USAGE_FLAG_BITS_MAX_ENUM };
        U8 _testRefreshCounter { 0u };
    };

} //namespace Divide

#endif //VK_TEXTURE_H
