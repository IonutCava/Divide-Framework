// Copyright (c) 2026 DIVIDE-Studio

#ifndef _MESH_PARALLAX_FRAG_
#define _MESH_PARALLAX_FRAG_

#define PARALLAX_HEIGHT_ARRAY texHeight
#include "parallax.frag"

#if defined( MESH_POM ) && !defined( PRE_PASS )
vec3 g_meshDxWV;
vec3 g_meshDyWV;
vec2 g_meshDxUV;
vec2 g_meshDyUV;
vec3 g_meshEyeWV;

vec3 surfaceLightTS( vec3 lightWV )
{
    // The projected view uses absolute facing. Reject lights on the opposite
    // side of the triangle before projecting them into that same frame.
    const vec3 normal = cross( g_meshDxWV, g_meshDyWV );
    if ( dot( normal, lightWV ) * dot( normal, g_meshEyeWV ) <= 0.f )
    {
        return vec3( 0.f );
    }
    return surfaceParallaxView( g_meshDxUV, g_meshDyUV, g_meshDxWV, g_meshDyWV, lightWV );
}

#define SURFACE_SHADOW_MARCH ParallaxShadow
#include "surfaceShadow.frag"
#endif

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

    const vec3 viewTS = surfaceParallaxView( dx, dy, px, py, -positionWV / distanceToEye );
    if ( viewTS.z <= 0.f )
    {
        return vec2( 0.f );
    }
    const float relief = scale * fade * smoothstep( 0.f, 0.25f, viewTS.z );
    ParallaxRay ray;
    ray._uvBounds  = vec4( 0.f );
    ray._uv        = uv;
    ray._dUVdx     = dx;
    ray._dUVdy     = dy;
    ray._shift     = ParallaxShiftUV( viewTS, vec2( 1.f ), relief );
    ray._curvature = vec2( 0.f );
    ray._steps     = ParallaxStepCount( viewTS.z, fade, high ? 6 : 3, high ? 24 : 10 );
    ray._flags     = high ? PARALLAX_FLAG_REFINE : 0u;
    const ParallaxHit hit = ParallaxMarch( ray );
#if defined( MESH_POM ) && !defined( PRE_PASS )
    g_meshDxWV    = px;
    g_meshDyWV    = py;
    g_meshDxUV    = dx;
    g_meshDyUV    = dy;
    g_meshEyeWV   = -positionWV;
    g_surfaceRay  = ray;
    g_surfaceHit  = hit;
    g_reliefScale = relief;
#endif
    const vec2 delta = hit._uv - uv;
    return meshParallaxPixels( delta, dx, dy, det );
}

vec4 sampleMeshSlot( sampler2DArray tex, vec3 uv )
{
    const vec2 dx = dFdx( uv.xy );
    const vec2 dy = dFdy( uv.xy );
    uv.xy += dx * g_meshHitPixels.x + dy * g_meshHitPixels.y;
    return textureGrad( tex, uv, dx, dy );
}
#endif //_MESH_PARALLAX_FRAG_
