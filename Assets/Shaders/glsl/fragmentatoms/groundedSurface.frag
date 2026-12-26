// Copyright (c) 2026 DIVIDE-Studio

#ifndef _GROUNDED_SURFACE_FRAG_
#define _GROUNDED_SURFACE_FRAG_

// A solid that stands on the terrain. Its foot takes the ground's colour and roughness, and growth such as moss covers what
// faces up in the shade. The depth and the colour pass call the same functions, so their edges agree. The material defines:
// GROUND_BLEND_HEIGHT: metres above the ground at which the blend ends
// TERRAIN_MAP_UV:      xy: world position of the terrain maps' corner, zw: one over their size
// GROUND_VARIATION:    the terrain's dry and lush patches (groundVariation.cmn)
// SURFACE_GROWTH:      how much grows in deep shade, 0 to 1
// SURFACE_GROWTH_TILE: size of the growth texture in metres

#include "skyOpenness.cmn"
#include "groundCover.cmn"
#include "valueNoise.cmn"

// Where the surface is before the wind moves it, so nothing slides along a swaying limb
#define ANCHORED_POSITION VAR._anchoredPosition.xyz
#define HEIGHT_ABOVE_GROUND VAR._anchoredPosition.w

// Value noise in three dimensions: over XZ alone it would smear into streaks on walls
float surfaceNoise( in vec3 positionW, in float frequency )
{
    const vec3 p = positionW * frequency;
    const float layer = floor( p.y );
    const float f = p.y - layer;
    const vec2 toNextLayer = vec2( 37.f, 17.f );
    return mix( valueNoise( p.xz + layer * toNextLayer ), valueNoise( p.xz + ( layer + 1.f ) * toNextLayer ), f * f * ( 3.f - 2.f * f ) );
}

#if defined(GROUND_BLEND_HEIGHT)
#include "groundVariation.cmn"

#define GROUND_BLEND_STRENGTH 0.75f
#define GROUND_BLEND_RAGGEDNESS 1.2f
#define GROUND_GRAIN_FREQUENCY 42.f
#define GROUND_GRAIN_CONTRAST 0.55f
#define GROUND_DAMP_TINT vec3( 0.8f, 0.72f, 0.64f ) // Soil that clings to a solid stays damp

float _groundBlend = -1.f;

float groundBlend()
{
    if ( _groundBlend >= 0.f )
    {
        return _groundBlend;
    }
    _groundBlend = 0.f;
    const float height = HEIGHT_ABOVE_GROUND / GROUND_BLEND_HEIGHT;
    if ( height > 1.f + 0.5f * GROUND_BLEND_RAGGEDNESS )
    {
        return _groundBlend;
    }
    const vec3 positionW = ANCHORED_POSITION;
    const float noise = 0.6f * surfaceNoise( positionW, 5.f ) + 0.4f * surfaceNoise( positionW, 19.f ) - 0.5f;
    _groundBlend = GROUND_BLEND_STRENGTH * ( 1.f - smoothstep( 0.f, 1.f, height + GROUND_BLEND_RAGGEDNESS * noise ) );
    return _groundBlend;
}

// rgb: albedo. a: roughness
vec4 groundSurface()
{
    const vec3 positionW = ANCHORED_POSITION;
    const vec2 mapUV = ( positionW.xz - TERRAIN_MAP_UV.xy ) * TERRAIN_MAP_UV.zw;
    vec4 ground = textureLod( texDiffuse1, vec3( mapUV, 0.f ), 0.f );
    vec2 variationShare = vec2( 1.f );
#if defined(HAS_GROUND_COVER)
    const float cover = groundCover( positionW );
    ground = mix( ground, textureLod( texDiffuse1, vec3( mapUV, 1.f ), 0.f ), cover );
    variationShare = mix( variationShare, GROUND_COVER_VARIATION, cover );
#endif //HAS_GROUND_COVER
    ground.rgb *= groundVariationTint( groundPatches( positionW.xz ), variationShare );
    return ground;
}

// The maps are too coarse to hold the soil's own light and dark
float groundGrain( in vec3 pixelStepW )
{
    const vec3 positionW = ANCHORED_POSITION;
    const float noise = 0.5f * surfaceNoise( positionW, 0.4f * GROUND_GRAIN_FREQUENCY ) + 0.5f * surfaceNoise( positionW, GROUND_GRAIN_FREQUENCY );
    const float blur = Saturate( length( pixelStepW ) * GROUND_GRAIN_FREQUENCY );
    return mix( 1.f - GROUND_GRAIN_CONTRAST, 1.f + GROUND_GRAIN_CONTRAST, mix( smoothstep( 0.25f, 0.75f, noise ), 0.5f, blur ) );
}
#endif //GROUND_BLEND_HEIGHT

#if defined(SURFACE_GROWTH)
// Sky openness at which the shade is deep enough for growth to thrive, and at which there is none
#define GROWTH_SHADE_OPENNESS vec2( 0.62f, 0.96f )
#define GROWTH_FACING_UP 0.6f
#define GROWTH_AT_FOOT 0.62f // On steep sides, such as bark
#define GROWTH_FOOT_HEIGHT 1.4f
#define GROWTH_PATCHINESS 1.6f
#define GROWTH_LIKELY 0.3f
#define GROWTH_RELIEF 0.35f
#define GROWTH_EDGE vec2( 0.5f, 0.66f )
#define GROWTH_BUMPS 1.1f
#define GROWTH_HOLLOW 0.5f // Brightness between the tufts
#define GROWTH_SMOOTHING 0.6f // How far it buries the relief under it
#define GROWTH_COLOUR_LAYER 0.f // rgb: colour, a: height
#define GROWTH_SURFACE_LAYER 1.f // rg: normal, b: roughness

vec3 _growthDx;
vec3 _growthDy;
vec3 _growthAxes;
vec3 _growthNormalW;
vec4 _growthColour = vec4( 0.f );
vec4 _growthSurfaceW = vec4( 0.f );
float _growthCover = -1.f;

#define GROWTH_TEXEL(PLANE, LAYER) \
    textureGrad( texEmissive, vec3( VAR._anchoredPosition.PLANE / SURFACE_GROWTH_TILE, LAYER ), _growthDx.PLANE / SURFACE_GROWTH_TILE, _growthDy.PLANE / SURFACE_GROWTH_TILE )

vec4 growthColour()
{
    vec4 colour = vec4( 0.f );
    if ( _growthAxes.x > 0.f )
    {
        colour += _growthAxes.x * GROWTH_TEXEL( zy, GROWTH_COLOUR_LAYER );
    }
    if ( _growthAxes.y > 0.f )
    {
        colour += _growthAxes.y * GROWTH_TEXEL( xz, GROWTH_COLOUR_LAYER );
    }
    if ( _growthAxes.z > 0.f )
    {
        colour += _growthAxes.z * GROWTH_TEXEL( xy, GROWTH_COLOUR_LAYER );
    }
    return colour;
}

float growthCover()
{
    if ( _growthCover >= 0.f )
    {
        return _growthCover;
    }
    const vec3 positionW = ANCHORED_POSITION;
    _growthDx = dFdx( positionW );
    _growthDy = dFdy( positionW );
    _growthCover = 0.f;

    const float openness = SKY_LIGHT_OPENNESS( positionW );
    const float shade = 1.f - smoothstep( GROWTH_SHADE_OPENNESS.x, GROWTH_SHADE_OPENNESS.y, openness );
    const float facing = dvd_IsDoubleSided( dvd_Materials[MATERIAL_IDX] ) ? 2.f * float( gl_FrontFacing ) - 1.f : 1.f;
    _growthNormalW = normalize( mat3( dvd_InverseViewMatrix ) * VAR._normalWV ) * facing;
    const float foot = 1.f - Saturate( HEIGHT_ABOVE_GROUND / GROWTH_FOOT_HEIGHT );
    const float facingUp = max( _growthNormalW.y, 0.f );
    const float chance = SURFACE_GROWTH * shade * ( GROWTH_FACING_UP * facingUp + GROWTH_AT_FOOT * foot * ( 1.f - facingUp ) );
    // Without the penalty the noise alone would grow stray patches in the open and high up on trunks
    const float likely = chance - GROWTH_EDGE.x * ( 1.f - smoothstep( 0.f, GROWTH_LIKELY, chance ) );
    if ( likely + 0.5f * ( GROWTH_PATCHINESS + GROWTH_RELIEF ) <= GROWTH_EDGE.x )
    {
        return _growthCover;
    }

    const float noise = 0.65f * surfaceNoise( positionW, 1.7f ) + 0.35f * surfaceNoise( positionW, 7.f ) - 0.5f;
    const float patches = likely + GROWTH_PATCHINESS * noise;
    if ( patches + 0.5f * GROWTH_RELIEF <= GROWTH_EDGE.x )
    {
        return _growthCover;
    }

    const vec3 squared = _growthNormalW * _growthNormalW;
    _growthAxes = max( squared * squared - 0.03f, vec3( 0.f ) );
    _growthAxes /= _growthAxes.x + _growthAxes.y + _growthAxes.z;
    _growthColour = growthColour();
    _growthCover = smoothstep( GROWTH_EDGE.x, GROWTH_EDGE.y, patches + GROWTH_RELIEF * ( _growthColour.a - 0.5f ) );
    return _growthCover;
}

// xyz: world normal. w: roughness
vec4 growthSurfaceW()
{
    if ( _growthSurfaceW.w > 0.f )
    {
        return _growthSurfaceW;
    }
    vec3 tiltW = vec3( 0.f );
    float roughness = 0.f;
    if ( _growthAxes.x > 0.f )
    {
        const vec3 texel = GROWTH_TEXEL( zy, GROWTH_SURFACE_LAYER ).rgb;
        tiltW.zy += _growthAxes.x * ( 2.f * texel.rg - 1.f );
        roughness += _growthAxes.x * texel.b;
    }
    if ( _growthAxes.y > 0.f )
    {
        const vec3 texel = GROWTH_TEXEL( xz, GROWTH_SURFACE_LAYER ).rgb;
        tiltW.xz += _growthAxes.y * ( 2.f * texel.rg - 1.f );
        roughness += _growthAxes.y * texel.b;
    }
    if ( _growthAxes.z > 0.f )
    {
        const vec3 texel = GROWTH_TEXEL( xy, GROWTH_SURFACE_LAYER ).rgb;
        tiltW.xy += _growthAxes.z * ( 2.f * texel.rg - 1.f );
        roughness += _growthAxes.z * texel.b;
    }
    _growthSurfaceW = vec4( normalize( _growthNormalW + GROWTH_BUMPS * tiltW ), max( roughness, 0.01f ) );
    return _growthSurfaceW;
}
#endif //SURFACE_GROWTH

#define GROUNDED_SHEEN 0.15f // Moss and loose soil trap most of the light that a solid surface would reflect

vec3 groundedAlbedo( in vec3 albedo )
{
#if defined(SURFACE_GROWTH)
    const float cover = growthCover();
    if ( cover > 0.f )
    {
        albedo = mix( albedo, ToLinear( _growthColour ).rgb * mix( GROWTH_HOLLOW, 1.f, _growthColour.a ), cover );
    }
#endif //SURFACE_GROWTH
#if defined(GROUND_BLEND_HEIGHT)
    const vec3 pixelStepW = fwidth( ANCHORED_POSITION );
    const float blend = groundBlend();
    if ( blend > 0.f )
    {
        albedo = mix( albedo, groundSurface().rgb * GROUND_DAMP_TINT * groundGrain( pixelStepW ), blend );
    }
#endif //GROUND_BLEND_HEIGHT
    return albedo;
}

float groundedRoughness( in float roughness )
{
#if defined(SURFACE_GROWTH)
    const float cover = growthCover();
    if ( cover > 0.f )
    {
        roughness = mix( roughness, growthSurfaceW().w, cover );
    }
#endif //SURFACE_GROWTH
#if defined(GROUND_BLEND_HEIGHT)
    const float blend = groundBlend();
    if ( blend > 0.f )
    {
        roughness = mix( roughness, groundSurface().a, blend );
    }
#endif //GROUND_BLEND_HEIGHT
    return roughness;
}

// Scales the reflectance at normal incidence and at grazing angles
float groundedSheen()
{
    float bare = 1.f;
#if defined(SURFACE_GROWTH)
    bare *= 1.f - growthCover();
#endif //SURFACE_GROWTH
#if defined(GROUND_BLEND_HEIGHT)
    bare *= 1.f - groundBlend();
#endif //GROUND_BLEND_HEIGHT
    return mix( GROUNDED_SHEEN, 1.f, bare );
}

vec3 groundedNormalWV( in vec3 normalWV )
{
#if defined(SURFACE_GROWTH)
    const float cover = growthCover();
    if ( cover > 0.f )
    {
        const vec3 growthWV = mat3( dvd_ViewMatrix ) * growthSurfaceW().xyz;
        const vec3 buriedWV = normalize( mix( normalWV, growthWV, GROWTH_SMOOTHING ) );
        return normalize( mix( normalWV, buriedWV, cover ) );
    }
#endif //SURFACE_GROWTH
    return normalWV;
}

#endif //_GROUNDED_SURFACE_FRAG_
