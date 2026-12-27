// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "UnitTests/Test-Engine/CountAllocations.h"

#include "Networking/Headers/NetChannel.h"
#include "Networking/Headers/Server.h"
#include "Networking/Headers/UdpLink.h"

namespace Divide
{
    using namespace Networking;

    namespace
    {
        using Buffer   = std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES>;
        using Endpoint = UdpSocket::Endpoint;

        constexpr const char* THIS_MACHINE = "127.0.0.1";
        /// Of a wait: several seconds
        constexpr U32 MAX_TICKS = 20'000u;

        /// The length of a tick here. Much shorter than a real one, but long enough for the operating system to hand on what was
        /// sent. Sleeping would take many times as long on some systems.
        void PassTick()
        {
            const auto end = std::chrono::steady_clock::now() + std::chrono::microseconds( 250 );
            while ( std::chrono::steady_clock::now() < end )
            {
                std::this_thread::yield();
            }
        }

        // The layout on the wire, as only a test may write it
        constexpr U8 KNOCK     = 1u;
        constexpr U8 CHALLENGE = 2u;
        constexpr U8 WELCOME   = 3u;
        constexpr U8 DATA      = 4u;
        constexpr U8 GOODBYE   = 5u;
        constexpr U32 PROTOCOL = 0x44565501u;
        constexpr size_t KNOCK_BYTES  = Config::Networking::MAX_DATAGRAM_BYTES;
        constexpr size_t ANSWER_BYTES = 17u;

        template<typename T>
        void Append( vector<Byte>& bytes, const T value )
        {
            for ( size_t i = 0u; i < sizeof( T ); ++i )
            {
                bytes.push_back( static_cast<Byte>( value >> ( 8u * i ) & 0xFFu ) );
            }
        }

        [[nodiscard]] vector<Byte> Knock( const U64 salt, const U64 token )
        {
            vector<Byte> bytes{ static_cast<Byte>( KNOCK ) };
            Append( bytes, PROTOCOL );
            Append( bytes, salt );
            Append( bytes, token );
            bytes.resize( KNOCK_BYTES );
            return bytes;
        }

        [[nodiscard]] vector<Byte> Goodbye( const U64 salt )
        {
            vector<Byte> bytes{ static_cast<Byte>( GOODBYE ) };
            Append( bytes, salt );
            return bytes;
        }

        [[nodiscard]] vector<Byte> WithToken( const U8 kind, const U64 token, const size_t payloadBytes )
        {
            vector<Byte> bytes{ static_cast<Byte>( kind ) };
            Append( bytes, token );
            bytes.resize( bytes.size() + payloadBytes, static_cast<Byte>( 0xEEu ) );
            return bytes;
        }

        [[nodiscard]] vector<Byte> WithSalt( const U8 kind, const U64 salt, const U64 token )
        {
            vector<Byte> bytes{ static_cast<Byte>( kind ) };
            Append( bytes, salt );
            Append( bytes, token );
            return bytes;
        }

        struct Answer
        {
            U64 _token = 0u;
            U8 _kind   = 0u;
        };

        /// Speaks to a host byte by byte
        struct Stranger
        {
            explicit Stranger( const U16 port )
                : _host( boost::asio::ip::make_address( THIS_MACHINE ), port )
            {
                REQUIRE_FALSE( _socket.connect( _host ) );
            }

            void send( const std::span<const Byte> bytes ) { REQUIRE( _socket.send( _host, bytes ) ); }

            /// The next answer that waits
            [[nodiscard]] std::optional<Answer> read()
            {
                Endpoint from;
                U32 readsLeft = 8u;
                const std::span<const Byte> bytes = _socket.receive( from, readsLeft );
                if ( bytes.size() != ANSWER_BYTES )
                {
                    return std::nullopt;
                }
                Answer answer{ ._kind = to_U8( bytes[0] ) };
                std::memcpy( &answer._token, bytes.data() + 9u, sizeof( answer._token ) );
                return answer;
            }

            UdpSocket _socket{};
            Endpoint _host;
        };

        /// For the message about foreign datagrams
        struct Language
        {
            Language() { platformInitRunListener::PlatformInit(); _scope.emplace(); }

            std::optional<platformInitRunListener::LocalizationScope> _scope{};
        };

        /// Speaks to a joining machine byte by byte
        struct FalseHost
        {
            FalseHost()
            {
                REQUIRE_FALSE( _socket.listen( Endpoint( boost::asio::ip::make_address( THIS_MACHINE ), 0u ) ) );
                _client = std::make_unique<UdpLink>( THIS_MACHINE, _socket.port() );
            }

            void step()
            {
                _client->advance( ++_tick );
                PassTick();
            }

            /// Waits for the next datagram of the client, with a knock's salt and token in it if it is one
            [[nodiscard]] U8 next()
            {
                for ( U32 i = 0u; i < MAX_TICKS; ++i )
                {
                    U32 readsLeft = 8u;
                    const std::span<const Byte> bytes = _socket.receive( _from, readsLeft );
                    if ( !bytes.empty() )
                    {
                        _last.assign( bytes.data(), bytes.data() + bytes.size() );
                        if ( bytes.size() == KNOCK_BYTES )
                        {
                            std::memcpy( &_salt, bytes.data() + 5u, sizeof( _salt ) );
                            std::memcpy( &_token, bytes.data() + 13u, sizeof( _token ) );
                        }
                        return to_U8( bytes[0] );
                    }
                    if ( _client != nullptr )
                    {
                        _client->advance( ++_tick );
                    }
                    PassTick();
                }
                return 0u;
            }

            void send( const std::span<const Byte> bytes ) { REQUIRE( _socket.send( _from, bytes ) ); }

            /// Steps until the client has counted that many foreign datagrams
            [[nodiscard]] bool hasForeign( const U32 count )
            {
                for ( U32 i = 0u; i < MAX_TICKS && _client->foreignDatagrams() < count; ++i )
                {
                    step();
                }
                return _client->foreignDatagrams() == count;
            }

            Language _language{};
            UdpSocket _socket{};
            Endpoint _from{};
            std::unique_ptr<UdpLink> _client;
            /// What next has found, as it came
            vector<Byte> _last{};
            U64 _salt  = 0u;
            U64 _token = 0u;
            U32 _tick  = 0u;
        };

        [[nodiscard]] bool SendNumber( NetLink& link, const U32 number )
        {
            return link.send( std::as_bytes( std::span( &number, 1u ) ) );
        }

        /// Everything that waits
        void ReceiveNumbers( NetLink& link, vector<U32>& numbersOut )
        {
            Buffer buffer{};
            while ( const size_t size = link.receive( buffer ) )
            {
                U32 number = 0u;
                REQUIRE( size == sizeof( number ) );
                std::memcpy( &number, buffer.data(), sizeof( number ) );
                numbersOut.push_back( number );
            }
        }

        struct Network
        {
            explicit Network( const ListenScope scope = ListenScope::LOOPBACK )
                : _host( std::make_unique<UdpHost>( U16{ 0u }, scope ) )
            {
                REQUIRE( _host->isOpen() );
                REQUIRE( _host->port() != 0u );
            }

            [[nodiscard]] std::unique_ptr<UdpLink> join( const char* const address = THIS_MACHINE ) const
            {
                auto link = std::make_unique<UdpLink>( address, _host->port() );
                REQUIRE( link->isOpen() );
                return link;
            }

            /// Runs ticks until something is true. False if it never is.
            template<typename Condition>
            [[nodiscard]] bool until( const std::initializer_list<UdpLink*> clients, const Condition& condition )
            {
                for ( U32 i = 0u; i < MAX_TICKS; ++i )
                {
                    ++_tick;
                    for ( UdpLink* const client : clients )
                    {
                        client->advance( _tick );
                    }
                    _host->update( _tick );
                    if ( condition() )
                    {
                        return true;
                    }
                    PassTick();
                }
                return false;
            }

            /// The host's end of a client, once both sides know each other
            [[nodiscard]] NetLink& connect( UdpLink& client )
            {
                NetLink* link = nullptr;
                REQUIRE( until( { &client }, [&]()
                {
                    link = link == nullptr ? _host->accept() : link;
                    return link != nullptr && client.isConnected();
                } ) );
                return *link;
            }

            /// Lets the operating system finish with what was sent
            void settle( const std::initializer_list<UdpLink*> clients = {}, const U32 ticks = 20u )
            {
                const U32 end = _tick + ticks;
                const bool isDone = until( clients, [&]() { return _tick >= end; } );
                REQUIRE( isDone );
            }

            Language _language{};
            std::unique_ptr<UdpHost> _host;
            U32 _tick = 0u;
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
        constexpr std::array FORMATS{ MessageFormat{ ._maxBits = MaxBits<Number>(), ._isReliable = true } };

        class Listener final : public MessageHandler
        {
        public:
            void check( [[maybe_unused]] const ReceivedMessage& message, BitReader& body ) noexcept override
            {
                Number number{};
                body >> number;
            }
            void handle( [[maybe_unused]] const ReceivedMessage& message, BitReader& body ) noexcept override
            {
                Number number{};
                body >> number;
                _isInOrder &= number._value == _count;
                ++_count;
            }

            U32 _count      = 0u;
            bool _isInOrder = true;
        };

        /// A channel as a game uses it, one datagram per tick
        struct End
        {
            explicit End( NetLink& link )
                : _channel( std::make_unique<NetChannel>( link, FORMATS, FORMATS ) )
            {
            }

            [[nodiscard]] bool step( const U32 tick, const bool hasNews )
            {
                _channel->advance( tick );
                _channel->receive( _listener );
                _longestSilence = std::max( _longestSilence, _channel->silentTicks() );
                const bool isQueued = !hasNews || _channel->queue( 0u, tick, Number{ _queued } );
                _queued += hasNews ? 1u : 0u;
                _channel->begin( tick );
                return _channel->send() && isQueued && !_channel->isBroken();
            }

            std::unique_ptr<NetChannel> _channel;
            Listener _listener{};
            U32 _queued         = 0u;
            U32 _longestSilence = 0u;
        };
    } // namespace

    TEST_CASE( "The keyed hash gives the published results of SipHash-2-4", "[udp-link]" )
    {
        constexpr HashKey KEY{ 0x0706050403020100ull, 0x0F0E0D0C0B0A0908ull };
        std::array<Byte, 15> bytes{};
        for ( size_t i = 0u; i < bytes.size(); ++i )
        {
            bytes[i] = static_cast<Byte>( i );
        }
        CHECK( KeyedHash( KEY, {} ) == 0x726FDB47DD0E0E31ull );
        CHECK( KeyedHash( KEY, std::span( bytes ).first( 8u ) ) == 0x93F5F5799A932462ull );
        CHECK( KeyedHash( KEY, bytes ) == 0xA129CA6149BE45E5ull );
    }

    TEST_CASE( "A UDP link carries whole datagrams both ways", "[udp-link]" )
    {
        const ListenScope scope = GENERATE( ListenScope::LOOPBACK, ListenScope::ALL_INTERFACES );
        const char* const address = GENERATE( "127.0.0.1", "::1" );
        Network network( scope );
        if ( address != std::string_view( THIS_MACHINE ) && !network._host->hasIPv6() )
        {
            SKIP( "This machine has no IPv6" );
        }
        const auto client = network.join( address );
        NetLink& host     = network.connect( *client );
        CHECK( network._host->accept() == nullptr );

        Buffer sent{};
        for ( size_t i = 0u; i < sent.size(); ++i )
        {
            sent[i] = static_cast<Byte>( i * 7u );
        }
        const auto carries = [&]( NetLink& from, NetLink& to, const size_t size )
        {
            Buffer received{};
            size_t receivedSize = 0u;
            REQUIRE( from.send( std::span( sent ).first( size ) ) );
            REQUIRE( network.until( { client.get() }, [&]() { receivedSize = to.receive( received ); return receivedSize != 0u; } ) );
            return receivedSize == size && std::equal( sent.begin(), sent.begin() + size, received.begin() );
        };
        for ( const size_t size : { size_t{ 1u }, size_t{ 38u }, sent.size() } )
        {
            CHECK( carries( *client, host, size ) );
            CHECK( carries( host, *client, size ) );
        }
        CHECK_FALSE( client->send( {} ) );
        CHECK_FALSE( host.send( {} ) );
        CHECK_FALSE( host.send( vector<Byte>( sent.size() + 1u ) ) );
        CHECK( network._host->foreignDatagrams() == 0u );
        CHECK( client->foreignDatagrams() == 0u );
    }

    TEST_CASE( "A UDP host gives nothing to an address that has proved nothing", "[udp-link]" )
    {
        // Whoever forges an address spends far more than the victim gets
        STATIC_REQUIRE( ANSWER_BYTES * 50u <= KNOCK_BYTES );
        Network network;
        Stranger stranger( network._host->port() );
        const vector<Byte> knock = Knock( 1u, 0u );
        stranger.send( std::span( knock ).first( KNOCK_BYTES - 1u ) );
        REQUIRE( network.until( {}, [&]() { return network._host->foreignDatagrams() == 1u; } ) );
        network.settle();
        CHECK_FALSE( stranger.read().has_value() );

        const auto ask = [&]( const U64 salt, const U64 token )
        {
            std::optional<Answer> answer;
            stranger.send( Knock( salt, token ) );
            REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
            return *answer;
        };

        // More strangers than there is room for, none of which comes back with its token
        for ( U64 salt = 1u; salt <= 3u * Config::Networking::MAX_UDP_LINKS; ++salt )
        {
            const Answer answer = ask( salt, 0u );
            CHECK( answer._kind == CHALLENGE );
            CHECK( answer._token != 0u );
        }
        CHECK( network._host->accept() == nullptr );

        const U64 token = ask( 7u, 0u )._token;
        // Another salt, another token and another address
        CHECK( ask( 8u, token )._kind == CHALLENGE );
        CHECK( ask( 7u, token + 1u )._kind == CHALLENGE );
        CHECK( ask( 7u, token ^ 1ull << 63u )._kind == CHALLENGE );
        {
            Stranger other( network._host->port() );
            std::optional<Answer> answer;
            other.send( Knock( 7u, token ) );
            REQUIRE( network.until( {}, [&]() { answer = other.read(); return answer.has_value(); } ) );
            CHECK( answer->_kind == CHALLENGE );
            CHECK( answer->_token != token );
        }
        CHECK( network._host->accept() == nullptr );

        // The right one lets in, once, however often the knock comes
        CHECK( ask( 7u, token )._kind == WELCOME );
        CHECK( ask( 7u, token )._kind == WELCOME );
        CHECK( network._host->accept() != nullptr );
        CHECK( network._host->accept() == nullptr );
    }

    TEST_CASE( "A flood of knocks keeps nobody out", "[udp-link]" )
    {
        // Few enough for the operating system to keep them all between two ticks, whatever its limit
        constexpr U32 KNOCKS = 96u;
        const char* const address = GENERATE( "127.0.0.1", "::1" );
        Network network;
        if ( address != std::string_view( THIS_MACHINE ) && !network._host->hasIPv6() )
        {
            SKIP( "This machine has no IPv6" );
        }
        Stranger flood( network._host->port() );
        const auto client   = network.join( address );
        const NetLink* link = nullptr;
        // The client's knocks always come behind the flood of their tick
        CHECK( network.until( { client.get() }, [&]()
        {
            while ( flood.read() )
            {
            }
            for ( U32 salt = 0u; salt < KNOCKS; ++salt )
            {
                flood.send( Knock( salt, 0u ) );
            }
            link = link == nullptr ? network._host->accept() : link;
            return link != nullptr && client->isConnected();
        } ) );
        CHECK( network._host->accept() == nullptr );
    }

    TEST_CASE( "A token stops working after a while", "[udp-link]" )
    {
        Network network;
        Stranger stranger( network._host->port() );
        std::optional<Answer> answer;
        stranger.send( Knock( 1u, 0u ) );
        REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
        const U64 token = answer->_token;

        SECTION( "It still works in the period after its own" )
        {
            network._tick += 600u;
            stranger.send( Knock( 1u, token ) );
            REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
            CHECK( answer->_kind == WELCOME );
            CHECK( answer->_token == token );
            CHECK( network._host->accept() != nullptr );
            return;
        }

        network._tick += 1'200u;
        stranger.send( Knock( 1u, token ) );
        REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
        CHECK( answer->_kind == CHALLENGE );
        CHECK( answer->_token != token );
        CHECK( network._host->accept() == nullptr );
    }

    TEST_CASE( "A machine whose token changes while it joins gets one link", "[udp-link]" )
    {
        Network network;
        Stranger stranger( network._host->port() );
        const auto ask = [&]( const U64 token )
        {
            std::optional<Answer> answer;
            stranger.send( Knock( 1u, token ) );
            REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
            return *answer;
        };
        const U64 first = ask( 0u )._token;
        network._tick += 600u;
        const U64 second = ask( 0u )._token;
        REQUIRE( first != second );

        // Both are good, and the link keeps the one it began with
        CHECK( ask( first )._kind == WELCOME );
        const Answer answer = ask( second );
        CHECK( answer._kind == WELCOME );
        CHECK( answer._token == first );
        NetLink* const link = network._host->accept();
        REQUIRE( link != nullptr );
        CHECK( network._host->accept() == nullptr );

        stranger.send( WithToken( DATA, first, 4u ) );
        Buffer buffer{};
        CHECK( network.until( {}, [&]() { return link->receive( buffer ) == 4u; } ) );
        // Another salt is another connection
        const U64 other = [&]()
        {
            std::optional<Answer> challenge;
            stranger.send( Knock( 2u, 0u ) );
            REQUIRE( network.until( {}, [&]() { challenge = stranger.read(); return challenge.has_value(); } ) );
            return challenge->_token;
        }();
        stranger.send( Knock( 2u, other ) );
        CHECK( network.until( {}, [&]() { return network._host->accept() != nullptr; } ) );
    }

    TEST_CASE( "A joining machine listens only to the host it asked", "[udp-link]" )
    {
        constexpr U64 TOKEN = 77u;
        FalseHost host;
        REQUIRE( host.next() == KNOCK );
        CHECK( host._token == 0u );

        // An answer to somebody else
        host.send( WithSalt( CHALLENGE, host._salt + 1u, TOKEN ) );
        CHECK( host.hasForeign( 1u ) );
        host.send( WithSalt( WELCOME, host._salt + 1u, TOKEN ) );
        CHECK( host.hasForeign( 2u ) );
        // Before there is a token, nothing has the right one
        host.send( WithToken( DATA, 0u, 4u ) );
        CHECK( host.hasForeign( 3u ) );
        CHECK_FALSE( host._client->isConnected() );
        while ( host._token == 0u )
        {
            host.send( WithSalt( CHALLENGE, host._salt, TOKEN ) );
            REQUIRE( host.next() == KNOCK );
        }
        CHECK( host._token == TOKEN );

        host.send( WithToken( DATA, TOKEN + 1u, 4u ) );
        CHECK( host.hasForeign( 4u ) );
        CHECK_FALSE( host._client->isConnected() );
        host.send( WithSalt( WELCOME, host._salt, TOKEN ) );
        for ( U32 i = 0u; i < MAX_TICKS && !host._client->isConnected(); ++i )
        {
            host.step();
        }
        REQUIRE( host._client->isConnected() );

        Buffer buffer{};
        host.send( WithToken( DATA, TOKEN + 1u, 4u ) );
        CHECK( host.hasForeign( 5u ) );
        CHECK( host._client->receive( buffer ) == 0u );
        host.send( Goodbye( host._salt + 1u ) );
        CHECK( host.hasForeign( 6u ) );
        CHECK( host._client->isOpen() );
        host.send( Goodbye( host._salt ) );
        for ( U32 i = 0u; i < MAX_TICKS && host._client->isOpen(); ++i )
        {
            host.step();
        }
        CHECK_FALSE( host._client->isOpen() );
        CHECK_FALSE( host._client->isConnected() );
    }

    TEST_CASE( "A joining machine knocks at once with its first token, however often that comes", "[udp-link]" )
    {
        FalseHost host;
        REQUIRE( host.next() == KNOCK );
        for ( U32 i = 0u; i < 3u; ++i )
        {
            host.send( WithSalt( CHALLENGE, host._salt, 77u ) );
        }
        // Long enough for all of them to arrive before one single tick
        std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) );
        const U32 tick = host._tick;
        host._client->advance( ++host._tick );
        PassTick();
        REQUIRE( host.next() == KNOCK );
        CHECK( host._token == 77u );
        // The next one by itself comes 15 ticks after the first
        CHECK( host._tick < tick + 15u );
    }

    TEST_CASE( "A machine that gives up joining frees its place", "[udp-link]" )
    {
        SECTION( "It says goodbye before it is welcome" )
        {
            FalseHost host;
            REQUIRE( host.next() == KNOCK );
            host.send( WithSalt( CHALLENGE, host._salt, 77u ) );
            while ( host._token == 0u )
            {
                REQUIRE( host.next() == KNOCK );
            }
            host._client.reset();
            U8 kind = host.next();
            while ( kind == KNOCK )
            {
                kind = host.next();
            }
            CHECK( kind == GOODBYE );
            CHECK( host._last == Goodbye( host._salt ) );
        }
        SECTION( "Also if its token has changed and the host still knows the first one" )
        {
            // Between the two, and loses every welcome
            FalseHost road;
            Network network;
            Stranger client( network._host->port() );
            const auto pass = [&]( const U8 expectedAnswer )
            {
                std::optional<Answer> answer;
                REQUIRE( road.next() == KNOCK );
                client.send( road._last );
                REQUIRE( network.until( {}, [&]() { answer = client.read(); return answer.has_value(); } ) );
                REQUIRE( answer->_kind == expectedAnswer );
                if ( answer->_kind == CHALLENGE )
                {
                    road.send( WithSalt( CHALLENGE, road._salt, answer->_token ) );
                    const U64 before = road._token;
                    while ( road._token == before )
                    {
                        REQUIRE( road.next() == KNOCK );
                    }
                    client.send( road._last );
                    REQUIRE( network.until( {}, [&]() { answer = client.read(); return answer.has_value(); } ) );
                    REQUIRE( answer->_kind == WELCOME );
                }
            };
            pass( CHALLENGE );
            network._tick += 1'200u;
            pass( CHALLENGE );

            road._client.reset();
            while ( road.next() != GOODBYE )
            {
            }
            client.send( road._last );
            network.settle();
            CHECK( network._host->accept() == nullptr );
        }
        SECTION( "The host forgets a link that nobody has accepted" )
        {
            Network network;
            Stranger stranger( network._host->port() );
            std::optional<Answer> answer;
            stranger.send( Knock( 1u, 0u ) );
            REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
            stranger.send( Knock( 1u, answer->_token ) );
            stranger.send( Goodbye( 1u ) );
            network.settle();
            CHECK( network._host->accept() == nullptr );
        }
    }

    TEST_CASE( "A knock that comes after its machine has left brings nobody back", "[udp-link]" )
    {
        Network network;
        Stranger stranger( network._host->port() );
        const auto ask = [&]( const U64 salt, const U64 token )
        {
            std::optional<Answer> answer;
            stranger.send( Knock( salt, token ) );
            REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
            return *answer;
        };
        const U64 token = ask( 1u, 0u )._token;
        REQUIRE( ask( 1u, token )._kind == WELCOME );
        const NetLink* const link = network._host->accept();
        REQUIRE( link != nullptr );

        const bool isMachineFirst = GENERATE( true, false );
        if ( isMachineFirst )
        {
            for ( U32 i = 0u; i < 3u; ++i )
            {
                stranger.send( Goodbye( 1u ) );
            }
            REQUIRE( network.until( {}, [&]() { return !link->isOpen(); } ) );
        }
        const auto isIgnored = [&]()
        {
            stranger.send( Knock( 1u, token ) );
            network.settle();
            return network._host->accept() == nullptr;
        };
        CHECK( ( !isMachineFirst || isIgnored() ) );
        network._host->close( *link );
        CHECK( isIgnored() );
        // For as long as the token would be good
        network._tick += 500u;
        CHECK( isIgnored() );
        // The other goodbyes are nothing strange
        CHECK( network._host->foreignDatagrams() == 0u );

        // The same machine can come again, which gives it another salt
        while ( stranger.read() )
        {
        }
        CHECK( ask( 2u, ask( 2u, 0u )._token )._kind == WELCOME );
        CHECK( network._host->accept() != nullptr );
    }

    TEST_CASE( "A machine that leaves when the tick starts again at 0 is remembered as well", "[udp-link]" )
    {
        Network network;
        Stranger stranger( network._host->port() );
        const auto ask = [&]( const U64 token )
        {
            std::optional<Answer> answer;
            stranger.send( Knock( 1u, token ) );
            REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
            return *answer;
        };
        REQUIRE( ask( ask( 0u )._token )._kind == WELCOME );
        const NetLink* const link = network._host->accept();
        REQUIRE( link != nullptr );

        for ( U32 i = 0u; i < 3u; ++i )
        {
            stranger.send( Goodbye( 1u ) );
        }
        // Long enough for all of them to arrive before one single tick
        std::this_thread::sleep_for( std::chrono::milliseconds( 20 ) );
        network._host->update( 0u );
        CHECK_FALSE( link->isOpen() );
        CHECK( network._host->foreignDatagrams() == 0u );
    }

    TEST_CASE( "Foreign datagrams are dropped, counted and harm no connection", "[udp-link]" )
    {
        Network network;
        const auto client = network.join();
        NetLink& host     = network.connect( *client );
        Stranger stranger( network._host->port() );
        vector<U32> numbers;

        U32 foreign = 0u;
        const auto expectForeign = [&]( const std::span<const Byte> bytes )
        {
            stranger.send( bytes );
            ++foreign;
            // One at a time, so the operating system never has to drop any
            REQUIRE( network.until( { client.get() }, [&]() { return network._host->foreignDatagrams() >= foreign; } ) );
        };

        // Every kind, sizes around its own and far beyond what is allowed
        for ( U32 kind = 0u; kind <= 6u; ++kind )
        {
            for ( const size_t size : { 1u, 2u, 8u, 9u, 10u, 16u, 17u, 18u, 20u, 21u, 22u, 1'200u, 1'209u, 1'210u, 1'211u, 4'000u } )
            {
                vector<Byte> bytes( size, static_cast<Byte>( 0xA5u ) );
                bytes[0] = static_cast<Byte>( kind );
                expectForeign( bytes );
            }
        }
        expectForeign( Goodbye( 1u ) );
        expectForeign( WithToken( DATA, 1u, 4u ) );
        CHECK( network._host->foreignDatagrams() == foreign );

        CHECK( host.isOpen() );
        CHECK( client->isOpen() );
        Buffer buffer{};
        CHECK( host.receive( buffer ) == 0u );
        REQUIRE( SendNumber( *client, 5u ) );
        REQUIRE( network.until( { client.get() }, [&]() { ReceiveNumbers( host, numbers ); return !numbers.empty(); } ) );
        CHECK( numbers == vector<U32>{ 5u } );
    }

    TEST_CASE( "Nobody can speak or leave for a connection from another address", "[udp-link]" )
    {
        Network network;
        Stranger owner( network._host->port() );
        std::optional<Answer> answer;
        owner.send( Knock( 3u, 0u ) );
        REQUIRE( network.until( {}, [&]() { answer = owner.read(); return answer.has_value(); } ) );
        const U64 token = answer->_token;
        owner.send( Knock( 3u, token ) );
        NetLink* link = nullptr;
        REQUIRE( network.until( {}, [&]() { link = network._host->accept(); return link != nullptr; } ) );

        // Even with the right token and salt
        Stranger thief( network._host->port() );
        thief.send( WithToken( DATA, token, 4u ) );
        thief.send( Goodbye( 3u ) );
        REQUIRE( network.until( {}, [&]() { return network._host->foreignDatagrams() == 2u; } ) );
        network.settle();
        Buffer buffer{};
        CHECK( link->isOpen() );
        CHECK( link->receive( buffer ) == 0u );

        // And the owner's address is not enough without it
        owner.send( WithToken( DATA, token + 1u, 4u ) );
        REQUIRE( network.until( {}, [&]() { return network._host->foreignDatagrams() == 3u; } ) );
        CHECK( link->receive( buffer ) == 0u );
        owner.send( WithToken( DATA, token, 4u ) );
        CHECK( network.until( {}, [&]() { return link->receive( buffer ) == 4u; } ) );
        owner.send( Goodbye( 3u ) );
        CHECK( network.until( {}, [&]() { return !link->isOpen(); } ) );
        CHECK_FALSE( SendNumber( *link, 1u ) );
    }

    TEST_CASE( "A full UDP host lets the next one in when somebody leaves", "[udp-link]" )
    {
        Network network;
        vector<std::unique_ptr<UdpLink>> clients;
        vector<NetLink*> links;
        for ( size_t i = 0u; i < Config::Networking::MAX_UDP_LINKS; ++i )
        {
            clients.push_back( network.join() );
            links.push_back( &network.connect( *clients.back() ) );
        }
        // Each has a link of its own
        for ( U32 i = 0u; i < clients.size(); ++i )
        {
            vector<U32> numbers;
            REQUIRE( SendNumber( *clients[i], i ) );
            REQUIRE( network.until( { clients[i].get() }, [&]() { ReceiveNumbers( *links[i], numbers ); return !numbers.empty(); } ) );
            CHECK( numbers == vector<U32>{ i } );
        }

        const auto late = network.join();
        network.settle( { late.get() }, 100u );
        CHECK_FALSE( late->isConnected() );
        CHECK( late->isOpen() );

        // The other end notices, and the place is free at once
        network._host->close( *links[3] );
        CHECK( network.until( { clients[3].get() }, [&]() { return !clients[3]->isOpen(); } ) );
        CHECK_FALSE( SendNumber( *clients[3], 1u ) );
        const NetLink& link = network.connect( *late );
        CHECK( link.isOpen() );

        // The other way round the owner has to close the link first
        clients[5].reset();
        CHECK( network.until( {}, [&]() { return !links[5]->isOpen(); } ) );
        const auto last = network.join();
        network.settle( { last.get() }, 100u );
        CHECK_FALSE( last->isConnected() );
        network._host->close( *links[5] );
        CHECK( network.connect( *last ).isOpen() );
    }

    TEST_CASE( "A machine that does not answer breaks no socket", "[udp-link]" )
    {
        Network network;
        U16 deadPort = 0u;
        {
            const auto gone = std::make_unique<UdpHost>( U16{ 0u }, ListenScope::LOOPBACK );
            REQUIRE( gone->isOpen() );
            deadPort = gone->port();
        }

        SECTION( "The client keeps knocking until the host is there" )
        {
            UdpLink client( THIS_MACHINE, deadPort );
            for ( U32 tick = 1u; tick <= 60u; ++tick )
            {
                client.advance( tick );
                CHECK( SendNumber( client, tick ) );
                PassTick();
            }
            CHECK( client.isOpen() );
            CHECK_FALSE( client.isConnected() );

            network._host = std::make_unique<UdpHost>( deadPort, ListenScope::LOOPBACK );
            REQUIRE( network._host->isOpen() );
            network._tick = 60u;
            CHECK( network.connect( client ).isOpen() );
        }
        SECTION( "The client says so after some seconds, until the host answers" )
        {
            const Language language{};
            UdpLink client( THIS_MACHINE, deadPort );
            const auto wait = [&]( const U32 firstTick, const U32 lastTick )
            {
                for ( U32 tick = firstTick; tick <= lastTick; ++tick )
                {
                    client.advance( tick );
                }
            };
            wait( 1u, 240u );
            CHECK_FALSE( client.isUnanswered() );
            wait( 241u, 420u );
            CHECK( client.isUnanswered() );
            CHECK( client.isOpen() );

            network._host = std::make_unique<UdpHost>( deadPort, ListenScope::LOOPBACK );
            REQUIRE( network._host->isOpen() );
            network._tick = 420u;
            CHECK( network.connect( client ).isOpen() );
            CHECK_FALSE( client.isUnanswered() );
        }
        SECTION( "The host serves the others when one vanishes without a word" )
        {
            const auto client = network.join();
            NetLink& host     = network.connect( *client );
            NetLink* vanished = nullptr;
            {
                Stranger stranger( network._host->port() );
                std::optional<Answer> answer;
                stranger.send( Knock( 1u, 0u ) );
                REQUIRE( network.until( {}, [&]() { answer = stranger.read(); return answer.has_value(); } ) );
                stranger.send( Knock( 1u, answer->_token ) );
                REQUIRE( network.until( {}, [&]() { vanished = network._host->accept(); return vanished != nullptr; } ) );
            }
            // Each of these may come back as an error on the port that everyone shares
            vector<U32> numbers;
            for ( U32 i = 0u; i < 30u; ++i )
            {
                const bool isSent = SendNumber( *vanished, i );
                DIVIDE_UNUSED( isSent );
                REQUIRE( SendNumber( *client, i ) );
                network.settle( { client.get() }, 1u );
                ReceiveNumbers( host, numbers );
            }
            REQUIRE( network.until( { client.get() }, [&]() { ReceiveNumbers( host, numbers ); return numbers.size() >= 30u; } ) );
            CHECK( numbers.size() == 30u );
            CHECK( network._host->isOpen() );
        }
    }

    TEST_CASE( "UDP links report ports and addresses they cannot use", "[udp-link]" )
    {
        const Network network;
        const auto second = std::make_unique<UdpHost>( network._host->port(), ListenScope::LOOPBACK );
        CHECK_FALSE( second->isOpen() );
        CHECK_FALSE( second->hasIPv6() );
        second->update( 1u );
        CHECK( second->accept() == nullptr );

        for ( const char* const address : { "", "localhost", "127.0.0", "300.0.0.1", "127.0.0.1:80", "[::1]:80", "::1::" } )
        {
            CAPTURE( address );
            UdpLink link( address, 1u );
            CHECK_FALSE( link.isOpen() );
            link.advance( 1u );
            CHECK_FALSE( SendNumber( link, 1u ) );
        }
    }

    TEST_CASE( "A stall of five seconds on either side drops nobody", "[udp-link]" )
    {
        constexpr U32 TICKS_PER_SECOND = 60u;
        constexpr U32 STALL_TICKS      = 5u * TICKS_PER_SECOND;
        constexpr size_t PLAYERS       = 3u;

        const bool isHostStalled = GENERATE( true, false );
        Network network;
        std::array<std::unique_ptr<UdpLink>, PLAYERS> links;
        vector<End> clients;
        vector<End> hosts;
        for ( auto& link : links )
        {
            link = network.join();
            hosts.emplace_back( network.connect( *link ) );
            clients.emplace_back( *link );
        }

        // News twice a second, as a game has it. The ticks of a stalled side stand still, those of the other go on.
        U32 clientTick = 0u;
        U32 hostTick   = 0u;
        U32 failures   = 0u;
        const auto run = [&]( const U32 ticks, const bool hasClients, const bool hasHost )
        {
            for ( U32 i = 0u; i < ticks; ++i )
            {
                if ( hasClients )
                {
                    ++clientTick;
                    for ( End& client : clients )
                    {
                        failures += client.step( clientTick, clientTick % 30u == 0u ) ? 0u : 1u;
                    }
                }
                if ( hasHost )
                {
                    ++hostTick;
                    network._host->update( hostTick );
                    for ( End& host : hosts )
                    {
                        failures += host.step( hostTick, hostTick % 30u == 0u ) ? 0u : 1u;
                    }
                }
                PassTick();
            }
        };
        run( 120u, true, true );
        run( STALL_TICKS, isHostStalled, !isHostStalled );
        run( 240u, true, true );

        CHECK( failures == 0u );
        for ( size_t i = 0u; i < PLAYERS; ++i )
        {
            CHECK( links[i]->isOpen() );
            for ( const auto& [from, to] : { std::pair( &clients[i], &hosts[i] ), std::pair( &hosts[i], &clients[i] ) } )
            {
                // The last ones may still be on their way
                CHECK( to->_listener._isInOrder );
                CHECK( to->_listener._count + 1u >= from->_queued );
                CHECK( to->_longestSilence <= STALL_TICKS + 60u );
            }
        }
    }

#if DVD_ALLOCATION_TRACKING
    TEST_CASE( "UDP links never allocate after construction", "[udp-link]" )
    {
        Network network;
        const auto known = network.join();
        NetLink& host    = network.connect( *known );
        const auto late  = network.join();

        Buffer buffer{};
        size_t received = 0u;
        NetLink* link   = nullptr;
        const U64 allocations = CountAllocations( [&]()
        {
            for ( U32 i = 0u; i < 200u; ++i )
            {
                ++network._tick;
                known->advance( network._tick );
                late->advance( network._tick );
                network._host->update( network._tick );
                link = link == nullptr ? network._host->accept() : link;
                received += SendNumber( *known, i ) && SendNumber( host, i ) ? 0u : 1'000'000u;
                received += known->receive( buffer ) + host.receive( buffer );
                PassTick();
            }
        } );
        CHECK( allocations == 0u );
        CHECK( link != nullptr );
        CHECK( late->isConnected() );
        CHECK( received > 0u );
        CHECK( received < 1'000'000u );
    }
#endif
} // namespace Divide
