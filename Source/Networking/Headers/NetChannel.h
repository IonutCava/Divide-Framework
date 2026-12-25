// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NETWORKING_NET_CHANNEL_H_
#define DVD_NETWORKING_NET_CHANNEL_H_

#include "NetLink.h"
#include "WireTypes.h"

namespace Divide::Networking
{
    /// What a channel must know about one type of message. The type is its place in the list of all messages that side may send, so
    /// a peer cannot even name one it may not send. Both sides need the same two lists.
    struct MessageFormat
    {
        /// Of the body alone. Larger ones are refused.
        U16 _maxBits = 0u;
        /// Arrives once and in the order of queueing. Otherwise it is sent once and may get lost.
        bool _isReliable = false;
        /// Belongs to a tick of its own instead of the datagram's
        bool _hasTick = false;
    };

    struct ReceivedMessage
    {
        /// Of the event if the format has one, otherwise the datagram's. The peer chooses it and the next one, and they can be any
        /// number: compare them with the own tick before anything lasting depends on them.
        U32 _tick = 0u;
        /// The tick the sender gave to the datagram that brought it
        U32 _datagramTick = 0u;
        U8 _type          = 0u;
        /// No later datagram arrived before. Always true for reliable messages.
        bool _isNewest = true;
    };

    /// Takes the messages of a NetChannel
    class MessageHandler
    {
    public:
        virtual ~MessageHandler() = default;

        /// Reads the body to its end and reports what cannot be right with BitReader::fail, which drops the whole datagram. Must
        /// not change anything: other messages of the datagram may still be wrong. Judge only the form. A message that comes at
        /// the wrong moment must pass here and be ignored in handle, or a reliable one would be sent again and again.
        virtual void check( const ReceivedMessage& message, BitReader& body ) noexcept = 0;
        /// Reads a body that check accepted once more and uses it. The peer now takes a message for known, whatever happens to it
        /// here. If later ones build on it, as states sent as differences do, keep it even at a moment when nothing else needs it.
        virtual void handle( const ReceivedMessage& message, BitReader& body ) noexcept = 0;
    };

    /// Turns the datagrams of a link into messages: newest-wins ones that may get lost, and reliable ones that arrive once and in
    /// order. A datagram goes out on every send, also without messages, because its header confirms what arrived.
    ///
    ///     channel.advance( now );
    ///     channel.receive( handler );
    ///     channel.queue( HELLO, tick, hello );                      // reliable, any time
    ///     channel.begin( tick );
    ///     channel.write( STATE, [&]( BitWriter& packet ) { ... } ); // newest wins
    ///     channel.send();
    ///
    /// Used by one thread at a time. Nothing allocates after construction. Too large for the stack.
    class NetChannel final
    {
    public:
        /// Message types per side
        static constexpr size_t MAX_TYPES = 30u;

        /// The link and both lists must outlive the channel
        NetChannel( NetLink& link, std::span<const MessageFormat> outgoing, std::span<const MessageFormat> incoming ) noexcept;

        NetChannel( const NetChannel& ) = delete;
        NetChannel& operator=( const NetChannel& ) = delete;

        /// Once per tick of real time, before receive. This clock only measures delays and keeps running while a game is paused.
        void advance( U32 now ) noexcept;

        /// Reads every datagram that waits. Reliable messages of a datagram come before the others.
        void receive( MessageHandler& handler ) noexcept;

        /// Keeps a reliable message until the peer confirms it. False if it is too large or too many wait, which only happens when
        /// the peer stopped answering: end the connection. The tick matters only to formats with one.
        template<Packable Message>
        [[nodiscard]] bool queue( const U8 type, const U32 tick, const Message& message ) noexcept
        {
            OutgoingReliable* const slot = reserve( type );
            if ( slot == nullptr )
            {
                return false;
            }
            BitWriter body{ slot->_body };
            body << message;
            return commit( *slot, type, tick, body );
        }

        /// Starts a datagram. The tick is the sender's simulation tick. It may stand still or jump, but not every time.
        void begin( U32 tick ) noexcept;

        /// Adds a message that may get lost, at most one of each type to a datagram. False if it does not fit; the datagram then stays as it was.
        template<typename Write>
            requires std::invocable<const Write&, BitWriter&>
        [[nodiscard]] bool write( const U8 type, const Write& writeBody ) noexcept
        {
            const size_t start = openMessage( type );
            writeBody( _datagram );
            return closeMessage( type, start );
        }

        /// Fills the space left with reliable messages and sends. False if the link refused the datagram, which counts as lost.
        [[nodiscard]] bool send() noexcept;

        /// Reliable messages are due that the last datagram had no room for. Begin another one in the same tick to avoid a delay.
        [[nodiscard]] bool hasMoreToSend() const noexcept;

        /// The tick of the newest datagram with this type that the peer confirmed, or nothing. The peer handled that message, so
        /// both sides know it and later ones can be sent as differences from it. Forgotten when the tick jumps.
        [[nodiscard]] std::optional<U32> confirmedTick( U8 type ) const noexcept;

        /// Since the last good datagram, or since the first advance if none has come
        [[nodiscard]] U32 silentTicks() const noexcept { return _now - _heardAt; }
        /// From sending a datagram to hearing that it arrived, smoothed
        [[nodiscard]] F32 roundTripTicks() const noexcept { return _roundTripTicks; }
        /// Several broken datagrams in a row. End the connection.
        [[nodiscard]] bool isBroken() const noexcept { return _brokenInARow >= MAX_BROKEN_IN_A_ROW; }

        struct Counters
        {
            U64 _sentBits          = 0u;
            U32 _sentDatagrams     = 0u;
            /// Accepted ones
            U32 _receivedDatagrams = 0u;
            /// Dropped whole because something in them was wrong
            U32 _brokenDatagrams   = 0u;
            /// Second copies, and ones that came too late to be confirmed or understood
            U32 _staleDatagrams    = 0u;
            /// Reliable messages sent again
            U32 _resentMessages    = 0u;
            /// Values outside the range of their wire type. Anything but 0 is a bug on this side.
            U32 _clampedValues     = 0u;
        };
        [[nodiscard]] const Counters& counters() const noexcept { return _counters; }

    private:
        using Storage = std::array<Byte, Config::Networking::MAX_DATAGRAM_BYTES>;
        using Body    = std::array<Byte, Config::Networking::MAX_RELIABLE_MESSAGE_BYTES>;

        static constexpr size_t WINDOW          = Config::Networking::MAX_RELIABLE_MESSAGES;
        static constexpr size_t MAX_RECORDS     = 128u;
        static constexpr U8 MAX_BROKEN_IN_A_ROW = 8u;

        struct OutgoingReliable
        {
            Body _body{};
            U32 _tick = 0u;
            /// When and with which datagram it last went out. Sequence 0 is never.
            U32 _sentAt       = 0u;
            U32 _sentSequence = 0u;
            U16 _bits         = 0u;
            U8 _type          = 0u;
            bool _isConfirmed = false;
        };

        struct IncomingReliable
        {
            Body _body{};
            ReceivedMessage _message{};
            bool _isInUse = false;
        };

        /// What a datagram carried, to know what its confirmation means
        struct SentDatagram
        {
            /// 0 is an unused record
            U32 _sequence      = 0u;
            /// The sequence it confirmed
            U32 _received      = 0u;
            U32 _tick          = 0u;
            U32 _sentAt        = 0u;
            U32 _firstReliable = 0u;
            /// One bit per type of the messages that may get lost
            U32 _types         = 0u;
            U8 _reliableCount  = 0u;
            bool _isConfirmed  = false;
        };

        struct Header
        {
            U32 _sequence     = 0u;
            U32 _confirmed    = 0u;
            U32 _confirmedOld = 0u;
            U32 _tick         = 0u;
            bool _isFull      = false;
        };

        /// A message that was checked but not used yet
        struct Parsed
        {
            BitReader _body{ {} };
            ReceivedMessage _message{};
            /// Counts reliable messages from the start of the connection
            U32 _number = 0u;
            U16 _bits   = 0u;
        };

        enum class Arrival : U8
        {
            GOOD = 0u,
            STALE,
            BROKEN
        };

        [[nodiscard]] OutgoingReliable* reserve( U8 type ) noexcept;
        [[nodiscard]] bool commit( OutgoingReliable& slot, U8 type, U32 tick, const BitWriter& body ) noexcept;
        [[nodiscard]] size_t openMessage( U8 type ) noexcept;
        [[nodiscard]] bool closeMessage( U8 type, size_t start ) noexcept;
        void writeReliable( SentDatagram& record ) noexcept;
        [[nodiscard]] bool isDue( const OutgoingReliable& message ) const noexcept;

        [[nodiscard]] Arrival accept( std::span<const Byte> bytes, MessageHandler& handler ) noexcept;
        [[nodiscard]] bool readHeader( BitReader& packet, Header& headerOut ) const noexcept;
        [[nodiscard]] bool isStale( const Header& header ) const noexcept;
        /// Reads all messages behind the header without using them. False if anything is wrong.
        [[nodiscard]] bool parse( BitReader& packet, const Header& header, MessageHandler& handler, std::span<Parsed> parsedOut, size_t& countOut ) const noexcept;
        void keepReliable( const Parsed& message ) noexcept;
        void deliverReliable( MessageHandler& handler ) noexcept;
        void markReceived( const Header& header ) noexcept;
        void confirm( U32 sequence, bool isNewest ) noexcept;

        std::array<OutgoingReliable, WINDOW> _outgoing{};
        std::array<IncomingReliable, WINDOW> _incoming{};
        std::array<SentDatagram, MAX_RECORDS> _records{};
        Storage _storage{};
        Storage _received{};
        std::array<std::optional<U32>, MAX_TYPES> _confirmedTicks{};
        BitWriter _datagram;
        Counters _counters{};
        NetLink& _link;
        std::span<const MessageFormat> _outgoingFormats;
        std::span<const MessageFormat> _incomingFormats;

        U32 _now     = 0u;
        U32 _heardAt = 0u;
        F32 _roundTripTicks;

        /// Sequences start at 1. They and the message numbers count on in 32 bits here and travel with their low bits only.
        U32 _sequence          = 0u;
        U32 _confirmedSequence = 0u;
        /// The first datagram after the tick jumped. Until the peer confirms it or a later one, every datagram has the full header.
        U32 _jumpSequence      = 1u;
        U32 _tick              = 0u;
        /// In the newest datagram the peer confirmed: its tick, and the sequence it confirmed itself
        U32 _tickPeerHas       = 0u;
        U32 _receivedPeerHas   = 0u;
        U32 _typesInDatagram   = 0u;

        /// Reliable messages from _oldestUnconfirmed up to but not including _nextNumber are kept
        U32 _oldestUnconfirmed = 0u;
        U32 _nextNumber        = 0u;

        U32 _receivedSequence = 0u;
        /// Bit i is the datagram i + 1 before the newest
        U32 _receivedOld = 0u;
        /// Datagrams before the peer's tick jumped would be read with the wrong tick
        U32 _peerJumpSequence = 0u;
        U32 _peerTick         = 0u;
        U32 _expectedNumber   = 0u;

        U8 _brokenInARow = 0u;
        bool _hasBegun   = false;
        /// The clock has been set
        bool _hasStarted = false;
    };
} // namespace Divide::Networking

#endif // DVD_NETWORKING_NET_CHANNEL_H_
