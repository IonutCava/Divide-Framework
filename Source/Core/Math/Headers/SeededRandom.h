// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_SEEDED_RANDOM_H_
#define DVD_SEEDED_RANDOM_H_

/// Unlike Random<T>, these repeat for a seed on every compiler and platform. Content depends on the exact values.
namespace Divide
{
    constexpr U64 RANDOM_SEQUENCE_STEP = 0x9E3779B97F4A7C15ull;

    /// The SplitMix64 finaliser: every input bit flips about half of the output bits
    [[nodiscard]] constexpr U64 MixBits( U64 value ) noexcept
    {
        value ^= value >> 30u;
        value *= 0xBF58476D1CE4E5B9ull;
        value ^= value >> 27u;
        value *= 0x94D049BB133111EBull;
        value ^= value >> 31u;
        return value;
    }

    /// Draw number index of RandomStream( seed ), without the stream. For more keys, use the result as the next seed.
    [[nodiscard]] constexpr U64 RandomBits( const U64 seed, const U64 index ) noexcept
    {
        return MixBits( seed + ( index + 1u ) * RANDOM_SEQUENCE_STEP );
    }

    /// In [0, 1)
    [[nodiscard]] constexpr F32 RandomUnit( const U64 bits ) noexcept
    {
        return to_F32( bits >> 40u ) * 0x1.0p-24f;
    }

    /// From min to max. Both products are exact, so a fused multiply-add gives the same result.
    /// Subnormal ends or results may differ between CPUs.
    [[nodiscard]] constexpr F32 RandomRange( const U64 bits, const F32 min, const F32 max ) noexcept
    {
        const U64 weight = bits >> 40u;
        const D64 sum    = to_D64( min ) * to_D64( ( 1ull << 24u ) - weight ) + to_D64( max ) * to_D64( weight );
        return to_F32( sum * 0x1.0p-24 );
    }

    /// In [0, count), or 0 if count is 0
    [[nodiscard]] constexpr U32 RandomBelow( const U64 bits, const U32 count ) noexcept
    {
        return to_U32( ( ( bits >> 32u ) * count ) >> 32u );
    }

    class RandomStream
    {
    public:
        explicit constexpr RandomStream( const U64 seed ) noexcept : _state( seed ) {}

        [[nodiscard]] constexpr U64 next() noexcept
        {
            _state += RANDOM_SEQUENCE_STEP;
            return MixBits( _state );
        }

        [[nodiscard]] constexpr F32 unit() noexcept { return RandomUnit( next() ); }
        [[nodiscard]] constexpr U32 below( const U32 count ) noexcept { return RandomBelow( next(), count ); }
        [[nodiscard]] constexpr F32 range( const F32 min, const F32 max ) noexcept
        {
            return RandomRange( next(), min, max );
        }

    private:
        U64 _state;
    };
} // namespace Divide

#endif // DVD_SEEDED_RANDOM_H_
