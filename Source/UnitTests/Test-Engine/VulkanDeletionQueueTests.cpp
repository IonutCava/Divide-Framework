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

    TEST_CASE( "Vulkan immediate context completes up to just before its oldest pending submission", "[vulkan][memory]" )
    {
        // Slots hold serials 5, 6, 7 and 8; serial 8 is the newest submission.
        const std::array<U64, VKImmediateCmdContext::BUFFER_COUNT> slots{ 5u, 6u, 7u, 8u };

        CHECK( VKImmediateCmdContext::CompletedSerial( 8u, slots, 0b0000u ) == 8u );
        CHECK( VKImmediateCmdContext::CompletedSerial( 8u, slots, 0b1000u ) == 7u );
        CHECK( VKImmediateCmdContext::CompletedSerial( 8u, slots, 0b0001u ) == 4u );

        // Out-of-order completion: 6 and 8 still pending while 5 and 7 finished; nothing past 5 counts as complete.
        CHECK( VKImmediateCmdContext::CompletedSerial( 8u, slots, 0b1010u ) == 5u );

        // A wrapped ring: slot 0 was reused for serial 9 and is pending while the older slots finished.
        const std::array<U64, VKImmediateCmdContext::BUFFER_COUNT> wrapped{ 9u, 6u, 7u, 8u };
        CHECK( VKImmediateCmdContext::CompletedSerial( 9u, wrapped, 0b0001u ) == 8u );
        CHECK( VKImmediateCmdContext::CompletedSerial( 0u, {}, 0b0000u ) == 0u );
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
