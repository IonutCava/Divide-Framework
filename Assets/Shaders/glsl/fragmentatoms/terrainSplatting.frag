// Copyright (c) 2026 DIVIDE-Studio

#ifndef _TERRAIN_SPLATTING_FRAG_
#define _TERRAIN_SPLATTING_FRAG_

#include "waterData.cmn"
#include "groundVariation.cmn"
#include "terrainLayerWeights.frag"

#define UNDERWATER_ROUGNESS 0.3f
#define DRY_SAND_ROUGHNESS 0.8f
#define WET_GROUND_BRIGHTNESS 0.55f

uniform float dvd_underwaterShorelineWidth;
uniform float dvd_underwaterShallowFade;
uniform float dvd_underwaterTileScale;
// How much of the ground variation's dry and lush colour, and of its brightness, each layer takes
uniform vec4 dvd_groundLayerDryness[MAX_TEXTURE_LAYERS];
uniform vec4 dvd_groundLayerBrightness[MAX_TEXTURE_LAYERS];
// Takes each albedo slice to its material's own average colour. The alpha is one and leaves the roughness alone.
uniform vec4 dvd_groundSliceScale[TERRAIN_SLICE_COUNT];

// The painted layers' shares of the ground variation, set where the layers are blended (see groundVariationTint)
vec2 _groundVariationShare = vec2(0.f);

vec4 textureNoTileInternal(in sampler2DArray tex, in vec3 texUV, in bool isNormalMap)
{
    if (VAR._LoDLevel == 0u) {
        return textureNoTile(tex, texUV, isNormalMap);
    }
    if (VAR._LoDLevel == 1u) {
        return textureNoTile(tex, texDiffuse1, texUV);
    }
    return texture(tex, texUV);
}

#if defined(LOW_QUALITY) || !defined(REDUCE_TEXTURE_TILE_ARTIFACT)
#define SampleTextureNoTile texture
#define SampleNormalTextureNoTile texture
#else //LOW_QUALITY || !REDUCE_TEXTURE_TILE_ARTIFACT
#define SampleTextureNoTile(TEX, UV) textureNoTileInternal(TEX, UV, false)
#define SampleNormalTextureNoTile(TEX, UV) textureNoTileInternal(TEX, UV, true)
#endif //LOW_QUALITY || !REDUCE_TEXTURE_TILE_ARTIFACT

#if defined( MAIN_DISPLAY_PASS )
#include "terrainParallax.frag"
#endif

#define getUnderwaterNormal() (2.f * GetCaustics(vec3(VAR._texCoord * dvd_underwaterTileScale, 2)).rgb - 1.f)

float _private_roughness = 1.f;
void getTextureOMR(in bool usePacked, in vec3 uv, in uvec3 texOps, inout vec3 OMR) {
    OMR.r = 1.f;
    OMR.g = 0.f;
    OMR.b = _private_roughness;
}

vec2 GetTerrainWaterData()
{
    return GetWaterDetails(VAR._vertexW.xyz, dvd_underwaterShorelineWidth, dvd_underwaterShallowFade);
}

// surface: albedo and roughness of the dry ground. sandShare: how much of it is the sand of the lake bed.
// Water fills the pores of rough ground such as sand and soil, which darkens it. Smooth rock hardly changes.
vec4 applyShoreWetness( in vec4 surface, in float sandShare )
{
    const vec2 wetness = GetShoreWetness( VAR._vertexW.xyz );
    const float porosity = smoothstep( 0.4f, 0.8f, surface.a );
    return vec4( surface.rgb * mix( 1.f, WET_GROUND_BRIGHTNESS, wetness.y * porosity ),
                 mix( surface.a, min( surface.a, UNDERWATER_ROUGNESS ), max( wetness.x * sandShare, wetness.y ) ) );
}

// Sampled from the heightmap rather than derived from the tessellated triangle, so lighting stays smooth
// where distant terrain is coarsely tessellated.
vec3 GetTerrainSurfaceNormalWV()
{
    // Copy out of the buffer first: NVIDIA's GLSL compiler rejects passing its members to unqualified parameters (C1317)
    TransformData nodeTransform = dvd_Transforms[TRANSFORM_IDX]._transform;
    return normalize(mat3(dvd_ViewMatrix) * getNormal(VAR._texCoord, nodeTransform));
}

// Used when U gives no tangent direction. Building T from the V direction keeps cross(N, T) aligned with V,
// so the handedness sign below cannot collapse to zero.
vec3 GetTerrainFallbackTangent(in vec3 N, in vec3 tangentV)
{
    const float vLen2 = dot(tangentV, tangentV);
    if (vLen2 > 1e-20)
    {
        const vec3 V = tangentV * inversesqrt(vLen2);
        const vec3 B = V - N * dot(N, V);
        const float bLen2 = dot(B, B);
        if (bLen2 > 1e-8)
        {
            return cross(B * inversesqrt(bLen2), N);
        }
    }
    return normalize(cross(N, abs(N.y) < 0.999f ? vec3(0.f, 1.f, 0.f) : vec3(1.f, 0.f, 0.f)));
}

mat3 GetTerrainTBNWV()
{
    const vec3 N = GetTerrainSurfaceNormalWV();
    const vec3 positionDx = dFdx(VAR._vertexWV.xyz);
    const vec3 positionDy = dFdy(VAR._vertexWV.xyz);
    const vec2 uvDx = dFdx(VAR._texCoord);
    const vec2 uvDy = dFdy(VAR._texCoord);
    const float uvOrientation = sign(uvDx.x * uvDy.y - uvDx.y * uvDy.x);
    const vec3 tangentU = (positionDx * uvDy.y - positionDy * uvDx.y) * uvOrientation;
    const vec3 tangentV = (positionDy * uvDx.x - positionDx * uvDy.x) * uvOrientation;
    // Normalize U first so parallelism with N is independent of derivative magnitude (camera distance).
    const float uLen2 = dot(tangentU, tangentU);
    vec3 T;
    if (uLen2 <= 1e-20)
    {
        T = GetTerrainFallbackTangent(N, tangentV);
    }
    else
    {
        const vec3 U = tangentU * inversesqrt(uLen2);
        T = U - N * dot(N, U);
        const float tLen2 = dot(T, T);
        if (tLen2 > 1e-8)
        {
            T *= inversesqrt(tLen2);
        }
        else
        {
            // U is genuinely parallel to the heightmap normal.
            T = GetTerrainFallbackTangent(N, tangentV);
        }
    }
    const vec3 B = normalize(cross(N, T));
    // A zero UV determinant makes tangentV zero. sign(0) is 0 and would clear the bitangent column.
    float bSign = 1.f;
    const float vLen2 = dot(tangentV, tangentV);
    if (vLen2 > 1e-20)
    {
        const float alignment = dot(B, tangentV * inversesqrt(vLen2));
        if (abs(alignment) > 1e-4)
        {
            bSign = sign(alignment);
        }
    }
    return mat3(T, B * bSign, N);
}

#if defined( TERRAIN_POM ) && defined( MAIN_DISPLAY_PASS )
vec3 terrainEyeTS( vec3 normalWV )
{
    // U follows the intersection of the surface and the local XY plane. Differencing
    // whole-terrain UVs loses precision when a pixel covers a fraction of a height texel.
    TransformData node = dvd_Transforms[TRANSFORM_IDX]._transform;
    const vec3  zWV     = mat3( dvd_ViewMatrix ) * QuaternionRotate( node._rotation, vec3( 0.f, 0.f, 1.f ) );
    const vec3  xWV     = mat3( dvd_ViewMatrix ) * QuaternionRotate( node._rotation, vec3( 1.f, 0.f, 0.f ) );
    const vec3  tangent = cross( normalWV, zWV );
    const float lenSq   = dot( tangent, tangent );
    if ( lenSq <= 1e-8f )
    {
        return vec3( 0.f );
    }

    const vec3 uWV = tangent * inversesqrt( lenSq );
    const vec3 vWV = cross( uWV, normalWV );
    const vec3 tWV = uWV * sign( dot( uWV, xWV ) * node._scale.x );
    const vec3 bWV = vWV * sign( node._scale.z );
    const mat3 frameWV = mat3( tWV, bWV, normalWV );
#if defined( SURFACE_RELIEF_SHADOW )
    g_terrainFrameWV = frameWV;
#endif
    return -VAR._vertexWV.xyz * frameWV;
}
#endif

void buildBlendedSurface( vec2 uv, out vec4 albedoOut, out vec3 normalOut )
{
    albedoOut = vec4( 0.f );
    normalOut = vec3( 0.f );
    _groundVariationShare = vec2( 0.f );

#if defined( MAIN_DISPLAY_PASS )
    // Preserve the original footprint at relief discontinuities and before skipping unpainted layers.
    const vec2 baseUV = ScaledTextureCoords( VAR._texCoord, TEXTURE_TILE_SIZE );
    const vec2 uvDx   = dFdx( baseUV );
    const vec2 uvDy   = dFdy( baseUV );
#endif
    float totalWeight = 0.f;
#if !defined( MAIN_DISPLAY_PASS ) || !( defined( TERRAIN_POM ) || defined( TERRAIN_HEIGHT_BLEND ) )
    readTerrainWeights( VAR._texCoord );
#endif
    for ( int i = 0; i < TERRAIN_LAYER_GROUPS; ++i )
    {
        const vec4 weights = g_terrainWeights[i];
        if ( i < MAX_TEXTURE_LAYERS )
        {
            _groundVariationShare += vec2( dot( weights, dvd_groundLayerDryness[i] ), dot( weights, dvd_groundLayerBrightness[i] ) );
        }
#if defined( HAS_GROUND_COVER )
        else
        {
            _groundVariationShare += weights.x * GROUND_COVER_VARIATION;
        }
#endif //HAS_GROUND_COVER
        for ( int j = 0; j < 4 && i * 4 + j < TERRAIN_LAYERS; ++j )
        {
            const int   layer        = i * 4 + j;
            const float weight       = weights[j];
            const vec2  factor       = CURRENT_TILE_FACTORS[layer];
            const uint  slice        = TerrainSlice( layer );
            const vec3  coords       = vec3( uv * factor, slice );
            const vec4  albedoWeight = dvd_groundSliceScale[slice] * weight;
            totalWeight += weight;

#if defined( MAIN_DISPLAY_PASS )
            if ( VAR._LoDLevel == 0u )
            {
                if ( weight > 0.f )
                {
                    const vec2 dx = uvDx * factor;
                    const vec2 dy = uvDy * factor;
                    albedoOut += sampleNearTerrain( texDiffuse0, coords, false, dx, dy ) * albedoWeight;
#if defined( PRE_PASS ) || defined( SHADE_RELIEF_NORMALS )
                    normalOut += sampleNearTerrain( texNormalMap, coords, true, dx, dy ).rgb * weight;
#endif
                }
                continue;
            }
#endif
            albedoOut += SampleTextureNoTile( texDiffuse0, coords ) * albedoWeight;
#if defined( PRE_PASS ) || defined( SHADE_RELIEF_NORMALS ) || !defined( MAIN_DISPLAY_PASS )
            normalOut += SampleNormalTextureNoTile( texNormalMap, coords ).rgb * weight;
#endif
        }
    }

    if ( totalWeight > 0.f )
    {
        albedoOut /= totalWeight;
        normalOut  = 2.f * normalOut / totalWeight - 1.f;
        _groundVariationShare /= totalWeight;
    }
    else
    {
        normalOut = vec3( 0.f, 0.f, 1.f );
    }
}

#if defined(MAIN_DISPLAY_PASS) && defined(PRE_PASS)
vec4 GetTerrainNormalWVAndRoughness()
{
    const vec2 waterData = GetTerrainWaterData();
    const mat3 tbnWV     = GetTerrainTBNWV();
    vec2       uv        = ScaledTextureCoords( VAR._texCoord, TEXTURE_TILE_SIZE );
#if defined( TERRAIN_POM )
    const vec3 eyeTS = terrainNeedsRay( VAR._vertexWV.xyz, waterData.x, VAR._LoDLevel )
                     ? terrainEyeTS( tbnWV[2] )
                     : vec3( 0.f );
#elif defined( TERRAIN_HEIGHT_BLEND )
    const vec3 eyeTS = vec3( 0.f );
#endif
#if defined( TERRAIN_POM ) || defined( TERRAIN_HEIGHT_BLEND )
    uv = terrainDetailUV( uv,                         //baseUV
                          VAR._texCoord,              //splatUV
                          eyeTS,                      //eyeTS
                          waterData.x,                //submerged
                          length( VAR._vertexWV.xyz ),//distanceToEye
                          VAR._LoDLevel );            //ring
#endif
    vec4 albedo;
    vec3 normal;
    buildBlendedSurface( uv, albedo, normal );
    normal             = mix( normal, getUnderwaterNormal(), waterData.x );
    albedo.a           = mix( albedo.a, DRY_SAND_ROUGHNESS, waterData.x );
    _private_roughness = applyShoreWetness( albedo, waterData.x ).a;
    return vec4( normalize( tbnWV * normal ), _private_roughness );
}

#else //MAIN_DISPLAY_PASS && PRE_PASS
vec4 getUnderwaterAlbedo(in vec2 uv, in float causticsStrength) {
    const float time2 = MSToSeconds(dvd_GameTimeMS) * 0.1f;
    const vec4 uvNormal = vec4(uv + time2.xx, uv + vec2(-time2, time2));

    const vec3 sand = GetCaustics(vec3(uv, 1)).rgb;
    const vec3 caustics = GetCaustics(vec3(uvNormal.xy, 0)).rgb + GetCaustics(vec3(uvNormal.zw, 0)).rgb;
    // Each layer averages about 0.5, so the bed keeps its brightness
    return vec4(sand * mix(vec3(1.f), caustics, causticsStrength), DRY_SAND_ROUGHNESS);
}

// Colour passes only: the depth pre-pass does not bind the mask
#if defined(HAS_COVERAGE_TINT) && !defined(PRE_PASS)
// rgb: the colour the ground takes where the coverage mask is set. a: the tint's strength.
uniform vec4 dvd_coverageTint;
// Viewer distances, across the ground, at which the tint starts and at which it is complete
uniform vec2 dvd_coverageTintFade;

// patches: the ground variation at this pixel, all of which the grass this stands in for takes
vec3 applyCoverageTint(in vec3 albedo, in vec2 patches) {
    const float fade = smoothstep(dvd_coverageTintFade.x, dvd_coverageTintFade.y, distance(VAR._vertexW.xz, dvd_CameraPosition.xz));
    if (fade <= 0.f) {
        return albedo;
    }
    // The mask lies over the terrain like the blend maps
    const float coverage = texture(texOcclusion, vec3(VAR._texCoord, 0)).r;
    const vec3 grass = dvd_coverageTint.rgb * groundVariationTint(patches, vec2(1.f));
    return mix(albedo, grass, coverage * dvd_coverageTint.a * fade);
}
#endif //HAS_COVERAGE_TINT && !PRE_PASS

vec4 BuildTerrainData( out vec3 normalWV )
{
    const vec2 waterData = GetTerrainWaterData();
    vec4 terrainAlbedo;

#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS)
    vec2 uv = ScaledTextureCoords( VAR._texCoord, TEXTURE_TILE_SIZE );
#if defined( SHADE_RELIEF_NORMALS )
    const mat3 tbnWV           = GetTerrainTBNWV();
    const vec3 surfaceNormalWV = tbnWV[2];
#elif defined( TERRAIN_POM )
    const vec3 surfaceNormalWV = GetTerrainSurfaceNormalWV();
#endif
#if defined( TERRAIN_POM )
    const vec3 eyeTS = terrainNeedsRay( VAR._vertexWV.xyz, waterData.x, VAR._LoDLevel )
                     ? terrainEyeTS( surfaceNormalWV )
                     : vec3( 0.f );
#elif defined( TERRAIN_HEIGHT_BLEND )
    const vec3 eyeTS = vec3( 0.f );
#endif
#if defined( TERRAIN_POM ) || defined( TERRAIN_HEIGHT_BLEND )
    uv = terrainDetailUV( uv,                         //baseUV
                          VAR._texCoord,              //splatUV
                          eyeTS,                      //eyeTS
                          waterData.x,                //submerged
                          length( VAR._vertexWV.xyz ),//distanceToEye
                          VAR._LoDLevel );            //ring
#endif
    buildBlendedSurface( uv, terrainAlbedo, normalWV );
#if defined( SHADE_RELIEF_NORMALS )
    normalWV = normalize( tbnWV * mix( normalWV, getUnderwaterNormal(), waterData.x ) );
#else
    normalWV = normalize( unpackNormal( sampleTexSceneNormals().rg ) );
#endif
#else //MAIN_DISPLAY_PASS && !PRE_PASS
    vec3 blendedNormal = vec3(0.f);
    buildBlendedSurface( ScaledTextureCoords( VAR._texCoord, TEXTURE_TILE_SIZE ), terrainAlbedo, blendedNormal );
    const vec3 normalMap = mix(blendedNormal, getUnderwaterNormal(), waterData.x);
    normalWV = normalize(GetTerrainTBNWV() * normalMap);
#endif //MAIN_DISPLAY_PASS && !PRE_PASS

    const vec2 patches = groundPatches(VAR._vertexW.xz);
    terrainAlbedo.rgb *= groundVariationTint(patches, _groundVariationShare);
#if defined(HAS_COVERAGE_TINT) && !defined(PRE_PASS)
    terrainAlbedo.rgb = applyCoverageTint(terrainAlbedo.rgb, patches);
#endif //HAS_COVERAGE_TINT && !PRE_PASS

    const vec4 dryGround = mix(terrainAlbedo, getUnderwaterAlbedo(VAR._texCoord * dvd_underwaterTileScale, waterData.y), waterData.x);
    const vec4 ret = applyShoreWetness( dryGround, waterData.x );
    _private_roughness = ret.a;
    return ret;
}
#endif //MAIN_DISPLAY_PASS && PRE_PASS

#endif //_TERRAIN_SPLATTING_FRAG_
