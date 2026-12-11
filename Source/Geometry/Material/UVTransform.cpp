// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/UVTransform.h"

namespace Divide
{

namespace
{
    // Assimp's TextureTransformStep skipped rotations up to half a degree (AI_TT_ROTATION_EPSILON)
    constexpr D64 g_assimpRotationEpsilon = 0.5 * M_PI / 180.0;
}

bool UVTransform::isIdentity() const noexcept
{
    return _offset.x == 0.f && _offset.y == 0.f &&
           _scale.x == 1.f && _scale.y == 1.f &&
           _rotation == 0.f;
}

bool UVTransform::operator==( const UVTransform& other ) const noexcept
{
    return _offset.x == other._offset.x && _offset.y == other._offset.y &&
           _scale.x == other._scale.x && _scale.y == other._scale.y &&
           _rotation == other._rotation;
}

UVAffine ToAffine( const UVTransform& transform ) noexcept
{
    const D64 c = std::cos( to_D64( transform._rotation ) );
    const D64 s = std::sin( to_D64( transform._rotation ) );
    const D64 sx = to_D64( transform._scale.x );
    const D64 sy = to_D64( transform._scale.y );
    const D64 ox = to_D64( transform._offset.x );
    const D64 oy = to_D64( transform._offset.y );

    // glTF: uv' = T * R * S * uv with R = [c s; -s c] (row-major), evaluated with V flipped on input and output
    UVAffine ret{};
    ret._row0.set( to_F32( sx * c ), to_F32( -sy * s ), to_F32( ox + sy * s ) );
    ret._row1.set( to_F32( sx * s ), to_F32( sy * c ), to_F32( 1.0 - oy - sy * c ) );
    return ret;
}

F32 RotationDegrees( const UVTransform& transform ) noexcept
{
    return to_F32( to_D64( transform._rotation ) * 180.0 / M_PI );
}

UVTransform UVTransformFromAssimpGLTF( const float2& translation, const float2& scaling, const F32 rotation ) noexcept
{
    const D64 r = -to_D64( rotation );
    const D64 c = std::cos( r );
    const D64 s = std::sin( r );
    const D64 sx = to_D64( scaling.x );
    const D64 sy = to_D64( scaling.y );

    UVTransform ret{};
    ret._scale = scaling;
    ret._rotation = -rotation;
    ret._offset.set( to_F32( to_D64( translation.x ) - 0.5 * sx * (1.0 - c + s) ),
                     to_F32( 1.0 - sy + 0.5 * sy * (s + c - 1.0) - to_D64( translation.y ) ) );
    return ret;
}

bool UVTransformFromAssimp( const float2& translation, const float2& scaling, const F32 rotation, UVTransform& transformOut ) noexcept
{
    // TextureTransformStep::PreProcessUVTransform: it subtracts whole multiples of pi (not 2 pi) from angles past a full turn,
    // moves negative angles up by 4 pi, then rotates only past half a degree
    D64 theta = to_D64( rotation );
    if ( rotation != 0.f )
    {
        const I32 turns = to_I32( rotation / to_F32( M_PI * 2.0 ) );
        theta -= turns * M_PI;
        if ( theta < 0.0 )
        {
            theta += M_PI * 4.0;
        }
    }
    if ( theta <= g_assimpRotationEpsilon )
    {
        theta = 0.0;
    }

    const D64 sx = to_D64( scaling.x );
    const D64 sy = to_D64( scaling.y );
    const D64 c = std::cos( theta );
    const D64 s = std::sin( theta );

    // The bake: uv' = C + S * R(theta) * (uv + t - C), with C = (0.5, 0.5) and R(theta) = [c -s; s c] (aiMatrix3x3::RotationZ)
    const D64 tx = to_D64( translation.x ) - 0.5;
    const D64 ty = to_D64( translation.y ) - 0.5;
    const D64 bx = 0.5 + sx * (c * tx - s * ty);
    const D64 by = 0.5 + sy * (s * tx + c * ty);

    // ToAffine's linear part is R(theta) * S, which equals S * R(theta) when theta is zero or the scale is uniform
    transformOut._scale = scaling;
    transformOut._rotation = to_F32( theta );
    transformOut._offset.set( to_F32( bx - sy * s ), to_F32( 1.0 - sy * c - by ) );

    return theta == 0.0 || scaling.x == scaling.y;
}

} //namespace Divide
