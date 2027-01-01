// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/LoopTimingData.h"
#include "Networking/Headers/NetLink.h"

namespace Divide
{
    using namespace Networking;

    namespace
    {
        using Buffer = std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES>;

        [[nodiscard]] bool SendNumber( NetLink& link, const U32 number )
        {
            return link.send( std::as_bytes( std::span( &number, 1u ) ) );
        }

        /// Everything that waits, in the order it comes
        void ReceiveNumbers( NetLink& link, vector<U32>& numbersOut )
        {
            Buffer buffer{};
            while ( link.receive( buffer ) == sizeof( U32 ) )
            {
                U32 number = 0u;
                std::memcpy( &number, buffer.data(), sizeof( number ) );
                numbersOut.push_back( number );
            }
        }

        struct Arrival
        {
            U32 _tick   = 0u;
            U32 _number = 0u;

            [[nodiscard]] bool operator==( const Arrival& ) const = default;
        };

        /// One numbered datagram per tick, then enough empty ticks for the last to arrive. The link's own tick starts after the offset.
        [[nodiscard]] vector<Arrival> Run( const LinkConditions& conditions, const U32 ticks, const U32 tickOffset = 0u )
        {
            const auto connection = std::make_unique<LoopbackConnection>();
            const auto link       = std::make_unique<ConditionedLink>( connection->client(), conditions );
            vector<Arrival> arrivals;
            vector<U32> numbers;
            for ( U32 tick = 1u; tick <= ticks + 60u; ++tick )
            {
                link->advance( tickOffset + tick );
                if ( tick <= ticks )
                {
                    REQUIRE( SendNumber( *link, tick ) );
                }
                numbers.clear();
                ReceiveNumbers( connection->host(), numbers );
                for ( const U32 number : numbers )
                {
                    arrivals.push_back( { tick, number } );
                }
            }
            return arrivals;
        }
    } // namespace

    TEST_CASE( "A loopback link delivers whole datagrams in order", "[net-link]" )
    {
        const auto connection = std::make_unique<LoopbackConnection>();
        Buffer sent{};
        for ( size_t i = 0u; i < sent.size(); ++i )
        {
            sent[i] = static_cast<Byte>( i * 7u );
        }
        Buffer received{};
        CHECK( connection->host().receive( received ) == 0u );
        CHECK_FALSE( connection->client().send( {} ) );
        std::array<Byte, sent.size() + 1u> tooLarge{};
        CHECK_FALSE( connection->client().send( tooLarge ) );

        REQUIRE( connection->client().send( sent ) );
        REQUIRE( connection->client().send( std::span( sent ).first( 3u ) ) );
        CHECK( connection->client().receive( received ) == 0u );
        REQUIRE( connection->host().receive( received ) == sent.size() );
        CHECK( received == sent );
        CHECK( connection->host().receive( received ) == 3u );
        CHECK( connection->host().receive( received ) == 0u );
    }

    TEST_CASE( "A loopback link refuses what does not fit and keeps the rest", "[net-link]" )
    {
        const auto connection = std::make_unique<LoopbackConnection>();
        vector<U32> numbers;
        // More than one round through the ring
        for ( U32 round = 0u; round < 3u; ++round )
        {
            numbers.clear();
            for ( U32 i = 0u; i < Config::Networking::MAX_QUEUED_DATAGRAMS; ++i )
            {
                REQUIRE( SendNumber( connection->host(), i ) );
            }
            CHECK_FALSE( SendNumber( connection->host(), 999u ) );
            ReceiveNumbers( connection->client(), numbers );
            REQUIRE( numbers.size() == Config::Networking::MAX_QUEUED_DATAGRAMS );
            CHECK( std::ranges::is_sorted( numbers ) );
            CHECK( numbers.back() == Config::Networking::MAX_QUEUED_DATAGRAMS - 1u );
        }

        REQUIRE( SendNumber( connection->host(), 5u ) );
        connection->close();
        CHECK_FALSE( connection->client().isOpen() );
        CHECK_FALSE( SendNumber( connection->host(), 6u ) );
        numbers.clear();
        ReceiveNumbers( connection->client(), numbers );
        CHECK( numbers == vector<U32>{ 5u } );
    }

    TEST_CASE( "A link without conditions changes nothing", "[net-link]" )
    {
        const vector<Arrival> arrivals = Run( {}, 100u );
        REQUIRE( arrivals.size() == 100u );
        for ( const Arrival& arrival : arrivals )
        {
            CHECK( arrival._tick == arrival._number );
        }
    }

    TEST_CASE( "Bad network conditions repeat exactly for one seed", "[net-link]" )
    {
        const LinkConditions conditions
        {
            ._seed             = 42u,
            ._delayTicks       = 5u,
            ._jitterTicks      = 2u,
            ._lossPercent      = 20u,
            ._duplicatePercent = 10u,
            ._reorderPercent   = 10u
        };
        const vector<Arrival> arrivals = Run( conditions, 2000u );
        CHECK( arrivals == Run( conditions, 2000u ) );
        LinkConditions otherSeed = conditions;
        otherSeed._seed          = 43u;
        CHECK( arrivals != Run( otherSeed, 2000u ) );

        vector<U32> copies( 2001u, 0u );
        U32 overtakes = 0u;
        U32 previous  = 0u;
        for ( const Arrival& arrival : arrivals )
        {
            ++copies[arrival._number];
            overtakes += arrival._number < previous ? 1u : 0u;
            previous   = arrival._number;
            CHECK( arrival._tick >= arrival._number + 5u );
            CHECK( arrival._tick <= arrival._number + 5u + 2u + LinkConditions::REORDER_TICKS );
        }
        // 20% lost, but a tenth of those still arrive as their duplicate
        const auto missing = std::ranges::count( copies, 0u ) - 1;
        CHECK( missing > 280 );
        CHECK( missing < 440 );
        CHECK( std::ranges::count( copies, 2u ) > 100 );
        CHECK( overtakes > 100u );
    }

    TEST_CASE( "Delays and order stay the same when the tick starts again at 0", "[net-link]" )
    {
        const LinkConditions conditions{ ._seed = 3u, ._delayTicks = 6u, ._jitterTicks = 4u, ._reorderPercent = 20u };
        const vector<Arrival> arrivals = Run( conditions, 40u );
        CHECK( arrivals.size() == 40u );
        CHECK( arrivals == Run( conditions, 40u, U32_MAX - 20u ) );
    }

    TEST_CASE( "A conditioned link loses what it cannot hold", "[net-link]" )
    {
        const auto connection = std::make_unique<LoopbackConnection>();
        const auto link       = std::make_unique<ConditionedLink>( connection->client(), LinkConditions{ ._delayTicks = 10u } );
        link->advance( 1u );
        for ( U32 i = 0u; i < Config::Networking::MAX_QUEUED_DATAGRAMS + 5u; ++i )
        {
            CHECK( SendNumber( *link, i ) );
        }
        CHECK( link->lostDatagrams() == 5u );
        vector<U32> numbers;
        link->advance( 10u );
        ReceiveNumbers( connection->host(), numbers );
        CHECK( numbers.empty() );
        link->advance( 11u );
        ReceiveNumbers( connection->host(), numbers );
        CHECK( numbers.size() == Config::Networking::MAX_QUEUED_DATAGRAMS );
        CHECK( std::ranges::is_sorted( numbers ) );
    }

    TEST_CASE( "The longest delays lose nothing at one datagram per tick", "[net-link]" )
    {
        const std::optional<LinkConditions> conditions = ParseLinkConditions( "delay=1000,jitter=1000,reorder=100", TICKS_PER_SECOND );
        REQUIRE( conditions.has_value() );
        const auto connection = std::make_unique<LoopbackConnection>();
        const auto link       = std::make_unique<ConditionedLink>( connection->client(), *conditions );
        vector<U32> numbers;
        for ( U32 tick = 1u; tick <= 10u * TICKS_PER_SECOND; ++tick )
        {
            link->advance( tick );
            REQUIRE( SendNumber( *link, tick ) );
            ReceiveNumbers( connection->host(), numbers );
        }
        CHECK( link->lostDatagrams() == 0u );
    }

    TEST_CASE( "Link conditions are read from text or refused whole", "[net-link]" )
    {
        CHECK( ParseLinkConditions( "", 60u ) == LinkConditions{} );
        CHECK( ParseLinkConditions( "delay=80,jitter=20,loss=5", 60u ) == LinkConditions{ ._delayTicks = 5u, ._jitterTicks = 1u, ._lossPercent = 5u } );
        CHECK( ParseLinkConditions( "seed=9,duplicate=1,reorder=100", 60u ) == LinkConditions{ ._seed = 9u, ._duplicatePercent = 1u, ._reorderPercent = 100u } );
        for ( const char* text : { "loss=101", "delay=", "delay", "delay=5x", "loss=-1", "speed=4", "delay=1001", ",", "seed=4294967296" } )
        {
            INFO( text );
            CHECK_FALSE( ParseLinkConditions( text, 60u ).has_value() );
        }
    }
} // namespace Divide
