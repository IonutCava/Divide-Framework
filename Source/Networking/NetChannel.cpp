// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NetChannel.h"

namespace Divide::Networking
{
    namespace
    {
        // The header: which datagram this is, the newest one received, the ones before it, and the sender's tick
        constexpr U8 SEQUENCE_BITS      = 14u; // Old copies pass for new ones only after 16,128 others
        constexpr U8 CONFIRMED_BITS     = 10u;
        constexpr U8 CONFIRMED_OLD_BITS = 8u;
        constexpr U8 TICK_BITS          = 10u;

        // Each message starts with its type plus 1. The end needs no mark, because a last byte is filled with zeros.
        constexpr U8 TYPE_BITS = 5u;
        constexpr U32 END      = 0u;
        /// Directly behind the header: its tick, its sequence and the newest one received follow in 32 bits each
        constexpr U32 FULL_HEADER = ( 1u << TYPE_BITS ) - 1u;
        static_assert( NetChannel::MAX_TYPES == FULL_HEADER - 1u );

        // Messages with their own tick say how long before the datagram's tick it was
        constexpr U8 AGE_BITS       = 6u;
        constexpr U32 AGE_FULL_TICK = ( 1u << AGE_BITS ) - 1u;

        // The first reliable message of a datagram is preceded by its number. The others follow it without gaps.
        constexpr U8 NUMBER_BITS                = 8u;
        constexpr U8 MAX_RELIABLE_IN_A_DATAGRAM = 15u;
        // Any datagram old enough to be mistaken for another number is refused as stale first
        static_assert( MAX_RELIABLE_IN_A_DATAGRAM * CONFIRMED_OLD_BITS < Config::Networking::MAX_RELIABLE_MESSAGES );
        static_assert( Config::Networking::MAX_RELIABLE_MESSAGES <= 1u << ( NUMBER_BITS - 1u ) );

        /// Later datagrams that may overtake one before it counts as lost
        constexpr U32 MAX_OVERTAKING         = 3u;
        constexpr F32 FIRST_ROUND_TRIP_TICKS = 12.f;
        /// How much one new measurement counts
        constexpr F32 ROUND_TRIP_WEIGHT      = 0.125f;
        constexpr F32 MIN_RESEND_TICKS       = 8.f;
        constexpr F32 MAX_RESEND_TICKS       = 60.f;
        /// A larger step of the tick counts as a jump. The peer reads the low bits as the nearest tick to the last one, so this
        /// leaves room for several seconds of loss.
        constexpr U32 MAX_TICK_STEP = 60u;
        /// Low bits only mean something to a peer that knows roughly where this side is. The header is sent in full when the sequence,
        /// the tick or the sequence it confirms is further than this from the last one the peer is known to have.
        constexpr U32 MAX_UNCONFIRMED = 1u << ( std::min( CONFIRMED_BITS, TICK_BITS ) - 2u );
        static_assert( MAX_UNCONFIRMED + MAX_TICK_STEP < 1u << ( TICK_BITS - 1u ) );
        /// With more datagrams than this unconfirmed, a short header could mean an old one or a new one
        constexpr U32 MAX_SHORT_CONFIRMATION = ( 1u << CONFIRMED_BITS ) - MAX_UNCONFIRMED;

        [[nodiscard]] constexpr U32 LowBits( const U32 value, const U8 bits ) noexcept
        {
            return value & ( ( 1u << bits ) - 1u );
        }

        /// The number with these low bits that is nearest to a known one. Wraps around like the numbers do.
        [[nodiscard]] constexpr U32 Nearest( const U32 lowBits, const U32 known, const U8 bits ) noexcept
        {
            const U32 half   = 1u << ( bits - 1u );
            const U32 offset = LowBits( lowBits - known + half, bits );
            return known + offset - half;
        }
        static_assert( Nearest( 1u, 1023u, 10u ) == 1025u );
        static_assert( Nearest( 1023u, 1025u, 10u ) == 1023u );

        void CopyBits( BitReader& source, BitWriter& target, size_t bits ) noexcept
        {
            constexpr size_t MAX_STEP = 32u;
            while ( bits > 0u )
            {
                const U8 step = static_cast<U8>( std::min( bits, MAX_STEP ) );
                target.write( source.read( step ), step );
                bits -= step;
            }
        }
    }

    NetChannel::NetChannel( NetLink& link, const std::span<const MessageFormat> outgoing, const std::span<const MessageFormat> incoming ) noexcept
        : _datagram( _storage )
        , _link( link )
        , _outgoingFormats( outgoing )
        , _incomingFormats( incoming )
        , _roundTripTicks( FIRST_ROUND_TRIP_TICKS )
    {
        DIVIDE_ASSERT( outgoing.size() <= MAX_TYPES && incoming.size() <= MAX_TYPES );
    }

    void NetChannel::advance( const U32 now ) noexcept
    {
        if ( !_hasStarted )
        {
            // The other side cannot have been silent before there was a channel
            _heardAt    = now;
            _hasStarted = true;
        }
        _now = now;
        _link.advance( now );
    }

    NetChannel::OutgoingReliable* NetChannel::reserve( const U8 type ) noexcept
    {
        DIVIDE_ASSERT( type < _outgoingFormats.size() && _outgoingFormats[type]._isReliable );

        return _nextNumber - _oldestUnconfirmed < WINDOW ? &_outgoing[_nextNumber % WINDOW] : nullptr;
    }

    bool NetChannel::commit( OutgoingReliable& slot, const U8 type, const U32 tick, const BitWriter& body ) noexcept
    {
        _counters._clampedValues += body.clampedValues();
        if ( body.hasOverflowed() || body.bitCount() > _outgoingFormats[type]._maxBits )
        {
            return false;
        }
        slot._tick         = tick;
        slot._sentAt       = 0u;
        slot._sentSequence = 0u;
        slot._bits         = to_U16( body.bitCount() );
        slot._type         = type;
        slot._isConfirmed  = false;
        ++_nextNumber;
        return true;
    }

    void NetChannel::begin( const U32 tick ) noexcept
    {
        ++_sequence;
        if ( _sequence == 1u || tick - _tick > MAX_TICK_STEP )
        {
            _jumpSequence = _sequence;
            _confirmedTicks.fill( std::nullopt );
        }
        _tick            = tick;
        _typesInDatagram = 0u;
        _hasBegun        = true;

        _datagram = BitWriter{ _storage };
        _datagram.write( LowBits( _sequence, SEQUENCE_BITS ), SEQUENCE_BITS );
        _datagram.write( LowBits( _receivedSequence, CONFIRMED_BITS ), CONFIRMED_BITS );
        _datagram.write( LowBits( _receivedOld, CONFIRMED_OLD_BITS ), CONFIRMED_OLD_BITS );
        _datagram.write( LowBits( tick, TICK_BITS ), TICK_BITS );
        const bool isFarAhead = _sequence - _confirmedSequence > MAX_UNCONFIRMED ||
                                _receivedSequence - _receivedPeerHas > MAX_UNCONFIRMED ||
                                tick - _tickPeerHas > MAX_UNCONFIRMED;
        if ( _confirmedSequence < _jumpSequence || isFarAhead )
        {
            _datagram.write( FULL_HEADER, TYPE_BITS );
            _datagram.write( tick, 32u );
            _datagram.write( _sequence, 32u );
            _datagram.write( _receivedSequence, 32u );
        }
    }

    size_t NetChannel::openMessage( const U8 type ) noexcept
    {
        DIVIDE_ASSERT( _hasBegun && type < _outgoingFormats.size() );
        DIVIDE_ASSERT( !_outgoingFormats[type]._isReliable && !_outgoingFormats[type]._hasTick );
        DIVIDE_ASSERT( ( _typesInDatagram >> type & 1u ) == 0u );

        const size_t start = _datagram.bitCount();
        _datagram.write( type + 1u, TYPE_BITS );
        return start;
    }

    bool NetChannel::closeMessage( const U8 type, const size_t start ) noexcept
    {
        const bool fits = !_datagram.hasOverflowed();
        if ( !fits || _datagram.bitCount() - start - TYPE_BITS > _outgoingFormats[type]._maxBits )
        {
            _datagram.rewind( start );
            return false;
        }
        _typesInDatagram |= 1u << type;
        return true;
    }

    bool NetChannel::isDue( const OutgoingReliable& message ) const noexcept
    {
        if ( message._isConfirmed )
        {
            return false;
        }
        const bool wasSent      = message._sentSequence != 0u;
        const bool wasOvertaken = _confirmedSequence >= message._sentSequence + MAX_OVERTAKING;
        const F32 patience      = std::clamp( 2.f * _roundTripTicks + 4.f, MIN_RESEND_TICKS, MAX_RESEND_TICKS );
        return !wasSent || wasOvertaken || to_F32( _now - message._sentAt ) > patience;
    }

    bool NetChannel::hasMoreToSend() const noexcept
    {
        for ( U32 number = _oldestUnconfirmed; number != _nextNumber; ++number )
        {
            if ( isDue( _outgoing[number % WINDOW] ) )
            {
                return true;
            }
        }
        return false;
    }

    void NetChannel::writeReliable( SentDatagram& record ) noexcept
    {
        U32 number = _oldestUnconfirmed;
        while ( number != _nextNumber && !isDue( _outgoing[number % WINDOW] ) )
        {
            ++number;
        }

        record._firstReliable = number;
        for ( ; number != _nextNumber && record._reliableCount < MAX_RELIABLE_IN_A_DATAGRAM; ++number )
        {
            OutgoingReliable& message = _outgoing[number % WINDOW];
            if ( !isDue( message ) )
            {
                return;
            }

            const size_t start = _datagram.bitCount();
            _datagram.write( message._type + 1u, TYPE_BITS );
            if ( record._reliableCount == 0u )
            {
                _datagram.write( LowBits( number, NUMBER_BITS ), NUMBER_BITS );
            }
            if ( _outgoingFormats[message._type]._hasTick )
            {
                const U32 age = std::min( _tick - message._tick, AGE_FULL_TICK );
                _datagram.write( age, AGE_BITS );
                if ( age == AGE_FULL_TICK )
                {
                    _datagram.write( message._tick, 32u );
                }
            }
            BitReader body{ message._body };
            CopyBits( body, _datagram, message._bits );
            if ( _datagram.hasOverflowed() )
            {
                _datagram.rewind( start );
                return;
            }

            _counters._resentMessages += message._sentSequence != 0u ? 1u : 0u;
            message._sentSequence      = _sequence;
            message._sentAt            = _now;
            ++record._reliableCount;
        }
    }

    bool NetChannel::send() noexcept
    {
        DIVIDE_ASSERT( _hasBegun );
        _hasBegun = false;

        SentDatagram& record = _records[_sequence % MAX_RECORDS];
        record = { ._sequence = _sequence, ._received = _receivedSequence, ._tick = _tick, ._sentAt = _now, ._types = _typesInDatagram };
        writeReliable( record );

        ++_counters._sentDatagrams;
        _counters._sentBits      += _datagram.bitCount();
        _counters._clampedValues += _datagram.clampedValues();
        return _link.send( _datagram.bytes() );
    }

    std::optional<U32> NetChannel::confirmedTick( const U8 type ) const noexcept
    {
        return type < MAX_TYPES ? _confirmedTicks[type] : std::nullopt;
    }

    void NetChannel::receive( MessageHandler& handler ) noexcept
    {
        // Limits the work per tick, also against a peer that sends without pause
        for ( size_t i = 0u; i < Config::Networking::MAX_QUEUED_DATAGRAMS; ++i )
        {
            const size_t size = _link.receive( _received );
            if ( size == 0u )
            {
                return;
            }

            switch ( accept( std::span<const Byte>( _received ).first( size ), handler ) )
            {
                case Arrival::GOOD:
                    ++_counters._receivedDatagrams;
                    _heardAt      = _now;
                    _brokenInARow = 0u;
                    break;
                case Arrival::STALE:
                    ++_counters._staleDatagrams;
                    break;
                case Arrival::BROKEN:
                    ++_counters._brokenDatagrams;
                    _brokenInARow = std::min<U8>( _brokenInARow + 1u, MAX_BROKEN_IN_A_ROW );
                    break;
            }
        }
    }

    bool NetChannel::readHeader( BitReader& packet, Header& headerOut ) const noexcept
    {
        const U32 sequence      = packet.read( SEQUENCE_BITS );
        const U32 confirmed     = packet.read( CONFIRMED_BITS );
        headerOut._confirmedOld = packet.read( CONFIRMED_OLD_BITS );
        const U32 tick          = packet.read( TICK_BITS );

        BitReader next = packet;
        if ( packet.bitsLeft() >= TYPE_BITS && next.read( TYPE_BITS ) == FULL_HEADER )
        {
            headerOut._tick      = next.read( 32u );
            headerOut._sequence  = next.read( 32u );
            headerOut._confirmed = next.read( 32u );
            headerOut._isFull    = true;
            packet               = next;
            const bool isSame    = LowBits( headerOut._tick, TICK_BITS ) == tick &&
                                   LowBits( headerOut._sequence, SEQUENCE_BITS ) == sequence &&
                                   LowBits( headerOut._confirmed, CONFIRMED_BITS ) == confirmed;
            return !packet.hasFailed() && isSame && headerOut._sequence != 0u && headerOut._confirmed <= _sequence;
        }

        headerOut._tick     = Nearest( tick, _peerTick, TICK_BITS );
        headerOut._sequence = Nearest( sequence, _receivedSequence, SEQUENCE_BITS );
        // The newest datagram with these low bits that was ever sent
        headerOut._confirmed = _sequence - LowBits( _sequence - confirmed, CONFIRMED_BITS );

        // Both wrap to huge numbers if the peer names a datagram from before the first
        const bool isSequenceValid  = headerOut._sequence != 0u && headerOut._sequence <= _receivedSequence + ( 1u << SEQUENCE_BITS );
        const bool isConfirmedValid = headerOut._confirmed <= _sequence;
        // The first ones are always in full
        return !packet.hasFailed() && isSequenceValid && isConfirmedValid && _receivedSequence != 0u;
    }

    bool NetChannel::isStale( const Header& header ) const noexcept
    {
        if ( header._sequence > _receivedSequence )
        {
            // The peer writes a full header when it is this far ahead, so this is a copy from long ago
            return !header._isFull && header._sequence - _receivedSequence > MAX_UNCONFIRMED;
        }
        const U32 age = _receivedSequence - header._sequence;
        return age == 0u || age > CONFIRMED_OLD_BITS || ( _receivedOld >> ( age - 1u ) & 1u ) != 0u || header._sequence < _peerJumpSequence;
    }

    NetChannel::Arrival NetChannel::accept( const std::span<const Byte> bytes, MessageHandler& handler ) noexcept
    {
        BitReader packet{ bytes };
        Header header{};
        if ( !readHeader( packet, header ) )
        {
            return Arrival::BROKEN;
        }
        // The peer sends a full header as soon as it received one of the datagrams that made the distance so large
        const bool isAmbiguous = !header._isFull && _sequence - _confirmedSequence > MAX_SHORT_CONFIRMATION;
        if ( isStale( header ) || isAmbiguous )
        {
            return Arrival::STALE;
        }

        // Reads everything before it uses anything
        std::array<Parsed, MAX_TYPES + MAX_RELIABLE_IN_A_DATAGRAM> parsed;
        size_t count = 0u;
        if ( !parse( packet, header, handler, parsed, count ) )
        {
            return Arrival::BROKEN;
        }

        // The peer's confirmations first, so handlers see the newest state of this side
        // The low bits of a late one can by now mean a much newer sequence, and the newest datagram has said it all anyway
        if ( header._sequence > _receivedSequence )
        {
            confirm( header._confirmed, true );
            for ( U32 age = 1u; age <= CONFIRMED_OLD_BITS && age < header._confirmed; ++age )
            {
                if ( ( header._confirmedOld >> ( age - 1u ) & 1u ) != 0u )
                {
                    confirm( header._confirmed - age, false );
                }
            }
        }
        markReceived( header );

        for ( const Parsed& message : std::span<const Parsed>( parsed ).first( count ) )
        {
            if ( _incomingFormats[message._message._type]._isReliable )
            {
                keepReliable( message );
            }
        }
        // Before the others, because a state may refer to what an event made
        deliverReliable( handler );
        for ( const Parsed& message : std::span<const Parsed>( parsed ).first( count ) )
        {
            if ( !_incomingFormats[message._message._type]._isReliable )
            {
                BitReader body = message._body;
                handler.handle( message._message, body );
            }
        }
        return Arrival::GOOD;
    }

    bool NetChannel::parse( BitReader& packet, const Header& header, MessageHandler& handler, const std::span<Parsed> parsedOut, size_t& countOut ) const noexcept
    {
        U32 number     = 0u;
        U32 seenTypes  = 0u;
        bool hasNumber = false;
        while ( packet.bitsLeft() >= TYPE_BITS )
        {
            const bool isLastByte = packet.bitsLeft() < 8u;
            const U32 code        = packet.read( TYPE_BITS );
            if ( code == END )
            {
                return isLastByte && packet.isComplete();
            }
            if ( code > _incomingFormats.size() || countOut == parsedOut.size() )
            {
                return false;
            }

            ReceivedMessage message
            {
                ._tick         = header._tick,
                ._datagramTick = header._tick,
                ._type         = static_cast<U8>( code - 1u )
            };
            const MessageFormat& format = _incomingFormats[message._type];
            if ( format._isReliable )
            {
                number    = hasNumber ? number + 1u : Nearest( packet.read( NUMBER_BITS ), _expectedNumber, NUMBER_BITS );
                hasNumber = true;
            }
            else if ( ( seenTypes >> message._type & 1u ) != 0u )
            {
                // No writer sends two, and reading many would cost a hostile peer far less than this side
                return false;
            }
            else
            {
                seenTypes        |= 1u << message._type;
                message._isNewest = header._sequence > _receivedSequence;
            }
            if ( format._hasTick )
            {
                const U32 age = packet.read( AGE_BITS );
                message._tick = age == AGE_FULL_TICK ? packet.read( 32u ) : header._tick - age;
            }

            const BitReader body = packet;
            handler.check( message, packet );
            const size_t bits = body.bitsLeft() - packet.bitsLeft();
            if ( packet.hasFailed() || bits > format._maxBits )
            {
                return false;
            }
            parsedOut[countOut++] = { ._body = body, ._message = message, ._number = number, ._bits = to_U16( bits ) };
        }
        return packet.isComplete();
    }

    void NetChannel::keepReliable( const Parsed& message ) noexcept
    {
        // Messages that arrived before wrap to a huge distance
        if ( message._number - _expectedNumber >= WINDOW )
        {
            return;
        }
        IncomingReliable& slot = _incoming[message._number % WINDOW];
        if ( slot._isInUse )
        {
            return;
        }
        BitReader source = message._body;
        BitWriter target{ slot._body };
        CopyBits( source, target, message._bits );
        slot._message = message._message;
        slot._isInUse = true;
    }

    void NetChannel::deliverReliable( MessageHandler& handler ) noexcept
    {
        while ( _incoming[_expectedNumber % WINDOW]._isInUse )
        {
            IncomingReliable& slot = _incoming[_expectedNumber % WINDOW];
            slot._isInUse = false;
            ++_expectedNumber;

            BitReader body{ slot._body };
            handler.handle( slot._message, body );
        }
    }

    void NetChannel::markReceived( const Header& header ) noexcept
    {
        if ( header._sequence < _receivedSequence )
        {
            _receivedOld |= 1u << ( _receivedSequence - header._sequence - 1u );
            return;
        }

        const U32 step     = header._sequence - _receivedSequence;
        const bool isFirst = _receivedSequence == 0u;
        if ( !isFirst )
        {
            // The one that was newest becomes a bit as well
            _receivedOld = step > CONFIRMED_OLD_BITS ? 0u : ( _receivedOld << 1u | 1u ) << ( step - 1u );
            if ( header._isFull && header._tick - _peerTick > MAX_TICK_STEP )
            {
                _peerJumpSequence = header._sequence;
            }
        }
        _receivedSequence = header._sequence;
        _peerTick         = header._tick;
    }

    void NetChannel::confirm( const U32 sequence, const bool isNewest ) noexcept
    {
        SentDatagram& record = _records[sequence % MAX_RECORDS];
        if ( sequence == 0u || record._sequence != sequence || record._isConfirmed )
        {
            return;
        }
        record._isConfirmed = true;

        if ( isNewest )
        {
            // Older ones may have been confirmed before in a datagram that got lost, which says nothing about the delay
            const F32 ticks = to_F32( _now - record._sentAt );
            _roundTripTicks = _confirmedSequence == 0u ? ticks : std::lerp( _roundTripTicks, ticks, ROUND_TRIP_WEIGHT );
        }
        if ( sequence > _confirmedSequence )
        {
            _confirmedSequence = sequence;
            _receivedPeerHas   = record._received;
            _tickPeerHas       = record._tick;
        }

        for ( U32 number = record._firstReliable; number != record._firstReliable + record._reliableCount; ++number )
        {
            if ( number - _oldestUnconfirmed < _nextNumber - _oldestUnconfirmed )
            {
                _outgoing[number % WINDOW]._isConfirmed = true;
            }
        }
        while ( _oldestUnconfirmed != _nextNumber && _outgoing[_oldestUnconfirmed % WINDOW]._isConfirmed )
        {
            ++_oldestUnconfirmed;
        }

        if ( sequence >= _jumpSequence )
        {
            for ( size_t type = 0u; type < MAX_TYPES; ++type )
            {
                if ( ( record._types >> type & 1u ) != 0u )
                {
                    _confirmedTicks[type] = std::max( _confirmedTicks[type].value_or( 0u ), record._tick );
                }
            }
        }
    }
} // namespace Divide::Networking
