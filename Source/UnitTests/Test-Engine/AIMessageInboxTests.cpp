// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "AI/Headers/AIEntity.h"
#include "AI/Headers/AIMessageInbox.h"

namespace Divide
{
    namespace
    {
        constexpr U32 PRODUCER_COUNT = 4u;
        constexpr U32 MESSAGES_PER_PRODUCER = 1000u;

        AI::AIMessage MakeMessage( const U32 producer, const U32 sequence )
        {
            return AI::AIMessage{ ._content = (producer << 16u) | sequence, ._type = static_cast<AI::AIMessageID>(producer) };
        }
    }

    TEST_CASE( "AI message senders resolve while they exist, with or without a team", "[ai]" )
    {
        I64 senderGUID = -1;
        {
            AI::AIEntity sender{ nullptr, float3{}, "sender" };
            senderGUID = sender.getGUID();
            REQUIRE( sender.getTeam() == nullptr );
            CHECK( AI::AIEntity::FindLiveEntity( senderGUID ) == &sender );
        }
        CHECK( AI::AIEntity::FindLiveEntity( senderGUID ) == nullptr );
    }

    TEST_CASE( "AI message inbox holds messages until the owner drains it", "[ai]" )
    {
        AI::AIMessageInbox inbox;
        inbox.push( MakeMessage( 1u, 0u ) );
        inbox.push( MakeMessage( 1u, 1u ) );
        CHECK( inbox.sizeApprox() == 2u );

        vector<U32> handled;
        inbox.drain( [&handled]( const AI::AIMessage& message )
        {
            handled.push_back( std::any_cast<U32>( message._content ) );
        } );

        REQUIRE( handled.size() == 2u );
        CHECK( handled[0] == ((1u << 16u) | 0u) );
        CHECK( handled[1] == ((1u << 16u) | 1u) );
        CHECK( inbox.sizeApprox() == 0u );

        U32 laterCalls = 0u;
        inbox.drain( [&laterCalls]( const AI::AIMessage& ) { ++laterCalls; } );
        CHECK( laterCalls == 0u );
    }

    TEST_CASE( "AI message inbox defers messages pushed by a handler until the next drain", "[ai]" )
    {
        AI::AIMessageInbox inbox;
        // The sender stays alive until the drain ends, so the queue cannot hand its producer slot to the draining thread
        std::promise<void> sent;
        std::promise<void> drained;
        std::thread otherSender( [&inbox, &sent, drainedFuture = drained.get_future()]()
        {
            inbox.push( MakeMessage( 1u, 0u ) );
            inbox.push( MakeMessage( 1u, 1u ) );
            sent.set_value();
            drainedFuture.wait();
        } );
        sent.get_future().wait();
        SCOPE_EXIT
        {
            if ( otherSender.joinable() )
            {
                drained.set_value();
                otherSender.join();
            }
        };

        vector<U32> handled;
        inbox.drain( [&]( const AI::AIMessage& message )
        {
            const U32 content = std::any_cast<U32>( message._content );
            handled.push_back( content );
            if ( content == ((1u << 16u) | 0u) )
            {
                inbox.push( MakeMessage( 2u, 0u ) );
                inbox.push( MakeMessage( 2u, 1u ) );
            }
        } );

        REQUIRE( handled.size() == 2u );
        CHECK( handled[0] == ((1u << 16u) | 0u) );
        CHECK( handled[1] == ((1u << 16u) | 1u) );

        handled.clear();
        inbox.drain( [&handled]( const AI::AIMessage& message )
        {
            handled.push_back( std::any_cast<U32>( message._content ) );
        } );
        REQUIRE( handled.size() == 2u );
        CHECK( handled[0] == ((2u << 16u) | 0u) );
        CHECK( handled[1] == ((2u << 16u) | 1u) );
    }

    TEST_CASE( "AI message inbox delivers every concurrent message once in per-sender order", "[ai]" )
    {
        AI::AIMessageInbox inbox;

        vector<std::thread> producers;
        producers.reserve( PRODUCER_COUNT );
        for ( U32 producer = 0u; producer < PRODUCER_COUNT; ++producer )
        {
            producers.emplace_back( [&inbox, producer]()
            {
                for ( U32 sequence = 0u; sequence < MESSAGES_PER_PRODUCER; ++sequence )
                {
                    inbox.push( MakeMessage( producer, sequence ) );
                }
            } );
        }
        for ( std::thread& producer : producers )
        {
            producer.join();
        }

        std::array<U32, PRODUCER_COUNT> nextSequence{};
        U32 total = 0u;
        bool inOrder = true;
        inbox.drain( [&]( const AI::AIMessage& message )
        {
            const U32 payload = std::any_cast<U32>( message._content );
            const U32 producer = payload >> 16u;
            const U32 sequence = payload & 0xFFFFu;
            REQUIRE( producer < PRODUCER_COUNT );
            CHECK( static_cast<U32>(message._type) == producer );
            inOrder = inOrder && sequence == nextSequence[producer];
            nextSequence[producer] = sequence + 1u;
            ++total;
        } );

        CHECK( inOrder );
        CHECK( total == PRODUCER_COUNT * MESSAGES_PER_PRODUCER );
        for ( const U32 next : nextSequence )
        {
            CHECK( next == MESSAGES_PER_PRODUCER );
        }
    }
} // namespace Divide
