// Copyright (c) 2026 DIVIDE-Studio

#ifndef _TERRAIN_SPLATTING_FRAG_
#define _TERRAIN_SPLATTING_FRAG_

#include "waterData.cmn"
#include "groundVariation.cmn"

#define UNDERWATER_ROUGNESS 0.3f

uniform float dvd_underwaterShorelineWidth;
uniform float dvd_underwaterShallowFade;
uniform float dvd_underwaterTileScale;
// How much of the ground variation's dry and lush colour, and of its brightness, each layer takes
uniform vec4 dvd_groundLayerDryness[MAX_TEXTURE_LAYERS];
uniform vec4 dvd_groundLayerBrightness[MAX_TEXTURE_LAYERS];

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

#define getScaledCoords(UV, AMNT) ScaledTextureCoords(UV, TEXTURE_TILE_SIZE)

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

vec4 getBlendedAlbedo() {
    vec4 albedo = vec4(0.f);
    float totalWeight = 0.f;
    _groundVariationShare = vec2(0.f);
    for (int i = 0; i < MAX_TEXTURE_LAYERS; ++i) {
        const vec4 blendAmnt = GetBlend(vec3(VAR._texCoord, i));
        _groundVariationShare += vec2(dot(blendAmnt, dvd_groundLayerDryness[i]), dot(blendAmnt, dvd_groundLayerBrightness[i]));
        const vec2 uv = getScaledCoords(VAR._texCoord, blendAmnt);
        // Albedo & Roughness
        for (int j = 0; j < 4; ++j) {
            const uint offset = Mad(i, 4u, j);
            albedo += SampleTextureNoTile(texDiffuse0, vec3(uv * CURRENT_TILE_FACTORS[offset], TerrainSlice( offset ))) * blendAmnt[j];
            totalWeight += blendAmnt[j];
        }
    }

    if (totalWeight > 0.f)
    {
        albedo /= totalWeight;
        _groundVariationShare /= totalWeight;
    }
    return albedo;
}

void BuildBlendedSurface(out vec4 albedo, out vec3 normal) {
    albedo = vec4(0.f);
    normal = vec3(0.f);
    float totalWeight = 0.f;
    _groundVariationShare = vec2(0.f);
    for (int i = 0; i < MAX_TEXTURE_LAYERS; ++i) {
        const vec4 blendAmnt = GetBlend(vec3(VAR._texCoord, i));
        _groundVariationShare += vec2(dot(blendAmnt, dvd_groundLayerDryness[i]), dot(blendAmnt, dvd_groundLayerBrightness[i]));
        const vec2 uv = getScaledCoords(VAR._texCoord, blendAmnt);

        for (int j = 0; j < 4; ++j) {
            const uint offset = Mad(i, 4u, j);
            const vec3 crtUV = vec3(uv * CURRENT_TILE_FACTORS[offset], TerrainSlice( offset ));
            const vec4 albedoAndRoughness = SampleTextureNoTile(texDiffuse0, crtUV);
            albedo += albedoAndRoughness * blendAmnt[j];
            normal += SampleNormalTextureNoTile(texNormalMap, crtUV).rgb * blendAmnt[j];
            totalWeight += blendAmnt[j];
        }
    }

    if (totalWeight > 0.f)
    {
        albedo /= totalWeight;
        _groundVariationShare /= totalWeight;
        normal = 2.f * normal / totalWeight - 1.f;
    }
    else
    {
        normal = vec3(0.f, 0.f, 1.f);
    }
}


#if defined(MAIN_DISPLAY_PASS) && defined(PRE_PASS)
vec4 GetBlendedNormalAndRoughness() {
    vec4 albedo = vec4(0.f);
    vec3 normal = vec3(0.f);
    BuildBlendedSurface(albedo, normal);
    return vec4(normal, albedo.a);
}

vec4 GetTerrainNormalWVAndRoughness() {
    const vec2 waterData = GetTerrainWaterData();
    vec4 normalAndRoughness = mix(GetBlendedNormalAndRoughness(), vec4(getUnderwaterNormal(), UNDERWATER_ROUGNESS), waterData.x);

    normalAndRoughness.xyz = normalize(GetTerrainTBNWV() * normalAndRoughness.xyz);
    _private_roughness = normalAndRoughness.w;

    return normalAndRoughness;
}

#else //MAIN_DISPLAY_PASS && PRE_PASS
vec4 getUnderwaterAlbedo(in vec2 uv, in float causticsStrength) {
    const float time2 = MSToSeconds(dvd_GameTimeMS) * 0.1f;
    const vec4 uvNormal = vec4(uv + time2.xx, uv + vec2(-time2, time2));

    const vec3 sand = GetCaustics(vec3(uv, 1)).rgb;
    const vec3 caustics = GetCaustics(vec3(uvNormal.xy, 0)).rgb + GetCaustics(vec3(uvNormal.zw, 0)).rgb;
    // Each layer averages about 0.5, so the bed keeps its brightness
    return vec4(sand * mix(vec3(1.f), caustics, causticsStrength), UNDERWATER_ROUGNESS);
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

vec4 BuildTerrainData(out vec3 normalWV) {
    const vec2 waterData = GetTerrainWaterData();
    vec4 terrainAlbedo = vec4(0.f);

#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS)
    terrainAlbedo = getBlendedAlbedo();
    normalWV = normalize(unpackNormal(sampleTexSceneNormals().rg));
#else //MAIN_DISPLAY_PASS && !PRE_PASS
    vec3 blendedNormal = vec3(0.f);
    BuildBlendedSurface(terrainAlbedo, blendedNormal);
    const vec3 normalMap = mix(blendedNormal, getUnderwaterNormal(), waterData.x);
    normalWV = normalize(GetTerrainTBNWV() * normalMap);
#endif //MAIN_DISPLAY_PASS && !PRE_PASS

    const vec2 patches = groundPatches(VAR._vertexW.xz);
    terrainAlbedo.rgb *= groundVariationTint(patches, _groundVariationShare);
#if defined(HAS_COVERAGE_TINT) && !defined(PRE_PASS)
    terrainAlbedo.rgb = applyCoverageTint(terrainAlbedo.rgb, patches);
#endif //HAS_COVERAGE_TINT && !PRE_PASS

    const vec4 ret = mix(terrainAlbedo, getUnderwaterAlbedo(VAR._texCoord * dvd_underwaterTileScale, waterData.y), waterData.x);
    _private_roughness = ret.a;
    return ret;
}
#endif //MAIN_DISPLAY_PASS && PRE_PASS

#endif //_TERRAIN_SPLATTING_FRAG_
