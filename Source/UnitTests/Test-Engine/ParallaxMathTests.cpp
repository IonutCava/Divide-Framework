// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

// The GLSL built-ins parallaxMath.cmn and parallaxMarch.cmn use, over the engine's vector types, so the shader code
// runs unchanged here. The fixture lives outside namespace Divide so its GLSL-named aliases never reach engine templates.
namespace ParallaxMathFixture
{
    using std::sqrt;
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

    inline F32 length( const vec3& v ) noexcept
    {
        return v.length();
    }

    inline F32 dot( const vec3& a, const vec3& b ) noexcept
    {
        return a.dot( b );
    }

    inline vec3 cross( const vec3& a, const vec3& b ) noexcept
    {
        vec3 result;
        result.cross( a, b );
        return result;
    }

    using HeightFunction = F32 ( * )( const vec2& uv );

    inline HeightFunction g_heightFunction = nullptr;
    inline U32 g_heightSamples = 0u;

    inline F32 SampleField( const vec2& uv, const vec2&, const vec2& ) noexcept
    {
        ++g_heightSamples;
        return g_heightFunction( uv );
    }

    // Depth 0.5 * u, so the surface sinks as u grows.
    inline F32 SampleSlope( const vec2& uv, const vec2&, const vec2& ) noexcept
    {
        return 1.f - 0.5f * uv.x;
    }

#include "../../../Assets/Shaders/glsl/common/parallaxMath.cmn"
#include "../../../Assets/Shaders/glsl/common/terrainHeightBlend.cmn"

#define PARALLAX_MARCH_NAME FieldMarch
#define PARALLAX_SHADOW_NAME FieldShadow
#define PARALLAX_SAMPLE_HEIGHT( UV, DX, DY ) SampleField( UV, DX, DY )
#include "../../../Assets/Shaders/glsl/common/parallaxMarch.cmn"

#define PARALLAX_MARCH_NAME SlopeMarch
#define PARALLAX_SHADOW_NAME SlopeShadow
#define PARALLAX_SAMPLE_HEIGHT( UV, DX, DY ) SampleSlope( UV, DX, DY )
#include "../../../Assets/Shaders/glsl/common/parallaxMarch.cmn"
}

namespace ParallaxMathTests
{
using namespace Divide;

TEST_CASE( "Decal relief in box units is independent of atlas layout", "[decals][parallax]" )
{
    using namespace ParallaxMathFixture;
    const auto shift = []( const float2 cell )
    {
        const float3 view = decalParallaxView( { 0.5f * cell.x, 0.f },   //dx
                                               { 0.f, cell.y },          //dy
                                               cell,                     //cellSize
                                               { 1.f, 0.f, 0.f },        //px
                                               { 0.f, 1.f, 0.f },        //py
                                               { 0.36f, 0.48f, 0.8f } ); //eye
        return ParallaxShiftUV( view, { 1.f, 1.f }, 0.04f );
    };
    const float2 full = shift( { 1.f, 1.f } );
    CHECK( full.x == Catch::Approx( -0.009f ) );
    CHECK( full.y == Catch::Approx( -0.024f ) );
    CHECK( shift( { 0.25f, 0.25f } ) == full * 0.25f );
    CHECK( shift( { 0.5f, 0.25f } ) == float2{ full.x * 0.5f, full.y * 0.25f } );
}

TEST_CASE( "Decal relief reserves the filter footprint at shared sheet edges", "[decals][parallax]" )
{
    using namespace ParallaxMathFixture;
    const F32 inset = decalParallaxInset( 1024.f, 512.f, 0.f );
    CHECK( inset == 0.5f / 512.f );
    CHECK( decalParallaxInset( 1024.f, 512.f, 0.01f ) > inset );
    const float4 left = decalParallaxBounds( { 0.5f, 1.f, 0.f, 0.f }, inset );
    CHECK( ParallaxInsideUVBounds( { 0.f, 1.f }, left ) );
    CHECK( ParallaxInsideUVBounds( { 0.5f - inset, 0.5f }, left ) );
    CHECK_FALSE( ParallaxInsideUVBounds( { 0.5f, 0.5f }, left ) );
    const float4 upper = decalParallaxBounds( { 0.5f, 0.5f, 0.5f, 0.5f }, inset );
    CHECK_FALSE( ParallaxInsideUVBounds( { 0.5f, 0.75f }, upper ) );
    CHECK_FALSE( ParallaxInsideUVBounds( { 0.75f, 0.5f }, upper ) );
    CHECK( ParallaxInsideUVBounds( { 1.f, 1.f }, upper ) );
}

TEST_CASE( "Mesh relief follows world direction through UV transforms", "[parallax][render_smoke]" )
{
    using namespace ParallaxMathFixture;
    const auto check = []( const float2 dx, const float2 dy, const float2 expected )
    {
        const float3 view = surfaceParallaxView( dx, dy, { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.6f, 0.f, 0.8f } );
        const float2 shift = ParallaxShiftUV( view, { 1.f, 1.f }, 1.f );
        CHECK( shift == expected );
        const float2 pixels = meshParallaxPixels( shift, dx, dy, dx.x * dy.y - dx.y * dy.x );
        CHECK( pixels == float2{ -0.75f, 0.f } );
    };
    check( { 1.f, 0.f }, { 0.f, 1.f }, { -0.75f, 0.f } );
    check( { -1.f, 0.f }, { 0.f, 1.f }, { 0.75f, 0.f } );
    check( { 0.f, 1.f }, { -1.f, 0.f }, { 0.f, -0.75f } );
    check( { 0.0625f, 0.f }, { 0.f, 1.f }, { -0.046875f, 0.f } );
}

TEST_CASE( "Terrain raises the higher material without painting new coverage", "[terrain][parallax][render_smoke]" )
{
    using ParallaxMathFixture::terrainHeightCoverage;
    CHECK( terrainHeightCoverage( 0.f, 1.f ) == 0.f );
    CHECK( terrainHeightCoverage( 1.f, -1.f ) == 1.f );
    CHECK( terrainHeightCoverage( 0.3f, 0.f ) == 0.3f );
    CHECK( terrainHeightCoverage( 0.35f, 0.1f ) > 0.5f );
    CHECK( terrainHeightCoverage( 0.65f, -0.1f ) < 0.5f );
}

TEST_CASE( "Terrain relief reaches further as the eye rises, within its limits", "[terrain][parallax]" )
{
    using ParallaxMathFixture::terrainReliefReach;
    CHECK( terrainReliefReach( 0.f, 12.f, 30.f ) == 12.f );
    CHECK( terrainReliefReach( 0.5f, 12.f, 30.f ) == 12.f );
    CHECK( terrainReliefReach( 1.f, 12.f, 30.f ) == 15.f );
    CHECK( terrainReliefReach( 1.7f, 12.f, 30.f ) > terrainReliefReach( 1.f, 12.f, 30.f ) );
    CHECK( terrainReliefReach( 40.f, 12.f, 30.f ) == 30.f );
}

TEST_CASE( "Terrain relief stretches a layer's height range over its depth", "[terrain][parallax]" )
{
    using ParallaxMathFixture::terrainCarvedDepth;
    const float3 relief{ 0.04f, 0.25f, 0.75f };
    CHECK( terrainCarvedDepth( 1.f, relief ) == 0.f );
    CHECK( terrainCarvedDepth( 0.75f, relief ) == 0.f );
    CHECK( terrainCarvedDepth( 0.5f, relief ) == 0.02f );
    CHECK( terrainCarvedDepth( 0.25f, relief ) == 0.04f );
    CHECK( terrainCarvedDepth( 0.f, relief ) == 0.04f );
    CHECK( terrainCarvedDepth( 0.f, { 0.f, 0.f, 1.f } ) == 0.f );
}

using ParallaxMathFixture::ParallaxRay;
using ParallaxMathFixture::ParallaxHit;
using ParallaxMathFixture::HeightFunction;
using ParallaxMathFixture::g_heightFunction;
using ParallaxMathFixture::FieldMarch;
using ParallaxMathFixture::FieldShadow;
using ParallaxMathFixture::SlopeMarch;
using ParallaxMathFixture::ParallaxShiftUV;
using ParallaxMathFixture::ParallaxDistanceFade;
using ParallaxMathFixture::ParallaxStepCount;
using ParallaxMathFixture::ParallaxReconstructUV;
using ParallaxMathFixture::ParallaxDepthOffsetView;
using ParallaxMathFixture::ParallaxCurvatureToRay;
using ParallaxMathFixture::ParallaxInsideUVBounds;
using ParallaxMathFixture::clamp;
using ParallaxMathFixture::max;
using ParallaxMathFixture::mix;

namespace
{
    constexpr F32 g_tolerance = 1e-5f;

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
    };

    // The height fields the cases march. Height 1 is the surface.
    [[nodiscard]] F32 FlatSurface( const float2& ) noexcept
    {
        return 1.f;
    }

    [[nodiscard]] F32 FlatHalfDepth( const float2& ) noexcept
    {
        return 0.5f;
    }

    [[nodiscard]] F32 FlatDeep( const float2& ) noexcept
    {
        return 0.f;
    }

    [[nodiscard]] F32 FlatDepth0p4( const float2& ) noexcept
    {
        return 0.6f;
    }

    // A rounding error below the floor, as a sampled height can carry.
    [[nodiscard]] F32 BelowFloor( const float2& ) noexcept
    {
        return -1e-6f;
    }

    // Surface at u < 0.34, a floor at depth 0.75 past it.
    [[nodiscard]] F32 StepField( const float2& uv ) noexcept
    {
        return uv.x < 0.34f ? 1.f : 0.25f;
    }

    // Depth 0.8 u.
    [[nodiscard]] F32 SlopeField( const float2& uv ) noexcept
    {
        return 1.f - 0.8f * uv.x;
    }

    // Depth 0.5 (u + v).
    [[nodiscard]] F32 PlaneField( const float2& uv ) noexcept
    {
        return 1.f - 0.5f * ( uv.x + uv.y );
    }

    constexpr F32 g_bowlDepth = 0.8f;
    constexpr F32 g_bowlRadius = 0.3f;

    // A hemispherical bump rising from a pit floor at depth 0.8: depth 0 at its centre, 0.8 outside its radius.
    [[nodiscard]] F32 BumpField( const float2& uv ) noexcept
    {
        const F32 du = uv.x - 0.5f;
        const F32 dv = uv.y - 0.5f;
        const F32 r2 = ( du * du + dv * dv ) / ( g_bowlRadius * g_bowlRadius );
        const F32 depth = g_bowlDepth - g_bowlDepth * std::sqrt( std::max( 1.f - r2, 0.f ) );
        return 1.f - depth;
    }

    // Smooth deterministic noise for the comparison against the old algorithm.
    [[nodiscard]] F32 NoiseField( const float2& uv ) noexcept
    {
        return 0.5f + 0.3f * std::sin( 9.f * uv.x + 1.3f ) * std::cos( 7.f * uv.y ) + 0.2f * std::sin( 23.f * ( uv.x + uv.y ) );
    }

    // Surface at u < 0.35, a wall (height 1) from there on, over a floor at depth 0.8.
    [[nodiscard]] F32 WallField( const float2& uv ) noexcept
    {
        return uv.x > 0.35f ? 1.f : 0.2f;
    }

    // Like WallField, with a wall only 0.3 deep.
    [[nodiscard]] F32 LowWallField( const float2& uv ) noexcept
    {
        return uv.x > 0.35f ? 0.7f : 0.2f;
    }

    [[nodiscard]] ParallaxRay MakeRay( const float2& uv, const float2& shift, const int steps, const U32 flags = 0u )
    {
        ParallaxRay ray;
        ray._uvBounds = float4( 0.f, 0.f, 1.f, 1.f );
        ray._uv = uv;
        ray._dUVdx = float2( 0.001f, 0.f );
        ray._dUVdy = float2( 0.f, 0.001f );
        ray._shift = shift;
        ray._curvature = float3( 0.f, 0.f, 0.f );
        ray._steps = steps;
        ray._flags = flags;
        return ray;
    }

    [[nodiscard]] ParallaxHit March( const HeightFunction field, const ParallaxRay& ray )
    {
        g_heightFunction = field;
        return FieldMarch( ray );
    }

    // The previous implementation, ParallaxOcclusionUV in fragmentatoms/parallax.frag, over a height function. Kept
    // here so a change to the shared march that alters decal parallax fails a test.
    [[nodiscard]] float2 ReferenceOcclusionUV( const HeightFunction field, const float2& uv, const float3& viewTS,
                                             const F32 heightScale, const int minSteps, const int maxSteps )
    {
        const F32 facing = clamp( std::abs( viewTS.z ), 0.f, 1.f );
        const int steps = to_I32( mix( to_F32( maxSteps ), to_F32( minSteps ), facing ) + 0.5f );
        if ( steps <= 0 || heightScale <= 0.f )
        {
            return uv;
        }

        const F32 layerStep = 1.f / to_F32( steps );
        const F32 stepScale = heightScale * layerStep / max( facing, 0.05f );
        const float2 uvStep( viewTS.x * stepScale, viewTS.y * stepScale );

        float2 currentUV = uv;
        F32 currentLayer = 0.f;
        F32 currentDepth = 1.f - field( currentUV );
        float2 previousUV = currentUV;
        F32 previousLayer = currentLayer;
        F32 previousDepth = currentDepth;

        for ( int i = 0; i < steps && currentLayer < currentDepth; ++i )
        {
            previousUV = currentUV;
            previousLayer = currentLayer;
            previousDepth = currentDepth;

            currentUV = float2( currentUV.x - uvStep.x, currentUV.y - uvStep.y );
            currentLayer += layerStep;
            currentDepth = 1.f - field( currentUV );
        }

        const F32 before = previousDepth - previousLayer;
        const F32 after = currentDepth - currentLayer;
        const F32 span = before - after;
        const F32 t = span > 1e-6f ? clamp( before / span, 0.f, 1.f ) : 0.f;
        return float2( mix( previousUV.x, currentUV.x, t ), mix( previousUV.y, currentUV.y, t ) );
    }

    // The first depth at which the ray is at or below the height field, by a scan far finer than any march step.
    [[nodiscard]] F32 AnalyticHitDepth( const HeightFunction field, const float2& uv, const float2& shift )
    {
        constexpr int fineSteps = 20000;
        for ( int i = 0; i <= fineSteps; ++i )
        {
            const F32 depth = to_F32( i ) / to_F32( fineSteps );
            const float2 at = ParallaxReconstructUV( uv, shift, depth );
            if ( depth >= 1.f - field( at ) )
            {
                return depth;
            }
        }
        return 1.f;
    }

    // Round to the nearest half float, the precision the pre-pass stores the hit fraction in.
    [[nodiscard]] F32 RoundToHalf( const F32 value )
    {
        if ( value <= 0.f )
        {
            return 0.f;
        }
        constexpr F32 smallestNormal = 6.103515625e-5f; // 2^-14
        if ( value < smallestNormal )
        {
            constexpr F32 subnormalStep = 5.9604645e-8f; // 2^-24
            return std::round( value / subnormalStep ) * subnormalStep;
        }
        int exponent = 0;
        const F32 mantissa = std::frexp( value, &exponent );
        return std::ldexp( std::round( mantissa * 2048.f ) / 2048.f, exponent );
    }

    [[nodiscard]] bool BitEqual( const F32 a, const F32 b ) noexcept
    {
        return std::memcmp( &a, &b, sizeof( F32 ) ) == 0;
    }
}

TEST_CASE( "Refining a coarse parallax hit narrows the bracket on either side of a wall", "[parallax][math]" )
{
    for ( const F32 start : { 0.f, 0.2f } )
    {
        const float2 uv{ start, 0.f };
        const float2 shift{ 1.f, 0.f };
        const ParallaxHit coarse  = March( &WallField, MakeRay( uv, shift, 2 ) );
        const ParallaxHit refined = March( &WallField, MakeRay( uv, shift, 2, PARALLAX_FLAG_REFINE ) );
        CHECK( std::abs( refined._uv.x - 0.35f ) < std::abs( coarse._uv.x - 0.35f ) );
        CHECK( refined._uv.x == Catch::Approx( start + refined._t ) );
        CHECK_FALSE( refined._clipped );
    }
}

TEST_CASE( "A flat field at the surface height returns the start UV with a hit fraction of zero", "[parallax][math]" )
{
    TestRandom random;
    for ( int i = 0; i < 32; ++i )
    {
        const float2 uv( random.range( 0.1f, 0.9f ), random.range( 0.1f, 0.9f ) );
        const float2 shift( random.range( -0.5f, 0.5f ), random.range( -0.5f, 0.5f ) );
        const ParallaxHit hit = March( &FlatSurface, MakeRay( uv, shift, 1 + i ) );
        CHECK( hit._uv.x == uv.x );
        CHECK( hit._uv.y == uv.y );
        CHECK( hit._t == 0.f );
        CHECK_FALSE( hit._clipped );
    }
}

TEST_CASE( "A ray with no steps returns the start UV", "[parallax][math]" )
{
    const ParallaxHit hit = March( &FlatDeep, MakeRay( float2( 0.4f, 0.6f ), float2( 0.3f, 0.1f ), 0 ) );
    CHECK( hit._uv.x == 0.4f );
    CHECK( hit._uv.y == 0.6f );
    CHECK( hit._t == 0.f );
    CHECK_FALSE( hit._clipped );
}

TEST_CASE( "A flat field below the surface hits at its depth", "[parallax][math]" )
{
    const float2 shift( 0.2f, -0.1f );
    const ParallaxHit hit = March( &FlatHalfDepth, MakeRay( float2( 0.4f, 0.5f ), shift, 8 ) );
    CHECK( hit._t == Catch::Approx( 0.5f ).margin( g_tolerance ) );
    CHECK( hit._uv.x == Catch::Approx( 0.5f ).margin( g_tolerance ) );
    CHECK( hit._uv.y == Catch::Approx( 0.45f ).margin( g_tolerance ) );
}

TEST_CASE( "The march hits within one step of the analytic intersection", "[parallax][math]" )
{
    struct Case
    {
        HeightFunction _field;
        float2 _uv;
        float2 _shift;
        const char* _name;
    };
    const Case cases[] = {
        { &StepField, float2( 0.3f, 0.5f ), float2( 0.2f, 0.f ), "step" },
        { &SlopeField, float2( 0.25f, 0.5f ), float2( 0.3f, 0.f ), "slope" },
        { &BumpField, float2( 0.2f, 0.5f ), float2( 0.6f, 0.f ), "hemisphere bump, ray crossing the pit" },
        { &BumpField, float2( 0.42f, 0.55f ), float2( 0.1f, -0.1f ), "hemisphere bump, ray from the flank" },
    };

    for ( const int steps : { 8, 16, 32 } )
    {
        for ( const Case& c : cases )
        {
            CAPTURE( c._name, steps );
            const F32 analytic = AnalyticHitDepth( c._field, c._uv, c._shift );
            const ParallaxHit hit = March( c._field, MakeRay( c._uv, c._shift, steps ) );
            CHECK_FALSE( hit._clipped );
            CHECK( std::abs( hit._t - analytic ) <= 1.f / to_F32( steps ) + g_tolerance );
        }
    }
}

TEST_CASE( "A second instantiation with its own hook marches independently", "[parallax][math]" )
{
    const float2 uv( 0.3f, 0.4f );
    const float2 shift( 0.3f, 0.f );
    constexpr F32 analytic = 0.5f * 0.3f / ( 1.f - 0.5f * 0.3f );
    const ParallaxHit hit = SlopeMarch( MakeRay( uv, shift, 16 ) );
    CHECK( hit._t == Catch::Approx( analytic ).margin( g_tolerance ) );

    const ParallaxHit field = March( &FlatHalfDepth, MakeRay( uv, shift, 16 ) );
    CHECK( field._t == Catch::Approx( 0.5f ).margin( g_tolerance ) );
}

TEST_CASE( "The march matches the previous ParallaxOcclusionUV algorithm", "[parallax][math]" )
{
    TestRandom random;
    const HeightFunction fields[] = { &NoiseField, &BumpField, &SlopeField, &StepField };
    const int stepRanges[][2] = { { 4, 16 }, { 8, 32 }, { 1, 1 }, { 4, 12 } };
    for ( const HeightFunction field : fields )
    {
        for ( const auto& range : stepRanges )
        {
            for ( int i = 0; i < 64; ++i )
            {
                const float3 viewTS = Normalized( float3( random.range( -1.f, 1.f ), random.range( -1.f, 1.f ), random.range( 0.02f, 1.f ) ) );
                const float2 uv( random.range( 0.3f, 0.7f ), random.range( 0.3f, 0.7f ) );
                const F32 heightScale = random.range( 0.01f, 0.15f );
                CAPTURE( viewTS.x, viewTS.y, viewTS.z, uv.x, uv.y, heightScale, range[0], range[1] );

                const F32 facing = clamp( std::abs( viewTS.z ), 0.f, 1.f );
                const int steps = ParallaxStepCount( facing, 1.f, range[0], range[1] );
                const float2 shift = ParallaxShiftUV( viewTS, float2( 1.f, 1.f ), heightScale );
                const ParallaxHit hit = March( field, MakeRay( uv, shift, steps ) );
                const float2 reference = ReferenceOcclusionUV( field, uv, viewTS, heightScale, range[0], range[1] );

                CHECK( hit._uv.x == Catch::Approx( reference.x ).margin( g_tolerance ) );
                CHECK( hit._uv.y == Catch::Approx( reference.y ).margin( g_tolerance ) );
            }
        }
    }
}

TEST_CASE( "Reconstructing the UV from the hit fraction reproduces the marched UV", "[parallax][math]" )
{
    TestRandom random;
    for ( const F32 viewZ : { 1.f, 0.7f, 0.3f, 0.1f, 0.05f, 0.02f } )
    {
        for ( int i = 0; i < 32; ++i )
        {
            const F32 angle = random.range( 0.f, 6.2831853f );
            const F32 planar = std::sqrt( std::max( 1.f - viewZ * viewZ, 0.f ) );
            const float3 viewTS( planar * std::cos( angle ), planar * std::sin( angle ), viewZ );
            const float2 uv( random.range( 0.3f, 0.7f ), random.range( 0.3f, 0.7f ) );
            constexpr F32 heightScale = 0.1f;
            const float2 shift = ParallaxShiftUV( viewTS, float2( 1.f, 1.f ), heightScale );
            CAPTURE( viewZ, uv.x, uv.y );

            const ParallaxHit hit = March( &NoiseField, MakeRay( uv, shift, 16 ) );
            const float2 rebuilt = ParallaxReconstructUV( uv, shift, hit._t );
            CHECK( BitEqual( rebuilt.x, hit._uv.x ) );
            CHECK( BitEqual( rebuilt.y, hit._uv.y ) );

            // The pre-pass stores t in half precision. A half float has 11 significant bits, so its rounding error is
            // at most 2^-12 for t in [0.5, 1) and smaller below it, and the UV moves by at most |shift| times that.
            const F32 rounded = RoundToHalf( hit._t );
            CHECK( std::abs( rounded - hit._t ) <= 1.f / 4096.f );
            const float2 fromHalf = ParallaxReconstructUV( uv, shift, rounded );
            const F32 bound = std::max( std::abs( shift.x ), std::abs( shift.y ) ) / 4096.f + g_tolerance;
            CHECK( std::abs( fromHalf.x - rebuilt.x ) <= bound );
            CHECK( std::abs( fromHalf.y - rebuilt.y ) <= bound );
        }
    }
}

TEST_CASE( "Half precision hit fractions stay sub-texel head-on and a few texels at grazing angles on a 4K texture", "[parallax][math]" )
{
    constexpr F32 texelAt4K = 1.f / 4096.f;
    const float2 uv( 0.5f, 0.5f );

    const float3 headOn = Normalized( float3( 0.2f, 0.1f, 1.f ) );
    const float2 headOnShift = ParallaxShiftUV( headOn, float2( 1.f, 1.f ), 0.05f );
    const ParallaxHit headOnHit = March( &FlatHalfDepth, MakeRay( uv, headOnShift, 8 ) );
    const float2 headOnHalf = ParallaxReconstructUV( uv, headOnShift, RoundToHalf( headOnHit._t ) );
    CHECK( std::abs( headOnHalf.x - headOnHit._uv.x ) < texelAt4K );
    CHECK( std::abs( headOnHalf.y - headOnHit._uv.y ) < texelAt4K );

    // At the facing clamp the shift reaches 20 times the height scale.
    const float3 grazing( 1.f, 0.f, 0.05f );
    const float2 grazingShift = ParallaxShiftUV( grazing, float2( 1.f, 1.f ), 0.1f );
    CHECK( grazingShift.x == Catch::Approx( -2.f ).margin( g_tolerance ) );
    constexpr F32 worstT = 1.f - 1.5f / 2048.f;
    const F32 error = std::abs( RoundToHalf( worstT ) - worstT ) * std::abs( grazingShift.x );
    CHECK( error > texelAt4K );
    CHECK( error <= 4.f * texelAt4K );

    // A back-facing z shifts like its mirror image, not by the maximum.
    const float2 backFacing = ParallaxShiftUV( float3( 0.3f, 0.2f, -0.9f ), float2( 1.f, 1.f ), 0.05f );
    const float2 frontFacing = ParallaxShiftUV( float3( 0.3f, 0.2f, 0.9f ), float2( 1.f, 1.f ), 0.05f );
    CHECK( backFacing.x == Catch::Approx( frontFacing.x ).margin( g_tolerance ) );
    CHECK( backFacing.y == Catch::Approx( frontFacing.y ).margin( g_tolerance ) );

    // Below the clamp the shift stops growing.
    const float2 belowClamp = ParallaxShiftUV( float3( 1.f, 0.f, 0.01f ), float2( 1.f, 1.f ), 0.1f );
    CHECK( belowClamp.x == Catch::Approx( grazingShift.x ).margin( g_tolerance ) );
}

TEST_CASE( "Step counts run from the maximum at grazing angles to the minimum head-on and follow the fade", "[parallax][math]" )
{
    CHECK( ParallaxStepCount( 0.f, 1.f, 4, 16 ) == 16 );
    CHECK( ParallaxStepCount( 1.f, 1.f, 4, 16 ) == 4 );
    CHECK( ParallaxStepCount( 0.5f, 1.f, 4, 16 ) == 10 );
    CHECK( ParallaxStepCount( -3.f, 1.f, 4, 16 ) == 16 );
    CHECK( ParallaxStepCount( 3.f, 1.f, 4, 16 ) == 4 );
    CHECK( ParallaxStepCount( 0.f, 0.f, 4, 16 ) == 0 );
    CHECK( ParallaxStepCount( 1.f, -1.f, 4, 16 ) == 0 );
    CHECK( ParallaxStepCount( 0.f, 0.5f, 4, 16 ) == 8 );
    CHECK( ParallaxStepCount( 1.f, 0.001f, 4, 16 ) == 1 );
    CHECK( ParallaxStepCount( 0.f, 0.001f, 4, 16 ) == 1 );

    int previousByFacing = ParallaxStepCount( 0.f, 1.f, 4, 32 );
    int previousByFade = 0;
    for ( int i = 0; i <= 100; ++i )
    {
        const F32 x = to_F32( i ) / 100.f;
        const int byFacing = ParallaxStepCount( x, 1.f, 4, 32 );
        const int byFade = ParallaxStepCount( 0.3f, x, 4, 32 );
        CHECK( byFacing <= previousByFacing );
        CHECK( byFade >= previousByFade );
        previousByFacing = byFacing;
        previousByFade = byFade;
    }
}

TEST_CASE( "The distance fade is 1 before its start, 0 after its end and monotonic between", "[parallax][math]" )
{
    CHECK( ParallaxDistanceFade( 0.f, 15.f, 25.f ) == 1.f );
    CHECK( ParallaxDistanceFade( 15.f, 15.f, 25.f ) == 1.f );
    CHECK( ParallaxDistanceFade( 20.f, 15.f, 25.f ) == Catch::Approx( 0.5f ) );
    CHECK( ParallaxDistanceFade( 25.f, 15.f, 25.f ) == 0.f );
    CHECK( ParallaxDistanceFade( 1000.f, 15.f, 25.f ) == 0.f );

    // An empty or inverted range is a hard step at its end.
    CHECK( ParallaxDistanceFade( 9.f, 10.f, 10.f ) == 1.f );
    CHECK( ParallaxDistanceFade( 10.f, 10.f, 10.f ) == 0.f );
    CHECK( ParallaxDistanceFade( 9.f, 12.f, 10.f ) == 1.f );
    CHECK( ParallaxDistanceFade( 11.f, 12.f, 10.f ) == 0.f );

    F32 previous = 1.f;
    for ( int i = 0; i <= 120; ++i )
    {
        const F32 fade = ParallaxDistanceFade( to_F32( i ), 40.f, 60.f );
        CHECK( fade <= previous );
        CHECK( fade >= 0.f );
        previous = fade;
    }
}

TEST_CASE( "The UV shift follows the per-axis UV rate, so a 4:1 decal marches correctly", "[parallax][math]" )
{
    const float3 viewTS = Normalized( float3( 0.3f, 0.2f, 0.9f ) );
    constexpr F32 heightScale = 0.05f;
    const float2 square = ParallaxShiftUV( viewTS, float2( 1.f, 1.f ), heightScale );
    const float2 wide = ParallaxShiftUV( viewTS, float2( 4.f, 1.f ), heightScale );
    const F32 reciprocal = heightScale / max( viewTS.z, PARALLAX_MIN_FACING );
    CHECK( square.x == Catch::Approx( -viewTS.x * reciprocal ).margin( g_tolerance ) );
    CHECK( square.y == Catch::Approx( -viewTS.y * reciprocal ).margin( g_tolerance ) );
    CHECK( wide.x == Catch::Approx( 4.f * square.x ).margin( g_tolerance ) );
    CHECK( wide.y == Catch::Approx( square.y ).margin( g_tolerance ) );

    // Depth 0.5 (u + v): the ray reaches the field where L = 0.5 (u0 + v0) + 0.5 (sx + sy) L.
    const float2 uv( 0.3f, 0.4f );
    for ( const float2& shift : { square, wide } )
    {
        const F32 analytic = 0.5f * ( uv.x + uv.y ) / ( 1.f - 0.5f * ( shift.x + shift.y ) );
        const ParallaxHit hit = March( &PlaneField, MakeRay( uv, shift, 16 ) );
        CHECK( hit._t == Catch::Approx( analytic ).margin( g_tolerance ) );
    }
    const ParallaxHit squareHit = March( &PlaneField, MakeRay( uv, square, 16 ) );
    const ParallaxHit wideHit = March( &PlaneField, MakeRay( uv, wide, 16 ) );
    CHECK( ( wideHit._uv.x - uv.x ) / ( squareHit._uv.x - uv.x ) != Catch::Approx( 1.f ).margin( 0.1f ) );
}

TEST_CASE( "Depth offset, curvature conversion and UV bounds follow their formulas", "[parallax][math]" )
{
    const float3 px( 0.04f, 0.f, 0.f );
    const float3 py( 0.f, 0.02f, 0.f );
    const float2 dx( -0.01f, 0.f );
    const float2 dy( 0.f, 0.01f );
    CHECK( ParallaxMathFixture::parallaxDepthMetres( dx, dy, px, py, 0.1f ) == Catch::Approx( 0.2f ) );
    CHECK( ParallaxMathFixture::parallaxDepthMetres( dx, dy, px, px, 0.1f ) == 0.f );
    CHECK( ParallaxDepthOffsetView( 0.5f, 0.2f, float3( 0.f, 0.f, 1.f ) ) == Catch::Approx( 0.1f ) );
    CHECK( ParallaxDepthOffsetView( 0.5f, 0.2f, float3( 0.6f, 0.f, 0.8f ) ) == Catch::Approx( 0.125f ) );
    CHECK( ParallaxDepthOffsetView( 1.f, 0.2f, float3( 1.f, 0.f, 0.f ) ) == Catch::Approx( 4.f ) );
    CHECK( ParallaxDepthOffsetView( 0.f, 0.2f, float3( 1.f, 0.f, 0.f ) ) == 0.f );
    // A back-facing z offsets like its mirror image, matching ParallaxShiftUV.
    CHECK( ParallaxDepthOffsetView( 0.5f, 0.2f, float3( 0.6f, 0.f, -0.8f ) ) == Catch::Approx( 0.125f ) );

    const float3 x( 1.f, 0.f, 0.f );
    const float3 y( 0.f, 1.f, 0.f );
    const float3 zero( 0.f );
    const float2 du( -1.f, 1.f );
    const float2 dv( 1.f, 1.f );
    const auto curvatureFor = [&du, &dv, &x, &y]( float3 nx, float3 ny )
    {
        return ParallaxMathFixture::parallaxSurfaceCurvature( du,      //dx
                                                              dv,      //dy
                                                              x,       //px
                                                              y,       //py
                                                              nx,      //nx
                                                              ny,      //ny
                                                              -2.f,    //det
                                                              0.1f );  //depth
    };
    const float3 cylinder = curvatureFor( x, zero );
    CHECK( cylinder.x + cylinder.y + cylinder.z == Catch::Approx( 0.f ) );
    CHECK( cylinder.x + cylinder.y - cylinder.z == Catch::Approx( 5.f ) );
    using ParallaxMathFixture::parallaxDirectionalDrop;
    using ParallaxMathFixture::parallaxGrazingScale;
    const float2 axis( 1.f, 1.f );
    const float2 across( 1.f, -1.f );
    CHECK( parallaxGrazingScale( 0.1f, parallaxDirectionalDrop( cylinder, axis ) ) == Catch::Approx( 0.1f ) );
    CHECK( parallaxGrazingScale( 0.1f, parallaxDirectionalDrop( cylinder, across ) ) == Catch::Approx( 1.f ) );
    CHECK( parallaxGrazingScale( 0.1f, 0.125f ) == Catch::Approx( 0.55f ) );
    const float3 saddle( 0.f, 0.f, 1.f );
    CHECK( parallaxGrazingScale( 0.1f, parallaxDirectionalDrop( saddle, across ) ) == Catch::Approx( 0.1f ) );
    CHECK( parallaxGrazingScale( 0.1f, parallaxDirectionalDrop( saddle, axis ) ) == Catch::Approx( 1.f ) );
    const float3 ball = curvatureFor( x * 0.5f, y * 0.5f );
    CHECK( ball.x + ball.y + ball.z == Catch::Approx( 2.5f ) );
    CHECK( curvatureFor( zero, zero ) == zero );

    // A sphere of radius 1 m with 0.1 m of relief over a surface that spans 1 m of UV.
    const float2 curvature = ParallaxCurvatureToRay( float2( 1.f, 0.5f ), float2( 1.f, 2.f ), 0.1f );
    CHECK( curvature.x == Catch::Approx( 5.f ) );
    CHECK( curvature.y == Catch::Approx( 10.f ) );
    const float2 flat = ParallaxCurvatureToRay( float2( 0.f, 0.f ), float2( 1.f, 1.f ), 0.1f );
    CHECK( flat.x == 0.f );
    CHECK( flat.y == 0.f );

    const float4 bounds( 0.25f, 0.5f, 0.75f, 1.f );
    CHECK( ParallaxInsideUVBounds( float2( 0.5f, 0.75f ), bounds ) );
    CHECK( ParallaxInsideUVBounds( float2( 0.25f, 0.5f ), bounds ) );
    CHECK( ParallaxInsideUVBounds( float2( 0.75f, 1.f ), bounds ) );
    CHECK_FALSE( ParallaxInsideUVBounds( float2( 0.24f, 0.75f ), bounds ) );
    CHECK_FALSE( ParallaxInsideUVBounds( float2( 0.5f, 0.49f ), bounds ) );
    CHECK_FALSE( ParallaxInsideUVBounds( float2( 0.76f, 0.75f ), bounds ) );
    CHECK_FALSE( ParallaxInsideUVBounds( float2( 0.5f, 1.01f ), bounds ) );
}

TEST_CASE( "A ray leaving the UV bounds before it hits is clipped only when the flag is set", "[parallax][math]" )
{
    constexpr int steps = 16;
    const float2 shift( 0.4f, 0.f );

    // Depth 0.5: the ray from u = 0.9 leaves [0, 1] at depth 0.25, before it can hit.
    const ParallaxHit clipped = March( &FlatHalfDepth, MakeRay( float2( 0.9f, 0.5f ), shift, steps, PARALLAX_FLAG_CLIP_UV ) );
    CHECK( clipped._clipped );
    CHECK( clipped._t >= 0.25f );
    CHECK( clipped._t <= 0.25f + 1.f / to_F32( steps ) + g_tolerance );
    CHECK( clipped._uv.x > 1.f );

    const ParallaxHit unflagged = March( &FlatHalfDepth, MakeRay( float2( 0.9f, 0.5f ), shift, steps ) );
    CHECK_FALSE( unflagged._clipped );
    CHECK( unflagged._t == Catch::Approx( 0.5f ).margin( g_tolerance ) );

    // From u = 0.5 the ray hits at u = 0.7, inside the bounds.
    const ParallaxHit inside = March( &FlatHalfDepth, MakeRay( float2( 0.5f, 0.5f ), shift, steps, PARALLAX_FLAG_CLIP_UV ) );
    CHECK_FALSE( inside._clipped );
    CHECK( inside._t == Catch::Approx( 0.5f ).margin( g_tolerance ) );

    // A sub-rectangle of the sheet: bounds are in the caller's UV space.
    ParallaxRay cell = MakeRay( float2( 0.3f, 0.3f ), float2( 0.f, -0.4f ), steps, PARALLAX_FLAG_CLIP_UV );
    cell._uvBounds = float4( 0.25f, 0.25f, 0.5f, 0.5f );
    const ParallaxHit leftCell = March( &FlatHalfDepth, cell );
    CHECK( leftCell._clipped );
    CHECK( leftCell._uv.y < 0.25f );

    // One step that ends outside the bounds: the hit at depth 0.5 (u = 0.95) comes before the exit at depth 0.6.
    const ParallaxHit hitBeforeExit = March( &FlatHalfDepth, MakeRay( float2( 0.7f, 0.5f ), float2( 0.5f, 0.f ), 1, PARALLAX_FLAG_CLIP_UV ) );
    CHECK_FALSE( hitBeforeExit._clipped );
    CHECK( hitBeforeExit._t == Catch::Approx( 0.5f ).margin( g_tolerance ) );
    CHECK( hitBeforeExit._uv.x == Catch::Approx( 0.95f ).margin( g_tolerance ) );

    // One step whose exit at depth 0.25 comes before the hit at depth 0.5 still clips.
    const ParallaxHit exitBeforeHit = March( &FlatHalfDepth, MakeRay( float2( 0.9f, 0.5f ), shift, 1, PARALLAX_FLAG_CLIP_UV ) );
    CHECK( exitBeforeHit._clipped );
}

TEST_CASE( "A curved surface clips the ray where it leaves a sphere and hits the relief where it does not", "[parallax][math]" )
{
    constexpr int steps = 32;
    constexpr U32 flags = PARALLAX_FLAG_CURVED;
    const float2 shift( 0.5f, 0.f );

    // The quadric drops cu * (shift.x L)^2 below the tangent plane, so a ray at depth L is back above it when
    // L < cu * shift.x^2 * L^2, which is past L = 1 / (cu * shift.x^2).
    const float2 sphere = ParallaxCurvatureToRay( float2( 1.f, 1.f ), float2( 1.f, 1.f ), 0.1f );
    ParallaxRay exits = MakeRay( float2( 0.5f, 0.5f ), shift, steps, flags );
    exits._curvature = float3( sphere.x, sphere.y, 0.f );
    const F32 exitDepth = 1.f / ( sphere.x * shift.x * shift.x );
    REQUIRE( exitDepth == Catch::Approx( 0.8f ) );
    const ParallaxHit leaves = March( &FlatDeep, exits );
    CHECK( leaves._clipped );
    CHECK( leaves._t >= exitDepth - g_tolerance );
    CHECK( leaves._t <= exitDepth + 1.f / to_F32( steps ) + g_tolerance );

    // A gentler sphere keeps the ray inside until the relief at depth 0.4 plus the curved drop: 0.5 L^2 - L + 0.4 = 0.
    ParallaxRay stays = MakeRay( float2( 0.5f, 0.5f ), shift, steps, flags );
    stays._curvature = float3( 2.f, 0.f, 0.f );
    const F32 analytic = 1.f - std::sqrt( 1.f - 4.f * 0.5f * 0.4f );
    const ParallaxHit hits = March( &FlatDepth0p4, stays );
    CHECK_FALSE( hits._clipped );
    CHECK( std::abs( hits._t - analytic ) <= 1.f / to_F32( steps ) );

    ParallaxRay distant = stays;
    distant._steps = 1;
    CHECK_FALSE( March( &FlatDepth0p4, distant )._clipped );

    distant._steps = 3;
    CHECK_FALSE( March( &FlatHalfDepth, distant )._clipped );

    // k = 0.3. The ray stays in the groove until it reaches the far wall at t = 2.5.
    ParallaxRay groove = MakeRay( float2( 0.f ), float2( 0.25f, 0.f ), 24, flags );
    groove._curvature = float3( 4.8f, 0.f, 0.f );
    const auto farWall = []( const float2& uv ) -> F32 { return uv.x >= 0.625f ? 0.7f : 0.f; };
    const ParallaxHit wall = March( farWall, groove );
    CHECK_FALSE( wall._clipped );
    CHECK( wall._t > 2.f );

    // The curvature is ignored without the flag.
    ParallaxRay flatSurface = stays;
    flatSurface._flags = 0u;
    const ParallaxHit flatHit = March( &FlatDepth0p4, flatSurface );
    CHECK_FALSE( flatHit._clipped );
    CHECK( flatHit._t == Catch::Approx( 0.4f ).margin( g_tolerance ) );

    // A concave surface (negative curvature) never leaves it and hits earlier than the flat one.
    ParallaxRay concave = stays;
    concave._curvature = float3( -2.f, 0.f, 0.f );
    const ParallaxHit concaveHit = March( &FlatDepth0p4, concave );
    CHECK_FALSE( concaveHit._clipped );
    CHECK( concaveHit._t < 0.4f );

    // Without the curved flag the same ray resolves at its last step, even over a height just below the floor.
    const ParallaxHit floorHit = March( &BelowFloor, MakeRay( float2( 0.5f, 0.5f ), float2( 1.f, 0.f ), 4 ) );
    CHECK_FALSE( floorHit._clipped );
    CHECK( floorHit._t == Catch::Approx( 1.f ).margin( g_tolerance ) );

    // A curved surface that meets the ray exactly at the deepest layer is a hit: twelve accumulated steps of 1/12 would
    // stop just short of depth 1 and report a miss.
    ParallaxRay touches = MakeRay( float2( 0.5f, 0.5f ), float2( 1.f, 0.f ), 12, flags );
    touches._curvature = float3( 0.25f, 0.f, 0.f );
    const ParallaxHit touchHit = March( &StepField, touches );
    CHECK_FALSE( touchHit._clipped );
    CHECK( touchHit._t == Catch::Approx( 1.f ).margin( g_tolerance ) );

    // A surface that stays below the ray for the whole march is a miss, not a hit at the last step.
    ParallaxRay passes = MakeRay( float2( 0.5f, 0.5f ), float2( 1.f, 0.f ), 4, flags );
    passes._curvature = float3( 0.5f, 0.f, 0.f );
    const ParallaxHit misses = March( &FlatDeep, passes );
    CHECK( misses._clipped );
    CHECK( misses._t == Catch::Approx( 2.f ) );

    // Even black texels are inside a gently curved silhouette.
    stays._curvature = float3( 0.04f, 0.f, 0.f );
    const ParallaxHit deep = March( &FlatDeep, stays );
    CHECK_FALSE( deep._clipped );
    CHECK( deep._t == Catch::Approx( 2.f / ( 1.f + std::sqrt( 0.96f ) ) ) );
}

TEST_CASE( "The shadow march returns 1 for a flat field and 0 behind a wall", "[parallax][math]" )
{
    constexpr int steps = 8;
    g_heightFunction = &FlatSurface;
    {
        const ParallaxRay ray = MakeRay( float2( 0.3f, 0.5f ), float2( 0.2f, 0.f ), 16 );
        const ParallaxHit hit = FieldMarch( ray );
        CHECK( FieldShadow( ray, hit, float2( -0.4f, 0.f ), steps ) == 1.f );
    }

    g_heightFunction = &FlatHalfDepth;
    {
        const ParallaxRay ray = MakeRay( float2( 0.3f, 0.5f ), float2( 0.2f, 0.f ), 16 );
        const ParallaxHit hit = FieldMarch( ray );
        REQUIRE( hit._t > 0.4f );
        ParallaxMathFixture::g_heightSamples = 0u;
        CHECK( FieldShadow( ray, hit, float2( -0.4f, 0.f ), steps ) == 1.f );
        CHECK( ParallaxMathFixture::g_heightSamples == steps - 1u );
    }

    // A wall in the next atlas cell cannot shadow this hit.
    g_heightFunction = &WallField;
    {
        ParallaxRay ray = MakeRay( float2( 0.3f, 0.5f ), float2( 0.f ), 16, PARALLAX_FLAG_CLIP_UV );
        ray._uvBounds = float4( 0.f, 0.f, 0.34f, 1.f );
        const ParallaxHit hit = FieldMarch( ray );
        CHECK( FieldShadow( ray, hit, float2( -0.4f, 0.f ), steps ) == 1.f );
    }

    // The floor is at depth 0.8. The light is towards +u, where a full-height wall stands from u = 0.35.
    g_heightFunction = &WallField;
    {
        const ParallaxRay ray = MakeRay( float2( 0.3f, 0.5f ), float2( 0.f, 0.f ), 16 );
        const ParallaxHit hit = FieldMarch( ray );
        REQUIRE( hit._t == Catch::Approx( 0.8f ).margin( g_tolerance ) );
        CHECK( FieldShadow( ray, hit, float2( -0.4f, 0.f ), steps ) == 0.f );
        CHECK( FieldShadow( ray, hit, float2( 0.4f, 0.f ), steps ) == 1.f );
        CHECK( FieldShadow( ray, hit, float2( -0.4f, 0.f ), 0 ) == 1.f );
    }

    // A curved surface over a flat field has no occluder, so it stays fully lit.
    g_heightFunction = &FlatDepth0p4;
    {
        ParallaxRay ray = MakeRay( float2( 0.5f, 0.5f ), float2( 0.5f, 0.f ), 32, PARALLAX_FLAG_CURVED );
        ray._curvature = float3( 2.f, 0.f, 0.f );
        const ParallaxHit hit = FieldMarch( ray );
        REQUIRE_FALSE( hit._clipped );
        REQUIRE( hit._t > 0.5f );
        CHECK( FieldShadow( ray, hit, float2( 0.5f, 0.f ), steps ) == 1.f );
        CHECK( FieldShadow( ray, hit, float2( -0.5f, 0.f ), steps ) == 1.f );
    }

    // A wall only 0.3 deep shadows partially.
    g_heightFunction = &LowWallField;
    {
        const ParallaxRay ray = MakeRay( float2( 0.3f, 0.5f ), float2( 0.f, 0.f ), 16 );
        const ParallaxHit hit = FieldMarch( ray );
        const F32 visibility = FieldShadow( ray, hit, float2( -0.4f, 0.f ), steps );
        CHECK( visibility > 0.f );
        CHECK( visibility < 1.f );
    }
}

TEST_CASE( "Planar visibility agrees with a full shadow ray on a zero-curvature surface", "[parallax][math]" )
{
    g_heightFunction = &NoiseField;
    for ( int sample = 0; sample < 128; ++sample )
    {
        const float2 uv( 0.1f + 0.006f * to_F32( sample ), 0.45f );
        const ParallaxRay planar = MakeRay( uv, float2( 0.04f, -0.02f ), 16 );
        const ParallaxHit hit = FieldMarch( planar );
        ParallaxRay full = planar;
        full._flags |= PARALLAX_FLAG_CURVED;
        for ( const int steps : { 3, 6 } )
        {
            const float2 shift( -0.08f, 0.18f );
            CHECK( FieldShadow( planar, hit, shift, steps ) ==
                   Catch::Approx( FieldShadow( full, hit, shift, steps ) ).margin( 1e-6f ) );
        }
    }
}

TEST_CASE( "The march and shadow march are deterministic", "[parallax][math]" )
{
    const float3 viewTS = Normalized( float3( 0.4f, -0.3f, 0.5f ) );
    const float2 shift = ParallaxShiftUV( viewTS, float2( 1.f, 1.f ), 0.1f );
    const ParallaxRay ray = MakeRay( float2( 0.45f, 0.5f ), shift, 24 );
    g_heightFunction = &NoiseField;
    const ParallaxHit first = FieldMarch( ray );
    const F32 firstShadow = FieldShadow( ray, first, float2( 0.1f, -0.2f ), 8 );
    for ( int i = 0; i < 8; ++i )
    {
        const ParallaxHit again = FieldMarch( ray );
        CHECK( BitEqual( again._uv.x, first._uv.x ) );
        CHECK( BitEqual( again._uv.y, first._uv.y ) );
        CHECK( BitEqual( again._t, first._t ) );
        CHECK( again._clipped == first._clipped );
        CHECK( BitEqual( FieldShadow( ray, again, float2( 0.1f, -0.2f ), 8 ), firstShadow ) );
    }
}

}
