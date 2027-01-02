// Copyright (c) 2026 DIVIDE-Studio

#ifndef _SURFACE_SHADOW_FRAG_
#define _SURFACE_SHADOW_FRAG_

// The primary march supplies the height hook, its original gradients and the
// effective displacement scale. Zero also covers pixels that skipped the ray.
ParallaxRay g_surfaceRay;
ParallaxHit g_surfaceHit;
float g_reliefScale = 0.f;
// Raise this with the relief depth to keep the spacing between shadow samples.
float g_shadowStepScale = 1.f;

float surfaceShadow( vec3 lightWV )
{
    if ( !dvd_ParallaxSelfShadow || g_reliefScale <= 0.f || g_surfaceHit._t <= 0.f )
    {
        return 1.f;
    }

    const vec3 lightTS = surfaceLightTS( lightWV );
    if ( lightTS.z <= 0.f )
    {
        return 1.f;
    }

    const vec2 shift = ParallaxShiftUV( lightTS, vec2( 1.f ), g_reliefScale );
    const int  steps = int( ( dvd_ParallaxQuality == 2 ? 6.f : 3.f ) * g_shadowStepScale + 0.5f );
    return SURFACE_SHADOW_MARCH( g_surfaceRay, g_surfaceHit, shift, steps );
}

#undef SURFACE_SHADOW_MARCH
#endif // _SURFACE_SHADOW_FRAG_
