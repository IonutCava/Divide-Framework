// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Math/Headers/TransformInterface.h"

namespace Divide
{

TEMPLATE_TEST_CASE( "Vectors are tightly packed", "[math_vectors_test]", I8, U8, I16, U16, I32, U32, I64, U64, F32, D64 )
{
    STATIC_CHECK( sizeof(vec2<TestType>) == sizeof(TestType) * 2u );
    STATIC_CHECK( sizeof(vec3<TestType>) == sizeof(TestType) * 3u );
    STATIC_CHECK( sizeof(vec4<TestType>) == sizeof(TestType) * 4u );
}

TEST_CASE( "SIMD-backed vectors keep SIMD alignment inside packed declarations", "[math_vectors_test]" )
{
    STATIC_CHECK( alignof(float4) == alignof(SimdVector<F32>) );
    STATIC_CHECK( alignof(quatf) >= alignof(SimdVector<F32>) );
    STATIC_CHECK( alignof(mat4<F32>) >= alignof(SimdVector<F32>) );
    STATIC_CHECK( sizeof(float4) == sizeof(F32) * 4 );
    STATIC_CHECK( sizeof(float4) == sizeof(SimdVector<F32>) );
    STATIC_CHECK( sizeof(quatf) == sizeof(float4) );
    STATIC_CHECK( alignof(vec4<U8>) == 1u );
    STATIC_CHECK( sizeof(vec4<U8>) == sizeof(U8) * 4 );
    STATIC_CHECK( sizeof(vec4<D64>) == sizeof(D64) * 4 );

    // Quaternion products return through SIMD temporaries; misaligned storage faulted on Clang x86.
    const quatf rotation(WORLD_Y_AXIS, Angle::to_RADIANS(Angle::DEGREES_F{ 90.f }));
    const quatf composed = rotation * rotation;
    const float4 product = float4(1.f, 2.f, 3.f, 4.f) * float4(2.f);

    CHECK( reinterpret_cast<uintptr_t>(&composed) % alignof(SimdVector<F32>) == 0u );
    CHECK( reinterpret_cast<uintptr_t>(&product) % alignof(SimdVector<F32>) == 0u );
    CHECK( product == float4(2.f, 4.f, 6.f, 8.f) );
}

TEST_CASE( "Vec Constructor Conversions", "[math_vectors_test]" )
{
    const float2 input1(1.0f, 2.0f);
    const int2 input2(1, 2);

    CHECK_EQUAL(input2, int2(input1));

    CHECK_EQUAL(float2(int3(uint4(5.0f))), float2(uint3(int4(5u))));
}

TEST_CASE( "Vec Length Tests", "[math_vectors_test]" )
{
    float2 input1;
    float3 input2;
    float4 input3;
    float4 input4{0.f, 0.f, 0.f, 1.f};

    CHECK_ZERO(input1.length());
    CHECK_ZERO(input2.length());
    CHECK_ZERO(input3.length());
    CHECK_TRUE(COMPARE(input4.length(), 1.f));
    input3.w = 0.0f;
    CHECK_ZERO(input3.length());


    input1.set(2.0f, 3.0f);
    CHECK_NOT_ZERO(input1.length());

    input2.set(4.0f, 3.0f, 2.0f);
    input3.set(4.0f, 3.0f, 2.0f, 0.0f);
    CHECK_TRUE(COMPARE(std::sqrt(input2.lengthSquared()), input3.length()));
}

TEST_CASE( "Vec-Scalar Multiply Tests", "[math_vectors_test]" )
{
    const int2 input1(-2);
    const float3 input2(5.0f, 0.0f, -5.0f);
    const uint4 input3(10);

    const int2 result1(-22);
    const float3 result2(2.5f, 0.0f, -2.5f);
    const uint4 result3(30);

    CHECK_EQUAL(input1 * 11, result1);
    CHECK_EQUAL(input2 * 0.5f, result2);
    CHECK_EQUAL(input3 * 3, result3);
}

TEST_CASE( "Vec-Vec Multiply Tests", "[math_vectors_test]" )
{
    const uint2 input1(2);
    const int3 input2(5, 0, -5);
    const float4 input3(10.0f);

    const uint2 input4(4);
    const int3 input5(2, 3, -1);
    const float4 input6(1.0f);

    const uint2 result1((2u * 4u), (2u * 4u));
    const int3 result2((5 * 2), (0 * 3), (-5 * -1));
    const float4 result3((10.0f * 1.0f), (10.0f * 1.0f), (10.0f * 1.0f), (10.0f * 1.0f));

    CHECK_EQUAL(input1 * input4, result1);
    CHECK_EQUAL(input2 * input5, result2);
    CHECK_EQUAL(input3 * input6, result3);
}

TEST_CASE( "Vec Dot Tests", "[math_vectors_test]" )
{
    const uint2 input1(2);
    const int3 input2(5, 0, -5);
    const float4 input3(10.0f);

    const uint2 input4(4);
    const int3 input5(2, 3, -1);
    const float4 input6(1.0f);

    CHECK_EQUAL(input1.dot(input4), (2u * 4u) + (2u * 4u));
    CHECK_EQUAL(input2.dot(input5), (5 * 2) +( 0 * 3) + (-5 * -1));
    CHECK_TRUE(COMPARE(input3.dot(input6), (10.0f * 1.0f) + (10.0f * 1.0f) + (10.0f * 1.0f) + (10.0f * 1.0f)));
}

TEST_CASE( "Quaternion compare treats a non-unit quat as equal to itself", "[math_vectors_test]" )
{
    // acos(rawDot) without normalizing makes q == q fail when |q| != 1; that made physics
    // write-back treat unchanged orientations as edits and teleport falling bodies back.
    const quatf identity{};
    CHECK( identity == identity );

    const quatf nearIdentity(0.f, 0.f, 0.f, 0.999878f);
    CHECK( nearIdentity == nearIdentity );
    CHECK( nearIdentity.compare(nearIdentity) );

    const quatf tilted = nearIdentity * quatf(WORLD_X_AXIS, Angle::to_RADIANS(Angle::DEGREES_F{ 5.f }));
    CHECK_FALSE( nearIdentity == tilted );
}

TEST_CASE( "Euler angles of a quaternion describe the same rotation", "[math_vectors_test]" )
{
    using Degrees = vec3<Angle::DEGREES_F>;

    const auto rotation = []( const Degrees& euler ) { return quatf( Angle::to_RADIANS( euler ) ); };

    // The same rotation has two quaternions of opposite sign
    const auto difference = []( const quatf& a, const quatf& b )
    {
        return std::min( ( a._elements - b._elements ).length(), ( a._elements + b._elements ).length() );
    };

    F32 largest = 0.f;
    for ( I32 pitch = -180; pitch <= 180; pitch += 15 )
    {
        for ( const F32 yaw : { -90.f, -89.999f, -89.97f, -89.f, -45.f, 0.f, 30.f, 88.f, 89.99f, 90.f, 135.f, 180.f } )
        {
            for ( I32 roll = -180; roll <= 180; roll += 15 )
            {
                const quatf original = rotation( Degrees( to_F32( pitch ), yaw, to_F32( roll ) ) );
                largest = std::max( largest, difference( original, quatf( original.getEuler() ) ) );
            }
        }
    }
    CHECK( largest < 2e-5f );

    // Angles from a scene file come back as they were written
    for ( const Degrees& written : { Degrees( -58, 90, 0 ), Degrees( -90, -90, 0 ), Degrees( 0, 0, 90 ), Degrees( 20, 40, -60 ) } )
    {
        const Degrees read = Angle::to_DEGREES( rotation( written ).getEuler() );
        CAPTURE( written.x, written.y, written.z, read.x, read.y, read.z );
        CHECK( ( read - written ).length() < 1e-2f );
    }
}

TEST_CASE( "An object at rest stays in place at every blend between two ticks", "[math_vectors_test]" )
{
    const float3 corner{ 20.f, 5.f, -20.f };
    F32 longest = 0.f, farthest = 0.f;
    for ( I32 yaw = -180; yaw <= 180; yaw += 5 )
    {
        const vec3<Angle::DEGREES_F> euler( 0.f, to_F32( yaw ), 20.f );
        TransformValues rest{ ._orientation = quatf( Angle::to_RADIANS( euler ) ) };
        rest._orientation.normalize();
        longest = std::max( longest, std::abs( rest._orientation.magnitude() - 1.f ) );

        const float3 expected = Rotate( corner, rest._orientation );
        for ( I32 step = 0; step <= 10; ++step )
        {
            const TransformValues blended = Lerp( rest, rest, to_F32( step ) * 0.1f );
            farthest = std::max( farthest, ( Rotate( corner, blended._orientation ) - expected ).length() );
        }
    }
    CHECK( longest < 1e-6f );
    CHECK( farthest < 1e-4f );
}

TEST_CASE( "sRGB colour channels convert to linear light and back", "[math_vectors_test]" )
{
    CHECK( Util::SRGBToLinear( 0.f ) == 0.f );
    CHECK( Util::SRGBToLinear( 1.f ) == Catch::Approx( 1.f ) );
    CHECK( Util::SRGBToLinear( 0.5f ) == Catch::Approx( 0.21404f ).epsilon( 1e-4 ) );
    CHECK( Util::LinearToSRGB( 0.18f ) == Catch::Approx( 0.46136f ).epsilon( 1e-4 ) );

    F32 previous = -1.f;
    for ( U32 byte = 0u; byte < 256u; ++byte )
    {
        CAPTURE( byte );
        const F32 linear = Util::SRGBToLinear( to_F32( byte ) / 255.f );
        CHECK( linear > previous );
        CHECK( std::lround( Util::LinearToSRGB( linear ) * 255.f ) == to_I32( byte ) );
        previous = linear;
    }
}

TEST_CASE( "Whole colours convert between sRGB and linear light like their channels", "[math_vectors_test]" )
{
    const FColour4 colour{ 0.02f, 0.5f, 0.9f, 0.3f };

    const FColour4 linear = Util::SRGBToLinear( colour );
    CHECK( linear.r == Catch::Approx( Util::SRGBToLinear( colour.r ) ) );
    CHECK( linear.g == Catch::Approx( Util::SRGBToLinear( colour.g ) ) );
    CHECK( linear.b == Catch::Approx( Util::SRGBToLinear( colour.b ) ) );
    CHECK( linear.a == colour.a );
    CHECK( Util::SRGBToLinear( colour.rgb ).compare( linear.rgb, 1e-6f ) );

    const FColour4 encoded = Util::LinearToSRGB( colour );
    CHECK( encoded.r == Catch::Approx( Util::LinearToSRGB( colour.r ) ) );
    CHECK( encoded.g == Catch::Approx( Util::LinearToSRGB( colour.g ) ) );
    CHECK( encoded.b == Catch::Approx( Util::LinearToSRGB( colour.b ) ) );
    CHECK( encoded.a == colour.a );
    CHECK( Util::LinearToSRGB( colour.rgb ).compare( encoded.rgb, 1e-6f ) );
}

} //namespace Divide
