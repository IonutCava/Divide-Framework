// Copyright (c) 2026 DIVIDE-Studio

#ifndef _DECAL_PARALLAX_FRAG_
#define _DECAL_PARALLAX_FRAG_

// A separate hook keeps the receiver's height sampler independent of the projected layer.
float g_decalHeightLayer;
#define PARALLAX_MARCH_NAME decalMarch
#define PARALLAX_SHADOW_NAME decalShadow
#define PARALLAX_SAMPLE_HEIGHT(UV, DX, DY) textureGrad(decalNormalArray, vec3(UV, g_decalHeightLayer), DX, DY).a
#include "parallaxMarch.cmn"

#if defined( DECAL_RELIEF_SHADOW )
ParallaxRay g_decalRay;
float g_decalScale;

vec2 decalLightVisibility( ParallaxHit hit, vec2 cellSize, vec3 px, vec3 py, vec3 receiver )
{
    vec2 visibility = vec2( 1.f );
    for ( uint i = 0u; i < min( 2u, DIRECTIONAL_LIGHT_COUNT ); ++i )
    {
        const vec3 lightW = normalize( mat3( dvd_InverseViewMatrix ) * -dvd_LightSource[i]._directionWV.xyz );
        if ( dot( receiver, lightW ) <= 0.f )
        {
            continue;
        }
        const vec3 lightTS = decalParallaxView( g_decalRay._dUVdx, //dx
                                               g_decalRay._dUVdy, //dy
                                               cellSize,          //cellSize
                                               px,                //px
                                               py,                //py
                                               lightW );          //eye
        if ( lightTS.z > 0.f )
        {
            const vec2 shift = ParallaxShiftUV( lightTS, vec2( 1.f ), g_decalScale );
            visibility[i] = decalShadow( g_decalRay, hit, shift, dvd_ParallaxQuality == 2 ? 6 : 3 );
        }
    }
    return visibility;
}
#endif

ParallaxHit decalParallaxHit( vec2 uv,
                              vec2 dx,
                              vec2 dy,
                              vec4 cell,
                              vec4 settings,
                              vec3 px,
                              vec3 py,
                              vec3 toEye,
                              float distanceToEye,
                              uint layer,
                              bool hasColour,
                              bool hasSurface,
                              int quality )
{
    const ParallaxHit flatHit = ParallaxHit( uv, 0.f, false );
    const bool high = quality == 2;
    const float limit = high ? 20.f : 10.f;
    const float endDistance = settings.y > 0.f ? min( settings.y, limit ) : limit;
    if ( distanceToEye >= endDistance || distanceToEye <= 0.f || settings.x <= 0.f ||
         any( lessThanEqual( cell.xy, vec2( 0.f ) ) ) )
    {
        return flatHit;
    }

    // Work in box coordinates so atlas layout cannot change the physical relief.
    const vec3 viewTS = decalParallaxView( dx,                      //dx
                                           dy,                      //dy
                                           cell.xy,                 //cellSize
                                           px,                      //px
                                           py,                      //py
                                           toEye / distanceToEye ); //eye
    const float fade = ParallaxDistanceFade( distanceToEye, endDistance * 0.6f, endDistance );
    const float scale = settings.x * fade * smoothstep( 0.f, 0.25f, viewTS.z );
    if ( scale <= 0.f )
    {
        return flatHit;
    }

    const int maximum = clamp( int( settings.w ), 1, high ? 32 : 10 );
    const int minimum = clamp( int( settings.z ), 1, min( maximum, high ? 32 : 4 ) );
    ParallaxRay ray;
    ray._uvBounds = vec4( 0.f, 0.f, 1.f, 1.f );
    if ( any( lessThan( cell.xy, vec2( 1.f ) ) ) )
    {
        // The march samples at the exit point. Reserve half a texel even under magnification,
        // plus room for the filtered footprint as the cell recedes.
        const float normalWidth = float( textureSize( decalNormalArray, 0 ).x );
        const float width = hasColour ? min( normalWidth, float( textureSize( decalColourArray, 0 ).x ) ) : normalWidth;
        const float surfaceWidth = hasSurface ? float( textureSize( decalSurfaceArray, 0 ).x ) : width;
        const float inset = decalParallaxInset( width, surfaceWidth, max( length( dx ), length( dy ) ) );
        ray._uvBounds = decalParallaxBounds( cell, inset );
        if ( any( greaterThanEqual( ray._uvBounds.xy, ray._uvBounds.zw ) ) ||
             !ParallaxInsideUVBounds( uv, ray._uvBounds ) )
        {
            return ParallaxHit( uv, 0.f, true );
        }
    }
    ray._uv = uv;
    ray._dUVdx = dx;
    ray._dUVdy = dy;
    ray._shift = ParallaxShiftUV( viewTS, vec2( 1.f ), scale );
    ray._curvature = vec3( 0.f );
    ray._steps = ParallaxStepCount( viewTS.z, fade, minimum, maximum );
    ray._flags = PARALLAX_FLAG_CLIP_UV | ( high ? PARALLAX_FLAG_REFINE : 0u );
    g_decalHeightLayer = float( layer );
#if defined( DECAL_RELIEF_SHADOW )
    g_decalRay = ray;
    g_decalScale = scale;
#endif
    const ParallaxHit hit = decalMarch( ray );
#if defined( MATERIAL_DEBUG_VIEWS )
    if ( ray._steps > 0 )
    {
        recordReliefWork( 0 );
    }
#endif
    return hit;
}

#endif //_DECAL_PARALLAX_FRAG_
