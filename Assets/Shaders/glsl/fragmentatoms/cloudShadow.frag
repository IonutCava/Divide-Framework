// Copyright (c) 2026 DIVIDE-Studio

#ifndef _CLOUD_SHADOW_FRAG_
#define _CLOUD_SHADOW_FRAG_

#include "sceneData.cmn"
#include "shadowStrength.cmn"

#if !defined(DISABLE_SHADOW_MAPPING)
DESCRIPTOR_SET_RESOURCE( PER_FRAME, CLOUD_SHADOW ) uniform sampler2D cloudShadowMap;
#endif //!DISABLE_SHADOW_MAPPING

// Share of the light the clouds shade that gets through them to a point of the world. toLightW is the direction to that
// light, the one the sky controls.
float getCloudShadowW( in vec3 positionW, in vec3 toLightW )
{
#if !defined(DISABLE_SHADOW_MAPPING)
    const float aboveClouds = max( positionW.y - dvd_cloudShadowHeight, 0.f );
    const float strength = dvd_cloudShadowStrength * Saturate( 1.f - aboveClouds / CLOUD_SHADOW_FADE_METRES );
    if ( strength > 0.f )
    {
        // Follow the ray towards the light up to the height in the clouds that the map's texels lie at
        const float climb = dvd_cloudShadowHeight + CLOUD_SHADOW_REFERENCE_METRES - positionW.y;
        const vec2 crossing = positionW.xz + toLightW.xz * (climb / toLightW.y);
        const float light = textureLod( cloudShadowMap, (crossing - dvd_cloudShadowOffset) / CLOUD_PATTERN_PERIOD, 0.f ).r;
        return SHADOW_VISIBILITY_WITH_STRENGTH( light, strength );
    }
#endif //!DISABLE_SHADOW_MAPPING
    return 1.f;
}

float getCloudShadow( in vec3 positionW, in vec3 toLightWV )
{
    return getCloudShadowW( positionW, mat3( dvd_InverseViewMatrix ) * toLightWV );
}

#endif //_CLOUD_SHADOW_FRAG_
