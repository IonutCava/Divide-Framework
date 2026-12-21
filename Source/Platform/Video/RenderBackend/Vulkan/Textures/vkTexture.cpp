// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/vkTexture.h"

#include "Utility/Headers/Localization.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/DepthConvention.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/VKWrapper.h"
#include "Platform/Video/RenderBackend/Vulkan/Buffers/Headers/vkBufferImpl.h" //For staging buffers

#include <glm/gtc/packing.hpp>

namespace Divide
{
    constexpr bool ENABLED_DEBUG_PRINTING = false;

    namespace
    {
        void FlushStagingBuffer( const VMABuffer& stagingBuffer, const size_t size )
        {
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            if ( VK_API::GetStateTracker()._allocatorInstance._allocator != nullptr )
            {
                VK_CHECK( vmaFlushAllocation( *VK_API::GetStateTracker()._allocatorInstance._allocator, stagingBuffer._allocation, 0u, size ) );
            }
        }

        VkFlags GetFlagForUsage( const ImageUsage usage , const TextureDescriptor& descriptor) noexcept
        {
            DIVIDE_GPU_ASSERT(usage != ImageUsage::COUNT);

            const bool multisampled = descriptor._msaaSamples > 0u;
            const bool compressed = IsCompressed( descriptor._baseFormat );
            const bool isDepthTexture = IsDepthTexture( descriptor._packing );
            const bool canUseStorage = !multisampled && !compressed && !isDepthTexture;

            VkFlags ret = (usage != ImageUsage::SHADER_WRITE ? VK_IMAGE_USAGE_SAMPLED_BIT : VK_FLAGS_NONE);

            switch ( usage )
            {
                case ImageUsage::SHADER_READ_WRITE:
                case ImageUsage::SHADER_WRITE: 
                {
                    DIVIDE_GPU_ASSERT(canUseStorage);
                    ret |= VK_IMAGE_USAGE_STORAGE_BIT;
                } break;

                case ImageUsage::RT_COLOUR_ATTACHMENT: 
                case ImageUsage::RT_DEPTH_ATTACHMENT:
                case ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT:
                {
                    ret |=  VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
                    ret |= ( usage == ImageUsage::RT_COLOUR_ATTACHMENT 
                                    ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                                    : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT);
                    
                } break;

                case ImageUsage::UNDEFINED:
                case ImageUsage::SHADER_READ:
                case ImageUsage::RT_RESOLVE_TARGET:
                case ImageUsage::CPU_READ:
                    break;
                case ImageUsage::COUNT:
                default:
                    DIVIDE_UNEXPECTED_CALL();
            }

            if ( descriptor._allowRegionUpdates )
            {
                ret |= VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            }

            return ret;
        }

        struct CopyImage
        {
            vkTexture::NamedVKImage _namedImage{};
            VkImageAspectFlags _aspect{ 0u };
            bool _is3D{ false };
            bool _usesDepthSliceBarriers{ false };
            bool _usesGeneralLayout{ false };
        };

        void CopyInternal( VkCommandBuffer cmdBuffer, const CopyImage& source, const CopyImage& destination, const CopyTexParams& params )
        {
            PROFILE_VK_EVENT_AUTO_AND_CONTEXT( cmdBuffer );

            const U32 layerCount = params._layerRange.count == ALL_LAYERS ? VK_REMAINING_ARRAY_LAYERS : params._layerRange.count;
            const VkImageSubresourceRange sourceRange{ source._aspect, params._sourceMipLevel, 1u, params._layerRange.offset, layerCount };
            const VkImageSubresourceRange destinationRange{ destination._aspect, params._targetMipLevel, 1u, params._layerRange.offset, layerCount };

            VkImageCopy region{};
            region.srcSubresource = vkTexture::TransferSubresource( sourceRange, source._is3D );
            region.dstSubresource = vkTexture::TransferSubresource( destinationRange, destination._is3D );
            region.srcOffset      = { to_I32( params._sourceCoords.x ), to_I32( params._sourceCoords.y ), params._depthRange.offset };
            region.dstOffset      = { to_I32( params._targetCoords.x ), to_I32( params._targetCoords.y ), 0 };
            region.extent         = { params._dimensions.width, params._dimensions.height, params._depthRange.count };

            const VkImageSubresourceRange sourceBarrier = vkTexture::CopyBarrierRange( region.srcSubresource,
                                                                                       source._is3D,
                                                                                       source._usesDepthSliceBarriers,
                                                                                       to_U32( region.srcOffset.z ),
                                                                                       region.extent.depth );
            const VkImageSubresourceRange destinationBarrier = vkTexture::CopyBarrierRange( region.dstSubresource,
                                                                                            destination._is3D,
                                                                                            destination._usesDepthSliceBarriers,
                                                                                            to_U32( region.dstOffset.z ),
                                                                                            region.extent.depth );

            VkDependencyInfo dependencyInfo = vk::dependencyInfo();
            std::array<VkImageMemoryBarrier2, 2> imageBarriers{};
            dependencyInfo.imageMemoryBarrierCount = to_U32( imageBarriers.size() );
            dependencyInfo.pImageMemoryBarriers   = imageBarriers.data();

            vkTexture::TransitionTexture(
                source._usesGeneralLayout ? vkTexture::TransitionType::SHADER_READ_WRITE_TO_COPY_READ : vkTexture::TransitionType::SHADER_READ_TO_COPY_READ,
                sourceBarrier,
                source._namedImage,
                imageBarriers[0]
            );

            vkTexture::TransitionTexture(
                destination._usesGeneralLayout ? vkTexture::TransitionType::SHADER_READ_WRITE_TO_COPY_WRITE : vkTexture::TransitionType::SHADER_READ_TO_COPY_WRITE,
                destinationBarrier,
                destination._namedImage,
                imageBarriers[1]
            );

            vkTexture::FlushPipelineBarriers( cmdBuffer, dependencyInfo );

            VK_PROFILE( vkCmdCopyImage, cmdBuffer,
                                        source._namedImage._image,
                                        VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                        destination._namedImage._image,
                                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                        1u,
                                        &region );

            vkTexture::TransitionTexture(
                source._usesGeneralLayout ? vkTexture::TransitionType::COPY_READ_TO_SHADER_READ_WRITE : vkTexture::TransitionType::COPY_READ_TO_SHADER_READ,
                sourceBarrier,
                source._namedImage,
                imageBarriers[0]
            );

            vkTexture::TransitionTexture(
                destination._usesGeneralLayout ? vkTexture::TransitionType::COPY_WRITE_TO_SHADER_READ_WRITE : vkTexture::TransitionType::COPY_WRITE_TO_SHADER_READ,
                destinationBarrier,
                destination._namedImage,
                imageBarriers[1]
            );

            vkTexture::FlushPipelineBarriers( cmdBuffer, dependencyInfo );
        }
    }

    AllocatedImage::~AllocatedImage()
    {
        if ( _image != VK_NULL_HANDLE )
        {
            VK_API::RegisterCustomAPIDelete( [img = _image, alloc = _allocation]( [[maybe_unused]] VkDevice device )
                                             {
                                                 LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
                                                 vmaDestroyImage( *VK_API::GetStateTracker()._allocatorInstance._allocator, img, alloc );
                                             }, true );
        }
    }

    size_t vkTexture::CachedImageView::Descriptor::getHash() const noexcept
    {
        _hash = 1337;
        Util::Hash_combine( _hash,
                            _subRange._layerRange._offset,
                            _subRange._layerRange._count,
                            _subRange._mipLevels._offset,
                            _subRange._mipLevels._count,
                            _format,
                            _type,
                            _usage,
                            _resolveTarget);
        return _hash;
    }


    VkImageAspectFlags vkTexture::GetAspectFlags( const TextureDescriptor& descriptor ) noexcept
    {
        const bool hasDepthStencil = descriptor._packing == GFXImagePacking::DEPTH_STENCIL;
        const bool hasDepth = IsDepthTexture( descriptor._packing );

        return hasDepth ? VK_IMAGE_ASPECT_DEPTH_BIT | (hasDepthStencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0u)
                        : VK_IMAGE_ASPECT_COLOR_BIT;
    }

    VkImageAspectFlags vkTexture::GetViewAspectFlags( const TextureDescriptor& descriptor, const ImageUsage viewUsage ) noexcept
    {
        const VkImageAspectFlags aspect = GetAspectFlags( descriptor );
        if ( (aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0u && viewUsage != ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT )
        {
            return VK_IMAGE_ASPECT_DEPTH_BIT;
        }

        return aspect;
    }

    vkTexture::vkTexture( PlatformContext& context, const ResourceDescriptor<Texture>& descriptor )
        : Texture( context, descriptor )
    {
    }

    vkTexture::~vkTexture()
    {
        clearImageViewCache();
    }

    void vkTexture::clearImageViewCache()
    {
        if ( !_imageViewCache.empty() )
        {
            for ( const auto& [_, imageView] : _imageViewCache )
            {
                VK_API::RegisterCustomAPIDelete( [view = imageView._view]( VkDevice device )
                                                 {
                                                     vkDestroyImageView( device, view, nullptr );
                                                 }, true );
            }
            _imageViewCache.clear();
        }
    }

    bool vkTexture::unload()
    {
        clearImageViewCache();
        return Texture::unload();
    }

    void vkTexture::generateMipmaps( VkCommandBuffer cmdBuffer, const U16 baseLevel, U16 baseLayer, U16 layerCount, const ImageUsage crtUsage )
    {
        PROFILE_VK_EVENT_AUTO_AND_CONTEXT( cmdBuffer );

        if constexpr (ENABLED_DEBUG_PRINTING)
        {
            Console::d_errorfn("vkTexture::generateMipmaps [ {} ]!", resourceName().c_str());
        }

        const Configuration& config = _context.context().config();

        VK_API::PushDebugMessage( config, cmdBuffer, "vkTexture::generateMipmaps");

        if ( IsCubeTexture( _descriptor._texType ) )
        {
            baseLayer *= 6u;
            if ( layerCount != ALL_LAYERS )
            {
                layerCount *= 6u;
            }
        }

        const NamedVKImage namedImage{ image()->_image, resourceName().c_str(), HasUsageFlagSet(descriptor(), ImageUsage::RT_RESOLVE_TARGET) };

        VkImageSubresourceRange fullRange{};
        fullRange.aspectMask = GetAspectFlags(_descriptor);
        fullRange.baseMipLevel = 0;
        fullRange.levelCount = VK_REMAINING_MIP_LEVELS;
        fullRange.baseArrayLayer = 0;
        fullRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

        switch ( crtUsage )
        {
            case ImageUsage::UNDEFINED:
            {
                NOP();
            } break;
            case ImageUsage::SHADER_READ:
            {
                FlushPipelineBarrier(cmdBuffer, TransitionType::SHADER_READ_TO_COPY_READ, fullRange, namedImage );
            } break;
            case ImageUsage::SHADER_WRITE:
            case ImageUsage::SHADER_READ_WRITE:
            {
                FlushPipelineBarrier(cmdBuffer, TransitionType::SHADER_READ_WRITE_TO_COPY_READ, fullRange, namedImage );
            } break;
            default:
                DIVIDE_UNEXPECTED_CALL();
        }

        const VkImageSubresourceRange layerRange = {
            .aspectMask = GetAspectFlags( _descriptor ),
            .baseMipLevel = baseLevel,
            .levelCount = 1u,
            .baseArrayLayer = baseLayer,
            .layerCount = layerCount == ALL_LAYERS ? VK_REMAINING_ARRAY_LAYERS : layerCount
        };
        const bool barriersNameDepthSlices = usesDepthSliceBarriers();
        const bool is3D = vkType() == VK_IMAGE_TYPE_3D;

        VkImageBlit image_blit{};
        image_blit.srcSubresource = TransferSubresource( layerRange, is3D );
        image_blit.dstSubresource = image_blit.srcSubresource;

        for ( U16 m = baseLevel + 1u; m < mipCount(); ++m )
        {
            PROFILE_VK_EVENT( "Mip Loop" );

            // Source
            const int32_t mipWidthSrc = int32_t( _width >> ( m - 1) );
            const int32_t mipHeightSrc = int32_t( _height >> (m - 1) );

            image_blit.srcSubresource.mipLevel = m - 1u;
            image_blit.srcOffsets[1].x = mipWidthSrc > 1 ? mipWidthSrc : 1;
            image_blit.srcOffsets[1].y = mipHeightSrc > 1 ? mipHeightSrc : 1;
            image_blit.srcOffsets[1].z = to_I32( MipDimension( _depth, m - 1u ) );

            // Destination
            const int32_t mipWidthDst = int32_t( _width >> m );
            const int32_t mipHeightDst = int32_t( _height >> m );

            image_blit.dstSubresource.mipLevel = m;
            image_blit.dstOffsets[1].x = mipWidthDst > 1 ? mipWidthDst : 1;
            image_blit.dstOffsets[1].y = mipHeightDst > 1 ? mipHeightDst : 1;
            image_blit.dstOffsets[1].z = to_I32( MipDimension( _depth, m ) );

            const VkImageSubresourceRange subResourceRange = MipBarrierRange( layerRange, m, barriersNameDepthSlices, _depth );

            // Prepare current mip level as image blit destination
            FlushPipelineBarrier(cmdBuffer, TransitionType::COPY_READ_TO_COPY_WRITE, subResourceRange, namedImage );

            {
                // Blit from previous level
                VK_PROFILE( vkCmdBlitImage, cmdBuffer,
                                            _image->_image,
                                            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                            _image->_image,
                                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                            1,
                                            &image_blit,
                                            VK_FILTER_LINEAR );
            }

            // Prepare current mip level as image blit source for next level
            FlushPipelineBarrier(cmdBuffer, TransitionType::COPY_WRITE_TO_COPY_READ, subResourceRange, namedImage);

        }

        // After the loop, all mip layers are in TRANSFER_SRC layout, so transition all to their previous usage
        switch ( crtUsage )
        {
            case ImageUsage::UNDEFINED:
            case ImageUsage::SHADER_READ:
            {
                FlushPipelineBarrier(cmdBuffer, TransitionType::COPY_READ_TO_SHADER_READ, fullRange, namedImage );
            } break;
            case ImageUsage::SHADER_WRITE:
            case ImageUsage::SHADER_READ_WRITE:
            {
                FlushPipelineBarrier(cmdBuffer, TransitionType::COPY_READ_TO_SHADER_READ_WRITE, fullRange, namedImage );
            } break;
            default: DIVIDE_UNEXPECTED_CALL_MSG( "To compute mipmaps image must be in either LAYOUT_GENERAL or LAYOUT_READ_ONLY_OPTIMAL!" );
        }
        VK_API::PopDebugMessage( config, cmdBuffer );
    }

    ImageUsage vkTexture::prepareTextureData( const vec3<U16>& dimensions, const U16 layers, const bool makeImmutable, const U16 suppliedMipCount )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if constexpr (ENABLED_DEBUG_PRINTING)
        {
            Console::d_errorfn("vkTexture::prepareTextureData [ {} ] Immutable [ {} ]!", resourceName().c_str(), makeImmutable );
        }

        ImageUsage ret = Texture::prepareTextureData( dimensions, layers, makeImmutable, suppliedMipCount );
        DIVIDE_ASSERT(ret == ImageUsage::UNDEFINED);

        vkFormat( VKUtil::InternalFormat( _descriptor._baseFormat, _descriptor._dataType, _descriptor._packing ) );

        if ( _image != nullptr )
        {
            ++_testRefreshCounter;
        }
        clearImageViewCache();

        _image = std::make_unique<AllocatedImage>();
        _vkType = vkTextureTypeTable[to_base( _descriptor._texType )];
        const bool isCubeMap = IsCubeTexture(_descriptor._texType);
        DIVIDE_ASSERT(!(isCubeMap && _width != _height) && "vkTexture::prepareTextureData error: width and height for cube map texture do not match!");

        sampleFlagBits( VK_SAMPLE_COUNT_1_BIT );
        if ( _descriptor._msaaSamples > 0u )
        {
            DIVIDE_ASSERT( isPowerOfTwo( _descriptor._msaaSamples ) );
            sampleFlagBits( static_cast<VkSampleCountFlagBits>(_descriptor._msaaSamples) );
        }

        VkImageCreateInfo imageInfo = vk::imageCreateInfo();
        imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        imageInfo.samples = sampleFlagBits();
        imageInfo.format = vkFormat();
        imageInfo.imageType = vkType();
        imageInfo.mipLevels = mipCount();
        imageInfo.extent.width = _width;
        imageInfo.extent.height = _height;
        imageInfo.extent.depth = _depth;
        imageInfo.arrayLayers = layers;
        if ( _descriptor._texType != TextureType::TEXTURE_3D )
        {
           DIVIDE_ASSERT( _depth == 1u );
           imageInfo.arrayLayers *= (isCubeMap ? 6u : 1u);
        }

        if ( makeImmutable || _descriptor._allowRegionUpdates || imageInfo.mipLevels > 1u)
        {
            imageInfo.usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        }

        for ( U8 i = 0u; i < to_base( ImageUsage::COUNT ); ++i )
        {
            const ImageUsage testUsage = static_cast<ImageUsage>(i);
            if ( !HasUsageFlagSet( _descriptor, testUsage ) )
            {
                continue;
            }
            imageInfo.usage |= GetFlagForUsage( testUsage, _descriptor);
        }

        if ( !IsCompressed( _descriptor._baseFormat ) )
        {
            imageInfo.usage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        }

        if ( vkType() == VK_IMAGE_TYPE_3D )
        {
            imageInfo.flags |= VK_IMAGE_CREATE_2D_ARRAY_COMPATIBLE_BIT;
        }
        if ( isCubeMap )
        {
            imageInfo.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
        }

        if ( !makeImmutable )
        {
            imageInfo.flags |= VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
            imageInfo.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        }
        const VmaAllocationCreateInfo vmaallocinfo = ImageAllocationInfo();
        _createdImageUsageMask = imageInfo.usage;
        {
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            VK_CHECK( vmaCreateImage( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                      &imageInfo,
                                      &vmaallocinfo,
                                      &_image->_image,
                                      &_image->_allocation,
                                      &_image->_allocInfo ) );

            auto imageName = Util::StringFormat( "{}_{}", resourceName().c_str(), _testRefreshCounter );
            vmaSetAllocationName( *VK_API::GetStateTracker()._allocatorInstance._allocator, _image->_allocation, imageName.c_str() );
            Debug::SetObjectName( VK_API::GetStateTracker()._device->getVKDevice(), (uint64_t)_image->_image, VK_OBJECT_TYPE_IMAGE, imageName.c_str() );
        }

        if ( !makeImmutable && _descriptor._msaaSamples == 0u )
        {
            const PixelAlignment alignment{ ._alignment = 1u };
            loadDataInternal( nullptr, _image->_allocInfo.size, ALL_MIPS, {0u}, {_width, _height, _depth}, alignment );
            ret = ImageUsage::SHADER_READ;
        }

        return ret;
    }

    void vkTexture::loadDataInternal( const std::span<const Byte> data, const U16 targetMip, const vec3<U16>& offset, const vec3<U16>& dimensions, const PixelAlignment& pixelUnpackAlignment )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        TextureUpdateLayout layout;
        const bool valid = _image != nullptr && _descriptor._allowRegionUpdates && _descriptor._msaaSamples == 0u &&
                           GetAspectFlags( _descriptor ) == VK_IMAGE_ASPECT_COLOR_BIT &&
                           IsValidUpdateRegion( _descriptor._texType, {_width, _height, _depth}, _layerCount, _mipCount, targetMip, offset, dimensions ) &&
                           GetUpdateLayout( _descriptor, dimensions, pixelUnpackAlignment, layout ) &&
                           data.size() >= layout._requiredSize && layout._stagingSize <= GFXDevice::GetDeviceInformation()._maxBufferSizeBytes;
        DIVIDE_GPU_ASSERT( valid, "vkTexture::loadDataInternal: unsupported region update or invalid pixel data!" );
        if ( !valid )
        {
            return;
        }

        // A separate staging allocation per update avoids overwriting data from an in-flight atlas update.
        // VMABuffer destruction retires the allocation through the existing deferred deletion queue.
        const bool packFloatPixels = vkFormat() == VK_FORMAT_B10G11R11_UFLOAT_PACK32;
        const size_t stagingSize = packFloatPixels ? layout._stagingSize / 6u * sizeof( U32 ) : layout._stagingSize;
        const auto stagingBuffer = VKUtil::createStagingBuffer( stagingSize, resourceName().c_str(), false );
        Byte* target = reinterpret_cast<Byte*>( stagingBuffer->_allocInfo.pMappedData );
        for ( size_t slice = 0u; slice < dimensions.z; ++slice )
        {
            for ( size_t row = 0u; row < layout._rowCount; ++row )
            {
                const size_t sourceOffset = layout._sourceOffset + slice * layout._sliceStride + row * layout._rowStride;
                const Byte* source = data.data() + sourceOffset;
                if ( packFloatPixels )
                {
                    // The shared/GL source is RGB half-float; Vulkan's R11G11B10 image needs packed texels.
                    for ( size_t pixel = 0u; pixel < dimensions.x; ++pixel )
                    {
                        U16 components[3];
                        memcpy( components, source + pixel * sizeof( components ), sizeof( components ) );
                        const U32 packed = glm::packF2x11_1x10( glm::vec3( glm::unpackHalf1x16( components[0] ),
                                                                         glm::unpackHalf1x16( components[1] ),
                                                                         glm::unpackHalf1x16( components[2] ) ) );
                        memcpy( target, &packed, sizeof( packed ) );
                        target += sizeof( packed );
                    }
                }
                else
                {
                    memcpy( target, source, layout._rowBytes );
                    target += layout._rowBytes;
                }
            }
        }
        {
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            VK_CHECK( vmaFlushAllocation( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                         stagingBuffer->_allocation, 0u, stagingSize ) );
        }

        VK_API::GetStateTracker().IMCmdContext( QueueType::GRAPHICS )->flushCommandBuffer(
            [&]( VkCommandBuffer cmdBuffer, [[maybe_unused]] const QueueType queue, [[maybe_unused]] const U32 queueIndex )
        {
            PROFILE_VK_EVENT_AUTO_AND_CONTEXT( cmdBuffer );

            const bool is3D = Is3DTexture( _descriptor._texType );
            const VkImageSubresourceRange layers
            {
                .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
                .baseMipLevel   = targetMip,
                .levelCount     = 1u,
                .baseArrayLayer = offset.z,
                .layerCount     = dimensions.z
            };

            VkBufferImageCopy copyRegion{};
            copyRegion.imageSubresource = TransferSubresource( layers, is3D );
            copyRegion.imageOffset      = { to_I32( offset.x ), to_I32( offset.y ), is3D ? to_I32( offset.z ) : 0 };
            copyRegion.imageExtent      = { dimensions.x, dimensions.y, is3D ? to_U32( dimensions.z ) : 1u };

            const VkImageSubresourceRange barrierRange = CopyBarrierRange( copyRegion.imageSubresource,
                                                                          is3D,
                                                                          usesDepthSliceBarriers(),
                                                                          offset.z,
                                                                          dimensions.z );
            const NamedVKImage namedImage{ image()->_image, resourceName().c_str(), false };
            FlushPipelineBarrier( cmdBuffer, TransitionType::SHADER_READ_TO_COPY_WRITE, barrierRange, namedImage );
            VK_PROFILE( vkCmdCopyBufferToImage, cmdBuffer, stagingBuffer->_buffer, _image->_image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &copyRegion );

            FlushPipelineBarrier( cmdBuffer, TransitionType::COPY_WRITE_TO_SHADER_READ, barrierRange, namedImage );
        }, "vkTexture::replaceData" );
    }

    void vkTexture::loadDataInternal( const Byte* data, const size_t size, U16 targetMip, const vec3<U16>& offset, const vec3<U16>& dimensions, const PixelAlignment& pixelUnpackAlignment )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if ( size == 0u )
        {
            return;
        }

        if constexpr (ENABLED_DEBUG_PRINTING)
        {
            Console::d_errorfn("vkTexture::loadDataInternal: [ {} ]!", resourceName().c_str());
        }

        DIVIDE_ASSERT(targetMip == ALL_MIPS || targetMip < mipCount());

        const U16 topLeftX = offset.x;
        const U16 topLeftY = offset.y;
        const U16 bottomRightX = dimensions.x + offset.x;
        const U16 bottomRightY = dimensions.y + offset.y;

        DIVIDE_GPU_ASSERT( offset.z == 0u && dimensions.z == 1u, "vkTexture::loadDataInternal: 3D textures not supported for sub-image updates!");

        const U8 bpp_dest = GetBytesPerPixel( _descriptor._dataType, _descriptor._baseFormat, _descriptor._packing );
        const U16 subHeightBase = bottomRightY - topLeftY;
        const U16 subWidthBase = bottomRightX - topLeftX;

        const bool isCubeMap = IsCubeTexture(_descriptor._texType);
        // number of layers that we actually upload (array layers / cube faces)
        const size_t numLayers = to_size(_layerCount) * (isCubeMap ? 6u : 1u);
        const U16 totalMips = mipCount();
        const U16 numMips = targetMip == ALL_MIPS ? totalMips : 1u;

        // If targetMip specified and valid, only upload that single mip level.
        const U16 mipStart = targetMip == ALL_MIPS ? 0u : targetMip;
        const U16 mipEnd   = targetMip == ALL_MIPS ? numMips : (mipStart + numMips);

        _mipData.resize(numLayers);

        for ( size_t layer = 0u; layer < numLayers; ++layer )
        {
            auto& mips = _mipData[layer];
            mips.resize(totalMips);

            for ( U16 m = 0u; m < totalMips; ++m )
            {
                auto& mip = mips[m];

                const U16 mipW = std::max<U16>(1u, _width >> m);
                const U16 mipH = std::max<U16>(1u, _height >> m);

                const size_t mipRowBytes = to_size(mipW) * to_size(bpp_dest) * pixelUnpackAlignment._alignment;

                // full per-layer mip size = rowBytes * height * depthSlices (depth for 3D, 1 for 2D arrays)
                const size_t mipLayerSize = mipRowBytes * to_size(mipH) * to_size(_depth);

                mip._dimensions = { mipW, mipH, _depth };
                mip._size = mipLayerSize;
            }
        }

        size_t totalSizeTarget = 0u;
        for ( size_t layer = 0u; layer < numLayers; ++layer )
        {
            for ( U16 m = mipStart; m < mipEnd; ++m )
            {
                totalSizeTarget += _mipData[layer][m]._size;
            }
        }

        if (data != nullptr)
        {
            if ( size < totalSizeTarget )
            {
                DIVIDE_ASSERT(false, Util::StringFormat("vkTexture::loadDataInternal: provided data size (%zu) is smaller than expected totalSizeTarget (%zu) for '%s' - treating as partial data", size, totalSizeTarget, resourceName().c_str()));
            }
            else if ( size > totalSizeTarget )
            {
                DIVIDE_ASSERT(false, Util::StringFormat("vkTexture::loadDataInternal: provided data size (%zu) is larger than expected totalSizeTarget (%zu) for '%s' - extra bytes will be ignored", size, totalSizeTarget, resourceName().c_str()));
            }
        }

        const size_t deviceMaxBufferSize = GFXDevice::GetDeviceInformation()._maxBufferSizeBytes;
        const bool haveFullMipData = (data != nullptr && size >= totalSizeTarget);

        DIVIDE_GPU_ASSERT( !haveFullMipData || size == totalSizeTarget);

        // If we have full data for the selected mip(s) and it fits the device, use contiguous path
        if ( haveFullMipData && totalSizeTarget <= deviceMaxBufferSize )
        {
            // Selected mips are laid out layer-major in the source.
            const auto stagingBuffer = VKUtil::createStagingBuffer( totalSizeTarget, resourceName().c_str(), false );
            memcpy( stagingBuffer->_allocInfo.pMappedData, data, totalSizeTarget );
            FlushStagingBuffer( *stagingBuffer, totalSizeTarget );

            VK_API::GetStateTracker().IMCmdContext( QueueType::GRAPHICS )->flushCommandBuffer( [&]( VkCommandBuffer cmdBuffer, [[maybe_unused]] const QueueType queue, [[maybe_unused]] const bool isDedicatedQueue )
            {
                PROFILE_VK_EVENT_AUTO_AND_CONTEXT(cmdBuffer);

                const NamedVKImage namedImage{ image()->_image, resourceName().c_str(), HasUsageFlagSet(descriptor(), ImageUsage::RT_RESOLVE_TARGET) };

                if constexpr (ENABLED_DEBUG_PRINTING)
                {
                    Console::d_errorfn("vkTexture::loadDataInternal: IMCmdContext flush upload [ {} ]!", resourceName().c_str());
                }

                VkImageSubresourceRange range{};
                range.aspectMask = GetAspectFlags( _descriptor );
                range.levelCount = 1;
                range.layerCount = 1;

                VkImageSubresourceRange fullRange{};
                fullRange.aspectMask = GetAspectFlags(_descriptor);
                fullRange.baseMipLevel = 0;
                fullRange.levelCount = VK_REMAINING_MIP_LEVELS;
                fullRange.baseArrayLayer = 0;
                fullRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

                FlushPipelineBarrier(cmdBuffer, TransitionType::UNDEFINED_TO_COPY_WRITE, fullRange, namedImage);

                size_t dataOffset = 0u;

                for ( size_t layer = 0u; layer < numLayers; ++layer )
                {
                    range.baseArrayLayer = to_I32(layer);

                    const auto& mips = _mipData[layer];
                    for ( U16 m = mipStart; m < mipEnd; ++m )
                    {
                        range.baseMipLevel = m;

                        VkBufferImageCopy copyRegion = {};
                        copyRegion.bufferOffset = dataOffset;
                        copyRegion.bufferRowLength = 0u;
                        copyRegion.bufferImageHeight = 0u;
                        copyRegion.imageSubresource.aspectMask = range.aspectMask;
                        copyRegion.imageSubresource.mipLevel = m;
                        copyRegion.imageSubresource.baseArrayLayer = range.baseArrayLayer;
                        copyRegion.imageSubresource.layerCount = 1;
                        copyRegion.imageOffset = { 0, 0, 0 };
                        copyRegion.imageExtent.width = mips[m]._dimensions.width;
                        copyRegion.imageExtent.height = mips[m]._dimensions.height;
                        copyRegion.imageExtent.depth = mips[m]._dimensions.depth;

                        VK_PROFILE( vkCmdCopyBufferToImage, cmdBuffer, stagingBuffer->_buffer, _image->_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copyRegion );

                        dataOffset += mips[m]._size;
                    }
                }

                FlushPipelineBarrier(cmdBuffer, TransitionType::COPY_WRITE_TO_SHADER_READ, fullRange, namedImage);
            }, "vkTexture::loadDataInternal");

            return;
        }

        // Otherwise upload per mip and layer. Each region gets its own staging bytes, packed into buffers no larger than the
        // device limit, so no copy reads memory that a later region overwrote. Without source data, one zeroed buffer sized to
        // the largest region serves every copy.
        const size_t mipsPerLayer = to_size( mipEnd - mipStart );
        vector<size_t> regionSizes;
        regionSizes.reserve( numLayers * mipsPerLayer );
        for ( size_t layer = 0u; layer < numLayers; ++layer )
        {
            for ( U16 m = mipStart; m < mipEnd; ++m )
            {
                regionSizes.push_back( _mipData[layer][m]._size );
            }
        }

        StagingPlan plan;
        if ( haveFullMipData )
        {
            plan = PlanStagingBatches( regionSizes, deviceMaxBufferSize, StagingOffsetAlignment( to_size( bpp_dest ) ) );
        }
        else
        {
            plan._regions.resize( regionSizes.size() );
            plan._batchSizes.push_back( regionSizes.empty() ? 0u : *std::max_element( regionSizes.begin(), regionSizes.end() ) );
        }

        size_t regionBegin = 0u;
        size_t sourceOffset = 0u;
        bool firstSubmit = true;
        for ( size_t batch = 0u; batch < plan._batchSizes.size(); ++batch )
        {
            size_t regionEnd = regionBegin;
            while ( regionEnd < plan._regions.size() && plan._regions[regionEnd]._batch == batch )
            {
                ++regionEnd;
            }

            const size_t batchSize = plan._batchSizes[batch];
            if ( batchSize == 0u )
            {
                regionBegin = regionEnd;
                continue;
            }
            DIVIDE_GPU_ASSERT( batchSize <= deviceMaxBufferSize, "vkTexture::loadDataInternal: a single mip level exceeds the device's maximum buffer size!" );

            const auto stagingBuffer = VKUtil::createStagingBuffer( batchSize, resourceName().c_str(), false );
            Byte* stagingMapped = reinterpret_cast<Byte*>( stagingBuffer->_allocInfo.pMappedData );
            if ( haveFullMipData )
            {
                for ( size_t region = regionBegin; region < regionEnd; ++region )
                {
                    const size_t layer = region / mipsPerLayer;
                    const U16 m = to_U16( mipStart + region % mipsPerLayer );
                    const vec3<U16>& mipDimensions = _mipData[layer][m]._dimensions;

                    const size_t srcRowBytes = to_size( bpp_dest ) * to_size( mipDimensions.width ) * pixelUnpackAlignment._alignment;
                    const size_t srcRowStride = pixelUnpackAlignment._rowLength == 0u ? srcRowBytes : pixelUnpackAlignment._rowLength;

                    Byte* dst = stagingMapped + plan._regions[region]._offset;
                    const Byte* src = data + sourceOffset;
                    for ( U16 z = 0u; z < mipDimensions.depth; ++z )
                    {
                        for ( U16 row = 0u; row < mipDimensions.height; ++row )
                        {
                            memcpy( dst, src, srcRowBytes );
                            dst += srcRowBytes;
                            src += srcRowStride;
                        }
                    }
                    sourceOffset += regionSizes[region];
                }
            }
            else
            {
                memset( stagingMapped, 0, batchSize );
            }
            FlushStagingBuffer( *stagingBuffer, batchSize );

            VK_API::GetStateTracker().IMCmdContext( QueueType::GRAPHICS )->flushCommandBuffer( [&]( VkCommandBuffer cmdBuffer, [[maybe_unused]] const QueueType queue, [[maybe_unused]] const bool isDedicatedQueue )
            {
                PROFILE_VK_EVENT_AUTO_AND_CONTEXT(cmdBuffer);

                if constexpr (ENABLED_DEBUG_PRINTING)
                {
                    Console::d_errorfn("vkTexture::loadDataInternal: IMCmdContext flush fallback [ {} ]!", resourceName().c_str());
                }

                const NamedVKImage namedImage{ image()->_image, resourceName().c_str(), false };

                VkImageSubresourceRange fullRange{};
                fullRange.aspectMask = GetAspectFlags(_descriptor);
                fullRange.baseMipLevel = 0;
                fullRange.levelCount = VK_REMAINING_MIP_LEVELS;
                fullRange.baseArrayLayer = 0;
                fullRange.layerCount = VK_REMAINING_ARRAY_LAYERS;

                // The first submit finds the image in GENERAL; later ones find it where the previous submit left it.
                FlushPipelineBarrier( cmdBuffer, firstSubmit ? TransitionType::SHADER_READ_WRITE_TO_COPY_WRITE : TransitionType::SHADER_READ_TO_COPY_WRITE, fullRange, namedImage );

                for ( size_t region = regionBegin; region < regionEnd; ++region )
                {
                    const size_t layer = region / mipsPerLayer;
                    const U16 m = to_U16( mipStart + region % mipsPerLayer );
                    const auto& mip = _mipData[layer][m];

                    const U16 mipW = mip._dimensions.width;
                    const U16 mipH = mip._dimensions.height;
                    const U32 mipTopLeftX = std::min<U32>( to_U32(topLeftX) >> m, mipW - 1u );
                    const U32 mipTopLeftY = std::min<U32>( to_U32(topLeftY) >> m, mipH - 1u );
                    const U32 mipSubW = std::min<U32>( std::max<U32>(1u, to_U32(subWidthBase) >> m), mipW - mipTopLeftX );
                    const U32 mipSubH = std::min<U32>( std::max<U32>(1u, to_U32(subHeightBase) >> m), mipH - mipTopLeftY );

                    VkBufferImageCopy copyRegion{};
                    copyRegion.bufferOffset = plan._regions[region]._offset;
                    copyRegion.bufferRowLength = 0u;
                    copyRegion.bufferImageHeight = 0u;
                    copyRegion.imageSubresource.aspectMask = fullRange.aspectMask;
                    copyRegion.imageSubresource.mipLevel = m;
                    copyRegion.imageSubresource.baseArrayLayer = to_U32( layer );
                    copyRegion.imageSubresource.layerCount = 1;
                    copyRegion.imageOffset.x = to_I32( mipTopLeftX );
                    copyRegion.imageOffset.y = to_I32( mipTopLeftY );
                    copyRegion.imageOffset.z = 0;
                    copyRegion.imageExtent.width = mipSubW;
                    copyRegion.imageExtent.height = mipSubH;
                    copyRegion.imageExtent.depth = mip._dimensions.depth;

                    VK_PROFILE( vkCmdCopyBufferToImage, cmdBuffer, stagingBuffer->_buffer, _image->_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copyRegion );
                }

                FlushPipelineBarrier( cmdBuffer, TransitionType::COPY_WRITE_TO_SHADER_READ, fullRange, namedImage );
            }, "vkTexture::loadDataInternal" );

            firstSubmit = false;
            regionBegin = regionEnd;
        }
    }

    void vkTexture::loadDataInternal(const ImageTools::ImageData& imageData, const PixelAlignment& pixelUnpackAlignment)
    {
        PROFILE_SCOPE_AUTO(Profiler::Category::Graphics);

        if constexpr (ENABLED_DEBUG_PRINTING)
        {
            Console::d_errorfn("vkTexture::loadDataInternal image tools [ {} ]!", resourceName().c_str());
        }

        const U16 numLayers = imageData.layerCount();
        const U16 numMips = std::min<U16>( imageData.mipCount(), mipCount() );
        _mipData.resize(numLayers, vector<Mip>(numMips));

        // Transfer-only queues need buffer offsets that are multiples of 4 as well as of the texel size. Compressed mips
        // are whole blocks of at least 8 bytes, so their tightly packed offsets already qualify.
        const size_t regionAlignment = IsCompressed( _descriptor._baseFormat )
                                     ? 4u
                                     : StagingOffsetAlignment( GetBytesPerPixel( _descriptor._dataType, _descriptor._baseFormat, _descriptor._packing ) );
        const auto alignRegion = [regionAlignment]( const size_t offset ) noexcept
        {
            return (offset + regionAlignment - 1u) / regionAlignment * regionAlignment;
        };

        U16 maxDepth = 0u;
        size_t totalSize = 0u;
        for (U32 l = 0u; l < numLayers; ++l)
        {
            auto& mips = _mipData[l];
            const ImageTools::ImageLayer& layer = imageData.imageLayers()[l];
            for (U16 m = 0u; m < numMips; ++m)
            {
                const ImageTools::LayerData* mip = layer.getMip(m);
                totalSize = alignRegion( totalSize ) + mip->_size;
                mips[m]._size = mip->_size;
                mips[m]._dimensions = mip->_dimensions;
                maxDepth = std::max(maxDepth, mip->_dimensions.depth);
            }
        }
        DIVIDE_GPU_ASSERT(_depth >= maxDepth);

        const auto stagingBuffer = VKUtil::createStagingBuffer( totalSize, resourceName().c_str(), false );
        Byte* target = reinterpret_cast<Byte*>( stagingBuffer->_allocInfo.pMappedData );

        const NamedVKImage namedImage{ image()->_image, resourceName().c_str(), HasUsageFlagSet(descriptor(), ImageUsage::RT_RESOLVE_TARGET) };
        const VkImageSubresourceRange fullRange
        {
            .aspectMask = GetAspectFlags(_descriptor),
            .baseMipLevel = 0,
            .levelCount = VK_REMAINING_MIP_LEVELS,
            .baseArrayLayer = 0,
            .layerCount = VK_REMAINING_ARRAY_LAYERS
        };

        vector<VkBufferImageCopy> copyRegions;
        copyRegions.reserve( to_size( numLayers ) * numMips );

        size_t dataOffset = 0u;
        for (U32 l = 0u; l < numLayers; ++l)
        {
            const ImageTools::ImageLayer& layer = imageData.imageLayers()[l];
            for (U16 m = 0u; m < numMips; ++m)
            {
                const ImageTools::LayerData* mip = layer.getMip(m);
                dataOffset = alignRegion( dataOffset );
                memcpy(&target[dataOffset], mip->data(), mip->_size);

                VkBufferImageCopy& copyRegion = copyRegions.emplace_back();
                copyRegion.bufferOffset = dataOffset;
                copyRegion.bufferRowLength = to_U32(pixelUnpackAlignment._rowLength);
                copyRegion.bufferImageHeight = 0;
                copyRegion.imageSubresource.aspectMask = fullRange.aspectMask;
                copyRegion.imageSubresource.mipLevel = m;
                copyRegion.imageSubresource.baseArrayLayer = l;
                copyRegion.imageSubresource.layerCount = 1;
                copyRegion.imageOffset = { 0, 0, 0 };
                copyRegion.imageExtent.width = mip->_dimensions.width;
                copyRegion.imageExtent.height = mip->_dimensions.height;
                copyRegion.imageExtent.depth = mip->_dimensions.depth;
                dataOffset += mip->_size;
            }
        }

        FlushStagingBuffer( *stagingBuffer, totalSize );

        const bool needsMipMaps = _descriptor._mipMappingState == MipMappingState::AUTO && numMips < mipCount();

        // The image was just created, so the copy may run on the transfer queue. Every barrier it records names transfer
        // stages only; shader stages and mipmap blits belong to the graphics follow-up.
        VK_API::SubmitUpload( [&]( VkCommandBuffer cmdBuffer, const VKUploadFamilies& families )
        {
            if constexpr (ENABLED_DEBUG_PRINTING)
            {
                Console::d_errorfn("vkTexture::loadDataInternal: upload file data [ {} ]!", resourceName().c_str());
            }

            VkImageMemoryBarrier2 barrier = vk::imageMemoryBarrier2();
            VkDependencyInfo dependencyInfo = vk::dependencyInfo();
            dependencyInfo.imageMemoryBarrierCount = 1u;
            dependencyInfo.pImageMemoryBarriers = &barrier;

            TransitionTexture( TransitionType::UNDEFINED_TO_COPY_WRITE, fullRange, namedImage, barrier );
            vkCmdPipelineBarrier2( cmdBuffer, &dependencyInfo );

            vkCmdCopyBufferToImage( cmdBuffer, stagingBuffer->_buffer, _image->_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, to_U32( copyRegions.size() ), copyRegions.data() );

            if ( !families.transfersOwnership() )
            {
                TransitionTexture( TransitionType::COPY_WRITE_TO_SHADER_READ, fullRange, namedImage, barrier );
                vkCmdPipelineBarrier2( cmdBuffer, &dependencyInfo );
            }
            else if ( families.transfersOptimalImageOwnership( _createdImageUsageMask ) )
            {
                TransitionTexture( TransitionType::COPY_WRITE_TO_SHADER_READ, fullRange, namedImage, barrier );
                MakeQueueRelease( barrier, families._copy, families._graphics );
                vkCmdPipelineBarrier2( cmdBuffer, &dependencyInfo );
            }
        },
        [&]( VkCommandBuffer cmdBuffer, const VKUploadFamilies& families )
        {
            if ( families.transfersOwnership() )
            {
                VkImageMemoryBarrier2 barrier = vk::imageMemoryBarrier2();
                TransitionTexture( TransitionType::COPY_WRITE_TO_SHADER_READ, fullRange, namedImage, barrier );
                if ( families.transfersOptimalImageOwnership( _createdImageUsageMask ) )
                {
                    MakeQueueAcquire( barrier, families._copy, families._graphics );
                }
                else
                {
                    // maintenance9 lets graphics implicitly acquire this optimal image without QFOT; the semaphore wait
                    // already ordered and published the transfer copy, so only transition the layout on graphics.
                    barrier.srcStageMask = VKUploadFamilies::ACQUIRE_WAIT_STAGES;
                    barrier.srcAccessMask = VK_ACCESS_2_NONE;
                }

                VkDependencyInfo dependencyInfo = vk::dependencyInfo();
                dependencyInfo.imageMemoryBarrierCount = 1u;
                dependencyInfo.pImageMemoryBarriers = &barrier;
                FlushPipelineBarriers( cmdBuffer, dependencyInfo );
            }

            if (needsMipMaps)
            {
                generateMipmaps(cmdBuffer, 0u, 0u, ALL_LAYERS, ImageUsage::SHADER_READ);
            }
        }, "vkTexture::loadDataInternal", !CopyQueueSupportsAspects( fullRange.aspectMask ));
    }

    /*static*/ vkTexture::StagingPlan vkTexture::PlanStagingBatches( const std::span<const size_t> regionSizes, const size_t maxBatchSize, const size_t offsetAlignment )
    {
        DIVIDE_ASSERT( offsetAlignment > 0u );

        StagingPlan plan;
        plan._regions.reserve( regionSizes.size() );

        size_t batchSize = 0u;
        for ( const size_t regionSize : regionSizes )
        {
            const size_t alignedOffset = (batchSize + offsetAlignment - 1u) / offsetAlignment * offsetAlignment;
            if ( plan._batchSizes.empty() || (batchSize > 0u && alignedOffset + regionSize > maxBatchSize) )
            {
                plan._batchSizes.push_back( 0u );
                batchSize = 0u;
            }
            const size_t offset = batchSize == 0u ? 0u : alignedOffset;
            plan._regions.push_back( { plan._batchSizes.size() - 1u, offset } );
            batchSize = offset + regionSize;
            plan._batchSizes.back() = batchSize;
        }

        return plan;
    }

    /*static*/ size_t vkTexture::StagingOffsetAlignment( const size_t bytesPerTexel ) noexcept
    {
        if ( bytesPerTexel == 0u || bytesPerTexel % 4u == 0u )
        {
            return std::max<size_t>( bytesPerTexel, 4u );
        }
        return bytesPerTexel % 2u == 0u ? bytesPerTexel * 2u : bytesPerTexel * 4u;
    }

    /*static*/ ImageUsage vkTexture::InitialUsage( const TextureDescriptor& descriptor ) noexcept
    {
        if ( HasUsageFlagSet( descriptor, ImageUsage::SHADER_READ ) )
        {
            return ImageUsage::SHADER_READ;
        }

        const bool resolveTarget = HasUsageFlagSet( descriptor, ImageUsage::RT_RESOLVE_TARGET );
        if ( HasUsageFlagSet( descriptor, ImageUsage::RT_COLOUR_ATTACHMENT ) )
        {
            return resolveTarget ? ImageUsage::RT_RESOLVE_TARGET : ImageUsage::RT_COLOUR_ATTACHMENT;
        }
        if ( HasUsageFlagSet( descriptor, ImageUsage::RT_DEPTH_ATTACHMENT ) )
        {
            return resolveTarget ? ImageUsage::RT_RESOLVE_TARGET : ImageUsage::RT_DEPTH_ATTACHMENT;
        }
        if ( HasUsageFlagSet( descriptor, ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT ) )
        {
            return resolveTarget ? ImageUsage::RT_RESOLVE_TARGET : ImageUsage::RT_DEPTH_STENCIL_ATTACHMENT;
        }
        return ImageUsage::COUNT;
    }

    /*static*/ vkTexture::InitialClearPlan vkTexture::MakeInitialClearPlan( const TextureDescriptor& descriptor, const bool reverseDepth ) noexcept
    {
        InitialClearPlan plan{};
        plan._range = {
            .aspectMask = GetAspectFlags( descriptor ),
            .baseMipLevel = 0u,
            .levelCount = VK_REMAINING_MIP_LEVELS,
            .baseArrayLayer = 0u,
            .layerCount = VK_REMAINING_ARRAY_LAYERS
        };
        plan._isDepthStencil = IsDepthTexture( descriptor._packing );
        plan._depthStencil.depth = reverseDepth ? 0.f : 1.f;
        return plan;
    }

    void vkTexture::submitTextureData(ImageUsage& crtUsageInOut)
    {
        const ImageUsage targetUsage = InitialUsage( descriptor() );
        if ( targetUsage == ImageUsage::COUNT )
        {
            DIVIDE_UNEXPECTED_CALL_MSG( "vkTexture::submitTextureData: unsupported initial image usage." );
        }

        const VkImageSubresourceRange fullRange
        {
            .aspectMask = vkTexture::GetAspectFlags(descriptor()),
            .baseMipLevel = 0,
            .levelCount = VK_REMAINING_MIP_LEVELS,
            .baseArrayLayer = 0,
            .layerCount = VK_REMAINING_ARRAY_LAYERS
        };

        const NamedVKImage namedImage
        {
            ._image = image()->_image,
            ._name = resourceName().c_str(),
            ._isResolveImage = HasUsageFlagSet(descriptor(), ImageUsage::RT_RESOLVE_TARGET)
        };

        VkImageMemoryBarrier2 memBarrier = vk::imageMemoryBarrier2();

        if (crtUsageInOut != targetUsage)
        {
            if ( crtUsageInOut != ImageUsage::UNDEFINED && crtUsageInOut != ImageUsage::SHADER_READ )
            {
                DIVIDE_UNEXPECTED_CALL_MSG( "vkTexture::submitTextureData: unsupported previous image usage." );
            }

            if ( crtUsageInOut == ImageUsage::UNDEFINED && targetUsage == ImageUsage::SHADER_READ )
            {
                if ( !IsRenderTargetAttachment( descriptor() ) || IsCompressed( descriptor()._baseFormat ) )
                {
                    DIVIDE_UNEXPECTED_CALL_MSG( "vkTexture::submitTextureData: unsupported uninitialized sampled image." );
                }

                const InitialClearPlan clear = MakeInitialClearPlan( descriptor() );
                VK_API::GetStateTracker().IMCmdContext( QueueType::GRAPHICS )->flushCommandBuffer(
                    [&]( VkCommandBuffer cmdBuffer, [[maybe_unused]] const QueueType queue, [[maybe_unused]] const U32 queueIndex )
                    {
                        FlushPipelineBarrier( cmdBuffer, TransitionType::UNDEFINED_TO_COPY_WRITE, clear._range, namedImage );
                        if ( clear._isDepthStencil )
                        {
                            VK_PROFILE( vkCmdClearDepthStencilImage, cmdBuffer, namedImage._image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear._depthStencil, 1u, &clear._range );
                        }
                        else
                        {
                            VK_PROFILE( vkCmdClearColorImage, cmdBuffer, namedImage._image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear._colour, 1u, &clear._range );
                        }
                        FlushPipelineBarrier( cmdBuffer, TransitionType::COPY_WRITE_TO_SHADER_READ, clear._range, namedImage );
                    }, "vkTexture::initialClear" );
                crtUsageInOut = targetUsage;
                Texture::submitTextureData( crtUsageInOut );
                return;
            }

            TransitionType transitionType = TransitionType::COUNT;
            if ( targetUsage == ImageUsage::SHADER_READ )
            {
                transitionType = TransitionType::UNDEFINED_TO_SHADER_READ;
            }
            else if ( targetUsage == ImageUsage::RT_COLOUR_ATTACHMENT ||
                      (targetUsage == ImageUsage::RT_RESOLVE_TARGET && HasUsageFlagSet( descriptor(), ImageUsage::RT_COLOUR_ATTACHMENT )) )
            {
                transitionType = crtUsageInOut == ImageUsage::SHADER_READ ? TransitionType::SHADER_READ_TO_COLOUR_ATTACHMENT
                                                                         : TransitionType::UNDEFINED_TO_COLOUR_ATTACHMENT;
            }
            else
            {
                transitionType = crtUsageInOut == ImageUsage::SHADER_READ ? TransitionType::SHADER_READ_TO_DEPTH_ATTACHMENT
                                                                         : TransitionType::UNDEFINED_TO_DEPTH_ATTACHMENT;
            }

            vkTexture::TransitionTexture( transitionType, fullRange, namedImage, memBarrier );
            VK_API::RecordOrEnqueueImageBarriers({ &memBarrier, 1u });
            crtUsageInOut = targetUsage;
        }

        Texture::submitTextureData(crtUsageInOut);
    }

    void vkTexture::clearData( VkCommandBuffer cmdBuffer, const UColour4& clearColour, SubRange layerRange, U16 mipLevel ) const noexcept
    {
        PROFILE_VK_EVENT_AUTO_AND_CONTEXT( cmdBuffer );

        if constexpr (ENABLED_DEBUG_PRINTING)
        {
            Console::d_errorfn("vkTexture::clearData: [ {} ]!", resourceName().c_str());
        }

        const NamedVKImage namedImage{ image()->_image, resourceName().c_str(), HasUsageFlagSet(descriptor(), ImageUsage::RT_RESOLVE_TARGET) };

        DIVIDE_ASSERT( mipLevel == ALL_MIPS || mipLevel < mipCount() );
        const VkImageSubresourceRange clearRange
        {
            .aspectMask     = GetAspectFlags( _descriptor ),
            .baseMipLevel   = mipLevel == ALL_MIPS ? 0u : to_U32( mipLevel ),
            .levelCount     = mipLevel == ALL_MIPS ? VK_REMAINING_MIP_LEVELS : 1u,
            .baseArrayLayer = layerRange._offset,
            .layerCount     = layerRange._count == ALL_LAYERS ? VK_REMAINING_ARRAY_LAYERS : layerRange._count
        };
        // Clear commands address ordinary array layers and clear the full depth of each 3D mip, so the barrier covers
        // every slice: all of a 3D image's one layer, narrowed to the cleared mip's own slices with maintenance9.
        VkImageSubresourceRange barrierRange = clearRange;
        if ( vkType() == VK_IMAGE_TYPE_3D )
        {
            barrierRange.baseArrayLayer = 0u;
            barrierRange.layerCount     = VK_REMAINING_ARRAY_LAYERS;
        }
        if ( mipLevel != ALL_MIPS )
        {
            barrierRange = MipBarrierRange( barrierRange, mipLevel, usesDepthSliceBarriers(), _depth );
        }

        FlushPipelineBarrier( cmdBuffer, TransitionType::SHADER_READ_TO_BLIT_WRITE, barrierRange, namedImage );

        if ( IsDepthTexture( _descriptor._packing ) )
        {
            const VkClearDepthStencilValue clearValue = {
                .depth = to_F32(clearColour.r),
                .stencil = to_U32(clearColour.g)
            };

            VK_PROFILE( vkCmdClearDepthStencilImage, cmdBuffer, _image->_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue, 1u, &clearRange );
        }
        else
        {
            const VkClearColorValue clearValue =
            {
                .uint32 = {clearColour.r,clearColour.g,clearColour.b,clearColour.a}
            };

            VK_PROFILE( vkCmdClearColorImage, cmdBuffer, _image->_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearValue, 1u, &clearRange );
        }

        FlushPipelineBarrier( cmdBuffer, TransitionType::BLIT_WRITE_TO_SHADER_READ, barrierRange, namedImage );
    }

    VKSmokeReadback::~VKSmokeReadback() = default;

    void VKSmokeReadback::destroy( const VkDevice device ) noexcept
    {
        if ( _fence != VK_NULL_HANDLE )
        {
            vkDestroyFence( device, _fence, nullptr );
            _fence = VK_NULL_HANDLE;
        }
        if ( _pool != VK_NULL_HANDLE )
        {
            vkDestroyCommandPool( device, _pool, nullptr );
            _pool = VK_NULL_HANDLE;
            _commandBuffer = VK_NULL_HANDLE;
        }
        _staging.reset();
        _byteCount = 0u;
    }

    ImageReadbackData vkTexture::readDataForSmoke() const noexcept
    {
        VKSmokeReadback readback{};
        ImageReadbackData data{};
        readDataForSmoke( readback, data );
        readback.destroy( VK_API::GetStateTracker()._device->getVKDevice() );
        return data;
    }

    void vkTexture::readDataForSmoke( VKSmokeReadback& readback, ImageReadbackData& dataInOut ) const noexcept
    {
        if ( _image == nullptr || _image->_image == VK_NULL_HANDLE || _width == 0u || _height == 0u ||
             !SupportsSmokeReadback( vkFormat(), sampleFlagBits(), _descriptor._layerCount, _depth ) )
        {
            RenderSmokeTest::Fail( "capture", "Unsupported or unavailable scene image", RenderSmokeTest::CAPTURE_FAILURE_EXIT );
        }

        VKDevice* device = VK_API::GetStateTracker()._device;
        if ( device == nullptr )
        {
            RenderSmokeTest::Fail( "capture", "Vulkan device unavailable for scene readback", RenderSmokeTest::CAPTURE_FAILURE_EXIT );
        }

        const auto checkResult = []( const char* stage, const VkResult result )
        {
            if ( result == VK_SUCCESS )
            {
                return;
            }

            char detail[192]{};
            std::snprintf( detail, sizeof( detail ), "%s returned %d", stage, to_I32( result ) );
            if ( result == VK_ERROR_DEVICE_LOST )
            {
                ReportVulkanDeviceLost( detail );
            }
            if ( result == VK_TIMEOUT )
            {
                RenderSmokeTest::Fail( "gpu_hang", detail, RenderSmokeTest::DEVICE_LOST_EXIT );
            }
            RenderSmokeTest::Fail( "capture", detail, RenderSmokeTest::CAPTURE_FAILURE_EXIT );
        };

        const VkDevice vkDevice = device->getVKDevice();
        const size_t byteCount = to_size( _width ) * to_size( _height ) * 4u;
        if ( readback._staging == nullptr || readback._byteCount != byteCount )
        {
            readback._staging.reset();
            readback._staging = VKUtil::createStagingBuffer( byteCount, "SMOKE_SCENE_READBACK", true );
            if ( readback._staging == nullptr || readback._staging->_buffer == VK_NULL_HANDLE || readback._staging->_allocation == VK_NULL_HANDLE ||
                 readback._staging->_allocInfo.pMappedData == nullptr )
            {
                RenderSmokeTest::Fail( "capture", "Unable to allocate mapped scene readback buffer", RenderSmokeTest::CAPTURE_FAILURE_EXIT );
            }
            readback._byteCount = byteCount;
        }

        if ( readback._pool == VK_NULL_HANDLE )
        {
            VkCommandPoolCreateInfo poolInfo = vk::commandPoolCreateInfo();
            poolInfo.queueFamilyIndex = device->getQueue( QueueType::GRAPHICS )._index;
            checkResult( "vkCreateCommandPool", vkCreateCommandPool( vkDevice, &poolInfo, nullptr, &readback._pool ) );

            const VkCommandBufferAllocateInfo allocationInfo = vk::commandBufferAllocateInfo( readback._pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1u );
            checkResult( "vkAllocateCommandBuffers", vkAllocateCommandBuffers( vkDevice, &allocationInfo, &readback._commandBuffer ) );

            const VkFenceCreateInfo fenceInfo = vk::fenceCreateInfo();
            checkResult( "vkCreateFence", vkCreateFence( vkDevice, &fenceInfo, nullptr, &readback._fence ) );
        }
        else
        {
            checkResult( "vkResetCommandPool", vkResetCommandPool( vkDevice, readback._pool, 0u ) );
            checkResult( "vkResetFences", vkResetFences( vkDevice, 1u, &readback._fence ) );
        }

        const VkCommandBuffer commandBuffer = readback._commandBuffer;
        const VMABuffer& staging = *readback._staging;
        const VkCommandBufferBeginInfo beginInfo = vk::commandBufferBeginInfo( VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT );
        checkResult( "vkBeginCommandBuffer", vkBeginCommandBuffer( commandBuffer, &beginInfo ) );

        VkImageMemoryBarrier2 imageBarrier = vk::imageMemoryBarrier2();
        imageBarrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
        // Nothing writes an image in READ_ONLY_OPTIMAL, so earlier reads only need the execution dependency
        imageBarrier.srcAccessMask = VK_ACCESS_2_NONE;
        imageBarrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        imageBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        imageBarrier.oldLayout = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
        imageBarrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        imageBarrier.image = _image->_image;
        imageBarrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 1u, 0u, 1u };

        VkDependencyInfo dependency = vk::dependencyInfo();
        dependency.imageMemoryBarrierCount = 1u;
        dependency.pImageMemoryBarriers = &imageBarrier;
        VK_PROFILE( vkCmdPipelineBarrier2, commandBuffer, &dependency );

        VkBufferImageCopy copy{};
        copy.imageSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0u, 0u, 1u };
        copy.imageExtent = { _width, _height, 1u };
        VK_PROFILE( vkCmdCopyImageToBuffer, commandBuffer, _image->_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    staging._buffer, 1u, &copy );

        imageBarrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        imageBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        imageBarrier.dstStageMask = VK_API::AllShaderStages();
        imageBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
        imageBarrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        imageBarrier.newLayout = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

        VkBufferMemoryBarrier2 bufferBarrier = vk::bufferMemoryBarrier2();
        bufferBarrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        bufferBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        bufferBarrier.dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT;
        bufferBarrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        bufferBarrier.buffer = staging._buffer;
        bufferBarrier.offset = 0u;
        bufferBarrier.size = byteCount;
        dependency.bufferMemoryBarrierCount = 1u;
        dependency.pBufferMemoryBarriers = &bufferBarrier;
        VK_PROFILE( vkCmdPipelineBarrier2, commandBuffer, &dependency );

        checkResult( "vkEndCommandBuffer", vkEndCommandBuffer( commandBuffer ) );
        VkSubmitInfo submit = vk::submitInfo();
        submit.commandBufferCount = 1u;
        submit.pCommandBuffers = &commandBuffer;
        checkResult( "vkQueueSubmit", device->submitToQueue( QueueType::GRAPHICS, submit, readback._fence ) );
        checkResult( "vkWaitForFences", vkWaitForFences( vkDevice, 1u, &readback._fence, VK_TRUE, 10'000'000'000ull ) );

        dataInOut._width = _width;
        dataInOut._height = _height;
        dataInOut._depth = 1u;
        dataInOut._bpp = 4u;
        dataInOut._numComponents = 4u;
        dataInOut._sourceIsBGR = vkFormat() == VK_FORMAT_B8G8R8A8_UNORM || vkFormat() == VK_FORMAT_B8G8R8A8_SRGB;
        dataInOut._sourceIsCompressed = false;
        dataInOut._data.resize( byteCount );
        {
            LockGuard<Mutex> lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            checkResult( "vmaInvalidateAllocation",
                         vmaInvalidateAllocation( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                                  staging._allocation, 0u, byteCount ) );
            std::memcpy( dataInOut._data.data(), staging._allocInfo.pMappedData, byteCount );
        }
    }

    ImageReadbackData vkTexture::readData( const U16 mipLevel, const PixelAlignment& pixelPackAlignment ) const noexcept
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if (mipLevel == ALL_MIPS )
        {
            Console::errorfn("vkTexture::readData: ALL_MIPS not a valid mipLevel target!");
            return {};
        }

        DIVIDE_ASSERT(mipLevel < mipCount());

        ImageReadbackData ret{};
        VK_API::GetStateTracker().IMCmdContext( QueueType::GRAPHICS )->flushCommandBuffer( [&]( VkCommandBuffer cmd, [[maybe_unused]] const QueueType queue, [[maybe_unused]] const bool isDedicatedQueue )
        {
            PROFILE_VK_EVENT_AUTO_AND_CONTEXT( cmd );

            ret = readData(cmd, mipLevel, pixelPackAlignment );
        }, "vkTexture::readData()" );
        return ret;
    }

    ImageReadbackData vkTexture::readData( VkCommandBuffer cmdBuffer, const U16 mipLevel, [[maybe_unused]] const PixelAlignment& pixelPackAlignment) const noexcept
    {
        PROFILE_VK_EVENT_AUTO_AND_CONTEXT( cmdBuffer );

        ImageReadbackData grabData{};
        grabData._numComponents = numChannels();

        const auto desiredDataFormat = _descriptor._dataType;
        const auto desiredImageFormat = _descriptor._baseFormat;
        const auto desiredPacking = _descriptor._packing;

        grabData._sourceIsBGR = IsBGRTexture( desiredImageFormat );
        grabData._bpp = GetBytesPerPixel( desiredDataFormat, desiredImageFormat, desiredPacking );

        DIVIDE_GPU_ASSERT( (grabData._bpp == 3 || grabData._bpp == 4) && _depth == 1u && !IsCubeTexture( _descriptor._texType ), "vkTexture:readData: unsupported image for readback. Support is very limited!" );
        grabData._width = _width >> mipLevel;
        grabData._height = _height >> mipLevel;
        grabData._depth = _depth;

        const size_t sizeDest = grabData._width * grabData._height * grabData._depth * _descriptor._layerCount * grabData._bpp;

        auto stagingBuffer = VKUtil::createStagingBuffer( sizeDest, "STAGING_BUFFER_READ_TEXTURE", true );

        grabData._data.resize(sizeDest);

        // Create the linear tiled destination image to copy to and to read the memory from
        VkImageCreateInfo imageCreateCI = vk::imageCreateInfo();
        imageCreateCI.tiling = VK_IMAGE_TILING_LINEAR;
        imageCreateCI.format = VK_FORMAT_R8G8B8A8_UNORM;
        imageCreateCI.imageType = vkType();
        imageCreateCI.extent.width = to_U32( grabData._width );
        imageCreateCI.extent.height = to_U32( grabData._height );
        imageCreateCI.extent.depth = to_U32( grabData._depth );
        imageCreateCI.arrayLayers = _descriptor._layerCount;
        imageCreateCI.mipLevels = 1;
        imageCreateCI.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        imageCreateCI.samples = VK_SAMPLE_COUNT_1_BIT;
        imageCreateCI.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;

        VmaAllocationCreateInfo vmaallocinfo = {};
        vmaallocinfo.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        vmaallocinfo.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
        vmaallocinfo.priority = 1.f;

        VkImage dstImage;
        VmaAllocation allocation{ VK_NULL_HANDLE };
        {
            LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
            VK_CHECK( vmaCreateImage( *VK_API::GetStateTracker()._allocatorInstance._allocator,
                                      &imageCreateCI,
                                      &vmaallocinfo,
                                      &dstImage,
                                      &allocation,
                                      nullptr));
        }

        VK_API::RegisterCustomAPIDelete( [dstImage, allocation]( [[maybe_unused]] VkDevice device )
                                         {
                                             LockGuard<Mutex> w_lock( VK_API::GetStateTracker()._allocatorInstance._allocatorLock );
                                             vmaDestroyImage( *VK_API::GetStateTracker()._allocatorInstance._allocator, dstImage, allocation );
                                         }, true );

        CopyTexParams copyParams{};
        copyParams._layerRange = { 0u, _descriptor._layerCount };
        copyParams._depthRange = { 0u, grabData._depth };
        copyParams._sourceMipLevel = mipLevel;
        copyParams._targetMipLevel = mipLevel;
        copyParams._dimensions.width = grabData._width;
        copyParams._dimensions.height = grabData._height;

        const VkImageAspectFlags aspectFlags = GetAspectFlags( _descriptor );
        const bool is3D = vkType() == VK_IMAGE_TYPE_3D;
        const CopyImage source
        {
            ._namedImage             = { image()->_image, resourceName().c_str(), HasUsageFlagSet( descriptor(), ImageUsage::RT_RESOLVE_TARGET ) },
            ._aspect                 = aspectFlags,
            ._is3D                   = is3D,
            ._usesDepthSliceBarriers = usesDepthSliceBarriers(),
            ._usesGeneralLayout      = false
        };
        // The linear readback image was created without 2D array compatibility.
        const CopyImage destination
        {
            ._namedImage             = { dstImage, "STAGING_BUFFER_READ_TEXTURE", false },
            ._aspect                 = aspectFlags,
            ._is3D                   = is3D,
            ._usesDepthSliceBarriers = false,
            ._usesGeneralLayout      = true
        };
        CopyInternal( cmdBuffer, source, destination, copyParams );

        VkBufferMemoryBarrier2 bufferBarrier = vk::bufferMemoryBarrier2();
        // Enable destination buffer to be written to
        {
            bufferBarrier.srcAccessMask = 0;
            bufferBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            bufferBarrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            bufferBarrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            bufferBarrier.offset = 0;
            bufferBarrier.size = sizeDest;
            bufferBarrier.buffer = stagingBuffer->_buffer;
        }

        VkDependencyInfo dependencyInfo = vk::dependencyInfo();
        dependencyInfo.bufferMemoryBarrierCount = 1u;
        dependencyInfo.pBufferMemoryBarriers = &bufferBarrier;

        FlushPipelineBarriers(cmdBuffer, dependencyInfo);

        VkBufferImageCopy image_copy_region{};
        image_copy_region.bufferOffset = 0u;
        image_copy_region.bufferRowLength = grabData._width;
        image_copy_region.bufferImageHeight = grabData._height;
        image_copy_region.imageSubresource.aspectMask = aspectFlags;
        image_copy_region.imageSubresource.mipLevel = mipLevel;
        image_copy_region.imageSubresource.baseArrayLayer = copyParams._layerRange.offset;
        image_copy_region.imageSubresource.layerCount = copyParams._layerRange.count;
        image_copy_region.imageOffset.x = 0;
        image_copy_region.imageOffset.y = 0;
        image_copy_region.imageOffset.z = copyParams._depthRange.offset;
        image_copy_region.imageExtent.width = grabData._width;
        image_copy_region.imageExtent.height = grabData._height;
        image_copy_region.imageExtent.depth = copyParams._depthRange.count;

        VK_PROFILE( vkCmdCopyImageToBuffer, cmdBuffer, dstImage, VK_IMAGE_LAYOUT_GENERAL, stagingBuffer->_buffer, 1u, &image_copy_region );


        // Enable destination buffer to map memory
        {
            bufferBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
            bufferBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
            bufferBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_HOST_BIT;
            bufferBarrier.dstAccessMask = VK_ACCESS_2_HOST_READ_BIT;
        }

        FlushPipelineBarriers(cmdBuffer, dependencyInfo);

        memcpy(grabData._data.data(), (Byte*)stagingBuffer->_allocInfo.pMappedData, sizeDest);

        return grabData;
    }

    bool vkTexture::usesDepthSliceBarriers() const noexcept
    {
        // prepareTextureData creates every 3D image 2D-array compatible.
        return vkType() == VK_IMAGE_TYPE_3D && VK_API::GetStateTracker().supportsMaintenance9();
    }

    VkImageSubresourceRange vkTexture::GetViewSubresourceRange( const TextureType targetType, const ImageSubRange& range,
                                                                const VkImageAspectFlags aspect ) noexcept
    {
        const U32 layerScale = IsCubeTexture( targetType ) ? 6u : 1u;
        return VkImageSubresourceRange
        {
            .aspectMask = aspect,
            .baseMipLevel = range._mipLevels._offset,
            .levelCount = range._mipLevels._count == ALL_MIPS ? VK_REMAINING_MIP_LEVELS : range._mipLevels._count,
            .baseArrayLayer = range._layerRange._offset * layerScale,
            .layerCount = range._layerRange._count == ALL_LAYERS ? VK_REMAINING_ARRAY_LAYERS : range._layerRange._count * layerScale,
        };
    }

     VkImageView vkTexture::getImageView( const CachedImageView::Descriptor& viewDescriptor ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        const size_t viewHash = viewDescriptor.getHash();

        const auto it = _imageViewCache.find( viewHash );
        if ( it != end( _imageViewCache ) )
        {
            return it->second._view;
        }
        {
            PROFILE_SCOPE( "Cache miss", Profiler::Category::Graphics );

            DIVIDE_GPU_ASSERT( viewDescriptor._usage != ImageUsage::COUNT );

            CachedImageView newView{};
            newView._descriptor = viewDescriptor;

            const VkImageAspectFlags aspect = GetViewAspectFlags( _descriptor, viewDescriptor._usage );
            const VkImageSubresourceRange range = GetViewSubresourceRange( newView._descriptor._type, newView._descriptor._subRange, aspect );

            VkImageViewCreateInfo imageInfo = vk::imageViewCreateInfo();
            imageInfo.image = _image->_image;
            imageInfo.format = newView._descriptor._format;
            imageInfo.viewType = vkTextureViewTypeTable[to_base( newView._descriptor._type )];
            imageInfo.subresourceRange = range;

            VkImageViewUsageCreateInfo viewCreateInfo = vk::imageViewUsageCreateInfo();
            if (!viewDescriptor._resolveTarget)
            {
                const VkImageUsageFlags requestedUsage = static_cast<VkImageUsageFlags>(GetFlagForUsage(newView._descriptor._usage, _descriptor));

                viewCreateInfo.usage = requestedUsage & _createdImageUsageMask;
                if (viewCreateInfo.usage != 0u)
                {
                    imageInfo.pNext = &viewCreateInfo;
                }
            }

            VK_CHECK( vkCreateImageView( VK_API::GetStateTracker()._device->getVKDevice(), &imageInfo, nullptr, &newView._view ) );

            Debug::SetObjectName( VK_API::GetStateTracker()._device->getVKDevice(), (uint64_t)newView._view, VK_OBJECT_TYPE_IMAGE_VIEW, Util::StringFormat("{}_view_{}", resourceName().c_str(), _imageViewCache.size()).c_str() );
            hashAlg::emplace(_imageViewCache, viewHash, newView);
            return newView._view;
        }
    }

    /*static*/ void vkTexture::Copy(VkCommandBuffer cmdBuffer, const vkTexture* source, const U8 sourceSamples, const vkTexture* destination, const U8 destinationSamples, CopyTexParams params)
    {
        PROFILE_VK_EVENT_AUTO_AND_CONTEXT( cmdBuffer );

        if constexpr (ENABLED_DEBUG_PRINTING)
        {
            Console::d_errorfn("vkTexture::Copy: [ {} ] -> [ {} ]", source->resourceName().c_str(), destination->resourceName().c_str());
        }

        // We could handle this with a custom shader pass and temp render targets, so leaving the option i
        DIVIDE_GPU_ASSERT( sourceSamples == 0u && destinationSamples == 0u, "vkTexture::copy Multisampled textures is not supported yet!" );
        DIVIDE_GPU_ASSERT( source != nullptr && destination != nullptr, "vkTexture::copy Invalid source and/or destination textures specified!" );

        const TextureType srcType = source->_descriptor._texType;
        const TextureType dstType = destination->_descriptor._texType;
        DIVIDE_ASSERT( srcType != TextureType::COUNT && dstType != TextureType::COUNT );

        U32 layerOffset = params._layerRange.offset;
        U32 layerCount  = params._layerRange.count == ALL_LAYERS ? source->_depth : params._layerRange.count;
        if ( IsCubeTexture( srcType ) )
        {
            layerOffset *= 6;
            layerCount *= 6;
        }
        params._layerRange = { layerOffset, layerCount };

        if ( srcType != TextureType::COUNT && dstType != TextureType::COUNT )
        {
            const CopyImage sourceImage
            {
                ._namedImage             = { source->_image->_image, source->resourceName().c_str(),
                                             HasUsageFlagSet( source->descriptor(), ImageUsage::RT_RESOLVE_TARGET ) },
                ._aspect                 = GetAspectFlags( source->_descriptor ),
                ._is3D                   = Is3DTexture( srcType ),
                ._usesDepthSliceBarriers = source->usesDepthSliceBarriers(),
                ._usesGeneralLayout      = false
            };
            const CopyImage destinationImage
            {
                ._namedImage             = { destination->_image->_image, destination->resourceName().c_str(),
                                             HasUsageFlagSet( destination->descriptor(), ImageUsage::RT_RESOLVE_TARGET ) },
                ._aspect                 = GetAspectFlags( destination->_descriptor ),
                ._is3D                   = Is3DTexture( dstType ),
                ._usesDepthSliceBarriers = destination->usesDepthSliceBarriers(),
                ._usesGeneralLayout      = false
            };
            CopyInternal( cmdBuffer, sourceImage, destinationImage, params );
        }
    }

    /*static*/ void vkTexture::FlushPipelineBarrier(VkCommandBuffer cmdBuffer, TransitionType type, const VkImageSubresourceRange& subresourceRange, NamedVKImage image)
    {
        VkImageMemoryBarrier2 memBarrier = vk::imageMemoryBarrier2();

        TransitionTexture(type, subresourceRange, image, memBarrier);

        VkDependencyInfo dependencyInfo = vk::dependencyInfo();
        dependencyInfo.imageMemoryBarrierCount = 1;
        dependencyInfo.pImageMemoryBarriers = &memBarrier;

        FlushPipelineBarriers(cmdBuffer, dependencyInfo);
    }

    /*static*/ void vkTexture::FlushPipelineBarriers(VkCommandBuffer cmdBuffer, VkDependencyInfo& pDependencyInfo)
    {
        if constexpr (ENABLED_DEBUG_PRINTING)
        {
            Console::d_errorfn("FlushPipelineBarriers: [ {} ] barriers", pDependencyInfo.imageMemoryBarrierCount); 
        }

        VK_PROFILE(vkCmdPipelineBarrier2, cmdBuffer, &pDependencyInfo);
    }

    /*static*/ void vkTexture::TransitionTexture(const TransitionType type, const VkImageSubresourceRange & subresourceRange, const NamedVKImage namedImage, VkImageMemoryBarrier2 & memBarrier)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Graphics );

        if constexpr (ENABLED_DEBUG_PRINTING)
        {
            Console::d_errorfn("TransitionTexture [ {} ] to [ {} ]. IsResolve [ {} ] Layer [ {} - {} ]. Mip [ {} - {} ].", namedImage._name, Names::transitionType[to_base(type)], namedImage._isResolveImage, subresourceRange.baseArrayLayer, subresourceRange.layerCount, subresourceRange.baseMipLevel, subresourceRange.levelCount);
        }

        memBarrier = vk::imageMemoryBarrier2();
        memBarrier.image = namedImage._image;
        memBarrier.subresourceRange = subresourceRange;

        constexpr auto SHADER_READ_WRITE_BIT = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_SHADER_WRITE_BIT;

        static auto SHADER_SAMPLE_STAGE_MASK = VK_API::AllShaderStages();

        switch ( type )
        {
            case TransitionType::UNDEFINED_TO_COLOUR_ATTACHMENT:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_NONE;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;

                memBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                if (namedImage._isResolveImage)
                {
                    memBarrier.dstStageMask |= VK_PIPELINE_STAGE_2_RESOLVE_BIT;
                }
                memBarrier.newLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
            } break;
            case TransitionType::UNDEFINED_TO_DEPTH_ATTACHMENT:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_NONE;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;

                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                memBarrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

                if (namedImage._isResolveImage)
                {
                    // Resolve images may also be written by color/resolve domains; include those stages/accesses conservatively.
                    memBarrier.dstStageMask  |= VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                    memBarrier.dstAccessMask |= VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                }

                memBarrier.newLayout = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
            } break;
            case TransitionType::SHADER_READ_TO_COLOUR_ATTACHMENT:
            {
                if (namedImage._isResolveImage)
                {
                    memBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_SHADER_READ_BIT;
                    memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT;
                    memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
                }
                else
                {
                    memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                    memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                    memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
                }

                memBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | (namedImage._isResolveImage ? VK_PIPELINE_STAGE_2_RESOLVE_BIT : 0u);
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
            } break;
            case TransitionType::SHADER_READ_TO_DEPTH_ATTACHMENT:
            {
                if (namedImage._isResolveImage)
                {
                    memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                    memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                    memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
                }
                else
                {
                    memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                    memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                    memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
                }

                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT  | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
                                         | (namedImage._isResolveImage ? (VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) : 0);
                memBarrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                                         | (namedImage._isResolveImage ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0);
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
            } break;
            case TransitionType::COLOUR_ATTACHMENT_TO_SHADER_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | (namedImage._isResolveImage ? VK_PIPELINE_STAGE_2_RESOLVE_BIT : 0u);
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::DEPTH_ATTACHMENT_TO_SHADER_READ:
            {
                // After inline resolve, depth resolve images have writes in COLOR_ATTACHMENT_OUTPUT domain
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
                                         | (namedImage._isResolveImage ? (VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) : 0);
                memBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                                         | (namedImage._isResolveImage ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0);
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK | (namedImage._isResolveImage ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT);
                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | (namedImage._isResolveImage ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT: VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT);
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::COLOUR_ATTACHMENT_TO_SHADER_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::DEPTH_ATTACHMENT_TO_SHADER_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT
                                         | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::COLOUR_ATTACHMENT_TO_SHADER_READ_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::DEPTH_ATTACHMENT_TO_SHADER_READ_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::UNDEFINED_TO_SHADER_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_NONE;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::UNDEFINED_TO_SHADER_READ_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_NONE;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;

                memBarrier.dstAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::SHADER_WRITE_TO_SHADER_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::UNDEFINED_TO_SHADER_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_NONE;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;

                memBarrier.dstAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::SHADER_READ_TO_SHADER_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::SHADER_READ_TO_SHADER_READ_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

                memBarrier.dstAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::SHADER_READ_WRITE_TO_SHADER_READ:
            {
                memBarrier.srcAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT | ( namedImage._isResolveImage ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0);
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK | (namedImage._isResolveImage ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : 0);
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::SHADER_READ_TO_BLIT_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            } break;
            case TransitionType::SHADER_READ_TO_BLIT_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            } break;
            case TransitionType::BLIT_READ_TO_SHADER_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::BLIT_WRITE_TO_SHADER_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::UNDEFINED_TO_COPY_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_NONE;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_UNDEFINED;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            } break;
            case TransitionType::SHADER_READ_TO_COPY_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            } break;
            case TransitionType::SHADER_READ_WRITE_TO_COPY_WRITE:
            {
                memBarrier.srcAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            } break;
            case TransitionType::SHADER_READ_TO_COPY_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            } break;
            case TransitionType::COPY_READ_TO_SHADER_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::COPY_READ_TO_SHADER_READ_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

                memBarrier.dstAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::COPY_WRITE_TO_SHADER_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;
            } break;
            case TransitionType::COPY_WRITE_TO_SHADER_READ_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                
                memBarrier.dstAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.dstStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_GENERAL;
            } break;
            case TransitionType::SHADER_READ_WRITE_TO_COPY_READ:
            {
                memBarrier.srcAccessMask = SHADER_READ_WRITE_BIT;
                memBarrier.srcStageMask  = SHADER_SAMPLE_STAGE_MASK;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_GENERAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            } break;
            case TransitionType::COPY_WRITE_TO_COPY_READ:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            } break;
            case TransitionType::COPY_READ_TO_COPY_WRITE:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            } break;
            case TransitionType::ATTACHMENT_TO_BLIT_READ_COLOUR:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | (namedImage._isResolveImage ? VK_PIPELINE_STAGE_2_RESOLVE_BIT : 0);
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            } break;
            case TransitionType::ATTACHMENT_TO_BLIT_READ_DEPTH:
            {
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
                                         | (namedImage._isResolveImage ? (VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) : 0);
                memBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                                         | (namedImage._isResolveImage ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0);

                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            } break;
            case TransitionType::ATTACHMENT_TO_BLIT_WRITE_COLOUR:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | (namedImage._isResolveImage ? VK_PIPELINE_STAGE_2_RESOLVE_BIT : 0);
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            } break;
            case TransitionType::ATTACHMENT_TO_BLIT_WRITE_DEPTH:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                                         | (namedImage._isResolveImage ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0);
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
                                         | (namedImage._isResolveImage ? (VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) : 0);
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            } break;
            case TransitionType::BLIT_READ_TO_ATTACHMENT_COLOUR:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | (namedImage._isResolveImage ? VK_PIPELINE_STAGE_2_RESOLVE_BIT : 0);
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
            } break;
            case TransitionType::BLIT_READ_TO_ATTACHMENT_DEPTH:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                                         | (namedImage._isResolveImage ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0);
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
                                         | (namedImage._isResolveImage ? (VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) : 0);
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
            } break;
            case TransitionType::BLIT_WRITE_TO_ATTACHMENT_COLOUR:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT | (namedImage._isResolveImage ? VK_PIPELINE_STAGE_2_RESOLVE_BIT : 0);
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
            } break;
            case TransitionType::BLIT_WRITE_TO_ATTACHMENT_DEPTH:
            {
                memBarrier.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
                memBarrier.srcStageMask  = VK_PIPELINE_STAGE_2_TRANSFER_BIT | VK_PIPELINE_STAGE_2_BLIT_BIT;
                memBarrier.oldLayout     = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;

                memBarrier.dstAccessMask = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT
                                         | (namedImage._isResolveImage ? VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT : 0);
                memBarrier.dstStageMask  = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT
                                         | (namedImage._isResolveImage ? (VK_PIPELINE_STAGE_2_RESOLVE_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT) : 0);
                memBarrier.newLayout     = VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL;
            } break;
            default:
                DIVIDE_UNEXPECTED_CALL();
        }

        // Only reads can happen while an image is in READ_ONLY_OPTIMAL, so other accesses on that side of the barrier
        // synchronise nothing and newer validation layers report them (BestPractices-ImageBarrierAccessLayout).
        if ( memBarrier.oldLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL )
        {
            memBarrier.srcAccessMask &= READ_ONLY_LAYOUT_ACCESS_MASK;
        }
        if ( memBarrier.newLayout == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL )
        {
            memBarrier.dstAccessMask &= READ_ONLY_LAYOUT_ACCESS_MASK;
        }
    }
}; //namespace Divide
