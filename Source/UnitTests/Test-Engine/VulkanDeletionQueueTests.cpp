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
