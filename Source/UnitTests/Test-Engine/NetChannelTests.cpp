// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/CountAllocations.h"

#include "Networking/Headers/NetChannel.h"

#include <random>
#include <set>

namespace Divide
{
    using namespace Networking;

    namespace
    {
        enum MessageType : U8
        {
            /// Newest wins
            STATE = 0u,
            /// Reliable
            NOTE,
            /// Reliable, with the tick it happened on
            EVENT,
            /// Reliable, as large as a message may be
            LETTER
        };

        struct Number
        {
            U32 _value = 0u;
        };
        template<typename Visitor, ConstOrNot<Number> Message>
        constexpr void Fields( Visitor& visit, Message& message )
        {
            visit( As<Wire::Raw<32>>( message._value ) );
        }

        struct Letter
        {
            std::array<U32, Config::Networking::MAX_RELIABLE_MESSAGE_BYTES / sizeof( U32 )> _words{};
        };
        template<typename Visitor, ConstOrNot<Letter> Message>
        constexpr void Fields( Visitor& visit, Message& message )
        {
            visit.repeat( [&message]() { return message._words.size(); }, std::tuple_size_v<decltype( Letter::_words )>, [&]( const size_t i )
            {
                visit( As<Wire::Raw<32>>( message._words[i] ) );
            } );
        }

        constexpr std::array FORMATS
        {
            MessageFormat{ ._maxBits = MaxBits<Number>() },
            MessageFormat{ ._maxBits = MaxBits<Number>(), ._isReliable = true },
            MessageFormat{ ._maxBits = MaxBits<Number>(), ._isReliable = true, ._hasTick = true },
            MessageFormat{ ._maxBits = MaxBits<Letter>(), ._isReliable = true }
        };

        constexpr size_t IDLE_BITS = 42u;
        constexpr size_t FULL_BITS = IDLE_BITS + 5u + 3u * 32u;
        constexpr U32 WRONG_VALUE  = 0xBAD0BAD0u;

        /// A header with all numbers in full, as only a test may write it
        struct FullHeader
        {
            U32 _sequence     = 0u;
            U32 _confirmed    = 0u;
            U32 _confirmedOld = 0u;
            U32 _tick         = 0u;
            /// Of the sequence, the confirmed one and the tick, if they are not those of the full numbers
            std::optional<std::array<U32, 3>> _lowBits{};
        };
        void WriteFullHeader( BitWriter& writer, const FullHeader& header )
        {
            const auto low = header._lowBits.value_or( std::array{ header._sequence, header._confirmed, header._tick } );
            writer.write( low[0] & 16383u, 14u );
            writer.write( low[1] & 1023u, 10u );
            writer.write( header._confirmedOld, 8u );
            writer.write( low[2] & 1023u, 10u );
            writer.write( 31u, 5u );
            writer.write( header._tick, 32u );
            writer.write( header._sequence, 32u );
            writer.write( header._confirmed, 32u );
        }

        struct Heard
        {
            ReceivedMessage _message{};
            U32 _value = 0u;
        };

        /// Writes down what arrives. Numbers with WRONG_VALUE do not pass the check.
        class Listener final : public MessageHandler
        {
        public:
            explicit Listener( const size_t capacity ) { _heard.reserve( capacity ); }

            void check( const ReceivedMessage& message, BitReader& body ) noexcept override
            {
                if ( read( message, body ) == WRONG_VALUE )
                {
                    body.fail();
                }
            }

            void handle( const ReceivedMessage& message, BitReader& body ) noexcept override
            {
                const U32 value = read( message, body );
                _wrongBodies   += body.hasFailed() ? 1u : 0u;
                if ( _heard.size() < _heard.capacity() )
                {
                    _heard.push_back( { ._message = message, ._value = value } );
                }
            }

            [[nodiscard]] vector<Heard> of( const MessageType type ) const
            {
                vector<Heard> result;
                for ( const Heard& heard : _heard )
                {
                    if ( heard._message._type == type )
                    {
                        result.push_back( heard );
                    }
                }
                return result;
            }

            vector<Heard> _heard;
            U32 _wrongBodies = 0u;

        private:
            [[nodiscard]] static U32 read( const ReceivedMessage& message, BitReader& body ) noexcept
            {
                if ( message._type == LETTER )
                {
                    Letter letter{};
                    body >> letter;
                    return letter._words.back();
                }
                Number number{};
                body >> number;
                return number._value;
            }
        };

        /// Lets nothing through while it is cut, but remembers the last datagram all the same
        class CuttableLink final : public NetLink
        {
        public:
            explicit CuttableLink( NetLink& link )
                : _link( link )
            {
            }

            [[nodiscard]] bool send( const std::span<const Byte> datagram ) noexcept override
            {
                std::ranges::copy( datagram, _lastBytes.begin() );
                _lastSize = datagram.size();
                return _isCut || _link.send( datagram );
            }
            [[nodiscard]] size_t receive( const std::span<Byte> datagramOut ) noexcept override { return _link.receive( datagramOut ); }
            void advance( const U32 tick ) noexcept override { _link.advance( tick ); }
            [[nodiscard]] bool isOpen() const noexcept override { return _link.isOpen(); }

            [[nodiscard]] vector<Byte> last() const { return { _lastBytes.data(), _lastBytes.data() + _lastSize }; }

            bool _isCut = false;

        private:
            std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES> _lastBytes{};
            size_t _lastSize = 0u;
            NetLink& _link;
        };

        /// One end: its own bad network, channel and list of what it heard
        struct End
        {
            End( NetLink& link, const LinkConditions& conditions, const size_t capacity )
                : _conditioned( link, conditions )
                , _link( _conditioned )
                , _channel( _link, FORMATS, FORMATS )
                , _listener( capacity )
            {
            }

            ConditionedLink _conditioned;
            CuttableLink _link;
            NetChannel _channel;
            Listener _listener;
        };

        struct Session
        {
            explicit Session( const LinkConditions& conditions = {}, const size_t capacity = 20'000u )
                : _client( _connection.client(), conditions, capacity )
                , _host( _connection.host(), other( conditions ), capacity )
            {
            }

            [[nodiscard]] static LinkConditions other( LinkConditions conditions )
            {
                conditions._seed += 1000u;
                return conditions;
            }

            /// One datagram each way, the client first. The numbers go out as states.
            void step( const U32 clientTick, const U32 hostTick )
            {
                ++_now;
                step( _client, clientTick );
                step( _host, hostTick );
            }

            void step( End& end, const U32 tick )
            {
                end._channel.advance( _now );
                end._channel.receive( end._listener );
                end._channel.begin( tick );
                expect( end._channel.write( STATE, [tick]( BitWriter& packet ) { packet << Number{ tick }; } ) );
                expect( end._channel.send() );
            }

            void expect( const bool isTrue ) noexcept { _failures += isTrue ? 0u : 1u; }

            LoopbackConnection _connection;
            End _client;
            End _host;
            U32 _now      = 0u;
            U32 _failures = 0u;
        };

        constexpr LinkConditions BAD_NETWORK
        {
            ._seed             = 5u,
            ._delayTicks       = 4u,
            ._jitterTicks      = 3u,
            ._lossPercent      = 30u,
            ._duplicatePercent = 10u,
            ._reorderPercent   = 10u
        };

        /// Every number from 0 on, once and in order
        [[nodiscard]] bool IsComplete( const vector<Heard>& heard, const size_t count )
        {
            for ( size_t i = 0u; i < heard.size(); ++i )
            {
                if ( heard[i]._value != i )
                {
                    return false;
                }
            }
            return heard.size() == count;
        }
    } // namespace

    TEST_CASE( "A channel delivers on the tick of sending when the link is perfect", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>();
        End& client = session->_client;
        End& host   = session->_host;

        CHECK( client._channel.queue( NOTE, 0u, Number{ 7u } ) );
        CHECK( client._channel.queue( EVENT, 98u, Number{ 8u } ) );
        session->step( 100u, 500u );

        REQUIRE( host._listener._heard.size() == 3u );
        CHECK( host._listener._heard[0]._message._type == NOTE );
        CHECK( host._listener._heard[0]._value == 7u );
        CHECK( host._listener._heard[1]._message._type == EVENT );
        CHECK( host._listener._heard[1]._message._tick == 98u );
        CHECK( host._listener._heard[1]._message._datagramTick == 100u );
        CHECK( host._listener._heard[2]._message._type == STATE );
        CHECK( host._listener._heard[2]._message._tick == 100u );
        CHECK_FALSE( client._channel.confirmedTick( STATE ).has_value() );

        session->step( 101u, 501u );
        CHECK( client._channel.confirmedTick( STATE ) == 100u );
        CHECK( client._channel.roundTripTicks() == 1.f );
        CHECK( client._channel.silentTicks() == 0u );
        CHECK( client._channel.counters()._resentMessages == 0u );
    }

    TEST_CASE( "A datagram without messages costs six bytes", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>();
        session->step( 1u, 1u );
        session->step( 2u, 2u );

        NetChannel& client = session->_client._channel;
        const U64 before   = client.counters()._sentBits;
        client.begin( 3u );
        CHECK( client.send() );
        CHECK( client.counters()._sentBits - before == IDLE_BITS );
    }

    TEST_CASE( "Reliable messages arrive once and in order over a bad network", "[net-channel]" )
    {
        // Long enough for the 10 bit confirmed sequence and the 9 bit message number to wrap several times
        constexpr U32 TICKS      = 4000u;
        constexpr U32 QUIET      = 300u;
        constexpr U32 FIRST_TICK = 70'000u;

        const auto session = std::make_unique<Session>( BAD_NETWORK );
        End& client = session->_client;
        End& host   = session->_host;

        for ( U32 i = 0u; i < TICKS + QUIET; ++i )
        {
            if ( i < TICKS )
            {
                session->expect( client._channel.queue( i % 3u == 0u ? NOTE : EVENT, i, Number{ i } ) );
                session->expect( host._channel.queue( EVENT, FIRST_TICK + i, Number{ i } ) );
            }
            session->step( i, FIRST_TICK + i );
        }

        CHECK( session->_failures == 0u );
        U32 wrongTicks = 0u;
        for ( const End* end : { &client, &host } )
        {
            const U32 firstTick = end == &client ? FIRST_TICK : 0u;
            U32 expected   = 0u;
            U32 wrongOrder = 0u;
            U32 newest     = 0u;
            for ( const Heard& heard : end->_listener._heard )
            {
                if ( heard._message._type == STATE )
                {
                    wrongTicks += heard._message._tick != heard._value ? 1u : 0u;
                    // The flag tells late states from new ones
                    wrongOrder += heard._message._isNewest != ( heard._value >= newest ) ? 1u : 0u;
                    newest      = std::max( newest, heard._value );
                    continue;
                }
                wrongOrder += heard._value != expected ? 1u : 0u;
                wrongTicks += heard._message._type == EVENT && heard._message._tick != firstTick + heard._value ? 1u : 0u;
                ++expected;
            }
            CHECK( expected == TICKS );
            CHECK( wrongOrder == 0u );
            CHECK( end->_listener._wrongBodies == 0u );
            CHECK( end->_channel.counters()._brokenDatagrams == 0u );
            CHECK( end->_channel.counters()._staleDatagrams > 0u );
            CHECK( end->_channel.counters()._resentMessages > 0u );
            CHECK_FALSE( end->_channel.hasMoreToSend() );
        }
        CHECK( wrongTicks == 0u );
    }

    TEST_CASE( "A confirmed state was handled by the peer", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>( BAD_NETWORK );
        std::set<U32> handled;
        size_t seen      = 0u;
        U32 wrong        = 0u;
        U32 lastBaseline = 0u;
        for ( U32 tick = 1u; tick <= 3000u; ++tick )
        {
            session->step( tick, tick );
            const vector<Heard>& heard = session->_host._listener._heard;
            for ( ; seen < heard.size(); ++seen )
            {
                handled.insert( heard[seen]._value );
            }
            const std::optional<U32> confirmed = session->_client._channel.confirmedTick( STATE );
            if ( confirmed.has_value() )
            {
                wrong       += handled.contains( *confirmed ) && *confirmed >= lastBaseline ? 0u : 1u;
                lastBaseline = *confirmed;
            }
        }
        CHECK( wrong == 0u );
        // About the time for a round trip and a few losses
        CHECK( lastBaseline > 2950u );
    }

    TEST_CASE( "Ticks stay exact when the sender's tick stands still or jumps", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>( BAD_NETWORK );
        End& client = session->_client;

        // A lobby, a match, a new match and one with a tick far ahead
        U32 tick = 0u;
        for ( const auto& [firstTick, step] : { std::pair{ 40u, 0u }, { 5000u, 1u }, { 1u, 1u }, { 4'000'000'000u, 1u }, { 3'999'999'500u, 1u } } )
        {
            tick = firstTick;
            for ( U32 i = 0u; i < 400u; ++i, tick += step )
            {
                // Old events must keep their tick too
                const U32 eventTick = i % 50u == 0u ? firstTick / 2u : tick;
                session->expect( client._channel.queue( EVENT, eventTick, Number{ eventTick } ) );
                session->step( tick, 9u );
            }
        }
        for ( U32 i = 0u; i < 200u; ++i )
        {
            session->step( tick, 9u );
        }

        const vector<Heard> events = session->_host._listener.of( EVENT );
        CHECK( session->_failures == 0u );
        CHECK( events.size() == 2000u );
        CHECK( std::ranges::all_of( events, []( const Heard& heard ) { return heard._message._tick == heard._value; } ) );
        const vector<Heard> states = session->_host._listener.of( STATE );
        CHECK( std::ranges::all_of( states, []( const Heard& heard ) { return heard._message._tick == heard._value; } ) );
        CHECK( session->_host._channel.counters()._brokenDatagrams == 0u );
        CHECK( session->_client._channel.confirmedTick( STATE ) == tick );
    }

    TEST_CASE( "A jump of the tick forgets what was confirmed before", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>();
        session->step( 5000u, 1u );
        session->step( 5001u, 2u );
        REQUIRE( session->_client._channel.confirmedTick( STATE ) == 5000u );

        NetChannel& client = session->_client._channel;
        client.advance( 3u );
        client.receive( session->_client._listener );
        client.begin( 1u );
        CHECK_FALSE( client.confirmedTick( STATE ).has_value() );
    }

    TEST_CASE( "A channel survives silence and then catches up", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>();
        End& client = session->_client;
        U32 tick = 1u;
        for ( ; tick <= 10u; ++tick )
        {
            session->step( tick, tick );
        }

        client._link._isCut         = true;
        session->_host._link._isCut = true;
        U32 queued = 0u;
        for ( ; tick <= 200u; ++tick )
        {
            queued += client._channel.queue( NOTE, 0u, Number{ queued } ) ? 1u : 0u;
            session->step( tick, tick );
        }
        // Refuses more instead of forgetting any
        CHECK( queued == Config::Networking::MAX_RELIABLE_MESSAGES );
        // What the host sent before the cut still arrived one tick later
        CHECK( client._channel.silentTicks() == 189u );

        client._link._isCut         = false;
        session->_host._link._isCut = false;
        for ( ; tick <= 300u; ++tick )
        {
            session->step( tick, tick );
        }
        CHECK( IsComplete( session->_host._listener.of( NOTE ), queued ) );
        CHECK( client._channel.silentTicks() == 0u );
    }

    TEST_CASE( "A channel that is opened late has not been silent before", "[net-channel]" )
    {
        LoopbackConnection connection;
        NetChannel channel( connection.host(), {}, {} );
        channel.advance( 700u );
        CHECK( channel.silentTicks() == 0u );
        channel.advance( 705u );
        CHECK( channel.silentTicks() == 5u );
    }

    TEST_CASE( "A silence longer than the sequence numbers never delivers anything twice", "[net-channel]" )
    {
        // A game ends the connection long before, but only by looking at silentTicks
        for ( const U32 lost : { 255u, 256u, 257u, 511u, 512u, 513u, 700u, 1023u, 1024u, 1025u, 1500u, 16'384u } )
        {
            INFO( "Lost " << lost );
            const auto session = std::make_unique<Session>();
            End& client = session->_client;
            End& host   = session->_host;
            U32 tick    = 1u;
            U32 queued  = 0u;
            const auto step = [&]( const bool isCut )
            {
                client._link._isCut = isCut;
                if ( tick % 20u == 0u && client._channel.queue( NOTE, 0u, Number{ queued } ) )
                {
                    ++queued;
                }
                session->step( tick, tick );
                ++tick;
            };
            for ( U32 i = 0u; i < 50u; ++i )
            {
                step( false );
            }
            for ( U32 i = 0u; i < lost; ++i )
            {
                step( true );
            }
            CHECK( host._channel.silentTicks() >= lost );
            for ( U32 i = 0u; i < 1500u; ++i )
            {
                step( false );
            }
            // Whatever came through is in order and without gaps
            const vector<Heard> notes = host._listener.of( NOTE );
            CHECK( IsComplete( notes, notes.size() ) );
            CHECK( notes.size() + 1u >= queued );
            const vector<Heard> states = host._listener.of( STATE );
            CHECK( states.back()._value == tick - 1u );
            CHECK( std::ranges::all_of( states, []( const Heard& heard ) { return heard._message._tick == heard._value; } ) );

            // And the headers are short again
            CHECK( tick % 20u != 0u );
            const U64 before = client._channel.counters()._sentBits;
            step( false );
            CHECK( client._channel.counters()._sentBits - before == IDLE_BITS + 5u + MaxBits<Number>() );
        }
    }

    TEST_CASE( "A copy that comes late never passes for a new datagram", "[net-channel]" )
    {
        constexpr U32 LONGEST = 16'127u; // Datagrams after the original, over 4 minutes at 60 Hz
        constexpr U32 TICKS   = 17'000u; // Until the sequence has wrapped

        const auto session = std::make_unique<Session>( LinkConditions{}, 2u * TICKS );
        End& client = session->_client;
        End& host   = session->_host;
        vector<Byte> copy;
        U32 copies = 0u;
        U32 queued = 0u;
        for ( U32 tick = 1u; tick <= TICKS; ++tick )
        {
            if ( tick % 4u == 0u )
            {
                session->expect( client._channel.queue( NOTE, 0u, Number{ queued++ } ) );
            }
            session->step( tick, tick );
            if ( tick == 8u )
            {
                copy = client._link.last();
            }
            if ( !copy.empty() && copies <= LONGEST )
            {
                session->expect( session->_connection.client().send( copy ) );
                ++copies;
            }
        }
        CHECK( session->_failures == 0u );
        CHECK( host._channel.counters()._staleDatagrams == copies );
        CHECK( host._channel.counters()._receivedDatagrams == TICKS );
        CHECK( IsComplete( host._listener.of( NOTE ), queued ) );
    }

    TEST_CASE( "A late datagram does not confirm a lost message", "[net-channel]" )
    {
        constexpr U32 LATE = 50u;
        constexpr U32 LOST = LATE + 1024u; // The same low bits
        const auto session = std::make_unique<Session>();
        End& client = session->_client;
        End& host   = session->_host;
        const auto stepClient = [&session, &client, &host]( const U32 tick )
        {
            ++session->_now;
            session->step( client, tick );
            host._channel.advance( session->_now );
            host._channel.receive( host._listener );
        };

        for ( U32 tick = 1u; tick < LATE; ++tick )
        {
            session->step( tick, tick );
        }
        host._link._isCut = true;
        session->step( LATE, LATE );
        const vector<Byte> late = host._link.last();
        host._link._isCut       = false;

        // The host only listens
        for ( U32 tick = LATE + 1u; tick < LOST; ++tick )
        {
            stepClient( tick );
        }
        CHECK( client._channel.queue( NOTE, 0u, Number{ 0u } ) );
        client._link._isCut = true;
        stepClient( LOST );
        client._link._isCut = false;
        CHECK( host._listener.of( NOTE ).empty() );

        session->step( host, LATE + 1u );
        CHECK( session->_connection.host().send( late ) );
        for ( U32 i = 1u; i < 50u; ++i )
        {
            session->step( LOST + i, LATE + 1u + i );
        }
        CHECK( client._channel.counters()._resentMessages == 1u );
        CHECK( IsComplete( host._listener.of( NOTE ), 1u ) );
        // What else the late one brought still counts
        CHECK( client._channel.counters()._staleDatagrams == 0u );
        CHECK( std::ranges::count( client._listener.of( STATE ), LATE, []( const Heard& heard ) { return heard._value; } ) == 1 );
        CHECK( session->_failures == 0u );
    }

    TEST_CASE( "Messages sent again that come late are not read as later ones", "[net-channel]" )
    {
        constexpr U32 IN_A_DATAGRAM = 15u;
        const U32 first = GENERATE( 15u, 16u, to_U32( Config::Networking::MAX_RELIABLE_MESSAGES ) );
        CAPTURE( first );
        const auto session = std::make_unique<Session>();
        End& client = session->_client;
        End& host   = session->_host;
        U32 queued  = 0u;
        const auto queue = [&session, &client, &queued]( const U32 count )
        {
            for ( U32 i = 0u; i < count; ++i )
            {
                session->expect( client._channel.queue( NOTE, 0u, Number{ queued++ } ) );
            }
        };
        const auto hostListens = [&session, &host]()
        {
            host._channel.advance( session->_now );
            host._channel.receive( host._listener );
        };
        const auto stepClient = [&session, &client, &hostListens]()
        {
            ++session->_now;
            session->step( client, session->_now );
            hostListens();
        };

        // The host gets all of them, but the client does not hear about it and sends the first ones again
        queue( first );
        while ( host._listener.of( NOTE ).size() < first && session->_now < 20u )
        {
            stepClient();
        }
        CHECK( IsComplete( host._listener.of( NOTE ), first ) );
        client._link._isCut = true;
        while ( client._channel.counters()._resentMessages == 0u && session->_now < 100u )
        {
            stepClient();
        }
        CHECK( client._channel.counters()._resentMessages == IN_A_DATAGRAM );
        const vector<Byte> late = client._link.last();
        client._link._isCut     = false;

        // As many new ones as fit into the datagrams that may overtake
        session->step( host, 1u );
        client._channel.advance( session->_now );
        client._channel.receive( client._listener );
        queue( 8u * IN_A_DATAGRAM );
        for ( U32 i = 0u; i < 8u; ++i )
        {
            stepClient();
        }
        CHECK( IsComplete( host._listener.of( NOTE ), queued ) );
        CHECK( session->_connection.client().send( late ) );
        hostListens();
        CHECK( host._channel.counters()._staleDatagrams == 0u );

        for ( U32 i = 0u; i < 50u; ++i )
        {
            session->step( session->_now + 1u, 2u + i );
            // Once the client has heard that there is room, until a while before the end
            queue( i > 0u && i < 40u ? 10u : 0u );
        }
        CHECK( IsComplete( host._listener.of( NOTE ), queued ) );
        CHECK( session->_failures == 0u );
    }

    TEST_CASE( "A datagram from before a jump of the tick is not read as a later one", "[net-channel]" )
    {
        // Half the range of the tick's low bits, or just less
        const U32 jump = GENERATE( 61u, 300u, 510u, 511u, 512u, 5000u );
        CAPTURE( jump );
        const auto session = std::make_unique<Session>();
        End& client = session->_client;
        End& host   = session->_host;
        for ( U32 tick = 80u; tick < 90u; ++tick )
        {
            session->step( tick, tick );
        }
        client._link._isCut = true;
        session->step( 90u, 90u );
        const vector<Byte> late = client._link.last();
        client._link._isCut     = false;
        session->step( 100u, 91u );
        session->step( 100u + jump, 92u );

        CHECK( session->_connection.client().send( late ) );
        session->step( 101u + jump, 93u );
        CHECK( host._channel.counters()._staleDatagrams == 1u );
        const vector<Heard> states = host._listener.of( STATE );
        CHECK( states.size() == 13u );
        CHECK( std::ranges::all_of( states, []( const Heard& heard ) { return heard._message._tick == heard._value; } ) );
        CHECK( session->_failures == 0u );
    }

    TEST_CASE( "A side that stands still for long and then answers the oldest datagrams confirms only those", "[net-channel]" )
    {
        // As a machine that loads: the link kept the first datagrams and dropped the rest, and the simulation tick did not move
        for ( const bool isHostStill : { true, false } )
        {
            for ( const U32 ticks : { 60u, 255u, 256u, 257u, 511u, 512u, 700u, 1023u, 1024u, 1025u, 1100u, 1500u, 5000u } )
            {
                INFO( ( isHostStill ? "Host" : "Client" ) << " still for " << ticks );
                const auto session = std::make_unique<Session>( LinkConditions{}, 60'000u );
                End& still         = isHostStill ? session->_host : session->_client;
                End& busy          = isHostStill ? session->_client : session->_host;
                U32 busyTick       = 0u;
                U32 stillTick      = 0u;
                U32 queued         = 0u;
                const auto step    = [&]( const bool isStill )
                {
                    ++session->_now;
                    ++busyTick;
                    if ( busyTick % 20u == 0u && busy._channel.queue( NOTE, 0u, Number{ queued } ) )
                    {
                        ++queued;
                    }
                    busy._channel.advance( session->_now );
                    busy._channel.receive( busy._listener );
                    // The rest of the queue refuses what comes while nobody reads it
                    busy._channel.begin( busyTick );
                    const bool isSent = busy._channel.write( STATE, [busyTick]( BitWriter& packet ) { packet << Number{ busyTick }; } ) && busy._channel.send();
                    session->expect( isSent || isStill );
                    if ( !isStill )
                    {
                        session->step( still, ++stillTick );
                    }
                };
                const auto run = [&]( const U32 count, const bool isStill )
                {
                    for ( U32 i = 0u; i < count; ++i )
                    {
                        step( isStill );
                    }
                };
                run( 50u, false );
                run( ticks, true );
                run( 1500u, false );

                CHECK( session->_failures == 0u );
                const vector<Heard> notes = still._listener.of( NOTE );
                CHECK( IsComplete( notes, notes.size() ) );
                CHECK( notes.size() + 1u >= queued );
                CHECK( still._listener.of( STATE ).back()._value == busyTick );
                CHECK( busy._channel.confirmedTick( STATE ).value_or( 0u ) + 3u >= busyTick );
            }
        }
    }

    TEST_CASE( "A peer is believed about what it received, but not about datagrams nobody sent", "[net-channel]" )
    {
        // The liar hears nothing of what this side sends but claims all of it, and every second time also the next one
        const auto connection = std::make_unique<LoopbackConnection>();
        const auto channel    = std::make_unique<NetChannel>( connection->host(), FORMATS, FORMATS );
        Listener listener( 10u );
        std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES> buffer{};
        constexpr U32 TICKS = 3000u;
        U32 failures = 0u;
        U32 wrong    = 0u;
        for ( U32 tick = 1u; tick <= TICKS; ++tick )
        {
            channel->advance( tick );
            for ( const U32 confirmed : { tick, tick - 1u } )
            {
                BitWriter lie{ buffer };
                WriteFullHeader( lie, { ._sequence = tick, ._confirmed = confirmed, ._confirmedOld = 255u, ._tick = tick } );
                failures += connection->client().send( lie.bytes() ) ? 0u : 1u;
            }
            channel->receive( listener );
            wrong += channel->confirmedTick( STATE ).value_or( 0u ) == tick - 1u ? 0u : 1u;

            failures += channel->queue( NOTE, 0u, Number{ tick } ) ? 0u : 1u;
            channel->begin( tick );
            failures += channel->write( STATE, [tick]( BitWriter& packet ) { packet << Number{ tick }; } ) ? 0u : 1u;
            failures += channel->send() ? 0u : 1u;
            while ( connection->client().receive( buffer ) != 0u )
            {
            }
        }
        CHECK( failures == 0u );
        CHECK( wrong == 0u );
        CHECK( channel->counters()._receivedDatagrams == TICKS );
        CHECK( channel->counters()._brokenDatagrams == TICKS );
        CHECK_FALSE( channel->isBroken() );
        CHECK( channel->counters()._resentMessages == 0u );
    }

    TEST_CASE( "A full header that contradicts itself is dropped", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>();
        End& host          = session->_host;
        for ( U32 tick = 1u; tick <= 20u; ++tick )
        {
            session->step( tick, tick );
        }
        const std::optional<U32> confirmed = host._channel.confirmedTick( STATE );
        const size_t heard                 = host._listener._heard.size();
        const auto receive                 = [&]( const FullHeader& header, const size_t cutBytes = 0u )
        {
            std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES> buffer{};
            BitWriter writer{ buffer };
            WriteFullHeader( writer, header );
            REQUIRE( session->_connection.client().send( writer.bytes().first( writer.bytes().size() - cutBytes ) ) );
            const U32 before = host._channel.counters()._brokenDatagrams;
            host._channel.receive( host._listener );
            return host._channel.counters()._brokenDatagrams - before == 1u;
        };
        const FullHeader good{ ._sequence = 21u, ._confirmed = 20u, ._tick = 21u };

        FullHeader bad = good;
        bad._sequence  = 0u;
        CHECK( receive( bad ) );
        bad            = good;
        bad._confirmed = 21u;
        CHECK( receive( bad ) );
        bad._confirmed = U32_MAX;
        CHECK( receive( bad ) );
        for ( const U32 field : { 0u, 1u, 2u } )
        {
            bad           = good;
            bad._lowBits  = { good._sequence, good._confirmed, good._tick };
            ( *bad._lowBits )[field] ^= 1u;
            CHECK( receive( bad ) );
        }
        CHECK( receive( good, 1u ) );
        CHECK( host._channel.confirmedTick( STATE ) == confirmed );
        CHECK( host._listener._heard.size() == heard );

        // All that was wrong with them was what they said
        CHECK_FALSE( receive( good ) );
        CHECK_FALSE( host._channel.isBroken() );
    }

    TEST_CASE( "More datagrams per tick empty a long queue at once", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>();
        NetChannel& client = session->_client._channel;
        for ( U32 i = 0u; i < 40u; ++i )
        {
            CHECK( client.queue( NOTE, 0u, Number{ i } ) );
        }

        U32 datagrams = 0u;
        do
        {
            client.begin( 1u );
            CHECK( client.send() );
            ++datagrams;
        }
        while ( client.hasMoreToSend() );
        CHECK( datagrams == 3u );
        session->_host._channel.receive( session->_host._listener );
        CHECK( IsComplete( session->_host._listener.of( NOTE ), 40u ) );
        CHECK( client.counters()._resentMessages == 0u );
    }

    TEST_CASE( "Large reliable messages share datagrams with states", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>( BAD_NETWORK );
        constexpr U32 LETTERS = 30u;
        for ( U32 i = 0u; i < LETTERS; ++i )
        {
            Letter letter{};
            letter._words.fill( i );
            CHECK( session->_client._channel.queue( LETTER, 0u, letter ) );
        }
        for ( U32 tick = 1u; tick < 200u; ++tick )
        {
            session->step( tick, tick );
        }
        CHECK( session->_failures == 0u );
        CHECK( IsComplete( session->_host._listener.of( LETTER ), LETTERS ) );
    }

    TEST_CASE( "A message that does not fit leaves the datagram intact", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>();
        NetChannel& client = session->_client._channel;
        client.begin( 1u );
        CHECK_FALSE( client.write( STATE, []( BitWriter& packet )
        {
            packet << Number{ 1u } << Number{ 2u };
        } ) );
        CHECK( client.write( STATE, []( BitWriter& packet ) { packet << Number{ 3u }; } ) );
        CHECK( client.send() );

        session->_host._channel.receive( session->_host._listener );
        REQUIRE( session->_host._listener._heard.size() == 1u );
        CHECK( session->_host._listener._heard[0]._value == 3u );
    }

    namespace
    {
        using Datagram = vector<Byte>;

        /// Datagrams a client really sent, in order, and the reliable numbers in them go up from 0
        [[nodiscard]] vector<Datagram> RecordDatagrams( const U32 count )
        {
            const auto connection = std::make_unique<LoopbackConnection>();
            const auto channel    = std::make_unique<NetChannel>( connection->client(), FORMATS, FORMATS );
            vector<Datagram> datagrams;
            U32 number = 0u;
            for ( U32 tick = 1u; tick <= count; ++tick )
            {
                CHECK( channel->queue( NOTE, 0u, Number{ number++ } ) );
                CHECK( channel->queue( EVENT, tick - 1u, Number{ number++ } ) );
                channel->begin( tick );
                CHECK( channel->write( STATE, [tick]( BitWriter& packet ) { packet << Number{ tick }; } ) );
                CHECK( channel->send() );

                std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES> buffer{};
                const size_t size = connection->host().receive( buffer );
                datagrams.emplace_back( buffer.data(), buffer.data() + size );
            }
            return datagrams;
        }

        /// A host that has not heard anything yet
        struct Target
        {
            LoopbackConnection _connection;
            NetChannel _channel{ _connection.host(), FORMATS, FORMATS };
            Listener _listener{ 100u };

            void receive( const std::span<const Byte> datagram )
            {
                CHECK( _connection.client().send( datagram ) );
                _channel.receive( _listener );
            }
        };
    } // namespace

    TEST_CASE( "A broken datagram is dropped whole", "[net-channel]" )
    {
        const Datagram good = RecordDatagrams( 1u ).front();

        SECTION( "Cut short" )
        {
            const auto whole = std::make_unique<Target>();
            whole->receive( good );
            U32 accepted = 0u;
            for ( size_t size = 1u; size < good.size(); ++size )
            {
                const auto target = std::make_unique<Target>();
                target->receive( std::span<const Byte>( good ).first( size ) );
                const vector<Heard>& heard = target->_listener._heard;
                if ( target->_channel.counters()._brokenDatagrams == 0u )
                {
                    // A cut between two messages looks like a datagram that had fewer of them
                    ++accepted;
                    CHECK( heard.size() < whole->_listener._heard.size() );
                    for ( const Heard& message : heard )
                    {
                        CHECK( std::ranges::any_of( whole->_listener._heard, [&message]( const Heard& sent ) { return sent._message._type == message._message._type && sent._value == message._value; } ) );
                    }
                    continue;
                }
                CHECK( heard.empty() );
            }
            CHECK( accepted <= 2u );
        }
        SECTION( "With extra bytes" )
        {
            for ( const U8 extra : { 0x00u, 0x01u, 0xFFu } )
            {
                Datagram longer = good;
                longer.push_back( Byte{ extra } );
                const auto target = std::make_unique<Target>();
                target->receive( longer );
                CHECK( target->_listener._heard.empty() );
                CHECK( target->_channel.counters()._brokenDatagrams == 1u );
            }
        }
        SECTION( "With one message its handler refuses" )
        {
            const auto connection = std::make_unique<LoopbackConnection>();
            const auto sender     = std::make_unique<NetChannel>( connection->client(), FORMATS, FORMATS );
            const auto receiver   = std::make_unique<NetChannel>( connection->host(), FORMATS, FORMATS );
            Listener listener( 10u );
            CHECK( sender->queue( NOTE, 0u, Number{ 1u } ) );
            sender->begin( 1u );
            CHECK( sender->write( STATE, []( BitWriter& packet ) { packet << Number{ WRONG_VALUE }; } ) );
            CHECK( sender->send() );
            receiver->receive( listener );
            CHECK( listener._heard.empty() );
            CHECK( receiver->counters()._brokenDatagrams == 1u );
        }

        SECTION( "With two states" )
        {
            // The body of the state again behind a second type, as no channel writes it
            BitReader reader{ good };
            std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES> buffer{};
            BitWriter writer{ buffer };
            constexpr size_t STATE_BITS = 5u + MaxBits<Number>();
            // The first datagram has the full numbers behind the header
            const size_t stateStart = FULL_BITS;
            for ( size_t i = 0u; i < stateStart; ++i )
            {
                writer.write( reader.read( 1u ), 1u );
            }
            std::array<U32, STATE_BITS> state{};
            std::ranges::generate( state, [&reader]() { return reader.read( 1u ); } );
            const size_t once = writer.bitCount() + STATE_BITS;
            for ( U32 copy = 0u; copy < 2u; ++copy )
            {
                std::ranges::for_each( state, [&writer]( const U32 bit ) { writer.write( bit, 1u ); } );
            }

            const auto twice = std::make_unique<Target>();
            twice->receive( writer.bytes() );
            CHECK( twice->_listener._heard.empty() );
            CHECK( twice->_channel.counters()._brokenDatagrams == 1u );

            writer.rewind( once );
            const auto single = std::make_unique<Target>();
            single->receive( writer.bytes() );
            CHECK( single->_listener._heard.size() == 1u );
        }

        // The good one still works afterwards
        const auto target = std::make_unique<Target>();
        target->receive( std::span<const Byte>( good ).first( good.size() - 1u ) );
        target->receive( good );
        CHECK( target->_listener._heard.size() == 3u );
        CHECK_FALSE( target->_channel.isBroken() );
    }

    TEST_CASE( "Only broken datagrams in a row end a connection", "[net-channel]" )
    {
        const vector<Datagram> good = RecordDatagrams( 5u );
        constexpr std::array NOISE{ Byte{ 0xFFu }, Byte{ 0xFFu } };

        const auto target = std::make_unique<Target>();
        for ( const Datagram& datagram : good )
        {
            for ( U32 i = 0u; i < 7u; ++i )
            {
                target->receive( NOISE );
            }
            CHECK_FALSE( target->_channel.isBroken() );
            target->receive( datagram );
        }
        for ( U32 i = 0u; i < 8u; ++i )
        {
            target->receive( NOISE );
        }
        CHECK( target->_channel.isBroken() );
    }

    TEST_CASE( "A channel survives any bytes", "[net-channel][fuzz]" )
    {
        std::mt19937 random{ 11u };
        const vector<Datagram> good = RecordDatagrams( 40u );
        const auto target = std::make_unique<Target>();
        U32 wrongNumbers = 0u;

        for ( U32 round = 0u; round < 60'000u; ++round )
        {
            Datagram datagram = good[random() % good.size()];
            switch ( random() % 3u )
            {
                case 0u:
                    // A few flipped bits in a real datagram get much further than noise
                    for ( U32 flips = 1u + random() % 3u; flips > 0u; --flips )
                    {
                        datagram[random() % datagram.size()] ^= Byte{ static_cast<U8>( 1u << random() % 8u ) };
                    }
                    break;
                case 1u:
                    datagram.resize( 1u + random() % 60u );
                    std::ranges::generate( datagram, [&random]() { return Byte{ static_cast<U8>( random() ) }; } );
                    break;
                default:
                    datagram.resize( 1u + random() % ( datagram.size() + 8u ) );
                    break;
            }
            const auto wasSent = target->_connection.client().send( datagram );
            DIVIDE_UNUSED( wasSent );
            target->_channel.receive( target->_listener );
            wrongNumbers += static_cast<U32>( std::ranges::count_if( target->_listener._heard, []( const Heard& heard ) { return heard._message._type >= FORMATS.size() || heard._value == WRONG_VALUE; } ) );
            target->_listener._heard.clear();

            // Answers too, since the peer's confirmations change what goes out
            const bool isQueued = target->_channel.queue( EVENT, round, Number{ round } );
            DIVIDE_UNUSED( isQueued );
            target->_channel.advance( round );
            target->_channel.begin( round );
            const bool isSent = target->_channel.send();
            DIVIDE_UNUSED( isSent );
        }
        CHECK( wrongNumbers == 0u );
        CHECK( target->_listener._wrongBodies == 0u );
        CHECK( target->_channel.counters()._brokenDatagrams > 0u );
        CHECK( target->_channel.counters()._receivedDatagrams > 0u );
    }

#if DVD_ALLOCATION_TRACKING
    TEST_CASE( "Links and channels never allocate after construction", "[net-channel]" )
    {
        const auto session = std::make_unique<Session>( BAD_NETWORK );
        U32 tick = 1u;
        const U64 allocations = CountAllocations( [&]()
        {
            for ( ; tick <= 600u; ++tick )
            {
                session->expect( session->_client._channel.queue( EVENT, tick, Number{ tick } ) );
                session->expect( session->_host._channel.queue( NOTE, tick, Number{ tick } ) );
                session->step( tick, tick );
            }
        } );
        CHECK( allocations == 0u );
        CHECK( session->_failures == 0u );
        CHECK( session->_host._listener._heard.size() > 600u );

        // The count itself works
        CHECK( CountAllocations( []() { const vector<U64> values( 100u, 1u ); DIVIDE_UNUSED( values ); } ) > 0u );
    }
#endif
} // namespace Divide
