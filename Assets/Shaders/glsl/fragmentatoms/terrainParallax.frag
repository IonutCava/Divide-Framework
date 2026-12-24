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

#if defined( TERRAIN_POM ) || defined( TERRAIN_HEIGHT_BLEND )
#include "terrainHeightBlend.cmn"
// Keep the painted coverage fixed throughout the march, even when the detail UV crosses a splat boundary.
vec4 g_terrainWeights[MAX_TEXTURE_LAYERS];

ivec2 g_heightLayers;
float g_secondHeightWeight;

#if defined( REDUCE_TEXTURE_TILE_ARTIFACT )
float mirroredHeight( vec3 coords, vec2 tile, vec2 dx, vec2 dy )
{
    const vec4 transform = hash4( tile );
    const vec2 mirror    = sign( transform.zw - 0.5f );
    coords.xy = coords.xy * mirror + transform.xy;
    return textureGrad( texMetalness, coords, dx * mirror, dy * mirror ).r;
}
#endif

float climateHeight( int layer, vec2 uv, vec2 uvDx, vec2 uvDy )
{
    const vec2 factor = CURRENT_TILE_FACTORS[layer];
    const vec3 coords = vec3( uv * factor, layer );
    const vec2 dx     = uvDx * factor;
    const vec2 dy     = uvDy * factor;
#if defined( REDUCE_TEXTURE_TILE_ARTIFACT )
    // Split the four-way overlap along its diagonal. Both triangles agree on the
    // diagonal and match textureNoTileGrad on every edge of the overlap.
    const vec2 tile = floor( coords.xy );
    const vec2 b    = smoothstep( 0.25f, 0.75f, fract( coords.xy ) );
    const float hi  = max( b.x, b.y );
    const float lo  = min( b.x, b.y );
    float height = 0.f;
    if ( hi < 1.f )
    {
        height = ( 1.f - hi ) * mirroredHeight( coords, tile, dx, dy );
    }
    if ( hi > lo )
    {
        const vec2 edge = b.x > b.y ? vec2( 1.f, 0.f ) : vec2( 0.f, 1.f );
        height += ( hi - lo ) * mirroredHeight( coords, tile + edge, dx, dy );
    }
    if ( lo > 0.f )
    {
        height += lo * mirroredHeight( coords, tile + 1.f, dx, dy );
    }
    return height;
#else
    return textureGrad( texMetalness, coords, dx, dy ).r;
#endif
}

// The deepest point the selected pair can reach. Mixing the depths keeps it continuous across splat boundaries.
float g_terrainReliefDepth;

float terrainHeight( vec2 uv, vec2 uvDx, vec2 uvDy )
{
    float depth = terrainCarvedDepth( climateHeight( g_heightLayers.x, uv, uvDx, uvDy ), TERRAIN_LAYER_RELIEF[g_heightLayers.x] );
    if ( g_secondHeightWeight > 0.f )
    {
        const float second = terrainCarvedDepth( climateHeight( g_heightLayers.y, uv, uvDx, uvDy ), TERRAIN_LAYER_RELIEF[g_heightLayers.y] );
        depth = mix( depth, second, g_secondHeightWeight );
    }
    return 1.f - depth / g_terrainReliefDepth;
}

#define PARALLAX_MARCH_NAME terrainMarch
#define PARALLAX_SHADOW_NAME terrainShadow
#define PARALLAX_SAMPLE_HEIGHT(UV, DX, DY) terrainHeight( UV, DX, DY )
#include "parallaxMarch.cmn"

// The shortest and longest distances at which relief can end.
vec2 terrainReachLimits()
{
    return min( dvd_ParallaxQuality == 2 ? vec2( 12.f, 30.f ) : vec2( 8.f, 20.f ), vec2( TERRAIN_FINE_RADIUS ) );
}

bool terrainNeedsRay( vec3 eyeWV, float submerged, uint ring )
{
    const float endDistance = terrainReachLimits().y;
    return dvd_ParallaxQuality > 0 && ring == 0u && submerged < 1.f && dot( eyeWV, eyeWV ) < endDistance * endDistance;
}

#if defined( TERRAIN_POM )
#if defined( SURFACE_RELIEF_SHADOW )
mat3 g_terrainFrameWV;

vec3 surfaceLightTS( vec3 lightWV )
{
    return lightWV * g_terrainFrameWV;
}

#define SURFACE_SHADOW_MARCH terrainShadow
#include "surfaceShadow.frag"
#endif

vec2 marchTerrainUV( vec2 baseUV, vec2 uvDx, vec2 uvDy, vec3 viewTS, float fade )
{
    // The step counts suit this depth, which is also Config::Terrain::DEFAULT_RELIEF_DEPTH. Deeper layers take more steps, up to twice as many, to keep the spacing between samples.
    const float TUNED_DEPTH = 0.025f;
    const float stepScale   = clamp( g_terrainReliefDepth / TUNED_DEPTH, 1.f, 2.f );
    const int   MIN_STEPS   = 2;
    const int   MAX_STEPS   = int( ( dvd_ParallaxQuality == 2 ? 8.f : 3.f ) * stepScale + 0.5f );
    const float relief = g_terrainReliefDepth * fade * smoothstep( 0.f, 0.2f, viewTS.z );
    ParallaxRay ray;
    ray._uvBounds  = vec4( 0.f );
    ray._uv        = baseUV;
    ray._shift     = ParallaxShiftUV( viewTS, vec2( 1.f ), relief );
    ray._curvature = vec3( 0.f );
    ray._steps     = ParallaxStepCount( viewTS.z, fade, MIN_STEPS, MAX_STEPS );
    ray._flags     = dvd_ParallaxQuality == 2 ? PARALLAX_FLAG_REFINE : 0u;

    // At grazing angles adjacent samples can be many texels apart. Filter height over that interval
    // using the continuous step count so the mip level does not jump when the march rounds it.
    const float steps    = mix( float( MAX_STEPS ), float( MIN_STEPS ), viewTS.z ) * fade;
    const float strideUV = length( ray._shift ) / max( 1.f, steps );
    const float widthUV  = max( strideUV, max( length( uvDx ), length( uvDy ) ) );
    ray._dUVdx = vec2( widthUV, 0.f );
    ray._dUVdy = vec2( 0.f, widthUV );
    const ParallaxHit hit = terrainMarch( ray );
#if defined( MATERIAL_DEBUG_VIEWS )
    if ( ray._steps > 0 )
    {
        recordReliefWork( g_secondHeightWeight > 0.f ? 3 : 2 );
        g_terrainSources = g_heightLayers;
        recordReliefHit( hit._t );
    }
#endif
#if defined( SURFACE_RELIEF_SHADOW )
    g_surfaceRay      = ray;
    g_surfaceHit      = hit;
    g_reliefScale     = relief;
    g_shadowStepScale = stepScale;
#endif
    return hit._uv;
}

#endif

vec2 terrainDetailUV( vec2 baseUV, vec2 splatUV, vec3 eyeTS, float submerged, float distanceToEye, uint ring )
{
    const vec2 uvDx = dFdx( baseUV );
    const vec2 uvDy = dFdy( baseUV );
    const int layerCount  = textureSize( texMetalness, 0 ).z;
    for ( int i = 0; i < MAX_TEXTURE_LAYERS; ++i )
    {
        g_terrainWeights[i] = texture( texOpacityMap, vec3( splatUV, i ) );
        // An incomplete last splat map has no matching slices for the unused channels.
        const ivec4 layers = i * 4 + ivec4( 0, 1, 2, 3 );
        g_terrainWeights[i] *= vec4( lessThan( layers, ivec4( layerCount ) ) );
    }
    // Outer rings use different tile transforms. Keep their painted weights.
    if ( ring != 0u )
    {
        return baseUV;
    }

    float fade = 0.f;
#if defined( TERRAIN_POM )
    if ( eyeTS.z > 0.f )
    {
        // eyeTS is in metres, so z is the height of the eye above the ground at this point.
        const vec2 limits       = terrainReachLimits();
        const float endDistance = terrainReliefReach( eyeTS.z, limits.x, limits.y );
        fade = ParallaxDistanceFade( distanceToEye, endDistance / 3.f, endDistance ) * ( 1.f - submerged );
    }
#endif
    float blend = 0.f;
#if defined( TERRAIN_HEIGHT_BLEND )
    const float fadeEnd = min( 32.f, TERRAIN_FINE_RADIUS );
    blend = ( 1.f - smoothstep( 0.5f * fadeEnd, fadeEnd, distanceToEye ) ) * ( 1.f - submerged );
#endif
    if ( fade <= 0.f && blend <= 0.f )
    {
        return baseUV;
    }

    // Strict comparisons preserve the earlier layer on ties. Shading still uses every weight.
    float third    = 0.f;
    vec2 strongest = vec2( 0.f );
    g_heightLayers = ivec2( 0 );
    for ( int i = 0; i < MAX_TEXTURE_LAYERS; ++i )
    {
        for ( int j = 0; j < 4; ++j )
        {
            const float weight = g_terrainWeights[i][j];
            const int   layer  = i * 4 + j;
            if ( weight > strongest.x )
            {
                third          = strongest.y;
                strongest      = vec2( weight, strongest.x );
                g_heightLayers = ivec2( layer, g_heightLayers.x );
            }
            else if ( weight > strongest.y )
            {
                third            = strongest.y;
                strongest.y      = weight;
                g_heightLayers.y = layer;
            }
            else
            {
                third = max( third, weight );
            }
        }
    }
    if ( strongest.x <= 0.f )
    {
        return baseUV;
    }
    g_secondHeightWeight = strongest.y / ( strongest.x + strongest.y );

    vec2 uv = baseUV;
#if defined( TERRAIN_POM )
    g_terrainReliefDepth = mix( TERRAIN_LAYER_RELIEF[g_heightLayers.x].x,
                                TERRAIN_LAYER_RELIEF[g_heightLayers.y].x,
                                g_secondHeightWeight );
    if ( fade > 0.f && g_terrainReliefDepth > 0.f )
    {
        uv = marchTerrainUV( baseUV, uvDx, uvDy, normalize( eyeTS ), fade );
    }
#endif
#if defined( TERRAIN_HEIGHT_BLEND )
    // Ease out at a change in the dominant pair. Never transfer paint to a third layer.
    if ( blend > 0.f && strongest.y > third )
    {
        const int first  = g_heightLayers.x;
        const int second = g_heightLayers.y;
        const float delta = climateHeight( second, uv, uvDx, uvDy ) - climateHeight( first, uv, uvDx, uvDy );
        const float coverage = terrainHeightCoverage( g_secondHeightWeight, delta );
        blend *= smoothstep( 0.f, 0.25f, ( strongest.y - third ) / strongest.y );
        const float total = strongest.x + strongest.y;
        const float adjusted = total * mix( g_secondHeightWeight, coverage, blend );
        g_terrainWeights[first / 4][first % 4]   = total - adjusted;
        g_terrainWeights[second / 4][second % 4] = adjusted;
    }
#endif
    return uv;
}

#endif //TERRAIN_POM || TERRAIN_HEIGHT_BLEND

#endif //_TERRAIN_PARALLAX_FRAG_
