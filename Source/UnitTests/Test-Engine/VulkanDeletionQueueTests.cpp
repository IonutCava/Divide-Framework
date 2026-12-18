// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkResources.h"

namespace Divide
{
    TEST_CASE( "Vulkan deletion queue runs immediate deletions on the next flush in push order", "[vulkan][memory]" )
    {
        VKDeletionQueue queue;
        vector<U32> order;

        queue.push( [&order]( VkDevice ) { order.push_back( 1u ); } );
        queue.push( [&order]( VkDevice ) { order.push_back( 2u ); } );
        queue.push( [&order]( VkDevice ) { order.push_back( 3u ); } );
        CHECK_FALSE( queue.empty() );

        queue.flush( VK_NULL_HANDLE );

        REQUIRE( order.size() == 3u );
        CHECK( order[0] == 1u );
        CHECK( order[1] == 2u );
        CHECK( order[2] == 3u );
        CHECK( queue.empty() );
    }

    TEST_CASE( "Vulkan deletion queue holds transient deletions until the frames in flight retire", "[vulkan][memory]" )
    {
        VKDeletionQueue queue;
        queue.flags( to_base( VKDeletionQueue::Flags::TREAT_AS_TRANSIENT ) );

        U32 runs = 0u;
        queue.push( [&runs]( VkDevice ) { ++runs; } );

        for ( U32 frame = 0u; frame < Config::MAX_FRAMES_IN_FLIGHT + 1u; ++frame )
        {
            queue.flush( VK_NULL_HANDLE );
            CHECK( runs == 0u );
            queue.onFrameEnd();
        }

        queue.flush( VK_NULL_HANDLE );
        CHECK( runs == 1u );
        CHECK( queue.empty() );
    }

    TEST_CASE( "Vulkan deletion queue force flush runs every pending deletion once", "[vulkan][memory]" )
    {
        VKDeletionQueue queue;
        queue.flags( to_base( VKDeletionQueue::Flags::TREAT_AS_TRANSIENT ) );

        U32 runs = 0u;
        queue.push( [&runs]( VkDevice ) { ++runs; } );
        queue.push( [&runs]( VkDevice ) { ++runs; } );

        queue.flush( VK_NULL_HANDLE, true );
        CHECK( runs == 2u );
        CHECK( queue.empty() );

        queue.flush( VK_NULL_HANDLE, true );
        CHECK( runs == 2u );
    }

    TEST_CASE( "Vulkan deletion queue flush keeps unexpired transient deletions in push order", "[vulkan][memory]" )
    {
        VKDeletionQueue queue;
        queue.flags( to_base( VKDeletionQueue::Flags::TREAT_AS_TRANSIENT ) );

        vector<U32> order;
        queue.push( [&order]( VkDevice ) { order.push_back( 1u ); } );
        queue.onFrameEnd();
        queue.push( [&order]( VkDevice ) { order.push_back( 2u ); } );
        queue.push( [&order]( VkDevice ) { order.push_back( 3u ); } );

        for ( U32 frame = 0u; frame < Config::MAX_FRAMES_IN_FLIGHT; ++frame )
        {
            queue.onFrameEnd();
        }

        queue.flush( VK_NULL_HANDLE );
        REQUIRE( order.size() == 1u );
        CHECK( order[0] == 1u );
        CHECK_FALSE( queue.empty() );

        queue.onFrameEnd();
        queue.flush( VK_NULL_HANDLE );
        REQUIRE( order.size() == 3u );
        CHECK( order[1] == 2u );
        CHECK( order[2] == 3u );
        CHECK( queue.empty() );
    }

    TEST_CASE( "Vulkan deletion queue treats immediate work as complete only when every context reached its recorded serial", "[vulkan][memory]" )
    {
        const VKImmediateSerials recorded{ 4u, 0u, 7u };

        CHECK( VKDeletionQueue::ImmediateWorkCompleted( recorded, { 4u, 0u, 7u } ) );
        CHECK( VKDeletionQueue::ImmediateWorkCompleted( recorded, { 9u, 3u, 12u } ) );
        CHECK_FALSE( VKDeletionQueue::ImmediateWorkCompleted( recorded, { 3u, 0u, 7u } ) );
        CHECK_FALSE( VKDeletionQueue::ImmediateWorkCompleted( recorded, { 4u, 0u, 6u } ) );
        CHECK( VKDeletionQueue::ImmediateWorkCompleted( {}, {} ) );
    }

    TEST_CASE( "Vulkan immediate context completes up to its timeline counter", "[vulkan][memory]" )
    {
        CHECK( VKImmediateCmdContext::CompletedSerial( 0u, 0u ) == 0u );
        CHECK( VKImmediateCmdContext::CompletedSerial( 7u, 0u ) == 7u );

        // Serial 9 failed to submit and will never signal. It completes only once serial 8 has.
        CHECK( VKImmediateCmdContext::CompletedSerial( 7u, 9u ) == 7u );
        CHECK( VKImmediateCmdContext::CompletedSerial( 8u, 9u ) == 9u );
        CHECK( VKImmediateCmdContext::CompletedSerial( 0u, 1u ) == 1u );
    }

    TEST_CASE( "Vulkan deletion queue keeps a resource used by another queue until that queue completes", "[vulkan][memory]" )
    {
        VKDeletionQueue queue;
        queue.flags( to_base( VKDeletionQueue::Flags::TREAT_AS_TRANSIENT ) );

        U32 runs = 0u;
        VKImmediateSerials recorded{};
        recorded[to_base( QueueType::GRAPHICS )] = 3u;
        recorded[to_base( QueueType::TRANSFER )] = 5u;
        queue.push( [&runs]( VkDevice ) { ++runs; }, recorded );

        // Graphics finished its follow-up work, but the transfer copy that read the staging memory has not
        VKImmediateSerials completed{};
        completed[to_base( QueueType::GRAPHICS )] = 3u;
        completed[to_base( QueueType::TRANSFER )] = 4u;
        for ( U32 frame = 0u; frame < Config::MAX_FRAMES_IN_FLIGHT + 4u; ++frame )
        {
            CHECK( queue.onFrameEnd( completed )._waitingOnImmediateWork == 1u );
            queue.flush( VK_NULL_HANDLE );
        }
        CHECK( runs == 0u );

        completed[to_base( QueueType::TRANSFER )] = 5u;
        for ( U32 frame = 0u; frame < Config::MAX_FRAMES_IN_FLIGHT + 1u; ++frame )
        {
            CHECK( queue.onFrameEnd( completed )._waitingOnImmediateWork == 0u );
        }
        queue.flush( VK_NULL_HANDLE );
        CHECK( runs == 1u );
    }

    TEST_CASE( "Vulkan queue types without a separate family fall back to the graphics queue", "[vulkan][queue]" )
    {
        CHECK( IsSeparateQueueFamily( 0u, 1u ) );
        CHECK( IsSeparateQueueFamily( 2u, 0u ) );
        CHECK_FALSE( IsSeparateQueueFamily( 0u, 0u ) );
        CHECK_FALSE( IsSeparateQueueFamily( 0u, INVALID_VK_QUEUE_INDEX ) );
        CHECK_FALSE( IsSeparateQueueFamily( INVALID_VK_QUEUE_INDEX, 1u ) );
    }

    TEST_CASE( "Vulkan uploads use the transfer queue only when it is a separate family and allowed", "[vulkan][queue]" )
    {
        CHECK( SelectUploadQueue( true, 0u, 1u ) == QueueType::TRANSFER );
        CHECK( SelectUploadQueue( false, 0u, 1u ) == QueueType::GRAPHICS );
        // Integrated GPUs with one family alias the transfer queue to graphics
        CHECK( SelectUploadQueue( true, 0u, 0u ) == QueueType::GRAPHICS );
        CHECK( SelectUploadQueue( true, 0u, INVALID_VK_QUEUE_INDEX ) == QueueType::GRAPHICS );

        CHECK( VKUploadFamilies{ ._copy = 1u, ._graphics = 0u }.transfersOwnership() );
        CHECK_FALSE( VKUploadFamilies{ ._copy = 0u, ._graphics = 0u }.transfersOwnership() );
        // maintenance9 drops buffer ownership transfers, while images depend on usage and destination queue family support
        constexpr VKUploadFamilies implicitBuffers{ ._copy = 1u, ._graphics = 0u, ._maintenance9 = true };
        CHECK( implicitBuffers.transfersOwnership() );
        CHECK_FALSE( implicitBuffers.transfersBufferOwnership() );
        CHECK( VKUploadFamilies{ ._copy = 1u, ._graphics = 0u }.transfersBufferOwnership() );

        // Depth and stencil copies need a graphics-capable queue
        CHECK( CopyQueueSupportsAspects( VK_IMAGE_ASPECT_COLOR_BIT ) );
        CHECK_FALSE( CopyQueueSupportsAspects( VK_IMAGE_ASPECT_DEPTH_BIT ) );
        CHECK_FALSE( CopyQueueSupportsAspects( VK_IMAGE_ASPECT_STENCIL_BIT ) );
        CHECK_FALSE( CopyQueueSupportsAspects( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT ) );
    }

    TEST_CASE( "Vulkan optimal image uploads skip ownership transfers only when maintenance9 covers the destination family and usage", "[vulkan][queue]" )
    {
        constexpr VkImageUsageFlags sampledUsage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        constexpr U32 graphicsBit = 1u << 0u;

        CHECK_FALSE( SupportsImplicitOptimalImageOwnership( false, graphicsBit, 0u, sampledUsage ) );
        CHECK_FALSE( SupportsImplicitOptimalImageOwnership( true, 0u, 0u, sampledUsage ) );
        CHECK_FALSE( SupportsImplicitOptimalImageOwnership( true, 1u << 2u, 0u, sampledUsage ) );
        CHECK( SupportsImplicitOptimalImageOwnership( true, graphicsBit, 0u, sampledUsage ) );

        constexpr std::array<VkImageUsageFlags, 6> excludedUsages = {
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
            VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT,
            VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT,
            VK_IMAGE_USAGE_ATTACHMENT_FEEDBACK_LOOP_BIT_EXT,
            VK_IMAGE_USAGE_FRAGMENT_SHADING_RATE_ATTACHMENT_BIT_KHR
        };
        for ( const VkImageUsageFlags excluded : excludedUsages )
        {
            CHECK_FALSE( SupportsImplicitOptimalImageOwnership( true, graphicsBit, 0u, sampledUsage | excluded ) );
        }

        CHECK_FALSE( SupportsImplicitOptimalImageOwnership( true, 0xFFFFFFFFu, 32u, sampledUsage ) );
        CHECK_FALSE( SupportsImplicitOptimalImageOwnership( true, 0xFFFFFFFFu, INVALID_VK_QUEUE_INDEX, sampledUsage ) );

        constexpr VKUploadFamilies implicitOptimal{
            ._copy = 1u,
            ._graphics = 0u,
            ._maintenance9 = true,
            ._optimalImageTransferToQueueFamilies = graphicsBit
        };
        CHECK_FALSE( implicitOptimal.transfersOptimalImageOwnership( sampledUsage ) );
        CHECK( implicitOptimal.transfersOptimalImageOwnership( sampledUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT ) );

        constexpr VKUploadFamilies noMaintenance9{
            ._copy = 1u,
            ._graphics = 0u,
            ._maintenance9 = false,
            ._optimalImageTransferToQueueFamilies = graphicsBit
        };
        CHECK( noMaintenance9.transfersOptimalImageOwnership( sampledUsage ) );

        constexpr VKUploadFamilies sameFamily{
            ._copy = 0u,
            ._graphics = 0u,
            ._maintenance9 = false,
            ._optimalImageTransferToQueueFamilies = 0u
        };
        CHECK_FALSE( sameFamily.transfersOptimalImageOwnership( sampledUsage | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT ) );
    }

    TEST_CASE( "Vulkan queue ownership barriers split one transition into a release and an acquire", "[vulkan][queue]" )
    {
        constexpr U32 transferFamily = 2u;
        constexpr U32 graphicsFamily = 0u;

        VkImageMemoryBarrier2 transition{};
        transition.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        transition.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        transition.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        transition.dstAccessMask = VK_ACCESS_2_SHADER_READ_BIT;
        transition.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        transition.newLayout = VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL;

        VkImageMemoryBarrier2 release = transition;
        MakeQueueRelease( release, transferFamily, graphicsFamily );
        CHECK( release.srcQueueFamilyIndex == transferFamily );
        CHECK( release.dstQueueFamilyIndex == graphicsFamily );
        CHECK( release.srcStageMask == transition.srcStageMask );
        CHECK( release.srcAccessMask == transition.srcAccessMask );
        // A transfer queue cannot name shader stages, so the release carries no destination scope
        CHECK( release.dstStageMask == VK_PIPELINE_STAGE_2_NONE );
        CHECK( release.dstAccessMask == VK_ACCESS_2_NONE );

        // Waits without an ownership transfer keep their stage-specific mask
        VKQueueWait stageSpecificWait{ ._serial = 5u, ._stages = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, ._queue = QueueType::TRANSFER };
        CHECK( stageSpecificWait._stages == VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT );

        const VKQueueWait ownershipWait = VKQueueWait::ForOwnershipAcquire( QueueType::TRANSFER, 7u );
        CHECK( ownershipWait._queue == QueueType::TRANSFER );
        CHECK( ownershipWait._serial == 7u );
        CHECK( ownershipWait._stages == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT );

        VkImageMemoryBarrier2 acquire = transition;
        VKQueueWait acquireWait = stageSpecificWait;
        MakeQueueAcquire( acquire, transferFamily, graphicsFamily, acquireWait );
        CHECK( acquire.srcQueueFamilyIndex == transferFamily );
        CHECK( acquire.dstQueueFamilyIndex == graphicsFamily );
        CHECK( acquireWait._stages == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT );
        CHECK( acquire.srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT );
        CHECK( acquire.srcAccessMask == VK_ACCESS_2_NONE );
        CHECK( acquire.dstStageMask == transition.dstStageMask );
        CHECK( acquire.dstAccessMask == transition.dstAccessMask );

        // Both halves name the same layout change, which then runs once between them
        CHECK( release.oldLayout == acquire.oldLayout );
        CHECK( release.newLayout == acquire.newLayout );

        VkBufferMemoryBarrier2 bufferRelease{};
        bufferRelease.srcStageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
        bufferRelease.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_INPUT_BIT;
        bufferRelease.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
        MakeQueueRelease( bufferRelease, transferFamily, graphicsFamily );
        CHECK( bufferRelease.dstStageMask == VK_PIPELINE_STAGE_2_NONE );
        CHECK( bufferRelease.dstAccessMask == VK_ACCESS_2_NONE );
        CHECK( bufferRelease.srcQueueFamilyIndex == transferFamily );

        VkBufferMemoryBarrier2 bufferAcquire = bufferRelease;
        bufferAcquire.srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        bufferAcquire.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT;
        MakeQueueAcquire( bufferAcquire, transferFamily, graphicsFamily );
        CHECK( bufferAcquire.srcQueueFamilyIndex == transferFamily );
        CHECK( bufferAcquire.dstQueueFamilyIndex == graphicsFamily );
        CHECK( bufferAcquire.srcStageMask == VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT );
        CHECK( bufferAcquire.srcAccessMask == VK_ACCESS_2_NONE );
    }

    TEST_CASE( "Vulkan deletion queue holds a transient deletion while its immediate submission is pending", "[vulkan][memory]" )
    {
        VKDeletionQueue queue;
        queue.flags( to_base( VKDeletionQueue::Flags::TREAT_AS_TRANSIENT ) );

        U32 runs = 0u;
        queue.push( [&runs]( VkDevice ) { ++runs; }, { 0u, 0u, 5u } );

        for ( U32 frame = 0u; frame < 3u * (Config::MAX_FRAMES_IN_FLIGHT + 1u); ++frame )
        {
            const VKDeletionQueue::Backlog backlog = queue.onFrameEnd( { 0u, 0u, 4u } );
            CHECK( backlog._pending == 1u );
            CHECK( backlog._waitingOnImmediateWork == 1u );
            queue.flush( VK_NULL_HANDLE );
            CHECK( runs == 0u );
        }

        for ( U32 frame = 0u; frame < Config::MAX_FRAMES_IN_FLIGHT; ++frame )
        {
            CHECK( queue.onFrameEnd( { 0u, 0u, 5u } )._waitingOnImmediateWork == 0u );
            queue.flush( VK_NULL_HANDLE );
            CHECK( runs == 0u );
        }

        queue.onFrameEnd( { 0u, 0u, 5u } );
        queue.flush( VK_NULL_HANDLE );
        CHECK( runs == 1u );
        CHECK( queue.empty() );
    }

    TEST_CASE( "Vulkan deletion queue retires completed uploads while newer uploads stay pending", "[vulkan][memory]" )
    {
        VKDeletionQueue queue;
        queue.flags( to_base( VKDeletionQueue::Flags::TREAT_AS_TRANSIENT ) );

        vector<U32> order;
        queue.push( [&order]( VkDevice ) { order.push_back( 1u ); }, { 0u, 0u, 1u } );
        queue.push( [&order]( VkDevice ) { order.push_back( 2u ); }, { 0u, 0u, 2u } );
        queue.push( [&order]( VkDevice ) { order.push_back( 3u ); }, { 0u, 0u, 3u } );

        // Uploads keep overlapping every frame end: each frame completes one older submission only.
        queue.onFrameEnd( { 0u, 0u, 1u } );
        for ( U32 frame = 0u; frame < Config::MAX_FRAMES_IN_FLIGHT; ++frame )
        {
            queue.onFrameEnd( { 0u, 0u, 2u } );
        }

        queue.flush( VK_NULL_HANDLE );
        REQUIRE( order.size() == 1u );
        CHECK( order[0] == 1u );

        queue.onFrameEnd( { 0u, 0u, 2u } );
        queue.flush( VK_NULL_HANDLE );
        REQUIRE( order.size() == 2u );
        CHECK( order[1] == 2u );
        CHECK_FALSE( queue.empty() );
    }

    TEST_CASE( "Vulkan deletion queue waits for every immediate context an entry recorded", "[vulkan][memory]" )
    {
        VKDeletionQueue queue;
        queue.flags( to_base( VKDeletionQueue::Flags::TREAT_AS_TRANSIENT ) );

        U32 runs = 0u;
        queue.push( [&runs]( VkDevice ) { ++runs; }, { 2u, 0u, 3u } );

        for ( U32 frame = 0u; frame < 2u * (Config::MAX_FRAMES_IN_FLIGHT + 1u); ++frame )
        {
            queue.onFrameEnd( { 1u, 0u, 3u } );
            queue.onFrameEnd( { 2u, 0u, 2u } );
        }
        queue.flush( VK_NULL_HANDLE );
        CHECK( runs == 0u );

        for ( U32 frame = 0u; frame < Config::MAX_FRAMES_IN_FLIGHT + 1u; ++frame )
        {
            queue.onFrameEnd( { 2u, 0u, 3u } );
        }
        queue.flush( VK_NULL_HANDLE );
        CHECK( runs == 1u );
    }

    TEST_CASE( "Vulkan deletion queue keeps captured state when its storage grows", "[vulkan][memory]" )
    {
        constexpr U32 ENTRY_COUNT = 70u;

        VKDeletionQueue queue;
        vector<U32> order;
        for ( U32 i = 0u; i < ENTRY_COUNT; ++i )
        {
            queue.push( [&order, i]( VkDevice ) { order.push_back( i ); } );
        }

        queue.flush( VK_NULL_HANDLE );

        REQUIRE( order.size() == ENTRY_COUNT );
        for ( U32 i = 0u; i < ENTRY_COUNT; ++i )
        {
            CHECK( order[i] == i );
        }
        CHECK( queue.empty() );
    }
} // namespace Divide
