// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Math/Headers/Easing.h"

namespace Divide
{
    TEST_CASE( "Easing curves start at zero, end at one and clamp their input", "[math][easing]" )
    {
        for ( U8 i = 0u; i < to_U8( EaseType::COUNT ); ++i )
        {
            const EaseType type = static_cast<EaseType>(i);
            CAPTURE( TypeUtil::EaseTypeToString( type ) );
            CHECK( Ease( type, 0.f ) == Catch::Approx( 0.f ).margin( 1e-5f ) );
            CHECK( Ease( type, 1.f ) == Catch::Approx( 1.f ).margin( 1e-5f ) );
            CHECK( Ease( type, -1.f ) == Ease( type, 0.f ) );
            CHECK( Ease( type, 2.f ) == Ease( type, 1.f ) );
        }
    }

    TEST_CASE( "Every EaseType has a mid-curve reference sample", "[math][easing]" )
    {
        // One non-endpoint sample per EaseType. FAIL when COUNT grows without a row.
        constexpr struct
        {
            EaseType _type;
            F32 _t;
            F32 _expected;
            F32 _margin;
        } samples[] = {
            { EaseType::LINEAR,         0.3f,  0.3f,         1e-5f },
            { EaseType::SMOOTH_STEP,    0.25f, 0.15625f,     1e-5f },
            { EaseType::IN_SINE,        0.5f,  0.2928932f,   1e-4f },
            { EaseType::OUT_SINE,       0.5f,  0.7071068f,   1e-4f },
            { EaseType::IN_OUT_SINE,    0.5f,  0.5f,         1e-5f },
            { EaseType::IN_QUAD,        0.5f,  0.25f,        1e-5f },
            { EaseType::OUT_QUAD,       0.5f,  0.75f,        1e-5f },
            { EaseType::IN_OUT_QUAD,    0.5f,  0.5f,         1e-5f },
            { EaseType::IN_CUBIC,       0.5f,  0.125f,       1e-5f },
            { EaseType::OUT_CUBIC,      0.5f,  0.875f,       1e-5f },
            { EaseType::IN_OUT_CUBIC,   0.25f, 0.0625f,      1e-5f },
            { EaseType::IN_QUART,       0.5f,  0.0625f,      1e-5f },
            { EaseType::OUT_QUART,      0.5f,  0.9375f,      1e-5f },
            { EaseType::IN_OUT_QUART,   0.5f,  0.5f,         1e-5f },
            { EaseType::IN_QUINT,       0.5f,  0.03125f,     1e-5f },
            { EaseType::OUT_QUINT,      0.5f,  0.96875f,     1e-5f },
            { EaseType::IN_OUT_QUINT,   0.5f,  0.5f,         1e-5f },
            { EaseType::IN_EXPO,        0.5f,  0.03125f,     1e-5f },
            { EaseType::OUT_EXPO,       0.5f,  0.96875f,     1e-5f },
            { EaseType::IN_OUT_EXPO,    0.5f,  0.5f,         1e-5f },
            { EaseType::IN_CIRC,        0.5f,  0.1339746f,   1e-4f },
            { EaseType::OUT_CIRC,       0.5f,  0.8660254f,   1e-4f },
            { EaseType::IN_OUT_CIRC,    0.5f,  0.5f,         1e-5f },
            { EaseType::IN_BACK,        0.5f,  -0.0876975f,  1e-5f },
            { EaseType::OUT_BACK,       0.5f,  1.0876975f,   1e-5f },
            { EaseType::IN_OUT_BACK,    0.5f,  0.5f,         1e-4f },
            { EaseType::IN_ELASTIC,     0.5f,  -0.015625f,   1e-5f },
            { EaseType::OUT_ELASTIC,    0.5f,  1.015625f,    1e-5f },
            { EaseType::IN_OUT_ELASTIC, 0.5f,  0.5f,         1e-4f },
            { EaseType::IN_BOUNCE,      0.5f,  0.234375f,    1e-5f },
            { EaseType::OUT_BOUNCE,     0.5f,  0.765625f,    1e-5f },
            { EaseType::IN_OUT_BOUNCE,  0.5f,  0.5f,         1e-5f },
            { EaseType::CUBIC_BEZIER,   0.5f,  0.8024034f,   1e-3f },
        };
        CHECK( std::size( samples ) == to_base( EaseType::COUNT ) );

        std::array<bool, to_base( EaseType::COUNT )> covered{};
        for ( const auto& sample : samples )
        {
            CAPTURE( TypeUtil::EaseTypeToString( sample._type ) );
            covered[to_base( sample._type )] = true;
            CHECK( Ease( sample._type, sample._t ) == Catch::Approx( sample._expected ).margin( sample._margin ) );
        }
        for ( U8 i = 0u; i < to_U8( EaseType::COUNT ); ++i )
        {
            const char* name = TypeUtil::EaseTypeToString( static_cast<EaseType>( i ) );
            if ( !covered[i] )
            {
                FAIL( "EaseType " << name << " has no mid-curve reference sample" );
            }
        }
    }

    TEST_CASE( "In and out easing variants mirror each other", "[math][easing]" )
    {
        constexpr F32 samples[] = { 0.1f, 0.3f, 0.5f, 0.7f, 0.9f };
        for ( U8 first = to_U8( EaseType::IN_SINE ); first <= to_U8( EaseType::IN_BOUNCE ); first += 3u )
        {
            const EaseType in = static_cast<EaseType>(first);
            const EaseType out = static_cast<EaseType>(first + 1u);
            const EaseType inOut = static_cast<EaseType>(first + 2u);
            CAPTURE( TypeUtil::EaseTypeToString( in ) );

            for ( const F32 t : samples )
            {
                CAPTURE( t );
                CHECK( Ease( out, t ) == Catch::Approx( 1.f - Ease( in, 1.f - t ) ).margin( 1e-4f ) );
                CHECK( Ease( inOut, t ) + Ease( inOut, 1.f - t ) == Catch::Approx( 1.f ).margin( 1e-4f ) );
            }
        }
    }

    TEST_CASE( "Easing type names round-trip", "[math][easing]" )
    {
        for ( U8 i = 0u; i < to_U8( EaseType::COUNT ); ++i )
        {
            const EaseType type = static_cast<EaseType>(i);
            CHECK( TypeUtil::StringToEaseType( TypeUtil::EaseTypeToString( type ) ) == type );
        }
        CHECK( TypeUtil::StringToEaseType( "NOT_AN_EASE" ) == EaseType::COUNT );
    }

    TEST_CASE( "Cubic bezier easing follows CSS timing curves", "[math][easing]" )
    {
        for ( const F32 t : { 0.f, 0.2f, 0.5f, 0.8f, 1.f } )
        {
            CHECK( CubicBezierEase( { 0.f, 0.f }, { 1.f, 1.f }, t ) == Catch::Approx( t ).margin( 1e-4f ) );
        }

        // CSS "ease" and "ease-in-out"
        CHECK( CubicBezierEase( { 0.25f, 0.1f }, { 0.25f, 1.f }, 0.5f ) == Catch::Approx( 0.8024034f ).margin( 1e-3f ) );
        CHECK( CubicBezierEase( { 0.42f, 0.f }, { 0.58f, 1.f }, 0.5f ) == Catch::Approx( 0.5f ).margin( 1e-4f ) );

        // Flat x-tangent at the origin: must not early-out on x residual alone
        CHECK( CubicBezierEase( { 0.f, 1.f }, { 0.f, 1.f }, 1.0e-7f ) == Catch::Approx( 0.01386f ).margin( 1.0e-4f ) );

        // Unchanged y after a Newton step is not x-convergence: must not return 1.f here
        CHECK( CubicBezierEase( { 0.f, 1.f }, { 0.f, 4.f / 3.f }, 0.5f ) == Catch::Approx( 1.12118f ).margin( 1.0e-4f ) );

        const EaseCurve curve{ ._type = EaseType::CUBIC_BEZIER };
        F32 previous = 0.f;
        for ( U8 step = 1u; step <= 20u; ++step )
        {
            const F32 value = Ease( curve, step / 20.f );
            CHECK( value >= previous );
            previous = value;
        }
    }

    TEST_CASE( "Centripetal Catmull-Rom passes through its middle control points", "[math][easing]" )
    {
        const float3 p0{ 0.f, 0.f, 0.f };
        const float3 p1{ 1.f, 0.f, 0.f };
        const float3 p2{ 4.f, 2.f, 0.f };
        const float3 p3{ 5.f, 2.f, 1.f };

        const float3 start = CatmullRom( p0, p1, p2, p3, 0.f );
        const float3 end = CatmullRom( p0, p1, p2, p3, 1.f );
        CHECK( start.distance( p1 ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
        CHECK( end.distance( p2 ) == Catch::Approx( 0.f ).margin( 1e-4f ) );

        const float3 middle = CatmullRom( { 0.f, 0.f, 0.f }, { 1.f, 0.f, 0.f }, { 2.f, 0.f, 0.f }, { 3.f, 0.f, 0.f }, 0.5f );
        CHECK( middle.x == Catch::Approx( 1.5f ).margin( 1e-4f ) );
        CHECK( middle.y == Catch::Approx( 0.f ).margin( 1e-4f ) );

        const float3 held = CatmullRom( p0, p1, p1, p3, 0.5f );
        CHECK( held.distance( p1 ) == Catch::Approx( 0.f ).margin( 1e-4f ) );

        // Degenerate short segment: hold p1 for t < 1, reach p2 at t = 1
        const float3 shortEnd = CatmullRom( p0, p1, p1, p3, 1.f );
        CHECK( shortEnd.distance( p1 ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
        const float3 nearDupP2{ 1.f + 1.0e-5f, 0.f, 0.f };
        CHECK( CatmullRom( p0, p1, nearDupP2, p3, 0.f ).distance( p1 ) == Catch::Approx( 0.f ).margin( 1e-4f ) );
        CHECK( CatmullRom( p0, p1, nearDupP2, p3, 1.f ).distance( nearDupP2 ) == Catch::Approx( 0.f ).margin( 1e-4f ) );

        const float3 coincidentNeighbour = CatmullRom( p1, p1, p2, p2, 0.5f );
        CHECK( std::isfinite( coincidentNeighbour.x ) );
        CHECK( std::isfinite( coincidentNeighbour.y ) );
    }

} //namespace Divide
