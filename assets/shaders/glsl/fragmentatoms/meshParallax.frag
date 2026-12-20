// Copyright (c) 2026 DIVIDE-Studio

#ifndef _MESH_PARALLAX_FRAG_
#define _MESH_PARALLAX_FRAG_

#define PARALLAX_HEIGHT_ARRAY texHeight
#include "parallax.frag"

// Express the hit as a screen offset. Each slot projects it through its own
// gradients, including UV1 and affine transforms, without differentiating the hit.
vec2 g_meshHitPixels = vec2( 0.f );

vec2 meshHitPixels( vec2 uv, vec3 positionWV, float scale )
{
    const vec2 dx = dFdx( uv );
    const vec2 dy = dFdy( uv );
    const vec3 px = dFdx( positionWV );
    const vec3 py = dFdy( positionWV );
    const bool high = dvd_ParallaxQuality == 2;
    const float distanceToEye = length( positionWV );
    const float fade = ParallaxDistanceFade( distanceToEye, high ? 6.f : 3.f, high ? 20.f : 10.f );
    const float det = dx.x * dy.y - dx.y * dy.x;
    if ( dvd_ParallaxQuality == 0 || fade <= 0.f || scale <= 0.f || distanceToEye <= 0.f ||
         abs( det ) <= 1e-5f * length( dx ) * length( dy ) )
    {
        return vec2( 0.f );
    }

    const vec3 u = ( px * dy.y - py * dx.y ) * sign( det );
    // Avoid squaring the UV determinant in the normal on very large surfaces.
    const vec3 n = cross( px, py ) * sign( det );
    if ( dot( n, n ) <= 0.f || dot( u, u ) <= 0.f )
    {
        return vec2( 0.f );
    }
    const vec3 eye = -positionWV / distanceToEye;
    const vec3 tangent = normalize( u );
    const vec3 normal = normalize( n );
    const vec3 viewTS = vec3( dot( eye, tangent ), dot( eye, cross( normal, tangent ) ), abs( dot( eye, normal ) ) );
    ParallaxRay ray;
    ray._uvBounds  = vec4( 0.f );
    ray._uv        = uv;
    ray._dUVdx     = dx;
    ray._dUVdy     = dy;
    ray._shift     = ParallaxShiftUV( viewTS, vec2( 1.f ), scale * fade * smoothstep( 0.f, 0.25f, viewTS.z ) );
    ray._curvature = vec2( 0.f );
    ray._steps     = ParallaxStepCount( viewTS.z, fade, high ? 6 : 3, high ? 24 : 10 );
    ray._flags     = high ? PARALLAX_FLAG_REFINE : 0u;
    const vec2 delta = ParallaxMarch( ray )._uv - uv;
    return vec2( delta.x * dy.y - delta.y * dy.x, dx.x * delta.y - dx.y * delta.x ) / det;
}

vec4 sampleMeshSlot( sampler2DArray tex, vec3 uv )
{
    const vec2 dx = dFdx( uv.xy );
    const vec2 dy = dFdy( uv.xy );
    uv.xy += dx * g_meshHitPixels.x + dy * g_meshHitPixels.y;
    return textureGrad( tex, uv, dx, dy );
}
#endif //_MESH_PARALLAX_FRAG_
