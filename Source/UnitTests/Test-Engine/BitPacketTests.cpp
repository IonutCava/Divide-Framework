// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Networking/Headers/WireDelta.h"

namespace Divide
{
    using namespace Networking;

    namespace
    {
        enum class Fruit : U8
        {
            APPLE = 0u,
            PEAR,
            PLUM,
            COUNT
        };

        enum FixedSwitch : U8
        {
            FIXED_OFF = 0u,
            FIXED_ON
        };

        enum UnfixedSwitch
        {
            UNFIXED_OFF = 0,
            UNFIXED_ON
        };

        using Metres  = Wire::Fixed<-1024, 1024, 4096>;
        using Percent = Wire::Ranged<0, 100>;

        struct Basket
        {
            float3 _direction{ 0.f, 1.f, 0.f };
            F32 _place = 0.f;
            U32 _count = 0u;
            Fruit _fruit = Fruit::APPLE;
            bool _isFull = false;
        };

        template<typename Visitor, ConstOrNot<Basket> Message>
        constexpr void Fields( Visitor& visit, Message& message )
        {
            visit( As<Wire::Direction<8>>( message._direction ),
                   As<Metres>( message._place ),
                   As<Percent>( message._count ),
                   As<Wire::OneOf<Fruit>>( message._fruit ),
                   As<Wire::Flag>( message._isFull ) );
        }

        /// Uses everything a list can do besides plain fields
        struct Shelf
        {
            std::array<Basket, 3> _baskets{};
            Basket _spare{};
            F32 _height = 0.f;
            U8 _count      = 0u;
            U8 _label      = 0u;
            bool _hasSpare = false;
        };

        template<typename Visitor, ConstOrNot<Shelf> Message>
        constexpr void Fields( Visitor& visit, Message& message )
        {
            visit( As<Wire::Ranged<0, 3>>( message._count ), As<Wire::Flag>( message._hasSpare ) );
            visit.repeat( [&message]() { return message._count; }, 3u, [&]( const size_t i ) { visit( message._baskets[i] ); } );
            visit.either( [&message]() { return message._hasSpare; },
                          [&]() { visit( message._spare ); },
                          [&]() { visit( As<Wire::Unit<4>>( message._height ) ); } );
            visit.optional( [&message]() { return message._label != 0u; }, [&]() { visit( As<Wire::Raw<8>>( message._label ) ); } );
        }

        constexpr size_t BASKET_BITS = 16u + 23u + 7u + 2u + 1u;
        static_assert( MaxBits<Basket>() == BASKET_BITS );
        static_assert( MaxBits<Shelf>() == 2u + 1u + 4u * BASKET_BITS + 1u + 8u );
        static_assert( FIELD_BITS<Basket> == std::array<U8, 5>{ 16u, 23u, 7u, 2u, 1u } );

        template<typename Value>
        concept CanWrite = requires( BitWriter& packet, const Value& value ) { packet << value; };
        static_assert( CanWrite<Basket> );
        static_assert( CanWrite<WireField<Percent, const U32>> );
        static_assert( !CanWrite<F32> && !CanWrite<U32> && !CanWrite<bool> && !CanWrite<Fruit> && !CanWrite<float3> );

        /// Every code must decode, encode to itself and decode to the same bits again. That is what makes rounding twice equal
        /// rounding once. Types with many codes are sampled, with both ends included.
        template<typename Type, typename Value>
        void CheckCodes( const U32 maxCode )
        {
            constexpr U32 MAX_SAMPLES = 1u << 16u;
            const U32 stride          = std::max( maxCode / MAX_SAMPLES, 1u ) | 1u;

            size_t wrong = 0u;
            const auto check = [&wrong]( const U32 code )
            {
                Value value{};
                if ( !Type::Decode( code, value ) )
                {
                    ++wrong;
                    return;
                }
                const Wire::Encoded again = Type::Encode( value );
                wrong += again._code == code && !again._wasClamped ? 0u : 1u;
            };
            for ( U64 code = 0u; code <= maxCode; code += stride )
            {
                check( static_cast<U32>( code ) );
            }
            check( maxCode );
            CHECK( wrong == 0u );

            if ( maxCode != U32_MAX && maxCode >> ( Type::BITS - 1u ) != 0u && std::bit_width( maxCode + 1u ) == Type::BITS )
            {
                Value value{};
                CHECK_FALSE( Type::Decode( maxCode + 1u, value ) );
            }
        }

        template<typename Type>
        [[nodiscard]] F32 Round( const F32 value )
        {
            F32 result = 0.f;
            REQUIRE( Type::Decode( Type::Encode( value )._code, result ) );
            return result;
        }

        [[nodiscard]] bool HasSameBits( const float3& a, const float3& b )
        {
            return std::bit_cast<U32>( a.x ) == std::bit_cast<U32>( b.x ) &&
                   std::bit_cast<U32>( a.y ) == std::bit_cast<U32>( b.y ) &&
                   std::bit_cast<U32>( a.z ) == std::bit_cast<U32>( b.z );
        }

        constexpr F32 NOT_A_NUMBER = std::numeric_limits<F32>::quiet_NaN();
        constexpr F32 ENDLESS      = std::numeric_limits<F32>::infinity();
    } // namespace

    TEST_CASE( "Bits of every width survive at every offset", "[bit-packet]" )
    {
        std::array<Byte, 16> storage{};
        for ( U8 offset = 0u; offset < 8u; ++offset )
        {
            for ( U8 bits = 0u; bits <= 32u; ++bits )
            {
                const U32 ones = bits == 32u ? U32_MAX : ( 1u << bits ) - 1u;
                for ( const U32 value : { 0u, ones, 0xA5C3F00Fu & ones } )
                {
                    storage.fill( Byte{ 0xFFu } );
                    BitWriter writer( storage );
                    writer.write( 0u, offset );
                    writer.write( value, bits );
                    writer.write( 1u, 1u );
                    REQUIRE( writer.bitCount() == offset + bits + 1u );

                    BitReader reader( writer.bytes() );
                    REQUIRE( reader.read( offset ) == 0u );
                    REQUIRE( reader.read( bits ) == value );
                    REQUIRE( reader.read( 1u ) == 1u );
                    REQUIRE( reader.isComplete() );
                }
            }
        }
    }

    TEST_CASE( "A full packet refuses more and can go back", "[bit-packet]" )
    {
        std::array<Byte, 2> storage{};
        BitWriter writer( storage );
        writer.write( 0x3FFu, 10u );
        const size_t mark = writer.bitCount();
        writer.write( 0x7Fu, 7u );
        CHECK( writer.hasOverflowed() );
        CHECK( writer.bitCount() == mark );
        writer.write( 0u, 1u );
        CHECK( writer.bitCount() == mark );

        writer.rewind( 3u );
        CHECK_FALSE( writer.hasOverflowed() );
        writer.write( 0u, 5u );
        REQUIRE( writer.bytes().size() == 1u );
        CHECK( writer.bytes()[0] == Byte{ 0x07u } );
    }

    TEST_CASE( "A packet must be read exactly to its end", "[bit-packet]" )
    {
        std::array<Byte, 4> storage{};
        BitWriter writer( storage );
        writer.write( 0x15u, 5u );
        const auto read = []( const std::span<const Byte> bytes, const U8 bits )
        {
            BitReader reader( bytes );
            DIVIDE_UNUSED( reader.read( bits ) );
            return reader.isComplete();
        };

        CHECK( read( writer.bytes(), 5u ) );
        CHECK_FALSE( read( writer.bytes(), 4u ) );
        // One whole byte too many, even an empty one
        CHECK_FALSE( read( std::span<const Byte>( storage ).first( 2u ), 5u ) );
        storage[0] |= Byte{ 0x80u };
        CHECK_FALSE( read( writer.bytes(), 5u ) );

        BitReader reader( writer.bytes() );
        CHECK( reader.read( 9u ) == 0u );
        CHECK( reader.hasFailed() );
        CHECK( reader.read( 1u ) == 0u );
        CHECK_FALSE( reader.isComplete() );
        CHECK( BitReader( {} ).isComplete() );
    }

    static_assert( Wire::ExactSteps<-1024, 1024, 16384u> );
    static_assert( !Wire::ExactSteps<-1024, 1025, 16384u> );
    static_assert( !Wire::ExactSteps<-2048, 0, 16384u> );
    static_assert( !Wire::ExactSteps<0, 1, 3u> );

    static_assert( Wire::WireType<Wire::Raw<8>, U8> );
    static_assert( !Wire::WireType<Wire::Raw<9>, U8> );
    static_assert( !Wire::WireType<Wire::Raw<32>, I32> );
    static_assert( Wire::WireType<Wire::Ranged<-128, 127>, I8> );
    static_assert( !Wire::WireType<Wire::Ranged<-129, 0>, I8> );
    static_assert( !Wire::WireType<Wire::Ranged<-1, 1>, U32> );
    static_assert( !Wire::WireType<Wire::Ranged<0, 2>, bool> );
    static_assert( !Wire::WireType<Wire::Raw<9>, Fruit> );
    static_assert( Wire::WireType<Wire::Raw<2>, FixedSwitch> );
    static_assert( !Wire::WireType<Wire::Raw<2>, UnfixedSwitch> );
    static_assert( !Wire::WireType<Wire::Raw<8>, F32> );

    static_assert( OffsetCode( 5u, 3, 100u ) == 8u );
    static_assert( OffsetCode( 1u, std::numeric_limits<I64>::max(), 100u ) == 100u );
    static_assert( OffsetCode( U32_MAX, std::numeric_limits<I64>::min(), U32_MAX ) == 0u );

    TEST_CASE( "Decoded wire values encode to themselves", "[bit-packet]" )
    {
        CheckCodes<Wire::Ranged<0, 100>, U8>( 100u );
        CheckCodes<Wire::Ranged<-64, 191>, I16>( 255u );
        CheckCodes<Wire::Raw<32>, U32>( U32_MAX );
        CheckCodes<Wire::OneOf<Fruit>, Fruit>( 2u );
        CheckCodes<Wire::Flag, bool>( 1u );
        CheckCodes<Metres, F32>( Metres::MAX_CODE );
        CheckCodes<Wire::Fixed<-128, 128, 256>, F32>( U16_MAX );
        CheckCodes<Wire::Fixed<0, 5, 128>, F32>( 639u );
        // As many steps on each side of 0 as an F32 can tell apart
        CheckCodes<Wire::Fixed<-1024, 1024, 16384>, F32>( ( 1u << 25u ) - 1u );
        CheckCodes<Wire::Unit<4>, F32>( 15u );
        CheckCodes<Wire::Unit<20, 1000>, F32>( ( 1u << 20u ) - 1u );
        CheckCodes<Wire::Signed<7>, F32>( 126u );
        CheckCodes<Wire::Signed<15, 90>, F32>( 32766u );
        CheckCodes<Wire::Signed<20, 1000>, F32>( ( 1u << 20u ) - 2u );
        CheckCodes<Wire::Angle<7>, F32>( 127u );
        CheckCodes<Wire::Angle<18>, F32>( ( 1u << 18u ) - 1u );
    }

    TEST_CASE( "Wire values are exact where a game relies on it", "[bit-packet]" )
    {
        CHECK( Round<Metres>( 0.f ) == 0.f );
        CHECK( Round<Metres>( -1024.f ) == -1024.f );
        CHECK( Round<Metres>( 1023.99f ) == Catch::Approx( 1023.99f ).margin( 1.f / 8192.f ) );
        CHECK( Round<Wire::Signed<7>>( -1.f ) == -1.f );
        CHECK( Round<Wire::Signed<7>>( 0.f ) == 0.f );
        CHECK( Round<Wire::Signed<7>>( 1.f ) == 1.f );
        CHECK( Round<Wire::Unit<4, 20>>( 20.f ) == 20.f );
        CHECK( Round<Wire::Angle<16>>( 90.f ) == 90.f );
        CHECK( Round<Wire::Angle<16>>( 180.f ) == -180.f );
        CHECK( Round<Wire::Angle<16>>( 270.f ) == -90.f );
        CHECK( Round<Wire::Angle<16>>( -720.f ) == 0.f );
        CHECK( Round<Wire::Angle<16>>( 360.f * 1000.f + 45.f ) == 45.f );
        CHECK( Round<Wire::Exact>( 0.1f ) == 0.1f );
    }

    TEST_CASE( "Values out of range are limited and counted", "[bit-packet]" )
    {
        CHECK( Metres::Encode( 5000.f )._code == Metres::MAX_CODE );
        CHECK( Metres::Encode( -5000.f )._code == 0u );
        CHECK( Wire::Raw<32>::Encode( std::numeric_limits<U64>::max() )._code == U32_MAX );
        CHECK( Wire::Raw<32>::Encode( std::numeric_limits<U64>::max() )._wasClamped );
        CHECK( Wire::Raw<32>::Encode( std::numeric_limits<I64>::min() )._code == 0u );
        for ( const F32 value : { NOT_A_NUMBER, ENDLESS, -ENDLESS } )
        {
            CHECK( Metres::Encode( value )._wasClamped );
            CHECK( Round<Metres>( value ) == 0.f );
            CHECK( Round<Wire::Signed<7>>( value ) == 0.f );
            CHECK( Round<Wire::Unit<7>>( value ) == 0.f );
            CHECK( Round<Wire::Angle<16>>( value ) == 0.f );
            CHECK( Round<Wire::Exact>( value ) == 0.f );
        }

        Basket basket{ ._direction = float3{ 0.f }, ._place = NOT_A_NUMBER, ._count = 101u, ._fruit = Fruit::COUNT };
        std::array<Byte, 8> storage{};
        BitWriter writer( storage );
        writer << basket;
        CHECK( writer.clampedValues() == 4u );
        CHECK( writer.bitCount() == BASKET_BITS );

        BitReader reader( writer.bytes() );
        reader >> basket;
        CHECK( reader.isComplete() );
        CHECK( HasSameBits( basket._direction, float3{ 0.f, 1.f, 0.f } ) );
        CHECK( basket._place == 0.f );
        CHECK( basket._count == 100u );
        CHECK( basket._fruit == Fruit::PLUM );
    }

    TEST_CASE( "The reader refuses codes that no writer makes", "[bit-packet]" )
    {
        std::array<Byte, 8> storage{};
        const auto readCode = [&storage]<typename Type, typename Value>( const U32 code, Value& valueOut )
        {
            BitWriter writer( storage );
            writer.write( code, Type::BITS );
            BitReader reader( writer.bytes() );
            reader >> As<Type>( valueOut );
            return !reader.hasFailed();
        };

        U32 count    = 55u;
        Fruit fruit  = Fruit::PEAR;
        F32 number   = 5.f;
        CHECK( readCode.operator()<Percent>( 100u, count ) );
        CHECK( count == 100u );
        CHECK_FALSE( readCode.operator()<Percent>( 101u, count ) );
        CHECK( count == 0u );
        CHECK_FALSE( readCode.operator()<Wire::OneOf<Fruit>>( 3u, fruit ) );
        CHECK( fruit == Fruit::APPLE );
        CHECK_FALSE( readCode.operator()<Wire::Signed<7>>( 127u, number ) );
        CHECK_FALSE( readCode.operator()<Wire::Exact>( std::bit_cast<U32>( NOT_A_NUMBER ), number ) );
        CHECK_FALSE( readCode.operator()<Wire::Exact>( std::bit_cast<U32>( ENDLESS ), number ) );
        CHECK( number == 0.f );
    }

    TEST_CASE( "Packed directions keep their axes and round only once", "[bit-packet]" )
    {
        const auto round = []( const float3& direction )
        {
            float3 result{};
            REQUIRE( Wire::Direction<8>::Decode( Wire::Direction<8>::Encode( direction )._code, result ) );
            return result;
        };
        for ( const float3& axis : { float3{ 1.f, 0.f, 0.f }, float3{ 0.f, 1.f, 0.f }, float3{ 0.f, 0.f, 1.f } } )
        {
            CHECK( HasSameBits( round( axis ), axis ) );
            CHECK( round( axis * -1.f ).x == -axis.x );
            CHECK( round( axis * -1.f ).y == -axis.y );
            CHECK( round( axis * -1.f ).z == -axis.z );
        }

        // Every code, also the ones on the edges that name a direction twice
        size_t wrong  = 0u;
        F32 worstSine = 0.f;
        for ( U32 code = 0u; code <= U16_MAX; ++code )
        {
            float3 direction{};
            if ( !Wire::Direction<8>::Decode( code, direction ) )
            {
                continue;
            }
            const float3 once = round( direction );
            wrong += HasSameBits( once, round( once ) ) && HasSameBits( once, direction ) ? 0u : 1u;

            const float3 other = Normalized( direction + float3{ 0.003f, -0.002f, 0.004f } );
            worstSine          = std::max( worstSine, Cross( other, round( other ) ).length() );
        }
        CHECK( wrong == 0u );
        CHECK( worstSine < std::sin( 0.0175f ) );
    }

    TEST_CASE( "A field list packs, reads and rounds the same values", "[bit-packet]" )
    {
        Shelf shelf{ ._count = 2u, ._hasSpare = true };
        shelf._baskets[0] = { ._direction = Normalized( float3{ 1.f, 2.f, -3.f } ), ._place = 12.3456f, ._count = 7u, ._fruit = Fruit::PLUM, ._isFull = true };
        shelf._baskets[1]._place = -1000.77f;
        shelf._spare._count      = 100u;

        std::array<Byte, 32> storage{};
        BitWriter writer( storage );
        writer << shelf;
        CHECK( writer.bitCount() == 3u + 3u * BASKET_BITS + 1u );
        CHECK( writer.clampedValues() == 0u );

        Shelf read{};
        BitReader reader( writer.bytes() );
        reader >> read;
        REQUIRE( reader.isComplete() );

        RoundToWire( shelf );
        CHECK( read._count == 2u );
        for ( size_t i = 0u; i < 2u; ++i )
        {
            CHECK( HasSameBits( read._baskets[i]._direction, shelf._baskets[i]._direction ) );
            CHECK( read._baskets[i]._place == shelf._baskets[i]._place );
            CHECK( read._baskets[i]._count == shelf._baskets[i]._count );
            CHECK( read._baskets[i]._fruit == shelf._baskets[i]._fruit );
            CHECK( read._baskets[i]._isFull == shelf._baskets[i]._isFull );
        }
        CHECK( read._spare._count == 100u );
        CHECK( read._label == 0u );

        writer.rewind( 0u );
        writer << Shelf{ ._label = 200u };
        CHECK( writer.bitCount() == 3u + 4u + 1u + 8u );
        reader = BitReader( writer.bytes() );
        reader >> read;
        REQUIRE( reader.isComplete() );
        CHECK( read._label == 200u );

        const Shelf once = shelf;
        RoundToWire( shelf );
        CHECK( HasSameBits( once._baskets[0]._direction, shelf._baskets[0]._direction ) );
        CHECK( once._baskets[0]._place == shelf._baskets[0]._place );
    }

    TEST_CASE( "Cut and random packets never give a value out of range", "[bit-packet]" )
    {
        std::mt19937 random( 20261222u );
        std::array<Byte, 32> storage{};
        size_t accepted = 0u;
        for ( U32 round = 0u; round < 20'000u; ++round )
        {
            for ( Byte& byte : storage )
            {
                byte = static_cast<Byte>( random() & 0xFFu );
            }
            Shelf shelf{};
            BitReader reader( std::span<const Byte>( storage ).first( random() % ( storage.size() + 1u ) ) );
            reader >> shelf;
            accepted += reader.isComplete() ? 1u : 0u;

            REQUIRE( shelf._count <= 3u );
            for ( const Basket& basket : shelf._baskets )
            {
                REQUIRE( basket._count <= 100u );
                REQUIRE( basket._fruit < Fruit::COUNT );
                REQUIRE( std::abs( basket._place ) <= 1024.f );
                REQUIRE( basket._direction.length() == Catch::Approx( 1.f ).margin( 1e-5f ) );
            }
        }
        // Random bytes nearly always break a rule
        CHECK( accepted < 1000u );
    }

    namespace
    {
        struct Pair
        {
            U32 _first  = 0u;
            U32 _second = 0u;
        };

        template<typename Coder, ConstOrNot<Pair> Codes>
        void Code( Coder& coder, Codes& codes, const Pair& baseline )
        {
            if ( coder.flag( codes._first != 0u ) )
            {
                coder.whole( codes._first, 9u );
            }
            coder.delta( codes._second, baseline._second, 12u, { ._small = 3u } );
        }
    }

    TEST_CASE( "One layout serves the writer and the reader", "[bit-packet]" )
    {
        std::array<Byte, 8> storage{};
        for ( const Pair pair : { Pair{ 0u, 70u }, Pair{ 300u, 74u }, Pair{ 511u, 4000u } } )
        {
            constexpr Pair BASELINE{ ._second = 70u };
            BitWriter writer( storage );
            CodeWriter codeWriter( writer );
            Code( codeWriter, pair, BASELINE );

            Pair read{};
            BitReader reader( writer.bytes() );
            CodeReader codeReader( reader );
            Code( codeReader, read, BASELINE );
            CHECK( reader.isComplete() );
            CHECK( read._first == pair._first );
            CHECK( read._second == pair._second );
        }
    }

    TEST_CASE( "Differences restore every code and cost little when little changed", "[bit-packet]" )
    {
        std::array<Byte, 16> storage{};
        const auto cost = [&storage]( const U32 code, const U32 baseline, const U8 bits, const DeltaSize size )
        {
            BitWriter writer( storage );
            WriteDelta( writer, code, baseline, bits, size );
            BitReader reader( writer.bytes() );
            REQUIRE( ReadDelta( reader, baseline, bits, size ) == code );
            REQUIRE( reader.isComplete() );
            return writer.bitCount();
        };

        constexpr DeltaSize SIZES[] = { {}, { ._small = 2u }, { ._small = 2u, ._medium = 4u }, { ._small = 6u, ._medium = 9u } };
        for ( const DeltaSize size : SIZES )
        {
            for ( U32 baseline = 0u; baseline < 64u; ++baseline )
            {
                for ( U32 code = 0u; code < 64u; ++code )
                {
                    DIVIDE_UNUSED( cost( code, baseline, 6u, size ) );
                }
            }
            CHECK( cost( 0u, 1u, 1u, size ) == 2u );
            DIVIDE_UNUSED( cost( 0x80000000u, 0u, 32u, size ) );
            DIVIDE_UNUSED( cost( 0u, U32_MAX, 32u, size ) );
        }

        CHECK( cost( 40u, 40u, 23u, SIZES[2] ) == 1u );
        CHECK( cost( 42u, 40u, 23u, SIZES[2] ) == 1u + 1u + 2u );
        CHECK( cost( 38u, 40u, 23u, SIZES[2] ) == 1u + 1u + 2u );
        CHECK( cost( 48u, 40u, 23u, SIZES[2] ) == 1u + 2u + 4u );
        CHECK( cost( 49u, 40u, 23u, SIZES[2] ) == 1u + 2u + 23u );
        // An angle takes the short way round
        CHECK( cost( 1u, 127u, 7u, SIZES[1] ) == 1u + 1u + 2u );

        U32 clamped = 0u;
        const Basket basket{ ._place = 3.5f, ._count = 9u, ._fruit = Fruit::PEAR };
        WireCodes<Basket> codes = ToCodes( basket, clamped );
        CHECK( clamped == 0u );
        Basket copy{};
        REQUIRE( FromCodes( codes, copy ) );
        CHECK( copy._place == 3.5f );
        CHECK( copy._fruit == Fruit::PEAR );
        codes[3] = 3u;
        CHECK_FALSE( FromCodes( codes, copy ) );
        CHECK( copy._fruit == Fruit::APPLE );
    }
} // namespace Divide
