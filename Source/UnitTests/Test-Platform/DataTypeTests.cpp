// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

namespace Divide
{

TEST_CASE( "Enum underlying conversions preserve values and constexpr array extents", "[data_type_tests]" )
{
    enum class SignedValue : I8
    {
        NEGATIVE = -7
    };
    enum class UnsignedValue : U64
    {
        LARGE = U64_MAX
    };

    STATIC_CHECK( std::is_same_v<decltype(to_base(SignedValue::NEGATIVE)), I8> );
    STATIC_CHECK( std::is_same_v<decltype(to_base(UnsignedValue::LARGE)), U64> );
    STATIC_CHECK( to_base(SignedValue::NEGATIVE) == -7 );
    STATIC_CHECK( to_base(UnsignedValue::LARGE) == U64_MAX );
    STATIC_CHECK( noexcept(to_base(SignedValue::NEGATIVE)) );

    constexpr QueryResults queries{};
    constexpr AttributeFlags flags{};
    constexpr AttributeOffsets offsets{};
    STATIC_CHECK( queries.size() == to_base(QueryType::COUNT) );
    STATIC_CHECK( flags.size() == to_base(AttribLocation::COUNT) );
    STATIC_CHECK( offsets.size() == flags.size() );
}

TEST_CASE( "Fundamental types and resource handles have expected sizes", "[data_type_tests]" )
{
    STATIC_CHECK( sizeof(F32) == 4u );
    STATIC_CHECK( sizeof(D64) == 8u );
    STATIC_CHECK( sizeof(Handle<void>) == sizeof(U32) );
}

TEMPLATE_TEST_CASE( "Vectors and matrices are passed by value only if they fit in a register", "[data_type_tests]",
                    I8, U8, I16, U16, I32, U32, I64, U64, F32, D64 )
{
    constexpr auto fits = []( const size_t componentCount ) { return sizeof(TestType) * componentCount <= 8u; };

    STATIC_CHECK( pass_by_value<TestType>() );
    STATIC_CHECK( pass_by_value<vec2<TestType>>() == fits( 2u ) );
    STATIC_CHECK( pass_by_value<vec4<TestType>>() == fits( 4u ) );
    STATIC_CHECK( pass_by_value<mat2<TestType>>() == fits( 4u ) );
    // Three components never fill a register, whatever their size
    STATIC_CHECK_FALSE( pass_by_value<vec3<TestType>>() );
    STATIC_CHECK_FALSE( pass_by_value<mat3<TestType>>() );
    STATIC_CHECK_FALSE( pass_by_value<mat4<TestType>>() );

    STATIC_CHECK( can_be_returned_by_value<vec2<TestType>>() );
    STATIC_CHECK( can_be_returned_by_value<vec3<TestType>>() );
    STATIC_CHECK( can_be_returned_by_value<vec4<TestType>>() );
    STATIC_CHECK( can_be_returned_by_value<mat2<TestType>>() );
    STATIC_CHECK( can_be_returned_by_value<mat3<TestType>>() );
    STATIC_CHECK( can_be_returned_by_value<mat4<TestType>>() );
}

TEST_CASE( "Owning types are returned by value only if they can be copied", "[data_type_tests]" )
{
    STATIC_CHECK( can_be_returned_by_value<eastl::vector<vec4<I8>>>() );
    STATIC_CHECK( can_be_returned_by_value<std::shared_ptr<int2>>() );
    STATIC_CHECK_FALSE( can_be_returned_by_value<std::unique_ptr<float3>>() );

    STATIC_CHECK_FALSE( pass_by_value<eastl::vector<vec4<I8>>>() );
    STATIC_CHECK_FALSE( pass_by_value<std::shared_ptr<vec3<I8>>>() );
    // A unique pointer fits in a register but cannot be copied
    STATIC_CHECK( fits_in_registers<std::unique_ptr<mat3<I16>>>() );
    STATIC_CHECK_FALSE( pass_by_value<std::unique_ptr<vec4<D64>>>() );
}

} //namespace Divide
