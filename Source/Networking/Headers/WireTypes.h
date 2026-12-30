// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_NETWORKING_WIRE_TYPES_H_
#define DVD_NETWORKING_WIRE_TYPES_H_

#include "BitPacket.h"

#include "Core/Math/Headers/MathVectors.h"

#include <algorithm>
#include <limits>

/// Packs plain structs into BitWriter and BitReader. A struct lists its members once, each with the wire type that owns its range,
/// step and size, so the two sides cannot disagree:
///
///     template<typename Visitor, Networking::ConstOrNot<Damage> Message>
///     constexpr void Fields( Visitor& visit, Message& message )
///     {
///         visit( As<Ranged<0, 100>>( message._amount ), As<Direction<8>>( message._direction ) );
///     }
///     packet << damage;
///     packet >> damage;
///
/// A plain number has no `<<`. The same list gives the largest size at compile time (MaxBits) and rounds a value to what the other
/// side will read (RoundToWire).
namespace Divide::Networking
{
    namespace Wire
    {
        /// A value on its way to the packet
        struct Encoded
        {
            U32 _code         = 0u;
            bool _wasClamped  = false;
        };

        /// Turns a value into BITS bits and back. Encoding a decoded value gives the same code again. Decode refuses codes that Encode
        /// never makes and leaves the value alone.
        template<typename Type, typename Value>
        concept WireType = requires( const Value& value, std::remove_const_t<Value>& valueOut, const U32 code )
        {
            { Type::BITS } -> std::convertible_to<U8>;
            { Type::Encode( value ) } -> std::same_as<Encoded>;
            { Type::Decode( code, valueOut ) } -> std::same_as<bool>;
        };

        template<typename Value>
        struct StorageOf
        {
            using Type = Value;
        };
        template<typename Value>
            requires std::is_enum_v<Value>
        struct StorageOf<Value>
        {
            using Type = std::underlying_type_t<Value>;
        };

        /// An enum without a fixed underlying type cannot hold every value of that type
        template<typename Value>
        concept HasFixedType = !std::is_enum_v<Value> || requires { Value{ std::underlying_type_t<Value>{} }; };

        template<typename Value, I64 Min, I64 Max, typename Limits = std::numeric_limits<typename StorageOf<Value>::Type>>
        concept HoldsRange = HasFixedType<Value> && Limits::is_integer && static_cast<I64>( Limits::min() ) <= Min &&
                             ( Max < 0 || static_cast<U64>( Limits::max() ) >= static_cast<U64>( Max ) );

        /// Whole numbers, enums and booleans from Min to Max, both included
        template<I64 Min, I64 Max>
            requires( Min <= Max && Max - Min <= I64{ U32_MAX } )
        struct Ranged
        {
            static constexpr U32 MAX_CODE = static_cast<U32>( Max - Min );
            static constexpr U8 BITS      = static_cast<U8>( std::bit_width( MAX_CODE ) );

            template<HoldsRange<Min, Max> Value>
            [[nodiscard]] static constexpr Encoded Encode( const Value value ) noexcept
            {
                const I64 whole       = static_cast<I64>( value );
                const bool isAboveI64 = std::is_unsigned_v<typename StorageOf<Value>::Type> && whole < 0;
                const I64 limited     = isAboveI64 ? Max : std::clamp( whole, Min, Max );
                return { static_cast<U32>( limited - Min ), isAboveI64 || limited != whole };
            }

            template<HoldsRange<Min, Max> Value>
            [[nodiscard]] static constexpr bool Decode( const U32 code, Value& valueOut ) noexcept
            {
                if ( code > MAX_CODE )
                {
                    return false;
                }
                valueOut = static_cast<Value>( Min + I64{ code } );
                return true;
            }
        };

        /// Any value of that many bits
        template<U8 Bits>
        using Raw = Ranged<0, ( I64{ 1 } << Bits ) - 1>;

        using Flag = Ranged<0, 1>;

        /// Any enumerator before COUNT
        template<typename Enum>
        using OneOf = Ranged<0, static_cast<I64>( Enum::COUNT ) - 1>;

        /// Whether every multiple of 1 / StepsPerUnit from Min to Max is a value an F32 can hold
        template<I32 Min, I32 Max, U32 StepsPerUnit>
        concept ExactSteps = std::has_single_bit( StepsPerUnit ) &&
                             std::max( -I64{ Min }, I64{ Max } ) * StepsPerUnit <= I64{ 1 } << std::numeric_limits<F32>::digits;

        /// From Min up to but not including Max, with a fixed step. Every decoded value is exact.
        template<I32 Min, I32 Max, U32 StepsPerUnit>
            requires( Min < Max && ExactSteps<Min, Max, StepsPerUnit> )
        struct Fixed
        {
            static constexpr U32 MAX_CODE = static_cast<U32>( ( I64{ Max } - Min ) * StepsPerUnit - 1 );
            static constexpr U8 BITS      = static_cast<U8>( std::bit_width( MAX_CODE ) );

            [[nodiscard]] static Encoded Encode( F32 value ) noexcept;
            [[nodiscard]] static bool Decode( U32 code, F32& valueOut ) noexcept;
        };

        /// From 0 to Limit, both exact
        template<U8 Bits, U32 Limit = 1u>
            requires( Bits >= 1u && Bits <= 20u && Limit > 0u )
        struct Unit
        {
            static constexpr U32 MAX_CODE = ( 1u << Bits ) - 1u;
            static constexpr U8 BITS      = Bits;

            [[nodiscard]] static Encoded Encode( F32 value ) noexcept;
            [[nodiscard]] static bool Decode( U32 code, F32& valueOut ) noexcept;
        };

        /// From -Limit to Limit, with both ends and 0 exact
        template<U8 Bits, U32 Limit = 1u>
            requires( Bits >= 2u && Bits <= 20u && Limit > 0u )
        struct Signed
        {
            static constexpr I32 STEPS = ( 1 << ( Bits - 1u ) ) - 1;
            static constexpr U8 BITS   = Bits;

            [[nodiscard]] static Encoded Encode( F32 value ) noexcept;
            [[nodiscard]] static bool Decode( U32 code, F32& valueOut ) noexcept;
        };

        /// Degrees around a full turn. Any finite angle is valid and comes back from -180 up to but not including 180.
        template<U8 Bits>
            requires( Bits >= 2u && Bits <= 18u )
        struct Angle
        {
            static constexpr U8 BITS = Bits;

            [[nodiscard]] static Encoded Encode( F32 degrees ) noexcept;
            [[nodiscard]] static bool Decode( U32 code, F32& degreesOut ) noexcept;
        };

        /// A unit vector, spread evenly over the sphere with BitsPerAxis twice. The axes are exact. A zero vector counts as clamped
        /// and becomes +Y. Some directions have a second code. Encode never makes it, but Decode accepts it.
        template<U8 BitsPerAxis>
            requires( BitsPerAxis >= 2u && BitsPerAxis <= 16u )
        struct Direction
        {
            static constexpr I32 STEPS = ( 1 << ( BitsPerAxis - 1u ) ) - 1;
            static constexpr U8 BITS   = static_cast<U8>( 2u * BitsPerAxis );

            [[nodiscard]] static Encoded Encode( const float3& direction ) noexcept;
            [[nodiscard]] static bool Decode( U32 code, float3& directionOut ) noexcept;
        };

        /// All 32 bits of a finite number, for rare messages such as tuning values
        struct Exact
        {
            static constexpr U8 BITS = 32u;

            [[nodiscard]] static Encoded Encode( F32 value ) noexcept;
            [[nodiscard]] static bool Decode( U32 code, F32& valueOut ) noexcept;
        };
    } // namespace Wire

    template<typename Type, typename Message>
    concept ConstOrNot = std::same_as<std::remove_const_t<Type>, Message>;

    /// A member together with its wire type. Made by As.
    template<typename Type, typename Value>
    struct WireField
    {
        Value& _value;
    };

    template<typename Type, typename Value>
        requires Wire::WireType<Type, Value>
    [[nodiscard]] constexpr WireField<Type, Value> As( Value& value ) noexcept
    {
        return { value };
    }

    namespace Detail
    {
        template<typename>
        inline constexpr bool IS_WIRE_FIELD = false;
        template<typename Type, typename Value>
        inline constexpr bool IS_WIRE_FIELD<WireField<Type, Value>> = true;
    } // namespace Detail

    /// Walks the Fields list of a message. What happens to each field is up to the operation. Conditions are callables, because
    /// counting the largest size happens without a value.
    template<typename Operation>
    class FieldVisitor final
    {
    public:
        constexpr explicit FieldVisitor( Operation operation ) noexcept
            : _operation( operation )
        {
        }

        /// Fields made by As, or structs with their own Fields list
        template<typename... Parts>
        constexpr void operator()( Parts&&... parts ) noexcept
        {
            ( part( parts ), ... );
        }

        /// The condition may only use fields that were visited before. when, either, optional and repeat make the number of fields
        /// depend on values, so WireDelta cannot send such a message as a difference.
        template<typename Condition, typename Body>
        constexpr void when( const Condition& condition, const Body& body ) noexcept
        {
            if constexpr ( Operation::IS_COUNTING )
            {
                body();
            }
            else if ( condition() )
            {
                body();
            }
        }

        template<typename Condition, typename Body, typename OtherBody>
        constexpr void either( const Condition& condition, const Body& body, const OtherBody& otherBody ) noexcept
        {
            if constexpr ( Operation::IS_COUNTING )
            {
                const size_t before = _operation._bits;
                body();
                const size_t first = _operation._bits;
                _operation._bits   = before;
                otherBody();
                _operation._bits = std::max( _operation._bits, first );
            }
            else if ( condition() )
            {
                body();
            }
            else
            {
                otherBody();
            }
        }

        /// Sends one bit that says whether the body follows. A reader without the body leaves its members alone, so read into a
        /// fresh message.
        template<typename Condition, typename Body>
        constexpr void optional( const Condition& condition, const Body& body ) noexcept
        {
            bool isPresent = false;
            if constexpr ( !Operation::IS_COUNTING )
            {
                isPresent = condition();
            }
            _operation.template field<Wire::Flag>( isPresent );
            when( [&isPresent]() { return isPresent; }, body );
        }

        /// Runs the body with 0 to count() - 1. The count must already be limited to maxCount, as a Ranged field is.
        template<typename Count, typename Body>
        constexpr void repeat( const Count& count, const size_t maxCount, const Body& body ) noexcept
        {
            size_t repeats = maxCount;
            if constexpr ( !Operation::IS_COUNTING )
            {
                repeats = std::min<size_t>( count(), maxCount );
            }
            for ( size_t i = 0u; i < repeats; ++i )
            {
                body( i );
            }
        }

        [[nodiscard]] constexpr const Operation& operation() const noexcept { return _operation; }

    private:
        template<typename Type, typename Value>
        constexpr void part( const WireField<Type, Value>& field ) noexcept
        {
            _operation.template field<Type>( field._value );
        }

        template<typename Message>
            requires( !Detail::IS_WIRE_FIELD<std::remove_const_t<Message>> )
        constexpr void part( Message& message ) noexcept
        {
            static_assert( std::is_class_v<Message>, "Name the wire type of a plain value with As" );
            Fields( *this, message );
        }

        Operation _operation;
    };

    namespace Detail
    {
        struct CountOperation
        {
            static constexpr bool IS_COUNTING = true;

            size_t _bits   = 0u;
            size_t _fields = 0u;

            template<typename Type, typename Value>
            constexpr void field( const Value& ) noexcept
            {
                _bits += Type::BITS;
                ++_fields;
            }
        };

        struct WriteOperation
        {
            static constexpr bool IS_COUNTING = false;

            BitWriter& _packet;

            template<typename Type, typename Value>
            void field( const Value& value ) noexcept
            {
                const Wire::Encoded encoded = Type::Encode( value );
                if ( encoded._wasClamped )
                {
                    _packet.onClamped();
                }
                _packet.write( encoded._code, Type::BITS );
            }
        };

        struct ReadOperation
        {
            static constexpr bool IS_COUNTING = false;

            BitReader& _packet;

            template<typename Type, typename Value>
            void field( Value& valueOut ) noexcept
            {
                // Code 0 is valid for every type, so a failed packet still leaves values in range
                if ( !Type::Decode( _packet.read( Type::BITS ), valueOut ) )
                {
                    _packet.fail();
                    [[maybe_unused]] const bool isValid = Type::Decode( 0u, valueOut );
                }
            }
        };

        struct RoundOperation
        {
            static constexpr bool IS_COUNTING = false;

            template<typename Type, typename Value>
            void field( Value& valueInOut ) noexcept
            {
                [[maybe_unused]] const bool isValid = Type::Decode( Type::Encode( valueInOut )._code, valueInOut );
            }
        };

        /// Only its address is used, to walk a Fields list while compiling
        template<typename Message>
        struct Specimen
        {
            inline static Message s_value{};
        };

        template<typename Message>
        [[nodiscard]] consteval CountOperation CountFields() noexcept
        {
            FieldVisitor<CountOperation> visitor{ CountOperation{} };
            Fields( visitor, Specimen<Message>::s_value );
            return visitor.operation();
        }
    } // namespace Detail

    template<typename Message>
    concept Packable = std::is_class_v<Message> && requires( FieldVisitor<Detail::RoundOperation>& visitor, Message& message )
    {
        Fields( visitor, message );
    };

    /// The largest size of a message in bits
    template<Packable Message>
    [[nodiscard]] consteval size_t MaxBits() noexcept
    {
        return Detail::CountFields<Message>()._bits;
    }

    template<Packable Message>
    BitWriter& operator<<( BitWriter& packet, const Message& message ) noexcept
    {
        FieldVisitor<Detail::WriteOperation> visitor{ Detail::WriteOperation{ packet } };
        Fields( visitor, message );
        return packet;
    }

    template<Packable Message>
    BitReader& operator>>( BitReader& packet, Message& messageOut ) noexcept
    {
        FieldVisitor<Detail::ReadOperation> visitor{ Detail::ReadOperation{ packet } };
        Fields( visitor, messageOut );
        return packet;
    }

    template<typename Type, typename Value>
    BitWriter& operator<<( BitWriter& packet, const WireField<Type, Value>& field ) noexcept
    {
        Detail::WriteOperation{ packet }.template field<Type>( field._value );
        return packet;
    }

    template<typename Type, typename Value>
    BitReader& operator>>( BitReader& packet, const WireField<Type, Value>& field ) noexcept
    {
        Detail::ReadOperation{ packet }.template field<Type>( field._value );
        return packet;
    }

    /// Changes every listed member to the value the other side reads. Doing it twice changes nothing more.
    template<Packable Message>
    void RoundToWire( Message& messageInOut ) noexcept
    {
        FieldVisitor<Detail::RoundOperation> visitor{ Detail::RoundOperation{} };
        Fields( visitor, messageInOut );
    }
} // namespace Divide::Networking

#include "WireTypes.inl"

#endif // DVD_NETWORKING_WIRE_TYPES_H_
