// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NETWORKING_NET_LINK_H_
#define DVD_NETWORKING_NET_LINK_H_

#include "Core/Math/Headers/SeededRandom.h"
#include "EngineConfig.h"

namespace Divide::Networking
{
    /// One end of a path for datagrams of 1 to Config::Networking::MAX_DATAGRAM_BYTES. Datagrams can get lost, come twice or in
    /// another order, but never damaged or in parts. Used by one thread at a time. Nothing here allocates after construction.
    ///
    /// Only datagrams from the peer may come out of receive, since nothing above the link can tell them from others. An address is
    /// easy to forge, so a link over a network gives each connection a random token and drops every datagram without it.
    class NetLink
    {
    public:
        virtual ~NetLink() = default;

        NetLink( const NetLink& ) = delete;
        NetLink& operator=( const NetLink& ) = delete;

        /// Copies the datagram. False if the link is closed, full or the size is not allowed.
        [[nodiscard]] virtual bool send( std::span<const Byte> datagram ) noexcept = 0;
        /// The size of the next datagram, or 0 if none is waiting. The buffer must hold MAX_DATAGRAM_BYTES.
        [[nodiscard]] virtual size_t receive( std::span<Byte> datagramOut ) noexcept = 0;
        /// Once per tick, before the tick receives anything
        virtual void advance( U32 tick ) noexcept = 0;
        [[nodiscard]] virtual bool isOpen() const noexcept = 0;

    protected:
        NetLink() = default;

        [[nodiscard]] static constexpr bool IsAllowedSize( const size_t bytes ) noexcept
        {
            return bytes > 0u && bytes <= Config::Networking::MAX_DATAGRAM_BYTES;
        }
    };

    /// A fixed queue of datagrams, oldest first
    class DatagramQueue final
    {
    public:
        /// False if it is full
        [[nodiscard]] bool push( std::span<const Byte> datagram ) noexcept;
        [[nodiscard]] size_t pop( std::span<Byte> datagramOut ) noexcept;
        void clear() noexcept { _count = 0u; }

        [[nodiscard]] size_t size() const noexcept { return _count; }

    private:
        struct Datagram
        {
            std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES> _bytes;
            size_t _size;
        };

        std::array<Datagram, Config::Networking::MAX_QUEUED_DATAGRAMS> _datagrams{};
        size_t _first = 0u;
        size_t _count = 0u;
    };

    /// Connects two ends inside one process. What one end sends, the other can receive at once. Too large for the stack.
    class LoopbackConnection final
    {
    public:
        LoopbackConnection() noexcept;

        [[nodiscard]] NetLink& client() noexcept { return _client; }
        [[nodiscard]] NetLink& host() noexcept { return _host; }

        /// Neither end can send any more. Datagrams that wait can still be received.
        void close() noexcept { _isOpen = false; }

    private:
        class End final : public NetLink
        {
        public:
            End( DatagramQueue& incoming, DatagramQueue& outgoing, const bool& isOpen ) noexcept;

            [[nodiscard]] bool send( std::span<const Byte> datagram ) noexcept override;
            [[nodiscard]] size_t receive( std::span<Byte> datagramOut ) noexcept override;
            void advance( U32 tick ) noexcept override;
            [[nodiscard]] bool isOpen() const noexcept override { return _isOpen; }

        private:
            DatagramQueue& _incoming;
            DatagramQueue& _outgoing;
            const bool& _isOpen;
        };

        DatagramQueue _toHost{};
        DatagramQueue _toClient{};
        End _client;
        End _host;
        bool _isOpen = true;
    };

    /// How a bad network treats the datagrams one end sends
    struct LinkConditions
    {
        U32 _seed            = 1u; // The same seed, conditions and datagrams give the same result
        U16 _delayTicks      = 0u; // Every datagram waits this long
        U16 _jitterTicks     = 0u; // And up to this much longer, each by its own amount, so they can also change their order
        U8 _lossPercent      = 0u;
        U8 _duplicatePercent = 0u;
        U8 _reorderPercent   = 0u; // Datagrams that wait REORDER_TICKS longer, so later ones overtake them

        static constexpr U16 REORDER_TICKS = 3u;

        [[nodiscard]] bool operator==( const LinkConditions& ) const noexcept = default;
    };

    /// Reads text such as "delay=80,jitter=20,loss=5,duplicate=1,reorder=2,seed=7": milliseconds, percentages and a whole number.
    /// Nothing for an unknown name, a value that is not a number or a percentage above 100.
    [[nodiscard]] std::optional<LinkConditions> ParseLinkConditions( std::string_view text, U32 ticksPerSecond ) noexcept;

    /// Passes datagrams on to another link the way a bad network would. Affects only what this end sends, so wrap both ends to
    /// change both directions. The wrapped link must outlive it. Too large for the stack.
    class ConditionedLink final : public NetLink
    {
    public:
        ConditionedLink( NetLink& link, const LinkConditions& conditions ) noexcept;

        [[nodiscard]] bool send( std::span<const Byte> datagram ) noexcept override;
        [[nodiscard]] size_t receive( std::span<Byte> datagramOut ) noexcept override;
        void advance( U32 tick ) noexcept override;
        [[nodiscard]] bool isOpen() const noexcept override { return _link.isOpen(); }

        /// Datagrams that never reached the wrapped link: by chance, or because too many waited
        [[nodiscard]] U32 lostDatagrams() const noexcept { return _lostDatagrams; }

    private:
        struct Waiting
        {
            std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES> _bytes;
            size_t _size    = 0u; // 0 if the slot is free
            U64 _sequence   = 0u;
            U32 _heldAt     = 0u;
            U32 _delayTicks = 0u;
        };

        [[nodiscard]] bool roll( U8 percent ) noexcept;
        void hold( std::span<const Byte> datagram ) noexcept;
        void release() noexcept;

        std::array<Waiting, Config::Networking::MAX_QUEUED_DATAGRAMS> _waiting{};
        NetLink& _link;
        RandomStream _random;
        U64 _nextSequence = 0u;
        LinkConditions _conditions;
        U32 _tick          = 0u;
        U32 _lostDatagrams = 0u;
    };
} // namespace Divide::Networking

#endif // DVD_NETWORKING_NET_LINK_H_
