// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/WireDelta.h"

namespace Divide::Networking
{
    namespace
    {
        [[nodiscard]] constexpr U32 Mask( const U8 bits ) noexcept
        {
            return bits >= 32u ? U32_MAX : ( 1u << bits ) - 1u;
        }

        /// Differences 1, -1, 2, -2 and so on become 0, 1, 2, 3. A difference of 0 has its own bit.
        [[nodiscard]] constexpr U32 ToOrder( const U32 difference, const U8 fieldBits ) noexcept
        {
            const bool isNegative = ( difference >> ( fieldBits - 1u ) ) != 0u;
            const U32 magnitude   = isNegative ? ( 0u - difference ) & Mask( fieldBits ) : difference;
            return ( magnitude - 1u ) * 2u + ( isNegative ? 1u : 0u );
        }

        [[nodiscard]] constexpr U32 FromOrder( const U32 order ) noexcept
        {
            const U32 magnitude = order / 2u + 1u;
            return ( order & 1u ) != 0u ? 0u - magnitude : magnitude;
        }

        [[nodiscard]] constexpr bool IsUseful( const U8 deltaBits, const U8 fieldBits ) noexcept
        {
            return deltaBits != 0u && deltaBits < fieldBits;
        }
    }

    void WriteDelta( BitWriter& packet, const U32 code, const U32 baseline, const U8 fieldBits, const DeltaSize size ) noexcept
    {
        const U32 difference = ( code - baseline ) & Mask( fieldBits );
        packet.write( difference != 0u ? 1u : 0u, 1u );
        if ( difference == 0u )
        {
            return;
        }

        const U32 order = ToOrder( difference, fieldBits );
        for ( const U8 deltaBits : { size._small, size._medium } )
        {
            if ( !IsUseful( deltaBits, fieldBits ) )
            {
                continue;
            }
            const bool fits = order <= Mask( deltaBits );
            packet.write( fits ? 0u : 1u, 1u );
            if ( fits )
            {
                packet.write( order, deltaBits );
                return;
            }
        }
        packet.write( code, fieldBits );
    }

    U32 ReadDelta( BitReader& packet, const U32 baseline, const U8 fieldBits, const DeltaSize size ) noexcept
    {
        if ( packet.read( 1u ) == 0u )
        {
            return baseline;
        }

        for ( const U8 deltaBits : { size._small, size._medium } )
        {
            if ( IsUseful( deltaBits, fieldBits ) && packet.read( 1u ) == 0u )
            {
                return ( baseline + FromOrder( packet.read( deltaBits ) ) ) & Mask( fieldBits );
            }
        }
        return packet.read( fieldBits );
    }
} // namespace Divide::Networking
