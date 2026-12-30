// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/BitPacket.h"

namespace Divide::Networking
{
    namespace
    {
        constexpr U8 MAX_VALUE_BITS = 32u;

        /// The lowest bits, at most 8 of them
        [[nodiscard]] constexpr U32 LowMask( const size_t bitCount ) noexcept
        {
            return ( 1u << bitCount ) - 1u;
        }
    }

    BitWriter::BitWriter( const std::span<Byte> storage ) noexcept
        : _storage( storage )
    {
    }

    void BitWriter::write( U32 value, const U8 bitCount ) noexcept
    {
        DIVIDE_ASSERT( bitCount <= MAX_VALUE_BITS && ( bitCount == MAX_VALUE_BITS || value >> bitCount == 0u ) );

        if ( _hasOverflowed || bitCount > bitsLeft() )
        {
            _hasOverflowed = true;
            return;
        }

        size_t left = bitCount;
        while ( left > 0u )
        {
            const size_t offset = _bitCount % 8u;
            const size_t taken  = std::min( 8u - offset, left );
            Byte& target        = _storage[_bitCount / 8u];
            if ( offset == 0u )
            {
                target = Byte{ 0u };
            }
            target    |= static_cast<Byte>( ( value & LowMask( taken ) ) << offset );
            value    >>= taken;
            _bitCount += taken;
            left      -= taken;
        }
    }

    void BitWriter::rewind( const size_t bitCount ) noexcept
    {
        DIVIDE_ASSERT( bitCount <= _bitCount );

        _bitCount      = bitCount;
        _hasOverflowed = false;
        if ( bitCount % 8u != 0u )
        {
            _storage[bitCount / 8u] &= static_cast<Byte>( LowMask( bitCount % 8u ) );
        }
    }

    BitReader::BitReader( const std::span<const Byte> bytes ) noexcept
        : _bytes( bytes )
    {
    }

    U32 BitReader::read( const U8 bitCount ) noexcept
    {
        DIVIDE_ASSERT( bitCount <= MAX_VALUE_BITS );

        if ( _hasFailed || bitCount > bitsLeft() )
        {
            _hasFailed = true;
            return 0u;
        }

        U32 value   = 0u;
        size_t done = 0u;
        while ( done < bitCount )
        {
            const size_t offset = _bitCount % 8u;
            const size_t taken  = std::min<size_t>( 8u - offset, bitCount - done );
            const U32 bits      = std::to_integer<U32>( _bytes[_bitCount / 8u] ) >> offset & LowMask( taken );
            value     |= bits << done;
            _bitCount += taken;
            done      += taken;
        }
        return value;
    }

    bool BitReader::isComplete() const noexcept
    {
        if ( _hasFailed || bitsLeft() >= 8u )
        {
            return false;
        }
        const size_t offset = _bitCount % 8u;
        return offset == 0u || std::to_integer<U32>( _bytes[_bitCount / 8u] ) >> offset == 0u;
    }
} // namespace Divide::Networking
