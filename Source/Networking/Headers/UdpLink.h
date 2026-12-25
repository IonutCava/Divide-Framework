// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NETWORKING_UDP_LINK_H_
#define DVD_NETWORKING_UDP_LINK_H_

#include "NetLink.h"

#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/udp.hpp>

namespace Divide::Networking
{
    enum class ListenScope : U8;

    /// What UdpLink and UdpHost add in front of a datagram: its kind and the token of the connection
    inline constexpr size_t UDP_HEADER_BYTES = 1u + sizeof( U64 );

    using HashKey = std::array<U64, 2>;
    /// SipHash-2-4. Nobody without the key can predict the result, even after seeing others.
    [[nodiscard]] U64 KeyedHash( const HashKey& key, std::span<const Byte> bytes ) noexcept;

    /// A socket that never blocks. Between two calls the operating system keeps what arrives. There is no thread and no lock.
    class UdpSocket final
    {
    public:
        using Endpoint = boost::asio::ip::udp::endpoint;

        UdpSocket() : _socket( _context ) {}

        /// Fails if another program has the port. Port 0 picks a free one. With the address for all interfaces the operating system
        /// picks the one that answers come from, which may not be the one that somebody asked.
        [[nodiscard]] boost::system::error_code listen( const Endpoint& local ) noexcept;
        /// From then on only datagrams of that address come in
        [[nodiscard]] boost::system::error_code connect( const Endpoint& remote ) noexcept;
        void close() noexcept;

        /// The next datagram, empty if none waits or no reads are left. It stays valid until the next call. An error, such as the
        /// report that an earlier datagram reached nobody, uses up a read and nothing else.
        [[nodiscard]] std::span<const Byte> receive( Endpoint& fromOut, U32& readsLeft ) noexcept;
        /// False if the operating system has no room for it. True does not mean that it arrives.
        [[nodiscard]] bool send( const Endpoint& remote, std::span<const Byte> datagram ) noexcept;

        /// Counts a datagram that belongs to no connection, neither an open one nor one that has just ended. Only the first one is
        /// logged.
        void reportForeign() noexcept;
        [[nodiscard]] U32 foreignDatagrams() const noexcept { return _foreignDatagrams; }

        [[nodiscard]] bool isOpen() const noexcept { return _socket.is_open(); }
        [[nodiscard]] U16 port() const noexcept;

    private:
        [[nodiscard]] boost::system::error_code open( const Endpoint& like ) noexcept;

        /// One byte more than allowed, which shows a datagram that is too large
        std::array<Byte, UDP_HEADER_BYTES + Config::Networking::MAX_DATAGRAM_BYTES + 1u> _received{};
        boost::asio::io_context _context{};
        boost::asio::ip::udp::socket _socket;
        U32 _foreignDatagrams = 0u;
        bool _isConnected     = false;
    };

    /// The joining end of a path over a network. It knocks until the host lets it in, and until then everything sent is lost. It
    /// never gives up by itself: the channel above notices the silence.
    ///
    /// Only answers from the address it asked reach it. A host with several addresses in one network, such as cable and Wi-Fi, or
    /// with a temporary IPv6 address, may answer from another one. That one works. See isUnanswered.
    ///
    /// The host answers the first knock with a token. Only the owner of the address gets that answer, so whoever knocks with the
    /// token has not forged the address. Every later datagram carries it too. Nothing is encrypted: anyone on the path between the
    /// machines can read and change all of it.
    class UdpLink final : public NetLink
    {
    public:
        /// An IPv4 or IPv6 address in numbers, such as "192.168.1.20" or "::1". The link is closed at once if it is none.
        UdpLink( const std::string& address, U16 port );
        /// Tells the host, also if it has not let this link in yet
        ~UdpLink() override;

        [[nodiscard]] bool send( std::span<const Byte> datagram ) noexcept override;
        [[nodiscard]] size_t receive( std::span<Byte> datagramOut ) noexcept override { return _incoming.pop( datagramOut ); }
        void advance( U32 tick ) noexcept override;
        /// False once the host has closed the connection
        [[nodiscard]] bool isOpen() const noexcept override { return _isOpen; }

        /// The host has let this link in
        [[nodiscard]] bool isConnected() const noexcept { return _isConnected; }
        /// Nobody has answered for several seconds, which the log also says once. The link goes on knocking.
        [[nodiscard]] bool isUnanswered() const noexcept;
        [[nodiscard]] U32 foreignDatagrams() const noexcept { return _socket.foreignDatagrams(); }

    private:
        void handle( std::span<const Byte> datagram ) noexcept;
        void knock( U32 tick ) noexcept;

        DatagramQueue _incoming{};
        UdpSocket _socket{};
        UdpSocket::Endpoint _host{};
        /// Comes back with the host's answers, which shows that they belong to this link
        U64 _salt         = 0u;
        /// 0 until the host has sent one
        U64 _token        = 0u;
        U32 _knockTick    = 0u;
        /// Until the first answer
        U32 _knocks       = 0u;
        bool _mustKnock   = true;
        bool _isConnected = false;
        bool _isOpen      = false;
    };

    /// Lets other machines in, each with a link of its own. All of them share one port, for IPv4 and IPv6.
    ///
    ///     host.update( tick );
    ///     while ( NetLink* const link = host.accept() ) { ... }
    ///
    /// Too large for the stack. Allocates nothing after construction, except for one log message per socket.
    class UdpHost final
    {
    public:
        /// Check isOpen, because the port can be taken
        UdpHost( U16 port, ListenScope scope );
        /// Tells everyone
        ~UdpHost();

        /// Once per tick, before anyone reads the links. Hands out what has arrived.
        void update( U32 tick ) noexcept;
        /// A machine that has proved its address, once each, or null. Its link stays valid until close.
        [[nodiscard]] NetLink* accept() noexcept;
        /// Tells the other end and makes room for somebody else. Links that the other end has closed need it too.
        void close( const NetLink& link ) noexcept;

        [[nodiscard]] bool isOpen() const noexcept { return _sockets[IP_V4].isOpen(); }
        /// False on a machine without IPv6
        [[nodiscard]] bool hasIPv6() const noexcept { return _sockets[IP_V6].isOpen(); }
        [[nodiscard]] U16 port() const noexcept { return _sockets[IP_V4].port(); }
        [[nodiscard]] U32 foreignDatagrams() const noexcept { return _sockets[IP_V4].foreignDatagrams() + _sockets[IP_V6].foreignDatagrams(); }

    private:
        static constexpr size_t IP_V4 = 0u;
        static constexpr size_t IP_V6 = 1u;

        class Link final : public NetLink
        {
        public:
            enum class State : U8
            {
                FREE = 0u,
                /// Until accept
                WAITING,
                ACCEPTED,
                /// The other end has left. The owner has not closed the link yet.
                LEFT
            };

            [[nodiscard]] bool send( std::span<const Byte> datagram ) noexcept override;
            [[nodiscard]] size_t receive( std::span<Byte> datagramOut ) noexcept override { return _incoming.pop( datagramOut ); }
            void advance( [[maybe_unused]] U32 tick ) noexcept override {}
            [[nodiscard]] bool isOpen() const noexcept override { return _state == State::WAITING || _state == State::ACCEPTED; }

            DatagramQueue _incoming{};
            UdpSocket::Endpoint _remote{};
            /// The one the other end reaches
            UdpSocket* _socket = nullptr;
            /// Of the first knock that proved the address. Later ones can bring a newer token.
            U64 _token         = 0u;
            /// Tells the connections of one address apart, and both ends know it from the first knock on
            U64 _salt          = 0u;
            State _state       = State::FREE;
        };

        struct Departure
        {
            U64 _salt = 0u;
            /// 0 for none
            U32 _tick = 0u;
        };

        [[nodiscard]] boost::system::error_code listen( U16 port, ListenScope scope ) noexcept;
        void handle( UdpSocket& socket, const UdpSocket::Endpoint& from, std::span<const Byte> datagram ) noexcept;
        void handleKnock( UdpSocket& socket, const UdpSocket::Endpoint& from, U64 salt, U64 token ) noexcept;
        /// What proves an address for this period or the one before it
        [[nodiscard]] U64 tokenOf( const UdpSocket::Endpoint& from, U64 salt, U32 period ) const noexcept;
        /// The open link of that address with this value in one of its members
        [[nodiscard]] Link* find( const UdpSocket::Endpoint& from, U64 Link::*member, U64 value ) noexcept;
        void release( Link& link ) noexcept;
        void remember( U64 salt ) noexcept;
        /// The connection with that salt ended so recently that a knock for it can still come
        [[nodiscard]] bool hasLeft( U64 salt ) const noexcept;

        std::array<UdpSocket, 2> _sockets;
        std::array<std::unique_ptr<Link>, Config::Networking::MAX_UDP_LINKS> _links;
        /// The last ones, oldest first from _nextDeparture
        std::array<Departure, Config::Networking::MAX_UDP_DEPARTURES> _departures{};
        /// Never leaves this machine
        HashKey _secret;
        size_t _nextDeparture = 0u;
        U32 _tick             = 0u;
    };
} // namespace Divide::Networking

#endif // DVD_NETWORKING_UDP_LINK_H_
