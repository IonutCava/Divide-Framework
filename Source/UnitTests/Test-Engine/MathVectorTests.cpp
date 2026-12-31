// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/BoundingVolumes/Headers/OBB.h"
#include "Core/Math/Headers/Ray.h"
#include "Core/Math/Headers/TransformInterface.h"

namespace Divide
{

TEST_CASE( "Vec Size Tests", "[math_vectors_test]" )
{   
    const vec2<I8>  a1;
    const vec2<U8>  a2;
    const vec2<I16> a3;
    const vec2<U16> a4;
    const int2 a5;
    const uint2 a6;
    const vec2<I64> a7;
    const vec2<U64> a8;
    const float2 a9;
    const vec2<D64> a10;

    CHECK_EQUAL(sizeof(a5), (32 * 2) / 8);

    CHECK_EQUAL(sizeof(a1),  sizeof(I8)  * 2);
    CHECK_EQUAL(sizeof(a2),  sizeof(U8)  * 2);
    CHECK_EQUAL(sizeof(a3),  sizeof(I16) * 2);
    CHECK_EQUAL(sizeof(a4),  sizeof(U16) * 2);
    CHECK_EQUAL(sizeof(a5),  sizeof(I32) * 2);
    CHECK_EQUAL(sizeof(a6),  sizeof(U32) * 2);
    CHECK_EQUAL(sizeof(a7),  sizeof(I64) * 2);
    CHECK_EQUAL(sizeof(a8),  sizeof(U64) * 2);
    CHECK_EQUAL(sizeof(a9),  sizeof(F32) * 2);
    CHECK_EQUAL(sizeof(a10), sizeof(D64) * 2);
    CHECK_EQUAL(sizeof(a10), sizeof(a9)  * 2);

    const vec3<I8>  b1;
    const vec3<U8>  b2;
    const vec3<I16> b3;
    const vec3<U16> b4;
    const int3 b5;
    const uint3 b6;
    const vec3<I64> b7;
    const vec3<U64> b8;
    const float3 b9;
    const vec3<D64> b10;

    CHECK_EQUAL(sizeof(b5), (32 * 3) / 8);

    CHECK_EQUAL(sizeof(b1),  sizeof(I8)  * 3);
    CHECK_EQUAL(sizeof(b2),  sizeof(U8)  * 3);
    CHECK_EQUAL(sizeof(b3),  sizeof(I16) * 3);
    CHECK_EQUAL(sizeof(b4),  sizeof(U16) * 3);
    CHECK_EQUAL(sizeof(b5),  sizeof(I32) * 3);
    CHECK_EQUAL(sizeof(b6),  sizeof(U32) * 3);
    CHECK_EQUAL(sizeof(b7),  sizeof(I64) * 3);
    CHECK_EQUAL(sizeof(b8),  sizeof(U64) * 3);
    CHECK_EQUAL(sizeof(b9),  sizeof(F32) * 3);
    CHECK_EQUAL(sizeof(b10), sizeof(D64) * 3);
    CHECK_EQUAL(sizeof(b10), sizeof(b9)  * 2);

    const vec4<I8>  c1;
    const vec4<U8>  c2;
    const vec4<I16> c3;
    const vec4<U16> c4;
    const int4 c5;
    const uint4 c6;
    const vec4<I64> c7;
    const vec4<U64> c8;
    const float4 c9;
    const vec4<D64> c10;

    CHECK_EQUAL(sizeof(c5), (32 * 4) / 8);

    CHECK_EQUAL(sizeof(c1),  sizeof(I8)  * 4);
    CHECK_EQUAL(sizeof(c2),  sizeof(U8)  * 4);
    CHECK_EQUAL(sizeof(c3),  sizeof(I16) * 4);
    CHECK_EQUAL(sizeof(c4),  sizeof(U16) * 4);
    CHECK_EQUAL(sizeof(c5),  sizeof(I32) * 4);
    CHECK_EQUAL(sizeof(c6),  sizeof(U32) * 4);
    CHECK_EQUAL(sizeof(c7),  sizeof(I64) * 4);
    CHECK_EQUAL(sizeof(c8),  sizeof(U64) * 4);
    CHECK_EQUAL(sizeof(c9),  sizeof(F32) * 4);
    CHECK_EQUAL(sizeof(c10), sizeof(D64) * 4);
    CHECK_EQUAL(sizeof(c10), sizeof(c9)  * 2);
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

TEST_CASE( "Normalizing a vector without a length leaves it unchanged", "[math_vectors_test]" )
{
    float4 zero( 0.f, 0.f, 0.f, 0.f );
    zero.normalize();
    CHECK( zero.x == 0.f );
    CHECK( zero.y == 0.f );
    CHECK( zero.z == 0.f );
    CHECK( zero.w == 0.f );

    quatf empty( 0.f, 0.f, 0.f, 0.f );
    empty.normalize();
    CHECK_FALSE( std::isnan( empty._elements.x ) );
    CHECK_FALSE( std::isnan( empty._elements.y ) );
    CHECK_FALSE( std::isnan( empty._elements.z ) );
    CHECK_FALSE( std::isnan( empty._elements.w ) );

    float4 tiny( 6e-8f, 0.f, -8e-8f, 0.f );
    tiny.normalize();
    CHECK( tiny.x == Catch::Approx( 0.6f ) );
    CHECK( tiny.y == 0.f );
    CHECK( tiny.z == Catch::Approx( -0.8f ) );
    CHECK( tiny.w == 0.f );
}

TEST_CASE( "A box flattened by a zero scale keeps finite corners", "[math_vectors_test]" )
{
    const float3 boxMin{ -1.f, -2.f, -3.f };
    const float3 boxMax{ 3.f, 2.f, 1.f };
    const quatf rotation( Angle::to_RADIANS( vec3<Angle::DEGREES_F>( 20.f, 40.f, -60.f ) ) );

    for ( U8 flatAxis = 0u; flatAxis < 3u; ++flatAxis )
    {
        CAPTURE( to_U32( flatAxis ) );

        float3 scale{ 2.f, 3.f, 4.f };
        scale[flatAxis] = 0.f;
        const mat4<F32> world( float3{ 5.f, 6.f, 7.f }, scale, rotation );

        OBB box{};
        box.fromBoundingBox( BoundingBox{ boxMin, boxMax }, world );

        for ( U8 i = 0u; i < 8u; ++i )
        {
            CAPTURE( to_U32( i ) );
            const float3 corner = box.cornerPoint( i );
            CHECK( std::isfinite( corner.x ) );
            CHECK( std::isfinite( corner.y ) );
            CHECK( std::isfinite( corner.z ) );
        }
        CHECK( box.cornerPoint( 0u ).compare( world * boxMin, 1e-4f ) );
        CHECK( box.cornerPoint( 7u ).compare( world * boxMax, 1e-4f ) );
    }
}

TEST_CASE( "A box flattened by a zero scale has no extent along that direction", "[math_vectors_test]" )
{
    constexpr F32 RAY_LENGTH = 100.f;

    const quatf rotation( Angle::to_RADIANS( vec3<Angle::DEGREES_F>( 20.f, 40.f, -60.f ) ) );
    const mat4<F32> turn( VECTOR3_ZERO, VECTOR3_UNIT, rotation );
    const std::array<float3, 3> axes
    {
        ( turn * float4( WORLD_X_AXIS, 0.f ) ).xyz,
        ( turn * float4( WORLD_Y_AXIS, 0.f ) ).xyz,
        ( turn * float4( WORLD_Z_AXIS, 0.f ) ).xyz
    };

    const U8 flatAxes = GENERATE( to_U8( 1 ), to_U8( 2 ), to_U8( 3 ), to_U8( 4 ), to_U8( 5 ), to_U8( 6 ), to_U8( 7 ) );
    CAPTURE( to_U32( flatAxes ) );

    float3 scale = VECTOR3_UNIT;
    for ( U8 i = 0u; i < 3u; ++i )
    {
        if ( ( flatAxes & ( 1u << i ) ) != 0u )
        {
            scale[i] = 0.f;
        }
    }

    OBB box{};
    const mat4<F32> world( float3{ 5.f, 6.f, 7.f }, scale, rotation );
    box.fromBoundingBox( BoundingBox{ float3{ -2.f }, float3{ 2.f } }, world );

    CHECK( box.containsPoint( box.position() ) );
    for ( U8 i = 0u; i < 3u; ++i )
    {
        CAPTURE( to_U32( i ) );
        if ( scale[i] != 0.f )
        {
            continue;
        }

        const float3 beside = box.position() + axes[i];
        CHECK_FALSE( box.containsPoint( beside ) );

        const float3& along = axes[( i + 1u ) % 3u];
        const Ray missing{ beside - along * 10.f, along };
        CHECK_FALSE( box.intersect( GetIntersectionRay( missing ), 0.f, RAY_LENGTH ).hit );
    }

    const bool isPlane = flatAxes == 1u || flatAxes == 2u || flatAxes == 4u;
    if ( isPlane )
    {
        const U8 flatAxis = to_U8( flatAxes / 2u );
        const float3& normal = axes[flatAxis];
        const float3 inside = box.position() + axes[( flatAxis + 1u ) % 3u];
        const Ray hitting{ inside + normal * 10.f, normal * -1.f };
        CHECK( box.intersect( GetIntersectionRay( hitting ), 0.f, RAY_LENGTH ).hit );
    }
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
