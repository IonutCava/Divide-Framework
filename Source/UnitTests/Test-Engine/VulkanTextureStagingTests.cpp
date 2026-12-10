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
}
