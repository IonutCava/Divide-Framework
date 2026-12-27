// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NETWORKING_WIRE_DELTA_H_
#define DVD_NETWORKING_WIRE_DELTA_H_

#include "WireTypes.h"

/// Sends a struct as its difference from one that both sides already have. Works on the codes of the wire types, never on floats:
/// integers give the same result on every machine, so a difference can never drift. The two sides may first advance the shared
/// baseline to the present with the same integer sums, and then only surprises cost bits.
namespace Divide::Networking
{
    template<Packable Message>
    inline constexpr size_t FIELD_COUNT = Detail::CountFields<Message>()._fields;

    /// One code per listed field, in the order of the list. The list must not depend on values: no when, either, optional
    /// or repeat.
    template<Packable Message>
    using WireCodes = std::array<U32, FIELD_COUNT<Message>>;

    /// How far a field usually moves. A small difference costs _small bits and a selector, a larger one _medium bits if that is not
    /// 0, and any other the whole field.
    struct DeltaSize
    {
        U8 _small  = 0u;
        U8 _medium = 0u;
    };

    /// One bit if nothing changed. Codes wrap around at their size, so angles take the short way.
    void WriteDelta( BitWriter& packet, U32 code, U32 baseline, U8 fieldBits, DeltaSize size ) noexcept;
    /// The result has at most fieldBits bits but may still be a code the wire type refuses. FromCodes checks that.
    [[nodiscard]] U32 ReadDelta( BitReader& packet, U32 baseline, U8 fieldBits, DeltaSize size ) noexcept;

    /// CodeWriter and CodeReader have the same calls, so one function template can describe the layout for both sides. The writer
    /// sends what it is given. The reader ignores that and puts what it read in its place.
    class CodeWriter final
    {
    public:
        explicit CodeWriter( BitWriter& packet ) noexcept : _packet( packet ) {}

        void whole( const U32& code, const U8 bits ) noexcept { _packet.write( code, bits ); }
        void delta( const U32& code, const U32 baseline, const U8 fieldBits, const DeltaSize size ) noexcept { WriteDelta( _packet, code, baseline, fieldBits, size ); }
        [[nodiscard]] bool flag( const bool value ) noexcept
        {
            _packet.write( value ? 1u : 0u, 1u );
            return value;
        }

    private:
        BitWriter& _packet;
    };

    class CodeReader final
    {
    public:
        explicit CodeReader( BitReader& packet ) noexcept : _packet( packet ) {}

        void whole( U32& codeOut, const U8 bits ) noexcept { codeOut = _packet.read( bits ); }
        void delta( U32& codeOut, const U32 baseline, const U8 fieldBits, const DeltaSize size ) noexcept { codeOut = ReadDelta( _packet, baseline, fieldBits, size ); }
        [[nodiscard]] bool flag( [[maybe_unused]] const bool value ) noexcept { return _packet.read( 1u ) != 0u; }

    private:
        BitReader& _packet;
    };

    /// Adds a signed number of steps to a code and stays within 0 to maxCode
    [[nodiscard]] constexpr U32 OffsetCode( const U32 code, const I64 steps, const U32 maxCode ) noexcept
    {
        return static_cast<U32>( I64{ code } + std::clamp( steps, -I64{ code }, I64{ maxCode } - I64{ code } ) );
    }

    namespace Detail
    {
        struct ToCodesOperation
        {
            static constexpr bool IS_COUNTING = false;

            std::span<U32> _codes;
            size_t _next       = 0u;
            U32 _clampedValues = 0u;

            template<typename Type, typename Value>
            void field( const Value& value ) noexcept
            {
                const Wire::Encoded encoded = Type::Encode( value );
                _codes[_next++]             = encoded._code;
                _clampedValues             += encoded._wasClamped ? 1u : 0u;
            }
        };

        struct FromCodesOperation
        {
            static constexpr bool IS_COUNTING = false;

            std::span<const U32> _codes;
            size_t _next  = 0u;
            bool _isValid = true;

            template<typename Type, typename Value>
            void field( Value& valueOut ) noexcept
            {
                if ( !Type::Decode( _codes[_next++], valueOut ) )
                {
                    _isValid = false;
                    [[maybe_unused]] const bool isValid = Type::Decode( 0u, valueOut );
                }
            }
        };

        template<size_t Count>
        struct FieldBitsOperation
        {
            static constexpr bool IS_COUNTING = true;

            std::array<U8, Count> _sizes{};
            size_t _next = 0u;
            size_t _bits = 0u;

            template<typename Type, typename Value>
            constexpr void field( const Value& ) noexcept
            {
                _sizes[_next++] = Type::BITS;
            }
        };

        template<typename Message>
        [[nodiscard]] consteval auto ListFieldBits() noexcept
        {
            FieldVisitor<FieldBitsOperation<FIELD_COUNT<Message>>> visitor{ FieldBitsOperation<FIELD_COUNT<Message>>{} };
            Fields( visitor, Specimen<Message>::s_value );
            return visitor.operation()._sizes;
        }
    } // namespace Detail

    /// The size of each listed field in bits
    template<Packable Message>
    inline constexpr std::array<U8, FIELD_COUNT<Message>> FIELD_BITS = Detail::ListFieldBits<Message>();

    /// Adds the values out of their range to the count
    template<Packable Message>
    [[nodiscard]] WireCodes<Message> ToCodes( const Message& message, U32& clampedValuesInOut ) noexcept
    {
        WireCodes<Message> codes{};
        FieldVisitor<Detail::ToCodesOperation> visitor{ Detail::ToCodesOperation{ codes } };
        Fields( visitor, message );
        clampedValuesInOut += visitor.operation()._clampedValues;
        return codes;
    }

    /// False if a code is not one its wire type makes
    template<Packable Message>
    [[nodiscard]] bool FromCodes( const WireCodes<Message>& codes, Message& messageOut ) noexcept
    {
        FieldVisitor<Detail::FromCodesOperation> visitor{ Detail::FromCodesOperation{ codes } };
        Fields( visitor, messageOut );
        return visitor.operation()._isValid;
    }
} // namespace Divide::Networking

#endif // DVD_NETWORKING_WIRE_DELTA_H_
