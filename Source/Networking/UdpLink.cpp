// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/UdpLink.h"

#include "Headers/Server.h"
#include "Utility/Headers/Localization.h"

#include <boost/asio/ip/v6_only.hpp>

namespace Divide::Networking
{
    namespace
    {
        using Endpoint = UdpSocket::Endpoint;

        enum class Kind : U8
        {
            /// Protocol, salt and token, or 0 for the token before the host has sent one. Zeros fill the rest of the datagram.
            KNOCK = 1u,
            /// Salt and token: knock again with it
            CHALLENGE,
            /// Salt and token: let in
            WELCOME,
            /// Token, then the datagram
            DATA,
            /// Salt, which stays the same while a token can change
            GOODBYE
        };

        /// "DVU" and the version of this layout. A host answers nothing else.
        constexpr U32 PROTOCOL = 0x44565501u;

        constexpr size_t KNOCK_BYTES   = Config::Networking::MAX_DATAGRAM_BYTES;
        constexpr size_t ANSWER_BYTES  = 1u + 2u * sizeof( U64 );
        constexpr size_t GOODBYE_BYTES = 1u + sizeof( U64 );
        // A knock with a forged address costs its sender far more than it brings the victim
        static_assert( ANSWER_BYTES * 50u <= KNOCK_BYTES );
        static_assert( 1u + sizeof( PROTOCOL ) + 2u * sizeof( U64 ) <= KNOCK_BYTES );

        /// Between two knocks
        constexpr U32 KNOCK_TICKS = 15u;
        /// Five seconds. A host that is there answers the first one, unless it gets lost.
        constexpr U32 UNANSWERED_KNOCKS = 20u;
        /// A token proves an address for one to two of these
        constexpr U32 TOKEN_TICKS = 600u;
        /// So long can a late knock still have a good token
        constexpr U32 MAX_TOKEN_TICKS = 2u * TOKEN_TICKS;
        /// A goodbye can get lost, and nobody confirms it
        constexpr U8 GOODBYES = 3u;
        /// To find a port that is free for IPv4 and IPv6
        constexpr U8 PORT_ATTEMPTS = 8u;

        template<typename T>
        void Put( const std::span<Byte> bytes, const size_t offset, const T value ) noexcept
        {
            for ( size_t i = 0u; i < sizeof( T ); ++i )
            {
                bytes[offset + i] = static_cast<Byte>( value >> ( 8u * i ) & 0xFFu );
            }
        }

        template<typename T>
        [[nodiscard]] T Take( const std::span<const Byte> bytes, const size_t offset ) noexcept
        {
            T value = 0u;
            for ( size_t i = 0u; i < sizeof( T ); ++i )
            {
                value |= static_cast<T>( to_U8( bytes[offset + i] ) ) << ( 8u * i );
            }
            return value;
        }

        /// From the operating system or the processor's own generator on every platform the engine supports. Throws if there is none.
        [[nodiscard]] U64 SecureRandom()
        {
            std::random_device device;
            const U64 high = device();
            return high << 32u | device();
        }

        void Send( UdpSocket& socket, const Endpoint& remote, const std::span<const Byte> datagram ) noexcept
        {
            // One that does not go out is as good as lost, and all of these are repeated
            const bool isSent = socket.send( remote, datagram );
            DIVIDE_UNUSED( isSent );
        }

        [[nodiscard]] bool SendData( UdpSocket& socket, const Endpoint& remote, const U64 token, const std::span<const Byte> datagram ) noexcept
        {
            std::array<Byte, UDP_HEADER_BYTES + Config::Networking::MAX_DATAGRAM_BYTES> bytes;
            bytes[0] = static_cast<Byte>( Kind::DATA );
            Put( bytes, 1u, token );
            std::ranges::copy( datagram, bytes.begin() + UDP_HEADER_BYTES );
            return socket.send( remote, std::span( bytes ).first( UDP_HEADER_BYTES + datagram.size() ) );
        }

        void SendAnswer( UdpSocket& socket, const Endpoint& remote, const Kind kind, const U64 salt, const U64 token ) noexcept
        {
            std::array<Byte, ANSWER_BYTES> bytes;
            bytes[0] = static_cast<Byte>( kind );
            Put( bytes, 1u, salt );
            Put( bytes, 1u + sizeof( salt ), token );
            Send( socket, remote, bytes );
        }

        void SendGoodbye( UdpSocket& socket, const Endpoint& remote, const U64 salt ) noexcept
        {
            std::array<Byte, GOODBYE_BYTES> bytes{ static_cast<Byte>( Kind::GOODBYE ) };
            Put( bytes, 1u, salt );
            for ( U8 i = 0u; i < GOODBYES; ++i )
            {
                Send( socket, remote, bytes );
            }
        }

        /// Nothing for a name, or for an address with a port, which some systems would accept and then ignore the port
        [[nodiscard]] std::optional<boost::asio::ip::address> ParseAddress( const std::string& text )
        {
            boost::system::error_code error;
            const boost::asio::ip::address address = boost::asio::ip::make_address( text, error );
            const bool isPlain = address.is_v4() ? address.to_string() == text : !text.starts_with( '[' );
            return !error && isPlain ? std::optional{ address } : std::nullopt;
        }

        /// Nothing if it has no kind or not the size of its kind
        [[nodiscard]] std::optional<Kind> KindOf( const std::span<const Byte> datagram ) noexcept
        {
            const Kind kind = static_cast<Kind>( datagram[0] );
            switch ( kind )
            {
                case Kind::KNOCK:
                    return datagram.size() == KNOCK_BYTES && Take<U32>( datagram, 1u ) == PROTOCOL ? std::optional{ kind } : std::nullopt;
                case Kind::CHALLENGE:
                case Kind::WELCOME:
                    return datagram.size() == ANSWER_BYTES ? std::optional{ kind } : std::nullopt;
                case Kind::DATA:
                    return datagram.size() > UDP_HEADER_BYTES ? std::optional{ kind } : std::nullopt;
                case Kind::GOODBYE:
                    return datagram.size() == GOODBYE_BYTES ? std::optional{ kind } : std::nullopt;
            }
            return std::nullopt;
        }

        void Keep( DatagramQueue& queue, const std::span<const Byte> datagram ) noexcept
        {
            // After a long frame more can wait than one tick handles. What does not fit is lost, and what matters is sent again.
            const bool isKept = queue.push( datagram.subspan( UDP_HEADER_BYTES ) );
            DIVIDE_UNUSED( isKept );
        }
    } // namespace

    U64 KeyedHash( const HashKey& key, const std::span<const Byte> bytes ) noexcept
    {
        std::array<U64, 4> state{ key[0] ^ 0x736F6D6570736575ull, key[1] ^ 0x646F72616E646F6Dull, key[0] ^ 0x6C7967656E657261ull, key[1] ^ 0x7465646279746573ull };

        const auto mix = [&state]( const U8 rounds ) noexcept
        {
            auto& [a, b, c, d] = state;
            for ( U8 i = 0u; i < rounds; ++i )
            {
                a += b;
                c += d;
                b = std::rotl( b, 13 ) ^ a;
                d = std::rotl( d, 16 ) ^ c;
                a = std::rotl( a, 32 );
                c += b;
                a += d;
                b = std::rotl( b, 17 ) ^ c;
                d = std::rotl( d, 21 ) ^ a;
                c = std::rotl( c, 32 );
            }
        };
        const auto add = [&]( const U64 word ) noexcept
        {
            state[3] ^= word;
            mix( 2u );
            state[0] ^= word;
        };

        const size_t wholeBytes = bytes.size() / sizeof( U64 ) * sizeof( U64 );
        for ( size_t i = 0u; i < wholeBytes; i += sizeof( U64 ) )
        {
            add( Take<U64>( bytes, i ) );
        }
        U64 last = static_cast<U64>( bytes.size() ) << 56u;
        for ( size_t i = wholeBytes; i < bytes.size(); ++i )
        {
            last |= static_cast<U64>( to_U8( bytes[i] ) ) << ( 8u * ( i - wholeBytes ) );
        }
        add( last );
        state[2] ^= 0xFFu;
        mix( 4u );
        return state[0] ^ state[1] ^ state[2] ^ state[3];
    }

    boost::system::error_code UdpSocket::open( const Endpoint& like ) noexcept
    {
        boost::system::error_code error;
        _isConnected = false;
        if ( _socket.open( like.protocol(), error ) || _socket.non_blocking( true, error ) )
        {
            return error;
        }
        // A smaller buffer only loses more after a long frame, so a refusal does not matter
        boost::system::error_code ignored;
        _socket.set_option( boost::asio::socket_base::receive_buffer_size( Config::Networking::UDP_BUFFER_BYTES ), ignored );
        _socket.set_option( boost::asio::socket_base::send_buffer_size( Config::Networking::UDP_BUFFER_BYTES ), ignored );
        return error;
    }

    boost::system::error_code UdpSocket::listen( const Endpoint& local ) noexcept
    {
        boost::system::error_code error = open( local );
        if ( !error && local.protocol() == boost::asio::ip::udp::v6() )
        {
            // IPv4 has a socket of its own
            _socket.set_option( boost::asio::ip::v6_only( true ), error );
        }
#if defined( IS_WINDOWS_BUILD )
        // Otherwise another program could ask to share the port, and take the datagrams
        const BOOL exclusive = TRUE;
        if ( !error && ::setsockopt( _socket.native_handle(), SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>( &exclusive ), sizeof( exclusive ) ) != 0 )
        {
            error = { ::WSAGetLastError(), boost::system::system_category() };
        }
#endif // IS_WINDOWS_BUILD
        if ( error || _socket.bind( local, error ) )
        {
            close();
        }
        return error;
    }

    boost::system::error_code UdpSocket::connect( const Endpoint& remote ) noexcept
    {
        boost::system::error_code error = open( remote );
        if ( error || _socket.connect( remote, error ) )
        {
            close();
        }
        _isConnected = isOpen();
        return error;
    }

    void UdpSocket::close() noexcept
    {
        boost::system::error_code ignored;
        _socket.close( ignored );
    }

    std::span<const Byte> UdpSocket::receive( Endpoint& fromOut, U32& readsLeft ) noexcept
    {
        while ( isOpen() && readsLeft > 0u )
        {
            --readsLeft;
            boost::system::error_code error;
            const size_t size = _socket.receive_from( boost::asio::buffer( _received ), fromOut, 0, error );
            if ( error == boost::asio::error::would_block || error == boost::asio::error::try_again )
            {
                break;
            }
            const bool isTooLarge = error == boost::asio::error::message_size || ( !error && size == _received.size() );
            if ( isTooLarge || ( !error && size == 0u ) )
            {
                reportForeign();
            }
            else if ( !error )
            {
                return std::span( _received ).first( size );
            }
            // Anything else is about an earlier datagram of this side, such as one to a machine that no longer listens
        }
        return {};
    }

    bool UdpSocket::send( const Endpoint& remote, const std::span<const Byte> datagram ) noexcept
    {
        if ( !isOpen() )
        {
            return false;
        }
        boost::system::error_code error;
        const auto buffer = boost::asio::buffer( datagram.data(), datagram.size() );
        const size_t sent = _isConnected ? _socket.send( buffer, 0, error ) : _socket.send_to( buffer, remote, 0, error );
        DIVIDE_UNUSED( sent );
        return error != boost::asio::error::would_block && error != boost::asio::error::try_again && error != boost::asio::error::no_buffer_space;
    }

    void UdpSocket::reportForeign() noexcept
    {
        if ( _foreignDatagrams++ == 0u )
        {
            Console::warnfn( LOCALE_STR( "NETWORK_FOREIGN_DATAGRAM" ), port() );
        }
    }

    U16 UdpSocket::port() const noexcept
    {
        boost::system::error_code error;
        const Endpoint local = _socket.local_endpoint( error );
        return error ? U16{ 0u } : local.port();
    }

    UdpLink::UdpLink( const std::string& address, const U16 port )
        : _salt( SecureRandom() )
    {
        if ( const auto parsed = ParseAddress( address ) )
        {
            _host   = Endpoint( *parsed, port );
            _isOpen = !_socket.connect( _host );
        }
    }

    UdpLink::~UdpLink()
    {
        // The host may have let this link in while its answer is still on the way
        if ( _isOpen && _token != 0u )
        {
            SendGoodbye( _socket, _host, _salt );
        }
    }

    bool UdpLink::send( const std::span<const Byte> datagram ) noexcept
    {
        if ( !_isOpen || !IsAllowedSize( datagram.size() ) )
        {
            return false;
        }
        return !_isConnected || SendData( _socket, _host, _token, datagram );
    }

    void UdpLink::advance( const U32 tick ) noexcept
    {
        Endpoint from;
        U32 readsLeft = Config::Networking::MAX_UDP_READS_PER_TICK;
        while ( _isOpen )
        {
            const std::span<const Byte> datagram = _socket.receive( from, readsLeft );
            if ( datagram.empty() )
            {
                break;
            }
            handle( datagram );
        }
        if ( _isOpen && !_isConnected && ( _mustKnock || tick - _knockTick >= KNOCK_TICKS ) )
        {
            knock( tick );
        }
    }

    void UdpLink::handle( const std::span<const Byte> datagram ) noexcept
    {
        const std::optional<Kind> kind = KindOf( datagram );
        if ( kind == Kind::CHALLENGE || kind == Kind::WELCOME )
        {
            const U64 salt  = Take<U64>( datagram, 1u );
            const U64 token = Take<U64>( datagram, 1u + sizeof( salt ) );
            if ( salt != _salt )
            {
                _socket.reportForeign();
            }
            else if ( !_isConnected )
            {
                // Only the first token hurries. A host that never accepts one would otherwise get a knock for each answer.
                _mustKnock   = _mustKnock || _token == 0u;
                _knocks      = 0u;
                _token       = token;
                _isConnected = kind == Kind::WELCOME;
            }
            return;
        }

        if ( kind == Kind::GOODBYE && Take<U64>( datagram, 1u ) == _salt )
        {
            _isOpen = false;
            return;
        }
        const bool isForThisLink = kind == Kind::DATA && _token != 0u && Take<U64>( datagram, 1u ) == _token;
        if ( !isForThisLink )
        {
            _socket.reportForeign();
        }
        else
        {
            // Can overtake the welcome, and says the same
            _isConnected = true;
            Keep( _incoming, datagram );
        }
    }

    bool UdpLink::isUnanswered() const noexcept
    {
        return _knocks > UNANSWERED_KNOCKS;
    }

    void UdpLink::knock( const U32 tick ) noexcept
    {
        if ( _token == 0u && ++_knocks == UNANSWERED_KNOCKS + 1u )
        {
            Console::warnfn( LOCALE_STR( "NETWORK_UNANSWERED" ), _host.address().to_string(), _host.port() );
        }
        _mustKnock = false;
        _knockTick = tick;
        std::array<Byte, KNOCK_BYTES> bytes{ static_cast<Byte>( Kind::KNOCK ) };
        Put( bytes, 1u, PROTOCOL );
        Put( bytes, 1u + sizeof( PROTOCOL ), _salt );
        Put( bytes, 1u + sizeof( PROTOCOL ) + sizeof( _salt ), _token );
        Send( _socket, _host, bytes );
    }

    bool UdpHost::Link::send( const std::span<const Byte> datagram ) noexcept
    {
        return isOpen() && IsAllowedSize( datagram.size() ) && SendData( *_socket, _remote, _token, datagram );
    }

    UdpHost::UdpHost( const U16 port, const ListenScope scope )
        : _secret{ SecureRandom(), SecureRandom() }
    {
        for ( auto& link : _links )
        {
            link = std::make_unique<Link>();
        }
        // A free port for IPv4 can be taken for IPv6
        for ( U8 i = 0u; i < ( port == 0u ? PORT_ATTEMPTS : 1u ) && !isOpen(); ++i )
        {
            const boost::system::error_code error = listen( port, scope );
            DIVIDE_UNUSED( error );
        }
    }

    UdpHost::~UdpHost()
    {
        for ( const auto& link : _links )
        {
            release( *link );
        }
    }

    boost::system::error_code UdpHost::listen( const U16 port, const ListenScope scope ) noexcept
    {
        using boost::asio::ip::address_v4;
        using boost::asio::ip::address_v6;

        const bool isForAll = scope == ListenScope::ALL_INTERFACES;
        if ( const auto error = _sockets[IP_V4].listen( Endpoint( isForAll ? address_v4::any() : address_v4::loopback(), port ) ) )
        {
            return error;
        }
        const auto error = _sockets[IP_V6].listen( Endpoint( isForAll ? address_v6::any() : address_v6::loopback(), this->port() ) );
        if ( error == boost::asio::error::address_in_use || error == boost::asio::error::access_denied )
        {
            _sockets[IP_V4].close();
            return error;
        }
        // Any other error means that this machine has no IPv6
        return {};
    }

    void UdpHost::update( const U32 tick ) noexcept
    {
        _tick = tick;
        for ( UdpSocket& socket : _sockets )
        {
            Endpoint from;
            U32 readsLeft = Config::Networking::MAX_UDP_READS_PER_TICK;
            while ( true )
            {
                const std::span<const Byte> datagram = socket.receive( from, readsLeft );
                if ( datagram.empty() )
                {
                    break;
                }
                handle( socket, from, datagram );
            }
        }
    }

    void UdpHost::handle( UdpSocket& socket, const Endpoint& from, const std::span<const Byte> datagram ) noexcept
    {
        const std::optional<Kind> kind = KindOf( datagram );
        if ( kind == Kind::KNOCK )
        {
            const U64 salt = Take<U64>( datagram, 1u + sizeof( PROTOCOL ) );
            handleKnock( socket, from, salt, Take<U64>( datagram, 1u + sizeof( PROTOCOL ) + sizeof( salt ) ) );
            return;
        }

        if ( kind == Kind::GOODBYE )
        {
            const U64 salt = Take<U64>( datagram, 1u );
            if ( Link* const leaving = find( from, &Link::_salt, salt ) )
            {
                leaving->_state = leaving->_state == Link::State::ACCEPTED ? Link::State::LEFT : Link::State::FREE;
                remember( salt );
            }
            else if ( !hasLeft( salt ) )
            {
                // Can overtake the knock that proves the address. The link that knock opens stays until its owner notices the silence.
                socket.reportForeign();
            }
            return;
        }

        Link* const link = kind == Kind::DATA ? find( from, &Link::_token, Take<U64>( datagram, 1u ) ) : nullptr;
        if ( link != nullptr )
        {
            Keep( link->_incoming, datagram );
        }
        else
        {
            socket.reportForeign();
        }
    }

    void UdpHost::handleKnock( UdpSocket& socket, const Endpoint& from, const U64 salt, const U64 token ) noexcept
    {
        const U32 period    = _tick / TOKEN_TICKS;
        const U64 expected  = tokenOf( from, salt, period );
        const bool isProved = token != 0u && ( token == expected || token == tokenOf( from, salt, period - 1u ) );
        if ( !isProved )
        {
            SendAnswer( socket, from, Kind::CHALLENGE, salt, expected );
            return;
        }

        // The token of a machine can change while it joins, its salt never does
        Link* link = find( from, &Link::_salt, salt );
        if ( link == nullptr )
        {
            const auto free = std::ranges::find_if( _links, []( const auto& own )
            {
                return own->_state == Link::State::FREE;
            } );
            // A knock can come late, or somebody can repeat it, after its machine has left
            if ( free == _links.end() || hasLeft( salt ) )
            {
                return;
            }
            link = free->get();
            link->_incoming.clear();
            link->_remote = from;
            link->_socket = &socket;
            link->_token  = token;
            link->_salt   = salt;
            link->_state  = Link::State::WAITING;
        }
        // Again for each knock, because the first one can get lost
        SendAnswer( socket, from, Kind::WELCOME, salt, link->_token );
    }

    U64 UdpHost::tokenOf( const Endpoint& from, const U64 salt, const U32 period ) const noexcept
    {
        const boost::asio::ip::address address = from.address();
        const auto addressBytes = address.is_v6() ? address.to_v6().to_bytes() : boost::asio::ip::make_address_v6( boost::asio::ip::v4_mapped, address.to_v4() ).to_bytes();

        constexpr size_t ADDRESS_BYTES = std::tuple_size_v<boost::asio::ip::address_v6::bytes_type>;
        std::array<Byte, ADDRESS_BYTES + sizeof( U16 ) + sizeof( salt ) + sizeof( period )> bytes;
        std::ranges::transform( addressBytes, bytes.begin(), []( const auto byte )
        {
            return static_cast<Byte>( byte );
        } );
        Put( bytes, ADDRESS_BYTES, from.port() );
        Put( bytes, ADDRESS_BYTES + sizeof( U16 ), salt );
        Put( bytes, ADDRESS_BYTES + sizeof( U16 ) + sizeof( salt ), period );
        // 0 stands for no token
        return std::max<U64>( KeyedHash( _secret, bytes ), 1u );
    }

    UdpHost::Link* UdpHost::find( const Endpoint& from, U64 Link::* const member, const U64 value ) noexcept
    {
        const auto found = std::ranges::find_if( _links, [&]( const auto& link )
        {
            return link->isOpen() && link.get()->*member == value && link->_remote == from;
        } );
        return found == _links.end() ? nullptr : found->get();
    }

    void UdpHost::remember( const U64 salt ) noexcept
    {
        _departures[_nextDeparture] = { ._salt = salt, ._tick = _tick, ._isUsed = true };
        _nextDeparture = ( _nextDeparture + 1u ) % _departures.size();
    }

    bool UdpHost::hasLeft( const U64 salt ) const noexcept
    {
        return std::ranges::any_of( _departures, [&]( const Departure& departure )
        {
            return departure._isUsed && departure._salt == salt && _tick - departure._tick <= MAX_TOKEN_TICKS;
        } );
    }

    NetLink* UdpHost::accept() noexcept
    {
        const auto found = std::ranges::find_if( _links, []( const auto& link )
        {
            return link->_state == Link::State::WAITING;
        } );
        if ( found == _links.end() )
        {
            return nullptr;
        }
        ( *found )->_state = Link::State::ACCEPTED;
        return found->get();
    }

    void UdpHost::close( const NetLink& link ) noexcept
    {
        const auto found = std::ranges::find_if( _links, [&link]( const auto& own )
        {
            return own.get() == &link;
        } );
        DIVIDE_ASSERT( found != _links.end() );
        release( **found );
    }

    void UdpHost::release( Link& link ) noexcept
    {
        if ( link.isOpen() )
        {
            SendGoodbye( *link._socket, link._remote, link._salt );
            remember( link._salt );
        }
        link._state = Link::State::FREE;
    }
} // namespace Divide::Networking
