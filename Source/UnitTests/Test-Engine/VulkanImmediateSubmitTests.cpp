// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Platform/Video/RenderBackend/Vulkan/Headers/vkResources.h"

namespace Divide
{
    namespace
    {
        VkBuffer FakeBuffer( const uintptr_t value )
        {
            return reinterpret_cast<VkBuffer>( value );
        }
    }

    TEST_CASE( "Vulkan immediate slots claim the free slot with the oldest submission", "[vulkan][threading]" )
    {
        VKImmediateSlots<3> slots;
        const size_t a = slots.claim();
        const size_t b = slots.claim();
        const size_t c = slots.claim();
        slots.release( a, 7u );
        slots.release( b, 5u );
        slots.release( c, 9u );

        const size_t oldest = slots.claim();
        CHECK( oldest == b );
        CHECK( slots.serial( oldest ) == 5u );

        // The claimed slot is not handed out again while its owner waits and records
        const size_t next = slots.claim();
        CHECK( next == a );
        CHECK( slots.serial( next ) == 7u );
    }

    TEST_CASE( "Vulkan immediate slots hand out no slot while every slot is claimed", "[vulkan][threading]" )
    {
        VKImmediateSlots<2> slots;
        const size_t first = slots.claim();
        const size_t second = slots.claim();
        REQUIRE( first != VKImmediateSlots<2>::INVALID_SLOT );
        REQUIRE( second != VKImmediateSlots<2>::INVALID_SLOT );
        CHECK( first != second );
        CHECK_FALSE( slots.hasFree() );
        CHECK( slots.claim() == VKImmediateSlots<2>::INVALID_SLOT );

        slots.release( second, 4u );
        CHECK( slots.hasFree() );
        CHECK( slots.claim() == second );
    }

    TEST_CASE( "Vulkan immediate slot released without a submission keeps its previous serial", "[vulkan][threading]" )
    {
        VKImmediateSlots<1> slots;
        size_t slot = slots.claim();
        slots.release( slot, 12u );

        slot = slots.claim();
        slots.release( slot, slots.serial( slot ) );

        slot = slots.claim();
        CHECK( slots.serial( slot ) == 12u );
    }

    TEST_CASE( "Vulkan transfer request without a source buffer records only a valid post-write barrier", "[vulkan][memory]" )
    {
        VKTransferQueue::TransferRequest request{};
        request.dstBuffer = FakeBuffer( 0x20u );
        request.dstOffset = 64u;
        request.size = 128u;
        request.dstAccessMask = VK_ACCESS_2_SHADER_STORAGE_READ_BIT;
        request.dstStageMask = VK_PIPELINE_STAGE_2_COMPUTE_SHADER_BIT;

        const TransferRequestBarriers barriers = PrepareTransferRequestBarriers( request );
        REQUIRE( barriers._count == 1u );

        const VkBufferMemoryBarrier2& barrier = barriers._barriers[0];
        CHECK( barrier.sType == VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2 );
        CHECK( barrier.buffer == request.dstBuffer );
        CHECK( barrier.offset == request.dstOffset );
        CHECK( barrier.size == request.size );
        CHECK( barrier.srcStageMask == VK_PIPELINE_STAGE_2_TRANSFER_BIT );
        CHECK( barrier.dstStageMask == request.dstStageMask );
        CHECK( barrier.dstAccessMask == request.dstAccessMask );
    }

    TEST_CASE( "Vulkan transfer request with a source buffer records the pre-write and post-write barriers", "[vulkan][memory]" )
    {
        VKTransferQueue::TransferRequest request{};
        request.srcBuffer = FakeBuffer( 0x10u );
        request.dstBuffer = FakeBuffer( 0x20u );
        request.size = 256u;
        request.dstAccessMask = VK_ACCESS_2_VERTEX_ATTRIBUTE_READ_BIT;
        request.dstStageMask = VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT;

        const TransferRequestBarriers barriers = PrepareTransferRequestBarriers( request );
        REQUIRE( barriers._count == 2u );
        for ( U32 i = 0u; i < barriers._count; ++i )
        {
            CHECK( barriers._barriers[i].sType == VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER_2 );
            CHECK( barriers._barriers[i].buffer == request.dstBuffer );
        }
        CHECK( barriers._barriers[0].dstStageMask == VK_PIPELINE_STAGE_2_TRANSFER_BIT );
        CHECK( barriers._barriers[1].srcStageMask == VK_PIPELINE_STAGE_2_TRANSFER_BIT );
        CHECK( barriers._barriers[1].dstStageMask == request.dstStageMask );
    }
}
