// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/RenderBackend/Vulkan/Textures/Headers/vkTexture.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/VKWrapper.h"

namespace Divide
{
    TEST_CASE( "Vulkan depth-stencil formats require attachment and sampled-image support", "[vulkan][textures]" )
    {
        using DepthFormatInformation = VK_API::DepthFormatInformation;
        constexpr VkFormatFeatureFlags attachmentSupport = VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT;
        constexpr VkFormatFeatureFlags sampledImageSupport = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;

        CHECK_FALSE( DepthFormatInformation::SupportsSampledDepthStencil( attachmentSupport ) );
        CHECK_FALSE( DepthFormatInformation::SupportsSampledDepthStencil( sampledImageSupport ) );
        CHECK( DepthFormatInformation::SupportsSampledDepthStencil( attachmentSupport | sampledImageSupport ) );
    }

    namespace
    {
        void CheckRegionsDoNotOverlap( const vkTexture::StagingPlan& plan, const std::span<const size_t> sizes )
        {
            REQUIRE( plan._regions.size() == sizes.size() );
            for ( size_t a = 0u; a < sizes.size(); ++a )
            {
                const vkTexture::StagingRegion& regionA = plan._regions[a];
                // The upload walks batches in order and expects each batch's regions to be contiguous.
                const size_t previousBatch = a == 0u ? 0u : plan._regions[a - 1u]._batch;
                CHECK( regionA._batch >= previousBatch );
                CHECK( regionA._batch <= previousBatch + 1u );
                REQUIRE( regionA._batch < plan._batchSizes.size() );
                CHECK( regionA._offset + sizes[a] <= plan._batchSizes[regionA._batch] );
                for ( size_t b = a + 1u; b < sizes.size(); ++b )
                {
                    const vkTexture::StagingRegion& regionB = plan._regions[b];
                    if ( regionA._batch == regionB._batch && sizes[a] > 0u && sizes[b] > 0u )
                    {
                        const bool disjoint = regionA._offset + sizes[a] <= regionB._offset || regionB._offset + sizes[b] <= regionA._offset;
                        CHECK( disjoint );
                    }
                }
            }
        }
    }

    TEST_CASE( "Vulkan texture staging plan gives every mip its own range in one batch when it fits", "[vulkan][textures]" )
    {
        const std::array<size_t, 4> sizes{ 256u, 64u, 16u, 4u };
        const vkTexture::StagingPlan plan = vkTexture::PlanStagingBatches( sizes, 1024u, 4u );

        REQUIRE( plan._batchSizes.size() == 1u );
        CHECK( plan._batchSizes[0] == 340u );
        CHECK( plan._regions[0]._offset == 0u );
        CHECK( plan._regions[1]._offset == 256u );
        CHECK( plan._regions[2]._offset == 320u );
        CHECK( plan._regions[3]._offset == 336u );
        CheckRegionsDoNotOverlap( plan, sizes );
    }

    TEST_CASE( "Vulkan texture staging plan starts a new batch when the next region would exceed the maximum", "[vulkan][textures]" )
    {
        const std::array<size_t, 6> sizes{ 600u, 300u, 200u, 600u, 50u, 10u };
        const vkTexture::StagingPlan plan = vkTexture::PlanStagingBatches( sizes, 1000u, 4u );

        REQUIRE( plan._batchSizes.size() == 2u );
        CHECK( plan._regions[2]._batch == 1u );
        CHECK( plan._regions[2]._offset == 0u );
        for ( const size_t batchSize : plan._batchSizes )
        {
            CHECK( batchSize <= 1000u );
        }
        CheckRegionsDoNotOverlap( plan, sizes );
    }

    TEST_CASE( "Vulkan texture staging plan aligns region offsets to the texel size", "[vulkan][textures]" )
    {
        const std::array<size_t, 3> sizes{ 9u, 6u, 3u };
        const vkTexture::StagingPlan plan = vkTexture::PlanStagingBatches( sizes, 1024u, 12u );

        REQUIRE( plan._batchSizes.size() == 1u );
        CHECK( plan._regions[1]._offset == 12u );
        CHECK( plan._regions[2]._offset == 24u );
        CHECK( plan._batchSizes[0] == 27u );
        CheckRegionsDoNotOverlap( plan, sizes );
    }

    TEST_CASE( "Vulkan texture staging plan puts an oversized region in a batch of its own", "[vulkan][textures]" )
    {
        const std::array<size_t, 3> sizes{ 100u, 5000u, 100u };
        const vkTexture::StagingPlan plan = vkTexture::PlanStagingBatches( sizes, 1000u, 4u );

        REQUIRE( plan._batchSizes.size() == 3u );
        CHECK( plan._batchSizes[1] == 5000u );
        CHECK( plan._regions[1]._offset == 0u );
        CheckRegionsDoNotOverlap( plan, sizes );
    }

    TEST_CASE( "Vulkan texture staging plan with no regions has no batches", "[vulkan][textures]" )
    {
        const vkTexture::StagingPlan plan = vkTexture::PlanStagingBatches( {}, 1000u, 4u );
        CHECK( plan._regions.empty() );
        CHECK( plan._batchSizes.empty() );
    }

    TEST_CASE( "Vulkan texture staging offsets are a multiple of the texel size and 4 bytes", "[vulkan][textures]" )
    {
        CHECK( vkTexture::StagingOffsetAlignment( 0u ) == 4u );
        CHECK( vkTexture::StagingOffsetAlignment( 1u ) == 4u );
        CHECK( vkTexture::StagingOffsetAlignment( 2u ) == 4u );
        CHECK( vkTexture::StagingOffsetAlignment( 3u ) == 12u );
        CHECK( vkTexture::StagingOffsetAlignment( 4u ) == 4u );
        CHECK( vkTexture::StagingOffsetAlignment( 6u ) == 12u );
        CHECK( vkTexture::StagingOffsetAlignment( 8u ) == 8u );
        CHECK( vkTexture::StagingOffsetAlignment( 12u ) == 12u );
        CHECK( vkTexture::StagingOffsetAlignment( 16u ) == 16u );
    }

    TEST_CASE( "Vulkan mip barriers on depth-sliced 3D images stay inside the mip level", "[vulkan][textures]" )
    {
        constexpr VkImageSubresourceRange allLayers
        {
            .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel   = 0u,
            .levelCount     = VK_REMAINING_MIP_LEVELS,
            .baseArrayLayer = 0u,
            .layerCount     = VK_REMAINING_ARRAY_LAYERS
        };

        // A 32-slice volume has 6 mip levels; a wider one keeps a single slice on the levels after that.
        constexpr U32 baseDepth = 32u;
        constexpr std::array<U32, 8u> sliceCountPerMip{ 32u, 16u, 8u, 4u, 2u, 1u, 1u, 1u };
        for ( size_t i = 0u; i < sliceCountPerMip.size(); ++i )
        {
            const U32 mip = to_U32( i );
            const VkImageSubresourceRange range = vkTexture::MipBarrierRange( allLayers, mip, true, baseDepth );

            CHECK( range.aspectMask == allLayers.aspectMask );
            CHECK( range.baseMipLevel == mip );
            CHECK( range.levelCount == 1u );
            CHECK( range.baseArrayLayer == 0u );
            CHECK( range.layerCount == sliceCountPerMip[i] );
        }

        // A caller's slice selection cannot leave part of the level in its old layout while the blit writes all of it.
        VkImageSubresourceRange middleSliceOnly = allLayers;
        middleSliceOnly.baseArrayLayer = 2u;
        middleSliceOnly.layerCount = 1u;
        const VkImageSubresourceRange wholeLevel = vkTexture::MipBarrierRange( middleSliceOnly, 1u, true, baseDepth );
        CHECK( wholeLevel.baseArrayLayer == 0u );
        CHECK( wholeLevel.layerCount == 16u );
    }

    TEST_CASE( "Vulkan mip barriers keep the caller's layers when layers are not depth slices", "[vulkan][textures]" )
    {
        constexpr VkImageSubresourceRange cubeFaces
        {
            .aspectMask     = VK_IMAGE_ASPECT_COLOR_BIT,
            .baseMipLevel   = 0u,
            .levelCount     = 1u,
            .baseArrayLayer = 6u,
            .layerCount     = 6u
        };

        const VkImageSubresourceRange faces = vkTexture::MipBarrierRange( cubeFaces, 3u, false, 1u );
        CHECK( faces.baseMipLevel == 3u );
        CHECK( faces.levelCount == 1u );
        CHECK( faces.baseArrayLayer == 6u );
        CHECK( faces.layerCount == 6u );

        VkImageSubresourceRange remaining = cubeFaces;
        remaining.baseArrayLayer = 0u;
        remaining.layerCount     = VK_REMAINING_ARRAY_LAYERS;
        // Without maintenance9 a 3D image has one layer, which only VK_REMAINING_ARRAY_LAYERS names on every device.
        CHECK( vkTexture::MipBarrierRange( remaining, 2u, false, 32u ).layerCount == VK_REMAINING_ARRAY_LAYERS );
    }

    TEST_CASE( "Vulkan volume updates transition the written slices of one mip", "[vulkan][textures]" )
    {
        constexpr VkImageSubresourceRange layers{ VK_IMAGE_ASPECT_COLOR_BIT, 2u, 1u, 0u, 1u };
        constexpr VkImageSubresourceLayers copy = vkTexture::TransferSubresource( layers, true );
        const VkImageSubresourceRange barrier = vkTexture::CopyBarrierRange( copy, true, true, 3u, 2u );
        CHECK( barrier.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT );
        CHECK( barrier.baseMipLevel == 2u );
        CHECK( barrier.levelCount == 1u );
        CHECK( barrier.baseArrayLayer == 3u );
        CHECK( barrier.layerCount == 2u );
        CHECK( copy.baseArrayLayer == 0u );
        CHECK( copy.layerCount == 1u );

        // Without maintenance9 the barrier names the volume's one layer in the form that stays valid with it.
        const VkImageSubresourceRange legacy = vkTexture::CopyBarrierRange( copy, true, false, 3u, 2u );
        CHECK( legacy.baseMipLevel == 2u );
        CHECK( legacy.levelCount == 1u );
        CHECK( legacy.baseArrayLayer == 0u );
        CHECK( legacy.layerCount == VK_REMAINING_ARRAY_LAYERS );
    }

    TEST_CASE( "Vulkan volume clears transition every slice of the cleared mips", "[vulkan][textures]" )
    {
        // A caller's layer range does not narrow a volume clear: the clear writes the whole depth of each mip.
        constexpr VkImageSubresourceRange oneMip{ VK_IMAGE_ASPECT_COLOR_BIT, 2u, 1u, 1u, 1u };
        const VkImageSubresourceRange barrier = vkTexture::ClearBarrierRange( oneMip, true, true, 30u );
        CHECK( barrier.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT );
        CHECK( barrier.baseMipLevel == 2u );
        CHECK( barrier.levelCount == 1u );
        CHECK( barrier.baseArrayLayer == 0u );
        CHECK( barrier.layerCount == 7u );

        const VkImageSubresourceRange legacy = vkTexture::ClearBarrierRange( oneMip, true, false, 30u );
        CHECK( legacy.baseMipLevel == 2u );
        CHECK( legacy.levelCount == 1u );
        CHECK( legacy.baseArrayLayer == 0u );
        CHECK( legacy.layerCount == VK_REMAINING_ARRAY_LAYERS );

        // Every mip at once stays one range: explicit slices would be invalid across several levels.
        constexpr VkImageSubresourceRange allMips{ VK_IMAGE_ASPECT_COLOR_BIT, 0u, VK_REMAINING_MIP_LEVELS, 0u, 1u };
        const VkImageSubresourceRange chain = vkTexture::ClearBarrierRange( allMips, true, true, 30u );
        CHECK( chain.baseMipLevel == 0u );
        CHECK( chain.levelCount == VK_REMAINING_MIP_LEVELS );
        CHECK( chain.baseArrayLayer == 0u );
        CHECK( chain.layerCount == VK_REMAINING_ARRAY_LAYERS );

        // Array images keep the layers the caller clears.
        constexpr VkImageSubresourceRange arrayLayers{ VK_IMAGE_ASPECT_COLOR_BIT, 1u, 1u, 2u, 3u };
        const VkImageSubresourceRange arrayBarrier = vkTexture::ClearBarrierRange( arrayLayers, false, false, 1u );
        CHECK( arrayBarrier.baseMipLevel == 1u );
        CHECK( arrayBarrier.levelCount == 1u );
        CHECK( arrayBarrier.baseArrayLayer == 2u );
        CHECK( arrayBarrier.layerCount == 3u );
    }

    TEST_CASE( "Vulkan texture clears use the clear value type of the texture format", "[vulkan][textures]" )
    {
        const UColour4 colour{ 255u, 200u, 100u, 0u };

        TextureDescriptor descriptor{};
        descriptor._baseFormat = GFXImageFormat::RGBA;

        const auto clearValue = [&descriptor, &colour]( const GFXDataFormat dataType, const GFXImagePacking packing )
        {
            descriptor._dataType = dataType;
            descriptor._packing  = packing;
            return vkTexture::MakeClearColour( descriptor, colour );
        };

        const auto checkFloat = []( const VkClearColorValue& value )
        {
            CHECK( value.float32[0] == 1.f );
            CHECK( std::lround( value.float32[1] * 255.f ) == 200 );
            CHECK( std::lround( value.float32[2] * 255.f ) == 100 );
            CHECK( value.float32[3] == 0.f );
        };

        for ( const GFXDataFormat dataType : { GFXDataFormat::UNSIGNED_BYTE, GFXDataFormat::SIGNED_BYTE, GFXDataFormat::UNSIGNED_SHORT, GFXDataFormat::SIGNED_SHORT } )
        {
            CAPTURE( to_base( dataType ) );
            checkFloat( clearValue( dataType, GFXImagePacking::NORMALIZED ) );
        }
        checkFloat( clearValue( GFXDataFormat::FLOAT_16, GFXImagePacking::UNNORMALIZED ) );
        checkFloat( clearValue( GFXDataFormat::FLOAT_32, GFXImagePacking::UNNORMALIZED ) );
        checkFloat( clearValue( GFXDataFormat::FLOAT_16, GFXImagePacking::RGB_111110F ) );

        for ( const GFXDataFormat dataType : { GFXDataFormat::UNSIGNED_BYTE, GFXDataFormat::UNSIGNED_SHORT, GFXDataFormat::UNSIGNED_INT } )
        {
            CAPTURE( to_base( dataType ) );
            const VkClearColorValue value = clearValue( dataType, GFXImagePacking::UNNORMALIZED );
            CHECK( value.uint32[0] == 255u );
            CHECK( value.uint32[1] == 200u );
            CHECK( value.uint32[2] == 100u );
            CHECK( value.uint32[3] == 0u );
        }

        for ( const GFXDataFormat dataType : { GFXDataFormat::SIGNED_BYTE, GFXDataFormat::SIGNED_SHORT, GFXDataFormat::SIGNED_INT } )
        {
            CAPTURE( to_base( dataType ) );
            const I32 largest = dataType == GFXDataFormat::SIGNED_BYTE ? 127 : 255;
            const VkClearColorValue value = clearValue( dataType, GFXImagePacking::UNNORMALIZED );
            CHECK( value.int32[0] == std::min( 255, largest ) );
            CHECK( value.int32[1] == std::min( 200, largest ) );
            CHECK( value.int32[2] == 100 );
            CHECK( value.int32[3] == 0 );
        }

        // The image encodes these again, which gives back 200 and 100
        const VkClearColorValue linear = clearValue( GFXDataFormat::UNSIGNED_BYTE, GFXImagePacking::NORMALIZED_SRGB );
        CHECK( linear.float32[0] == Catch::Approx( 1.f ) );
        CHECK( linear.float32[1] == Catch::Approx( 0.57758f ).epsilon( 1e-4 ) );
        CHECK( linear.float32[2] == Catch::Approx( 0.12744f ).epsilon( 1e-4 ) );
        CHECK( linear.float32[3] == 0.f );
    }

    TEST_CASE( "Vulkan image copies keep transfer layers separate from volume barriers", "[vulkan][textures]" )
    {
        constexpr VkImageSubresourceRange source{ VK_IMAGE_ASPECT_COLOR_BIT, 2u, 1u, 0u, VK_REMAINING_ARRAY_LAYERS };
        constexpr VkImageSubresourceRange target{ VK_IMAGE_ASPECT_COLOR_BIT, 1u, 1u, 4u, 3u };
        const VkImageSubresourceLayers sourceCopy = vkTexture::TransferSubresource( source, true );
        const VkImageSubresourceLayers targetCopy = vkTexture::TransferSubresource( target, true );
        CHECK( sourceCopy.mipLevel == 2u );
        CHECK( sourceCopy.baseArrayLayer == 0u );
        CHECK( sourceCopy.layerCount == 1u );
        CHECK( targetCopy.mipLevel == 1u );
        CHECK( targetCopy.baseArrayLayer == 0u );
        CHECK( targetCopy.layerCount == 1u );

        const VkImageSubresourceRange sourceBarrier = vkTexture::CopyBarrierRange( sourceCopy, true, true, 2u, 3u );
        const VkImageSubresourceRange targetBarrier = vkTexture::CopyBarrierRange( targetCopy, true, true, 0u, 3u );
        CHECK( sourceBarrier.baseMipLevel == 2u );
        CHECK( sourceBarrier.levelCount == 1u );
        CHECK( sourceBarrier.baseArrayLayer == 2u );
        CHECK( sourceBarrier.layerCount == 3u );
        CHECK( targetBarrier.baseMipLevel == 1u );
        CHECK( targetBarrier.levelCount == 1u );
        CHECK( targetBarrier.baseArrayLayer == 0u );
        CHECK( targetBarrier.layerCount == 3u );

        const VkImageSubresourceRange legacy = vkTexture::CopyBarrierRange( sourceCopy, true, false, 2u, 3u );
        CHECK( legacy.baseArrayLayer == 0u );
        CHECK( legacy.layerCount == VK_REMAINING_ARRAY_LAYERS );

        const VkImageSubresourceLayers arrayCopy = vkTexture::TransferSubresource( target, false );
        const VkImageSubresourceRange arrayBarrier = vkTexture::CopyBarrierRange( arrayCopy, false, false, 0u, 1u );
        CHECK( arrayCopy.baseArrayLayer == 4u );
        CHECK( arrayCopy.layerCount == 3u );
        CHECK( arrayBarrier.baseArrayLayer == 4u );
        CHECK( arrayBarrier.layerCount == 3u );
    }
}
