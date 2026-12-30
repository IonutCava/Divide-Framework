// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NETWORKING_BIT_PACKET_H_
#define DVD_NETWORKING_BIT_PACKET_H_

namespace Divide::Networking
{
    /// Writes values of 0 to 32 bits one after another into storage that the caller owns. Never allocates. Once the storage is
    /// full it writes nothing more and reports it. Values normally go through the types in WireTypes.h, which know their size.
    class BitWriter final
    {
    public:
        explicit BitWriter( std::span<Byte> storage ) noexcept;

        /// The value must fit into that many bits
        void write( U32 value, U8 bitCount ) noexcept;

        /// Forgets everything written after this point, also an overflow
        void rewind( size_t bitCount ) noexcept;

        /// The finished datagram. The bits left in its last byte are zero, as BitReader::isComplete expects.
        [[nodiscard]] std::span<const Byte> bytes() const noexcept { return _storage.first( ( _bitCount + 7u ) / 8u ); }

        [[nodiscard]] size_t bitCount() const noexcept { return _bitCount; }
        [[nodiscard]] size_t bitsLeft() const noexcept { return _storage.size() * 8u - _bitCount; }
        [[nodiscard]] bool hasOverflowed() const noexcept { return _hasOverflowed; }

        /// Counts values their wire type had to change by more than rounding: out of range or not finite
        void onClamped() noexcept { ++_clampedValues; }
        [[nodiscard]] U32 clampedValues() const noexcept { return _clampedValues; }

    private:
        std::span<Byte> _storage;
        size_t _bitCount    = 0u;
        U32 _clampedValues  = 0u;
        bool _hasOverflowed = false;
    };

    /// Reads what BitWriter wrote, from bytes nobody has checked. A read past the end, or a value no writer makes, fails the whole
    /// packet: every later read gives 0 and does not move. Decode everything first, check isComplete, and only then use the values.
    class BitReader final
    {
    public:
        explicit BitReader( std::span<const Byte> bytes ) noexcept;

        [[nodiscard]] U32 read( U8 bitCount ) noexcept;

        void fail() noexcept { _hasFailed = true; }
        [[nodiscard]] bool hasFailed() const noexcept { return _hasFailed; }

        /// True if nothing failed and only the zero bits that fill up the last byte are left
        [[nodiscard]] bool isComplete() const noexcept;

        [[nodiscard]] size_t bitsLeft() const noexcept { return _bytes.size() * 8u - _bitCount; }

    private:
        std::span<const Byte> _bytes;
        size_t _bitCount = 0u;
        bool _hasFailed  = false;
    };
} // namespace Divide::Networking

#endif // DVD_NETWORKING_BIT_PACKET_H_
