// Copyright (c) 2026 DIVIDE-Studio

#ifndef DVD_NETWORKING_WIRE_TYPES_INL_
#define DVD_NETWORKING_WIRE_TYPES_INL_

namespace Divide::Networking::Wire
{
    namespace Detail
    {
        /// Nearest whole number, limited to the range. Everything here uses D64: it holds any F32 times any step count exactly
        /// enough that a decoded value never lands near the border between two codes.
        [[nodiscard]] inline Encoded ToCode( const D64 steps, const U32 maxCode ) noexcept
        {
            const D64 rounded = std::floor( steps + 0.5 );
            if ( rounded < 0.0 )
            {
                return { 0u, true };
            }
            if ( rounded > static_cast<D64>( maxCode ) )
            {
                return { maxCode, true };
            }
            return { static_cast<U32>( rounded ), false };
        }

        [[nodiscard]] inline D64 SignOf( const D64 value ) noexcept
        {
            return value < 0.0 ? -1.0 : 1.0;
        }

        /// Turns -0 into 0, so equal directions also have equal bits. Works on the bits because optimised
        /// MSVC builds drop an added 0.
        [[nodiscard]] inline F32 WithoutNegativeZero( const D64 value ) noexcept
        {
            const F32 result = static_cast<F32>( value );
            return std::bit_cast<U32>( result ) == 0x80000000u ? 0.f : result;
        }
    } // namespace Detail

    template<I32 Min, I32 Max, U32 StepsPerUnit>
        requires( Min < Max && ExactSteps<Min, Max, StepsPerUnit> )
    Encoded Fixed<Min, Max, StepsPerUnit>::Encode( const F32 value ) noexcept
    {
        if ( !std::isfinite( value ) )
        {
            constexpr D64 fallback = std::clamp( 0.0, static_cast<D64>( Min ), static_cast<D64>( Max ) );
            return { Detail::ToCode( ( fallback - Min ) * StepsPerUnit, MAX_CODE )._code, true };
        }
        return Detail::ToCode( ( static_cast<D64>( value ) - Min ) * StepsPerUnit, MAX_CODE );
    }

    template<I32 Min, I32 Max, U32 StepsPerUnit>
        requires( Min < Max && ExactSteps<Min, Max, StepsPerUnit> )
    bool Fixed<Min, Max, StepsPerUnit>::Decode( const U32 code, F32& valueOut ) noexcept
    {
        if ( code > MAX_CODE )
        {
            return false;
        }
        valueOut = static_cast<F32>( Min + static_cast<D64>( code ) / StepsPerUnit );
        return true;
    }

    template<U8 Bits, U32 Limit>
        requires( Bits >= 1u && Bits <= 20u && Limit > 0u )
    Encoded Unit<Bits, Limit>::Encode( const F32 value ) noexcept
    {
        if ( !std::isfinite( value ) )
        {
            return { 0u, true };
        }
        return Detail::ToCode( static_cast<D64>( value ) * MAX_CODE / Limit, MAX_CODE );
    }

    template<U8 Bits, U32 Limit>
        requires( Bits >= 1u && Bits <= 20u && Limit > 0u )
    bool Unit<Bits, Limit>::Decode( const U32 code, F32& valueOut ) noexcept
    {
        if ( code > MAX_CODE )
        {
            return false;
        }
        valueOut = static_cast<F32>( static_cast<D64>( code ) * Limit / MAX_CODE );
        return true;
    }

    template<U8 Bits, U32 Limit>
        requires( Bits >= 2u && Bits <= 20u && Limit > 0u )
    Encoded Signed<Bits, Limit>::Encode( const F32 value ) noexcept
    {
        if ( !std::isfinite( value ) )
        {
            return { static_cast<U32>( STEPS ), true };
        }
        return Detail::ToCode( static_cast<D64>( value ) * STEPS / Limit + STEPS, static_cast<U32>( 2 * STEPS ) );
    }

    template<U8 Bits, U32 Limit>
        requires( Bits >= 2u && Bits <= 20u && Limit > 0u )
    bool Signed<Bits, Limit>::Decode( const U32 code, F32& valueOut ) noexcept
    {
        if ( code > static_cast<U32>( 2 * STEPS ) )
        {
            return false;
        }
        valueOut = static_cast<F32>( ( static_cast<D64>( code ) - STEPS ) * Limit / STEPS );
        return true;
    }

    template<U8 Bits>
        requires( Bits >= 2u && Bits <= 18u )
    Encoded Angle<Bits>::Encode( const F32 degrees ) noexcept
    {
        if ( !std::isfinite( degrees ) )
        {
            return { 0u, true };
        }
        // remainder is exact, so an angle that has turned many times loses nothing more here
        const D64 turned = std::remainder( static_cast<D64>( degrees ), 360.0 ) * ( 1u << Bits ) / 360.0;
        const I32 step   = static_cast<I32>( std::floor( turned + 0.5 ) );
        return { static_cast<U32>( step ) & ( ( 1u << Bits ) - 1u ), false };
    }

    template<U8 Bits>
        requires( Bits >= 2u && Bits <= 18u )
    bool Angle<Bits>::Decode( const U32 code, F32& degreesOut ) noexcept
    {
        constexpr U32 TURN = 1u << Bits;
        if ( code >= TURN )
        {
            return false;
        }
        const I32 step = static_cast<I32>( code ) - ( code >= TURN / 2u ? static_cast<I32>( TURN ) : 0 );
        degreesOut     = static_cast<F32>( step * 360.0 / TURN );
        return true;
    }

    // An octahedron around the Y axis, unfolded into a square. The upper half is the diamond in its middle.
    template<U8 BitsPerAxis>
        requires( BitsPerAxis >= 2u && BitsPerAxis <= 16u )
    Encoded Direction<BitsPerAxis>::Encode( const float3& direction ) noexcept
    {
        const D64 x   = direction.x;
        const D64 y   = direction.y;
        const D64 z   = direction.z;
        const D64 sum = std::abs( x ) + std::abs( y ) + std::abs( z );
        if ( !std::isfinite( sum ) || sum <= 0.0 )
        {
            return { static_cast<U32>( STEPS ) << BitsPerAxis | static_cast<U32>( STEPS ), true };
        }

        D64 u = x / sum;
        D64 v = z / sum;
        if ( y < 0.0 )
        {
            const D64 folded = ( 1.0 - std::abs( v ) ) * Detail::SignOf( u );
            v = ( 1.0 - std::abs( u ) ) * Detail::SignOf( v );
            u = folded;
        }

        I32 uStep = static_cast<I32>( std::floor( u * STEPS + 0.5 ) );
        I32 vStep = static_cast<I32>( std::floor( v * STEPS + 0.5 ) );
        // Two halves of each edge of the square are the same line on the sphere. Always use the positive one.
        if ( std::abs( uStep ) == STEPS )
        {
            vStep = std::abs( vStep );
        }
        if ( std::abs( vStep ) == STEPS )
        {
            uStep = std::abs( uStep );
        }
        return { static_cast<U32>( vStep + STEPS ) << BitsPerAxis | static_cast<U32>( uStep + STEPS ), false };
    }

    template<U8 BitsPerAxis>
        requires( BitsPerAxis >= 2u && BitsPerAxis <= 16u )
    bool Direction<BitsPerAxis>::Decode( const U32 code, float3& directionOut ) noexcept
    {
        constexpr U32 MAX_AXIS_CODE = static_cast<U32>( 2 * STEPS );

        const U32 uCode = code & ( ( 1u << BitsPerAxis ) - 1u );
        const U32 vCode = code >> BitsPerAxis;
        if ( uCode > MAX_AXIS_CODE || vCode > MAX_AXIS_CODE )
        {
            return false;
        }

        const D64 u = ( static_cast<D64>( uCode ) - STEPS ) / STEPS;
        const D64 v = ( static_cast<D64>( vCode ) - STEPS ) / STEPS;
        const D64 y = 1.0 - std::abs( u ) - std::abs( v );
        D64 x = u;
        D64 z = v;
        if ( y < 0.0 )
        {
            x = ( 1.0 - std::abs( v ) ) * Detail::SignOf( u );
            z = ( 1.0 - std::abs( u ) ) * Detail::SignOf( v );
        }
        const D64 length = std::sqrt( x * x + y * y + z * z );
        directionOut = float3
        {
            Detail::WithoutNegativeZero( x / length ),
            Detail::WithoutNegativeZero( y / length ),
            Detail::WithoutNegativeZero( z / length )
        };
        return true;
    }

    inline Encoded Exact::Encode( const F32 value ) noexcept
    {
        return std::isfinite( value ) ? Encoded{ std::bit_cast<U32>( value ), false } : Encoded{ 0u, true };
    }

    inline bool Exact::Decode( const U32 code, F32& valueOut ) noexcept
    {
        const F32 value = std::bit_cast<F32>( code );
        if ( !std::isfinite( value ) )
        {
            return false;
        }
        valueOut = value;
        return true;
    }
} // namespace Divide::Networking::Wire

#endif // DVD_NETWORKING_WIRE_TYPES_INL_
