// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Math/Headers/MathVectors.h"

namespace SkinMathFixture
{
    using namespace Divide;
    using vec3 = float3;

    inline F32 dot( const vec3& a, const vec3& b ) noexcept
    {
        return Divide::Dot( a, b );
    }

    inline vec3 cross( const vec3& a, const vec3& b ) noexcept
    {
        return Divide::Cross( a, b );
    }

#include "../../../Assets/Shaders/glsl/common/skinMath.cmn"
}

namespace SkinMathTests
{
using namespace Divide;
using namespace SkinMathFixture;

namespace
{
    constexpr F32 g_tolerance = 1e-5f;

    struct Skin
    {
        float3 _x, _y, _z;

        [[nodiscard]] float3 transform( const float3& v ) const noexcept { return _x * v.x + _y * v.y + _z * v.z; }
        [[nodiscard]] float3 normal( const float3& n ) const noexcept { return Normalized( SkinNormal( _x, _y, _z, n ) ); }
        [[nodiscard]] F32 orientation() const noexcept { return SkinOrientation( _x, _y, _z ); }
    };
}

TEST_CASE( "Skinned normals stay perpendicular to the surface", "[animation][shader_math]" )
{
    const float3 normal = Normalized( float3{ 1.f, 1.f, 0.f } );
    const float3 tangent = Normalized( float3{ 1.f, -1.f, 0.f } );
    const float3 bitangent{ 0.f, 0.f, 1.f };

    const Skin skins[] = {
        { { 2.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 1.f } },      // uneven scale
        { { 0.f, 0.01f, 0.f }, { -0.01f, 0.f, 0.f }, { 0.f, 0.f, 0.01f } }, // small scale with a rotation
        { { 1.f, 0.f, 0.f }, { 0.5f, 1.f, 0.f }, { 0.f, 0.f, 1.f } },     // shear
        { { -1.f, 0.f, 0.f }, { 0.f, 3.f, 0.f }, { 0.f, 0.f, 1.f } },     // mirror with uneven scale
    };
    for ( const Skin& skin : skins )
    {
        const float3 skinned = skin.normal( normal );
        CHECK_THAT( Dot( skinned, skin.transform( tangent ) ), Catch::Matchers::WithinAbs( 0.f, g_tolerance ) );
        CHECK_THAT( Dot( skinned, skin.transform( bitangent ) ), Catch::Matchers::WithinAbs( 0.f, g_tolerance ) );
        // The side the authored normal points to stays the outer side
        CHECK( Dot( skinned, skin.transform( normal ) ) > 0.f );
    }
}

TEST_CASE( "A mirroring skin flips the bitangent sign", "[animation][shader_math]" )
{
    const float3 normal{ 0.f, 0.f, 1.f };
    const float3 tangent{ 1.f, 0.f, 0.f };
    const float3 bitangent{ 0.f, 1.f, 0.f };

    const Skin mirror{ { -1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 1.f } };
    CHECK( mirror.orientation() == -1.f );
    CHECK( Skin{ tangent, bitangent, normal }.orientation() == 1.f );

    // What the lighting shader rebuilds must match the transformed bitangent
    const float3 rebuilt = Cross( mirror.normal( normal ), mirror.transform( tangent ) ) * mirror.orientation();
    CHECK( rebuilt.compare( mirror.transform( bitangent ), g_tolerance ) );
}

TEST_CASE( "A flattened skin still has a normal", "[animation][shader_math]" )
{
    const Skin flat{ { 1.f, 0.f, 0.f }, { 0.f, 1.f, 0.f }, { 0.f, 0.f, 0.f } };
    CHECK( flat.normal( { 0.f, 0.f, 1.f } ).compare( { 0.f, 0.f, 1.f }, g_tolerance ) );
    CHECK( flat.normal( { 1.f, 0.f, 0.f } ).compare( { 1.f, 0.f, 0.f }, g_tolerance ) );

    const Skin line{ { 0.f, 1.f, 0.f }, { 0.f, 0.f, 0.f }, { 0.f, 0.f, 0.f } };
    const Skin point{ { 0.f, 0.f, 0.f }, { 0.f, 0.f, 0.f }, { 0.f, 0.f, 0.f } };
    for ( const float3& normal : { WORLD_X_AXIS, WORLD_Y_AXIS, WORLD_Z_AXIS } )
    {
        CHECK_THAT( line.normal( normal ).length(), Catch::Matchers::WithinAbs( 1.f, g_tolerance ) );
        CHECK_THAT( point.normal( normal ).length(), Catch::Matchers::WithinAbs( 1.f, g_tolerance ) );
    }
}
}
