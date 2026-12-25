// Copyright (c) 2026 DIVIDE-Studio

#ifndef _MESH_PARALLAX_FRAG_
#define _MESH_PARALLAX_FRAG_

#define PARALLAX_HEIGHT_ARRAY texHeight
#include "parallax.frag"

#if defined( SURFACE_RELIEF_SHADOW )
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

#if defined( POM_CLIP_UV ) || defined( POM_CURVATURE )
bool g_meshClipped = false;
#endif
#if defined( POM_DEPTH_OFFSET )
float g_meshDepthOffset = 0.f;
#endif

// Express the hit as a screen offset. Each slot projects it through its own
// gradients, including UV1 and affine transforms, without differentiating the hit.
vec2 g_meshHitPixels = vec2( 0.f );

vec2 meshHitPixels( vec2 uv, vec3 positionWV, vec3 normalWV, float scale )
{
    const vec2 dx = dFdx( uv );
    const vec2 dy = dFdy( uv );
    vec3 px = dFdx( positionWV );
    vec3 py = dFdy( positionWV );
#if defined( POM_CURVATURE )
    const vec3 nx = dFdx( normalWV );
    const vec3 ny = dFdy( normalWV );
#endif
#if defined( POM_CLIP_UV )
    const vec4 bounds = vec4( 0.f, 0.f, 1.f, 1.f );
    if ( dvd_ParallaxQuality != 0 && !ParallaxInsideUVBounds( uv, bounds ) )
    {
        g_meshClipped = true;
        return vec2( 0.f );
    }
#endif
    const bool high = dvd_ParallaxQuality == 2;
    const float distanceToEye = length( positionWV );
    const float fade = ParallaxDistanceFade( distanceToEye, high ? 6.f : 3.f, high ? 20.f : 10.f );
    const float det = dx.x * dy.y - dx.y * dy.x;
    if ( dvd_ParallaxQuality == 0 || fade <= 0.f || scale <= 0.f || distanceToEye <= 0.f ||
         abs( det ) <= 1e-5f * length( dx ) * length( dy ) )
    {
        return vec2( 0.f );
    }

#if defined( POM_CURVATURE )
    // Use the smooth tangent plane so the ray moves continuously across facets.
    const vec3 normal = normalWV * inversesqrt( max( dot( normalWV, normalWV ), 1e-12f ) );
    px -= normal * dot( normal, px );
    py -= normal * dot( normal, py );
#endif
    const vec3 viewTS = surfaceParallaxView( dx, dy, px, py, -positionWV / distanceToEye );
    if ( viewTS.z <= 0.f )
    {
        return vec2( 0.f );
    }
    float relief = scale * fade;
    float grazing = smoothstep( 0.f, 0.25f, viewTS.z );
#if defined( POM_CURVATURE )
    // Fading at the outline would leave an uncut rim around the silhouette.
    const float depth = parallaxDepthMetres( dx, dy, px, py, relief );
    const vec3 curvature = parallaxSurfaceCurvature( dx,       //dx
                                                    dy,       //dy
                                                    px,       //px
                                                    py,       //py
                                                    nx,       //nx
                                                    ny,       //ny
                                                    det,      //det
                                                    depth );  //depth
    const bool curved = curvature.x > 0.f || curvature.y > 0.f ||
                        curvature.z * curvature.z > 4.f * curvature.x * curvature.y;
    const vec2 shift = ParallaxShiftUV( viewTS, vec2( 1.f ), relief );
    grazing = parallaxGrazingScale( grazing, parallaxDirectionalDrop( curvature, shift ) );
#endif
    relief *= grazing;
    ParallaxRay ray;
    ray._uvBounds  = vec4( 0.f );
    ray._uv        = uv;
    ray._dUVdx     = dx;
    ray._dUVdy     = dy;
    ray._shift     = ParallaxShiftUV( viewTS, vec2( 1.f ), relief );
    ray._curvature = vec3( 0.f );
    ray._steps     = ParallaxStepCount( viewTS.z, fade, high ? 6 : 3, high ? 24 : 10 );
    ray._flags     = high ? PARALLAX_FLAG_REFINE : 0u;
#if defined( POM_CLIP_UV )
    ray._uvBounds = bounds;
    ray._flags |= PARALLAX_FLAG_CLIP_UV;
#endif
#if defined( POM_CURVATURE )
    if ( curved )
    {
        // The coefficients are normalised by the unfaded depth.
        ray._curvature = curvature / max( grazing, 1e-6f );
        ray._flags |= PARALLAX_FLAG_CURVED;
    }
#endif
    const ParallaxHit hit = ParallaxMarch( ray );
#if defined( MATERIAL_DEBUG_VIEWS )
    if ( ray._steps > 0 )
    {
        recordReliefWork( 1 );
        recordReliefHit( hit._t );
    }
#endif
#if defined( POM_CLIP_UV ) || defined( POM_CURVATURE )
    g_meshClipped = hit._clipped;
#endif
#if defined( POM_DEPTH_OFFSET )
    const float metres = parallaxDepthMetres( dx, dy, px, py, relief );
    g_meshDepthOffset = ParallaxDepthOffsetView( hit._t, metres, viewTS );
#endif
#if defined( SURFACE_RELIEF_SHADOW )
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
