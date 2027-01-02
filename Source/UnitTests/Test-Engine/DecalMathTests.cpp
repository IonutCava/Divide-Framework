// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

// The GLSL built-ins decalMath.cmn uses, over the engine's vector types, so the shader code runs unchanged here.
// The fixture lives outside namespace Divide so its GLSL-named aliases never reach engine templates.
namespace DecalMathFixture
{
    using Divide::F32;
    using Divide::U32;
    using Divide::float2;
    using Divide::float3;
    using Divide::float4;
    using vec2 = float2;
    using vec3 = float3;
    using vec4 = float4;
    using uint = U32;

    inline F32 abs( const F32 x ) noexcept
    {
        return x < 0.f ? -x : x;
    }

    inline F32 min( const F32 a, const F32 b ) noexcept
    {
        return a < b ? a : b;
    }

    inline F32 max( const F32 a, const F32 b ) noexcept
    {
        return a > b ? a : b;
    }

    inline F32 clamp( const F32 x, const F32 low, const F32 high ) noexcept
    {
        return min( max( x, low ), high );
    }

    inline F32 mix( const F32 a, const F32 b, const F32 t ) noexcept
    {
        return a * ( 1.f - t ) + b * t;
    }

    inline vec3 mix( const vec3& a, const vec3& b, const F32 t ) noexcept
    {
        return a * ( 1.f - t ) + b * t;
    }

    inline F32 dot( const vec3& a, const vec3& b ) noexcept
    {
        return Divide::Dot( a, b );
    }

    inline vec3 cross( const vec3& a, const vec3& b ) noexcept
    {
        return Divide::Cross( a, b );
    }

    inline vec3 normalize( const vec3& v ) noexcept
    {
        return Divide::Normalized( v );
    }

#include "../../../Assets/Shaders/glsl/common/decalMath.cmn"
}

namespace DecalMathTests
{
using namespace Divide;
using namespace DecalMathFixture;

namespace
{

    constexpr F32 g_tolerance = 1e-4f;

    struct TestDecalBox
    {
        float3 _centre;
        float3 _axisX;
        float3 _axisY;
        float3 _axisZ;
        float3 _size;
    };

    struct DecalRows
    {
        float4 _row0;
        float4 _row1;
        float4 _row2;
    };

    // Deterministic, so a failing case reproduces exactly.
    struct TestRandom
    {
        U32 _state = 0x2545F491u;

        F32 next() noexcept
        {
            _state = _state * 1664525u + 1013904223u;
            return to_F32( _state >> 8u ) * ( 1.f / 16777216.f );
        }

        F32 range( const F32 low, const F32 high ) noexcept
        {
            return low + ( high - low ) * next();
        }

        float3 inBox( const F32 extent ) noexcept
        {
            return float3( range( -extent, extent ), range( -extent, extent ), range( -extent, extent ) );
        }
    };

    [[nodiscard]] DecalRows WorldToDecalRows( const TestDecalBox& box ) noexcept
    {
        const auto row = [&box]( const float3& axis, const F32 size )
        {
            const float3 scaled = axis / size;
            return float4( scaled.x, scaled.y, scaled.z, -Dot( scaled, box._centre ) );
        };
        return { row( box._axisX, box._size.x ), row( box._axisY, box._size.y ), row( box._axisZ, box._size.z ) };
    }

    [[nodiscard]] float3 BoxPoint( const TestDecalBox& box, const float3& local ) noexcept
    {
        return box._centre + box._axisX * ( local.x * box._size.x ) + box._axisY * ( local.y * box._size.y ) + box._axisZ * ( local.z * box._size.z );
    }

    // A right-handed orthonormal basis from two random directions.
    [[nodiscard]] TestDecalBox RandomBox( TestRandom& random, const F32 centreExtent, const F32 minSize, const F32 maxSize )
    {
        TestDecalBox box{};
        box._centre = random.inBox( centreExtent );
        box._axisZ = Normalized( random.inBox( 1.f ) + float3( 0.f, 0.f, 0.01f ) );
        const float3 helper = DecalMathFixture::abs( box._axisZ.y ) < 0.9f ? float3( 0.f, 1.f, 0.f ) : float3( 1.f, 0.f, 0.f );
        box._axisX = Normalized( Cross( helper, box._axisZ ) );
        box._axisY = Cross( box._axisZ, box._axisX );
        box._size = float3( random.range( minSize, maxSize ), random.range( minSize, maxSize ), random.range( minSize, maxSize ) );
        return box;
    }

    [[nodiscard]] TestDecalBox AxisAlignedBox( const float3& centre, const float3& size ) noexcept
    {
        return { centre, float3( 1.f, 0.f, 0.f ), float3( 0.f, 1.f, 0.f ), float3( 0.f, 0.f, 1.f ), size };
    }

    [[nodiscard]] bool Overlaps( const float3& boxMin, const float3& boxMax, const TestDecalBox& decal ) noexcept
    {
        const DecalRows rows = WorldToDecalRows( decal );
        const DecalBounds bounds = DecalBoxBounds( rows._row0, rows._row1, rows._row2 );
        return DecalOverlapsAABB( boxMin, boxMax, bounds, rows._row0, rows._row1, rows._row2 );
    }

    void CheckVec( const float3& actual, const float3& expected )
    {
        CHECK( actual.x == Catch::Approx( expected.x ).margin( g_tolerance ) );
        CHECK( actual.y == Catch::Approx( expected.y ).margin( g_tolerance ) );
        CHECK( actual.z == Catch::Approx( expected.z ).margin( g_tolerance ) );
    }
}

TEST_CASE( "Decal transforms map the box to the unit cube and its faces to UVs", "[decals][math]" )
{
    constexpr F32 yaw = 0.5235988f; // 30 degrees
    TestDecalBox box{};
    box._centre = float3( 10.f, 2.f, -3.f );
    box._axisX = float3( std::cos( yaw ), 0.f, -std::sin( yaw ) );
    box._axisY = float3( 0.f, 1.f, 0.f );
    box._axisZ = float3( std::sin( yaw ), 0.f, std::cos( yaw ) );
    box._size = float3( 2.f, 1.f, 0.5f );
    const DecalRows rows = WorldToDecalRows( box );

    CheckVec( DecalTransformPoint( rows._row0, rows._row1, rows._row2, box._centre ), float3( 0.f ) );
    for ( const float3 local : { float3( -0.5f, -0.5f, -0.5f ), float3( 0.5f, -0.5f, 0.5f ), float3( 0.25f, 0.5f, -0.1f ) } )
    {
        CAPTURE( local.x, local.y, local.z );
        const float3 world = BoxPoint( box, local );
        const float3 mapped = DecalTransformPoint( rows._row0, rows._row1, rows._row2, world );
        CheckVec( mapped, local );
        CHECK( DecalInsideBox( mapped ) );
        CheckVec( DecalTransformVector( rows._row0, rows._row1, rows._row2, world - box._centre ), local );
    }

    // Just outside each face, one axis at a time.
    for ( const float3 local : { float3( 0.51f, 0.f, 0.f ), float3( 0.f, -0.51f, 0.f ), float3( 0.f, 0.f, 0.51f ) } )
    {
        CAPTURE( local.x, local.y, local.z );
        CHECK_FALSE( DecalInsideBox( DecalTransformPoint( rows._row0, rows._row1, rows._row2, BoxPoint( box, local ) ) ) );
    }

    CheckVec( DecalAxis( rows._row0 ), box._axisX );
    CheckVec( DecalAxis( rows._row1 ), box._axisY );
    CheckVec( DecalAxis( rows._row2 ), box._axisZ );

    const float2 lowCorner = DecalBoxUV( float3( -0.5f, -0.5f, 0.3f ) );
    const float2 highCorner = DecalBoxUV( float3( 0.5f, 0.5f, -0.3f ) );
    CHECK( lowCorner.x == Catch::Approx( 0.f ) );
    CHECK( lowCorner.y == Catch::Approx( 0.f ) );
    CHECK( highCorner.x == Catch::Approx( 1.f ) );
    CHECK( highCorner.y == Catch::Approx( 1.f ) );

    // Cell (1, 2) of a 4x4 sheet.
    const float4 sheetCell{ 0.25f, 0.25f, 0.25f, 0.5f };
    const float2 cellLow = DecalSubRectUV( lowCorner, sheetCell );
    const float2 cellHigh = DecalSubRectUV( highCorner, sheetCell );
    CHECK( cellLow.x == Catch::Approx( 0.25f ) );
    CHECK( cellLow.y == Catch::Approx( 0.5f ) );
    CHECK( cellHigh.x == Catch::Approx( 0.5f ) );
    CHECK( cellHigh.y == Catch::Approx( 0.75f ) );
}

TEST_CASE( "Decal UV gradients follow the box size and the sub-rectangle", "[decals][math]" )
{
    const TestDecalBox box = AxisAlignedBox( float3( 3.f, -1.f, 7.f ), float3( 2.f, 0.5f, 1.f ) );
    const DecalRows rows = WorldToDecalRows( box );
    const float4 sheetCell{ 0.25f, 0.25f, 0.5f, 0.5f };

    const float2 alongX = DecalUVGradient( rows._row0, rows._row1, rows._row2, float3( 1.f, 0.f, 0.f ), sheetCell );
    CHECK( alongX.x == Catch::Approx( 0.5f * 0.25f ) );
    CHECK( alongX.y == Catch::Approx( 0.f ).margin( g_tolerance ) );

    const float2 alongY = DecalUVGradient( rows._row0, rows._row1, rows._row2, float3( 0.f, 1.f, 0.f ), sheetCell );
    CHECK( alongY.x == Catch::Approx( 0.f ).margin( g_tolerance ) );
    CHECK( alongY.y == Catch::Approx( 2.f * 0.25f ) );

    // Movement along the projection axis does not change the UV.
    const float2 alongZ = DecalUVGradient( rows._row0, rows._row1, rows._row2, float3( 0.f, 0.f, 1.f ), sheetCell );
    CHECK( alongZ.x == Catch::Approx( 0.f ).margin( g_tolerance ) );
    CHECK( alongZ.y == Catch::Approx( 0.f ).margin( g_tolerance ) );
}

TEST_CASE( "Decal box bounds enclose exactly the box corners", "[decals][math]" )
{
    TestRandom random{};
    for ( U32 i = 0u; i < 64u; ++i )
    {
        CAPTURE( i );
        const TestDecalBox box = RandomBox( random, 50.f, 0.05f, 8.f );
        const DecalRows rows = WorldToDecalRows( box );
        const DecalBounds bounds = DecalBoxBounds( rows._row0, rows._row1, rows._row2 );

        float3 expectedMin( F32_MAX );
        float3 expectedMax( -F32_MAX );
        for ( U32 corner = 0u; corner < 8u; ++corner )
        {
            const float3 local( ( corner & 1u ) ? 0.5f : -0.5f, ( corner & 2u ) ? 0.5f : -0.5f, ( corner & 4u ) ? 0.5f : -0.5f );
            const float3 world = BoxPoint( box, local );
            expectedMin = float3( std::min( expectedMin.x, world.x ), std::min( expectedMin.y, world.y ), std::min( expectedMin.z, world.z ) );
            expectedMax = float3( std::max( expectedMax.x, world.x ), std::max( expectedMax.y, world.y ), std::max( expectedMax.z, world.z ) );
        }
        CheckVec( bounds._min, expectedMin );
        CheckVec( bounds._max, expectedMax );
    }
}

TEST_CASE( "Decal and cluster overlap separates on either box's axes", "[decals][math][clusters]" )
{
    const float3 clusterMin( 0.f );
    const float3 clusterMax( 1.f );

    SECTION( "a box containing the cluster overlaps it" )
    {
        CHECK( Overlaps( clusterMin, clusterMax, AxisAlignedBox( float3( 0.5f ), float3( 4.f ) ) ) );
    }
    SECTION( "a box inside the cluster overlaps it" )
    {
        CHECK( Overlaps( clusterMin, clusterMax, AxisAlignedBox( float3( 0.5f ), float3( 0.1f ) ) ) );
    }
    SECTION( "a thin box grazing a face overlaps it only while it touches" )
    {
        CHECK( Overlaps( clusterMin, clusterMax, AxisAlignedBox( float3( 0.5f, 0.5f, 1.004f ), float3( 2.f, 2.f, 0.01f ) ) ) );
        CHECK_FALSE( Overlaps( clusterMin, clusterMax, AxisAlignedBox( float3( 0.5f, 0.5f, 1.02f ), float3( 2.f, 2.f, 0.01f ) ) ) );
    }
    SECTION( "boxes apart on a cluster axis do not overlap" )
    {
        CHECK_FALSE( Overlaps( clusterMin, clusterMax, AxisAlignedBox( float3( 3.f, 0.5f, 0.5f ), float3( 1.f ) ) ) );
    }
    SECTION( "a rotated slab whose bounds overlap is separated on its own axis" )
    {
        // Thin along (1, 1, 0); its bounds reach the cluster but the slab stays near x + y = 3.2.
        TestDecalBox slab{};
        slab._axisX = Normalized( float3( 1.f, 1.f, 0.f ) );
        slab._axisY = Normalized( float3( -1.f, 1.f, 0.f ) );
        slab._axisZ = float3( 0.f, 0.f, 1.f );
        slab._size = float3( 0.2f, 3.f, 1.f );

        slab._centre = float3( 1.6f, 1.6f, 0.5f );
        const DecalRows rows = WorldToDecalRows( slab );
        const DecalBounds bounds = DecalBoxBounds( rows._row0, rows._row1, rows._row2 );
        REQUIRE( bounds._min.x < clusterMax.x );
        REQUIRE( bounds._min.y < clusterMax.y );
        CHECK_FALSE( Overlaps( clusterMin, clusterMax, slab ) );

        // Moved so the slab passes through the cluster's (1, 1) edge.
        slab._centre = float3( 1.f, 1.f, 0.5f );
        CHECK( Overlaps( clusterMin, clusterMax, slab ) );
    }
    SECTION( "the test never misses a real overlap" )
    {
        TestRandom random{};
        U32 overlapsFound = 0u;
        for ( U32 i = 0u; i < 400u; ++i )
        {
            CAPTURE( i );
            const TestDecalBox decal = RandomBox( random, 2.f, 0.05f, 2.f );
            const float3 boxMin = random.inBox( 2.f );
            const float3 boxMax = boxMin + float3( random.range( 0.1f, 1.5f ), random.range( 0.1f, 1.5f ), random.range( 0.1f, 1.5f ) );
            const DecalRows rows = WorldToDecalRows( decal );

            bool pointInBoth = false;
            constexpr U32 samples = 7u;
            for ( U32 x = 0u; x < samples && !pointInBoth; ++x )
            {
                for ( U32 y = 0u; y < samples && !pointInBoth; ++y )
                {
                    for ( U32 z = 0u; z < samples && !pointInBoth; ++z )
                    {
                        const float3 t( to_F32( x ) / ( samples - 1u ), to_F32( y ) / ( samples - 1u ), to_F32( z ) / ( samples - 1u ) );
                        const float3 point = boxMin + ( boxMax - boxMin ) * t;
                        pointInBoth = DecalInsideBox( DecalTransformPoint( rows._row0, rows._row1, rows._row2, point ) );
                    }
                }
            }
            if ( pointInBoth )
            {
                ++overlapsFound;
                CHECK( Overlaps( boxMin, boxMax, decal ) );
            }
        }
        // The random set must exercise the overlap path, not only separations.
        CHECK( overlapsFound >= 25u );
    }
}

TEST_CASE( "Decal subtile masks retain boundary hits and the highest list bit", "[decals][math]" )
{
    constexpr U32 LAST = 1u << 31u;
    // The oldest entry spans the grid. The newest touches the boundary between columns 2 and 3.
    for ( U32 x = 0u; x < Config::Decals::SUBTILES_PER_AXIS; ++x )
    {
        for ( U32 y = 0u; y < Config::Decals::SUBTILES_PER_AXIS; ++y )
        {
            CAPTURE( x, y );
            const U32 columns = decalCandidateBit( -1.f, 9.f, to_F32( x ), LAST ) |
                                decalCandidateBit( 2.5f, 3.f, to_F32( x ), 1u );
            const U32 rows    = decalCandidateBit( -1.f, 9.f, to_F32( y ), LAST ) |
                                decalCandidateBit( 4.1f, 4.9f, to_F32( y ), 1u );
            const U32 mask    = columns & rows;
            CHECK( mask == ( ( x == 2u || x == 3u ) && y == 4u ? LAST | 1u : LAST ) );
        }
    }
    CHECK( decalCandidateBit( -3.f, -0.1f, 0.f, 1u ) == 0u );
    CHECK( decalCandidateBit( 8.1f, 9.f, 7.f, LAST ) == 0u );
}

TEST_CASE( "Decal projection follows the visible face across framebuffer conventions", "[decals][math]" )
{
    const float3 dx( 2.f, 0.f, 0.f );
    const float3 dy( 0.f, 2.f, 2.f );
    const float3 eye( 1.f, -2.f, 1.f );
    const float3 front = Normalized( float3( 0.f, -1.f, 1.f ) );

    CheckVec( decalReceiverNormal( dx, dy, eye ), front );
    CheckVec( decalReceiverNormal( dx, -dy, eye ), front );
    CheckVec( decalReceiverNormal( dx, dy, -eye ), -front );
    CheckVec( decalReceiverNormal( dx, dx, eye ), float3( 0.f ) );
}

TEST_CASE( "Decal fades reach their end points", "[decals][math]" )
{
    const float3 decalAxisZ( 0.f, 0.f, 1.f );
    constexpr F32 cosStart = 0.8f;
    constexpr F32 cosEnd = 0.2f;

    CHECK( DecalAngleFade( decalAxisZ, decalAxisZ, cosStart, cosEnd ) == Catch::Approx( 1.f ) );
    CHECK( DecalAngleFade( Normalized( float3( 0.6f, 0.f, 0.8f ) ), decalAxisZ, cosStart, cosEnd ) == Catch::Approx( 1.f ) );
    CHECK( DecalAngleFade( Normalized( float3( 0.f, 0.5f, 0.5f ) ), decalAxisZ, cosStart, cosEnd ) == Catch::Approx( ( 0.70710678f - cosEnd ) / ( cosStart - cosEnd ) ) );
    CHECK( DecalAngleFade( float3( 0.f, 1.f, 0.f ), decalAxisZ, cosStart, cosEnd ) == Catch::Approx( 0.f ) );
    CHECK( DecalAngleFade( float3( 0.f, 0.f, -1.f ), decalAxisZ, cosStart, cosEnd ) == Catch::Approx( 0.f ) );
    // Equal angles make a hard cut.
    CHECK( DecalAngleFade( Normalized( float3( 0.f, 0.5f, 0.5f ) ), decalAxisZ, 0.5f, 0.5f ) == Catch::Approx( 1.f ) );
    CHECK( DecalAngleFade( Normalized( float3( 0.f, 0.9f, 0.1f ) ), decalAxisZ, 0.5f, 0.5f ) == Catch::Approx( 0.f ) );

    CHECK( DecalRangeFade( 10.f, 20.f, 40.f ) == Catch::Approx( 1.f ) );
    CHECK( DecalRangeFade( 30.f, 20.f, 40.f ) == Catch::Approx( 0.5f ) );
    CHECK( DecalRangeFade( 40.f, 20.f, 40.f ) == Catch::Approx( 0.f ) );
    CHECK( DecalRangeFade( 15.f, 20.f, 20.f ) == Catch::Approx( 1.f ) );
    CHECK( DecalRangeFade( 20.f, 20.f, 20.f ) == Catch::Approx( 0.f ) );
    CHECK( DecalRangeFade( 25.f, 20.f, 20.f ) == Catch::Approx( 0.f ) );

    CHECK( DecalLifetimeFade( 2147483785u, 2147483768u, 50.f, 50.f ) == Catch::Approx( 0.66f ) );
    CHECK( DecalLifetimeFade( 33554432u, 33554432u, 1.f, 0.f ) == Catch::Approx( 1.f ) );
    CHECK( DecalLifetimeFade( 0u, 4294967040u, 512.f, 512.f ) == Catch::Approx( 0.5f ) );
    CHECK( DecalLifetimeFade( 1000000u, 0u, 0.f, 500.f ) == Catch::Approx( 1.f ) );
    CHECK( DecalLifetimeFade( 1000u, 1000u, 4000.f, 1000.f ) == Catch::Approx( 1.f ) );
    CHECK( DecalLifetimeFade( 4500u, 1000u, 4000.f, 1000.f ) == Catch::Approx( 0.5f ) );
    CHECK( DecalLifetimeFade( 5000u, 1000u, 4000.f, 1000.f ) == Catch::Approx( 0.f ) );
    CHECK( DecalLifetimeFade( 9000u, 1000u, 4000.f, 1000.f ) == Catch::Approx( 0.f ) );
    CHECK( DecalLifetimeFade( 4900u, 1000u, 4000.f, 0.f ) == Catch::Approx( 1.f ) );
    CHECK( DecalLifetimeFade( 5000u, 1000u, 4000.f, 0.f ) == Catch::Approx( 0.f ) );
    // A fade longer than the lifetime starts at spawn.
    CHECK( DecalLifetimeFade( 1000u, 1000u, 4000.f, 8000.f ) == Catch::Approx( 1.f ) );
    CHECK( DecalLifetimeFade( 3000u, 1000u, 4000.f, 8000.f ) == Catch::Approx( 0.5f ) );
}

TEST_CASE( "Decal tangent frames follow the receiver and keep the decal's orientation", "[decals][math]" )
{
    const float3 decalX( 1.f, 0.f, 0.f );
    const float3 decalY( 0.f, 1.f, 0.f );
    const float3 decalZ( 0.f, 0.f, 1.f );

    SECTION( "a receiver facing the projector gets the decal's own axes" )
    {
        const DecalTangentFrame frame = DecalBuildTangentFrame( decalZ, decalX, decalY );
        CheckVec( frame._tangent, decalX );
        CheckVec( frame._bitangent, decalY );
        CheckVec( frame._normal, decalZ );
    }
    SECTION( "tilted and edge-on receivers get orthonormal frames" )
    {
        for ( const float3 normal : { Normalized( float3( 0.3f, -0.4f, 0.8f ) ), Normalized( float3( 0.f, 0.7f, 0.3f ) ), decalX } )
        {
            CAPTURE( normal.x, normal.y, normal.z );
            const DecalTangentFrame frame = DecalBuildTangentFrame( normal, decalX, decalY );
            CHECK( frame._tangent.length() == Catch::Approx( 1.f ) );
            CHECK( frame._bitangent.length() == Catch::Approx( 1.f ) );
            CHECK( Dot( frame._tangent, normal ) == Catch::Approx( 0.f ).margin( g_tolerance ) );
            CHECK( Dot( frame._bitangent, normal ) == Catch::Approx( 0.f ).margin( g_tolerance ) );
            CHECK( Dot( frame._tangent, frame._bitangent ) == Catch::Approx( 0.f ).margin( g_tolerance ) );
            CheckVec( Cross( frame._tangent, frame._bitangent ), normal );
        }
    }
    SECTION( "a receiver facing away from the projector keeps the decal's V direction" )
    {
        const float3 backFacing( 0.f, 0.f, -1.f );
        const DecalTangentFrame frame = DecalBuildTangentFrame( backFacing, decalX, decalY );
        CheckVec( frame._tangent, decalX );
        CheckVec( frame._bitangent, decalY );
        const float3 tiltedV = Normalized( float3( 0.f, 0.5f, 0.87f ) );
        CHECK( Dot( DecalBlendNormal( frame, tiltedV, 1.f ), decalY ) > 0.f );
    }
    SECTION( "normal blending" )
    {
        const float3 receiver = Normalized( float3( 0.2f, 0.1f, 0.9f ) );
        const DecalTangentFrame frame = DecalBuildTangentFrame( receiver, decalX, decalY );
        const float3 tilted = Normalized( float3( 0.5f, 0.f, 0.8f ) );

        CheckVec( DecalBlendNormal( frame, tilted, 0.f ), receiver );
        CheckVec( DecalBlendNormal( frame, float3( 0.f, 0.f, 1.f ), 1.f ), receiver );
        CheckVec( DecalBlendNormal( frame, tilted, 1.f ), Normalized( frame._tangent * tilted.x + frame._normal * tilted.z ) );
        // A tangent-space tilt towards +X leans the normal towards the decal's +X.
        CHECK( Dot( DecalBlendNormal( frame, tilted, 1.f ), decalX ) > Dot( receiver, decalX ) );
    }
}

TEST_CASE( "Projected decal normals stay flat across receiver detail", "[decals][math]" )
{
    const float3 decalX( 1.f, 0.f, 0.f );
    const float3 decalY( 0.f, 1.f, 0.f );
    const float3 decalZ( 0.f, 0.f, 1.f );
    const float3 flat( 0.f, 0.f, 1.f );
    const float3 tilted = Normalized( float3( 0.5f, 0.f, 0.8f ) );

    // The walls of a mortar joint
    for ( const float3 receiver : { Normalized( float3( 0.6f, 0.f, 0.8f ) ), Normalized( float3( -0.6f, 0.2f, 0.7f ) ), decalZ } )
    {
        CAPTURE( receiver.x, receiver.y, receiver.z );
        CheckVec( DecalProjectedNormal( receiver, receiver, decalX, decalY, decalZ, flat, 1.f ), decalZ );
        CheckVec( DecalProjectedNormal( receiver, receiver, decalX, decalY, decalZ, tilted, 1.f ), tilted );
        CheckVec( DecalProjectedNormal( receiver, receiver, decalX, decalY, decalZ, flat, 0.f ), receiver );
    }

    // The back of a thin receiver keeps its own side, and halfway weights stay finite
    const float3 back( 0.f, 0.f, -1.f );
    CheckVec( DecalProjectedNormal( back, back, decalX, decalY, decalZ, flat, 1.f ), back );
    CheckVec( DecalProjectedNormal( back, back, decalX, decalY, decalZ, flat, 0.5f ), back );
    CheckVec( DecalProjectedNormal( decalZ, back, decalX, decalY, decalZ, flat, 0.5f ), back );

    // An older decal bent the normal past the sheet's plane; the sheet still faces the receiver's side
    const float3 receiver = Normalized( float3( 0.95f, 0.f, 0.3f ) );
    const float3 bent = Normalized( float3( 0.95f, 0.f, -0.3f ) );
    CheckVec( DecalProjectedNormal( receiver, bent, decalX, decalY, decalZ, flat, 1.f ), decalZ );

    // A mirrored decal keeps its texture's lean along its own axes
    CheckVec( DecalProjectedNormal( decalZ, decalZ, decalX * -1.f, decalY, decalZ, tilted, 1.f ), float3( -tilted.x, 0.f, tilted.z ) );
}

TEST_CASE( "Folded decal channels match blending the decals one after another", "[decals][math]" )
{
    TestRandom random{};
    for ( U32 stack = 0u; stack < 64u; ++stack )
    {
        CAPTURE( stack );
        const U32 depth = 1u + stack % 6u;
        const float3 base3 = float3( random.next(), random.next(), random.next() );
        const F32 base1 = random.next();

        DecalChannel3 folded3 = DecalChannel3Identity();
        DecalChannel1 folded1 = DecalChannel1Identity();
        float3 sequential3 = base3;
        F32 sequential1 = base1;
        for ( U32 layer = 0u; layer < depth; ++layer )
        {
            const U32 mode = to_U32( random.next() * DECAL_BLEND_COUNT ) % DECAL_BLEND_COUNT;
            const float3 value3 = float3( random.next(), random.next(), random.next() );
            const F32 value1 = random.next();
            const F32 weight = random.next();
            CAPTURE( layer, mode, weight );

            folded3 = DecalFold3( folded3, value3, weight, mode );
            folded1 = DecalFold1( folded1, value1, weight, mode );
            switch ( mode )
            {
                case DECAL_BLEND_MULTIPLY:
                    sequential3 = sequential3 * mix( float3( 1.f ), value3, weight );
                    sequential1 = sequential1 * mix( 1.f, value1, weight );
                    break;
                case DECAL_BLEND_ADD:
                    sequential3 = sequential3 + value3 * weight;
                    sequential1 = sequential1 + value1 * weight;
                    break;
                default:
                    sequential3 = mix( sequential3, value3, weight );
                    sequential1 = mix( sequential1, value1, weight );
                    break;
            }
        }

        CheckVec( DecalApply3( folded3, base3 ), sequential3 );
        CHECK( DecalApply1( folded1, base1 ) == Catch::Approx( sequential1 ).margin( g_tolerance ) );
    }

    CheckVec( DecalApply3( DecalChannel3Identity(), float3( 0.3f, 0.6f, 0.9f ) ), float3( 0.3f, 0.6f, 0.9f ) );
    CHECK( DecalApply1( DecalChannel1Identity(), 0.42f ) == Catch::Approx( 0.42f ) );
}

} // namespace DecalMathTests
