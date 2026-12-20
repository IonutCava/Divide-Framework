// Copyright (c) 2026 DIVIDE-Studio

#ifndef _TERRAIN_PARALLAX_FRAG_
#define _TERRAIN_PARALLAX_FRAG_

vec4 sampleNearTerrain( sampler2DArray tex, vec3 coords, bool isNormal, vec2 dx, vec2 dy )
{
#if defined( REDUCE_TEXTURE_TILE_ARTIFACT )
    return textureNoTileGrad( tex, coords, isNormal, dx, dy );
#else
    return textureGrad( tex, coords, dx, dy );
#endif
}

#if defined( TERRAIN_POM )
// Keep the painted coverage fixed throughout the march, even when the detail UV crosses a splat boundary.
vec4 g_terrainWeights[MAX_TEXTURE_LAYERS];

float terrainHeight( vec2 uv, vec2 uvDx, vec2 uvDy )
{
    float height = 0.f;
    for ( int i = 0; i < MAX_TEXTURE_LAYERS; ++i )
    {
        for ( int j = 0; j < 4; ++j )
        {
            const float weight = g_terrainWeights[i][j];
            if ( weight > 0.f )
            {
                const int  layer  = i * 4 + j;
                const vec2 factor = CURRENT_TILE_FACTORS[layer];
                const vec3 coords = vec3( uv * factor, layer );
                const vec2 dx     = uvDx * factor;
                const vec2 dy     = uvDy * factor;
                height += weight * sampleNearTerrain( texMetalness, coords, false, dx, dy ).r;
            }
        }
    }
    return height;
}

#define PARALLAX_MARCH_NAME terrainMarch
#define PARALLAX_SHADOW_NAME terrainShadow
#define PARALLAX_SAMPLE_HEIGHT(UV, DX, DY) terrainHeight( UV, DX, DY )
#include "parallaxMarch.cmn"

const float TERRAIN_POM_END = 12.f;

bool terrainNeedsRay( vec3 eyeWV, float submerged, uint ring )
{
    return ring == 0u && submerged < 1.f && dot( eyeWV, eyeWV ) < TERRAIN_POM_END * TERRAIN_POM_END;
}

vec2 terrainDetailUV( vec2 baseUV, vec2 splatUV, vec3 eyeTS, float submerged )
{
    const vec2  uvDx          = dFdx( baseUV );
    const vec2  uvDy          = dFdy( baseUV );
    const float distanceToEye = length( eyeTS );
    const float fade          = ParallaxDistanceFade( distanceToEye, 4.f, TERRAIN_POM_END ) * ( 1.f - submerged );

    const int layerCount  = textureSize( texMetalness, 0 ).z;
    float     totalWeight = 0.f;
    for ( int i = 0; i < MAX_TEXTURE_LAYERS; ++i )
    {
        g_terrainWeights[i] = texture( texOpacityMap, vec3( splatUV, i ) );
        // An incomplete last splat map has no matching slices for the unused channels.
        const ivec4 layers = i * 4 + ivec4( 0, 1, 2, 3 );
        g_terrainWeights[i] *= vec4( lessThan( layers, ivec4( layerCount ) ) );
        totalWeight         += dot( g_terrainWeights[i], vec4( 1.f ) );
    }
    if ( fade <= 0.f || eyeTS.z <= 0.f || totalWeight <= 0.f )
    {
        return baseUV;
    }
    for ( int i = 0; i < MAX_TEXTURE_LAYERS; ++i )
    {
        g_terrainWeights[i] /= totalWeight;
    }

    const int  MIN_STEPS = 2;
    const int  MAX_STEPS = 5;
    const vec3 viewTS    = eyeTS / distanceToEye;
    ParallaxRay ray;
    ray._uvBounds  = vec4( 0.f );
    ray._uv        = baseUV;
    ray._shift     = ParallaxShiftUV( viewTS, vec2( 1.f ), 0.025f * fade * smoothstep( 0.f, 0.3f, viewTS.z ) );
    ray._curvature = vec2( 0.f );
    ray._steps     = ParallaxStepCount( viewTS.z, fade, MIN_STEPS, MAX_STEPS );
    ray._flags     = PARALLAX_FLAG_REFINE;

    // At grazing angles adjacent samples can be many texels apart. Filter height over that interval
    // using the continuous step count so the mip level does not jump when the march rounds it.
    const float steps    = mix( float( MAX_STEPS ), float( MIN_STEPS ), viewTS.z ) * fade;
    const float strideUV = length( ray._shift ) / max( 1.f, steps );
    const float widthUV  = max( strideUV, max( length( uvDx ), length( uvDy ) ) );
    ray._dUVdx = vec2( widthUV, 0.f );
    ray._dUVdy = vec2( 0.f, widthUV );
    return terrainMarch( ray )._uv;
}

#endif //TERRAIN_POM

#endif //_TERRAIN_PARALLAX_FRAG_
