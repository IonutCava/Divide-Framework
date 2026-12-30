// Copyright (c) 2026 DIVIDE-Studio

#ifndef _CROWN_LIGHT_FRAG_
#define _CROWN_LIGHT_FRAG_

// The sky light is captured in the open. Between tree crowns less of it arrives, and it has met other leaves on its way.

#define CROWN_LIGHT_COLOUR vec3( 1.06f, 1.f, 0.78f ) // What leaves do to white light
#define CROWN_LIGHT_WEIGHTS vec3( 0.2126f, 0.7152f, 0.0722f )

// skyShare: how much of the light comes straight from the sky
vec3 getCrownIrradiance( in vec3 flatAmbient, in vec3 skyIrradiance, in float skyShare )
{
    const vec3 mutedSky = mix( vec3( dot( skyIrradiance, CROWN_LIGHT_WEIGHTS ) ), skyIrradiance, skyShare );
    return mix( flatAmbient, mutedSky, skyShare ) * mix( CROWN_LIGHT_COLOUR, vec3( 1.f ), skyShare );
}

#if defined(ENABLE_VERTEX_TRANSMISSION)

#define LEAF_UNDERSIDE_LIGHT vec3( 0.4f, 0.43f, 0.34f ) // Share of the light from above that a leaf passes on downwards
#define LEAF_UNDERSIDE_REFLECTION 0.2f

// 1 for a viewer under the leaf, who sees the light that came through it
float getLeafUnderside( in vec3 viewDirectionWV )
{
    const vec3 toViewer = dvd_ProjectionMatrix[2][3] == 0.f ? dvd_InverseViewMatrix[2].xyz : mat3( dvd_InverseViewMatrix ) * viewDirectionWV;
    return 1.f - smoothstep( -0.35f, 0.35f, normalize( toViewer ).y );
}

#endif //ENABLE_VERTEX_TRANSMISSION

#endif //_CROWN_LIGHT_FRAG_
