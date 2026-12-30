// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/NetLink.h"

namespace Divide::Networking
{
    bool DatagramQueue::push( const std::span<const Byte> datagram ) noexcept
    {
        if ( _count == _datagrams.size() || datagram.size() > Config::Networking::MAX_DATAGRAM_BYTES )
        {
            return false;
        }
        Datagram& slot = _datagrams[( _first + _count ) % _datagrams.size()];
        std::ranges::copy( datagram, slot._bytes.begin() );
        slot._size = datagram.size();
        ++_count;
        return true;
    }

    size_t DatagramQueue::pop( const std::span<Byte> datagramOut ) noexcept
    {
        DIVIDE_ASSERT( datagramOut.size() >= Config::Networking::MAX_DATAGRAM_BYTES );

        if ( _count == 0u || datagramOut.size() < _datagrams[_first]._size )
        {
            return 0u;
        }
        const Datagram& slot = _datagrams[_first];
        std::copy_n( slot._bytes.begin(), slot._size, datagramOut.begin() );
        _first = ( _first + 1u ) % _datagrams.size();
        --_count;
        return slot._size;
    }

    LoopbackConnection::LoopbackConnection() noexcept
        : _client( _toClient, _toHost, _isOpen )
        , _host( _toHost, _toClient, _isOpen )
    {
    }

    LoopbackConnection::End::End( DatagramQueue& incoming, DatagramQueue& outgoing, const bool& isOpen ) noexcept
        : _incoming( incoming )
        , _outgoing( outgoing )
        , _isOpen( isOpen )
    {
    }

    bool LoopbackConnection::End::send( const std::span<const Byte> datagram ) noexcept
    {
        return _isOpen && IsAllowedSize( datagram.size() ) && _outgoing.push( datagram );
    }

    size_t LoopbackConnection::End::receive( const std::span<Byte> datagramOut ) noexcept
    {
        return _incoming.pop( datagramOut );
    }

    void LoopbackConnection::End::advance( [[maybe_unused]] const U32 tick ) noexcept
    {
    }

    std::optional<LinkConditions> ParseLinkConditions( const std::string_view text, const U32 ticksPerSecond ) noexcept
    {
        constexpr U32 MAX_MILLISECONDS = 1000u;
        constexpr U32 MAX_PERCENT      = 100u;

        LinkConditions conditions{};
        std::string_view rest = text;
        while ( !rest.empty() )
        {
            const size_t comma          = rest.find( ',' );
            const std::string_view part = rest.substr( 0u, comma );
            rest = comma == std::string_view::npos ? std::string_view{} : rest.substr( comma + 1u );

            const size_t equals = part.find( '=' );
            if ( equals == std::string_view::npos )
            {
                return std::nullopt;
            }
            const std::string_view name   = part.substr( 0u, equals );
            const std::string_view number = part.substr( equals + 1u );
            U32 value = 0u;
            const auto [end, error] = std::from_chars( number.data(), number.data() + number.size(), value );
            if ( error != std::errc{} || end != number.data() + number.size() )
            {
                return std::nullopt;
            }

            if ( name == "seed" )
            {
                conditions._seed = value;
            }
            else if ( name == "delay" || name == "jitter" )
            {
                if ( value > MAX_MILLISECONDS )
                {
                    return std::nullopt;
                }
                const U16 ticks = to_U16( ( value * ticksPerSecond + 500u ) / 1000u );
                ( name == "delay" ? conditions._delayTicks : conditions._jitterTicks ) = ticks;
            }
            else
            {
                U8* const percent = name == "loss"      ? &conditions._lossPercent
                                  : name == "duplicate" ? &conditions._duplicatePercent
                                  : name == "reorder"   ? &conditions._reorderPercent
                                                        : nullptr;
                if ( percent == nullptr || value > MAX_PERCENT )
                {
                    return std::nullopt;
                }
                *percent = to_U8( value );
            }
        }
        return conditions;
    }

    ConditionedLink::ConditionedLink( NetLink& link, const LinkConditions& conditions ) noexcept
        : _link( link )
        , _randomState( conditions._seed )
        , _conditions( conditions )
    {
    }

    U32 ConditionedLink::next() noexcept
    {
        // The engine's Random seeds itself from the device, and the standard distributions differ between libraries
        _randomState += 0x9E3779B97F4A7C15ull;
        U64 mixed     = _randomState;
        mixed         = ( mixed ^ mixed >> 30u ) * 0xBF58476D1CE4E5B9ull;
        mixed         = ( mixed ^ mixed >> 27u ) * 0x94D049BB133111EBull;
        return static_cast<U32>( mixed >> 32u );
    }

    bool ConditionedLink::roll( const U8 percent ) noexcept
    {
        return next() % 100u < percent;
    }

    bool ConditionedLink::send( const std::span<const Byte> datagram ) noexcept
    {
        if ( !isOpen() || !IsAllowedSize( datagram.size() ) )
        {
            return false;
        }

        const bool isLost       = roll( _conditions._lossPercent );
        const bool isDuplicated = roll( _conditions._duplicatePercent );
        if ( isLost )
        {
            // A sender cannot know this, so it is not a failure
            ++_lostDatagrams;
        }
        else
        {
            hold( datagram );
        }
        if ( isDuplicated )
        {
            hold( datagram );
        }
        release();
        return true;
    }

    size_t ConditionedLink::receive( const std::span<Byte> datagramOut ) noexcept
    {
        return _link.receive( datagramOut );
    }

    void ConditionedLink::advance( const U32 tick ) noexcept
    {
        _tick = tick;
        _link.advance( tick );
        release();
    }

    void ConditionedLink::hold( const std::span<const Byte> datagram ) noexcept
    {
        const U32 jitter  = next() % ( _conditions._jitterTicks + 1u );
        const U32 reorder = roll( _conditions._reorderPercent ) ? LinkConditions::REORDER_TICKS : 0u;

        const auto slot = std::ranges::find( _waiting, size_t{ 0u }, &Waiting::_size );
        if ( slot == _waiting.end() )
        {
            ++_lostDatagrams;
            return;
        }
        std::ranges::copy( datagram, slot->_bytes.begin() );
        slot->_size       = datagram.size();
        slot->_sequence   = _nextSequence++;
        slot->_heldAt     = _tick;
        slot->_delayTicks = _conditions._delayTicks + jitter + reorder;
    }

    void ConditionedLink::release() noexcept
    {
        while ( true )
        {
            Waiting* first    = nullptr;
            U32 firstLateness = 0u;
            for ( Waiting& waiting : _waiting )
            {
                const U32 waited = _tick - waiting._heldAt; // Also right when the tick starts again at 0
                if ( waiting._size == 0u || waited < waiting._delayTicks )
                {
                    continue;
                }
                const U32 lateness = waited - waiting._delayTicks;
                const bool isFirst = first == nullptr || lateness > firstLateness ||
                                     ( lateness == firstLateness && waiting._sequence < first->_sequence );
                if ( isFirst )
                {
                    first         = &waiting;
                    firstLateness = lateness;
                }
            }
            if ( first == nullptr )
            {
                return;
            }
            if ( !_link.send( std::span<const Byte>( first->_bytes ).first( first->_size ) ) )
            {
                ++_lostDatagrams;
            }
            first->_size = 0u;
        }
    }
} // namespace Divide::Networking
