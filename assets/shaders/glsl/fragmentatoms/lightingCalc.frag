// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#ifndef _LIGHTING_CALC_FRAG_
#define _LIGHTING_CALC_FRAG_

#include "lightInput.cmn"

#include "IBL.frag"

#if defined(SHADING_MODE_PBR)
#include "pbr.frag"
#else //SHADING_MODE_PBR...
#include "specialBRDFs.frag"
#endif //SHADING_MODE_PBR..

// Same as "Saturate(tan(acos(ndl)))" but maybe faster?
#define TanAcosNdL(NdL) (Saturate(sqrt(1.f - Squared(NdL)) / NdL))
#define GetNdotL(N, L) clamp(dot(N, L), M_EPSILON, 1.f)

float getShadowMultiplier(in vec3 normalWV, in vec4 positionDx, in vec4 positionDy)
{
    float ret = 1.f;

    for (int lightIdx = 0; lightIdx < DIRECTIONAL_LIGHT_COUNT; ++lightIdx)
    {
        const Light light = dvd_LightSource[lightIdx];

        const vec3 lightVec = normalize(-light._directionWV.xyz);
        const int shadowIndex = dvd_LightSource[lightIdx]._options.y;
        ret *= (shadowIndex >= 0 ? getShadowMultiplierDirectional(shadowIndex, TanAcosNdL(GetNdotL(normalWV, lightVec)), positionDx, positionDy) : 1.f);
    }

    const uint cluster = GetClusterIndex(gl_FragCoord);
    const uint lightIndexOffset = lightGrid[cluster]._offset;

    const uint lightCountPoint = lightGrid[cluster]._countPoint;
    for (int i = 0; i < lightCountPoint; ++i)
    {
        const Light light = dvd_LightSource[globalLightIndexList[lightIndexOffset + i] + DIRECTIONAL_LIGHT_COUNT];
        ret *= (light._options.y >= 0 ? getShadowMultiplierPoint( light._options.y, TanAcosNdL(GetNdotL(normalWV, normalize( light._positionWV.xyz - VAR._vertexWV.xyz ))), positionDx, positionDy) : 1.f);
    }

    const uint lightCountSpot = lightGrid[cluster]._countSpot;
    for (int i = 0; i < lightCountSpot; ++i)
    {
        const Light light = dvd_LightSource[globalLightIndexList[lightIndexOffset + lightCountPoint + i] + DIRECTIONAL_LIGHT_COUNT];
        ret *= (light._options.y >= 0 ? getShadowMultiplierSpot( light._options.y, TanAcosNdL(GetNdotL(normalWV, normalize( light._positionWV.xyz - VAR._vertexWV.xyz ))), positionDx, positionDy) : 1.f);
    }

    return ret;
}

vec3 getLightContribution(in PBRMaterial material, in vec3 N, in vec3 V, in bool receivesShadows,
                          in vec4 positionDx, in vec4 positionDy, vec3 radianceIn)
{
    radianceIn += material._emissive;

#if defined(SHADING_MODE_FLAT)
    radianceIn += material._diffuseColour * material._occlusion * (receivesShadows ? getShadowMultiplier(N, positionDx, positionDy) : 1.f);
#else //SHADING_MODE_FLAT

    uvec4 occluders = uvec4(0);
#if defined(MAIN_DISPLAY_PASS)
    // Isolate coverage and the IDs that reach the direct lighting loop.
    if ((giProbes[0].w & 240u) != 0u)
    {
        uvec4 data = screenReceiver(12u);
        if (data.w == 0u) return vec3(0);
        uvec4 ids = uvec4(data.yz & 65535u,data.yz >> 16u);
        return vec3(any(notEqual(ids,uvec4(0))) ? 1. : 0.,unpackUnorm4x8(data.x).w,.025);
    }
    if (receivesShadows)
    {
        uvec2 pair = screenReceiver(8u).yz;
        occluders = uvec4(pair & 65535u,pair >> 16u);
    }
#endif
    const float ndv = abs(dot(N, V)) + M_EPSILON;
    for ( uint lightIdx = 0u; lightIdx < DIRECTIONAL_LIGHT_COUNT; ++lightIdx )
    {
        const Light light = dvd_LightSource[lightIdx];
        const vec3 lightVec = normalize(-light._directionWV.xyz);
        const float ndl = GetNdotL(N, lightVec);
        const int shadowIndex = light._options.y;
        float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierDirectional(shadowIndex, TanAcosNdL(ndl), positionDx, positionDy) : 1.f;
        if (light._options.w != 0 && any(equal(occluders,uvec4(1u + lightIdx)))) shadowMultiplier = 0.;
        radianceIn += GetBRDF(lightVec, V, N, light._colour.rgb, shadowMultiplier, ndl, ndv, material);
    }

    const LightGrid grid = lightGrid[GetClusterIndex(gl_FragCoord)];
    const uint lightIndexOffset = grid._offset;

    const uint pointLightCount = grid._countPoint;
    for (uint i = 0u; i < pointLightCount; ++i)
    {
        const Light light = dvd_LightSource[globalLightIndexList[lightIndexOffset + i] + DIRECTIONAL_LIGHT_COUNT];
        const vec3 lightDir = light._positionWV.xyz - VAR._vertexWV.xyz;
        const vec3 lightVec = normalize(lightDir);

        const float ndl = GetNdotL(N, lightVec);
        const int shadowIndex = light._options.y;
        float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierPoint(shadowIndex, TanAcosNdL(ndl), positionDx, positionDy) : 1.f;

        const float att = pointAttenuation(length(lightDir), light._positionWV.w);
        if (light._options.w != 0 && any(equal(occluders,uvec4(1u + globalLightIndexList[lightIndexOffset + i] + DIRECTIONAL_LIGHT_COUNT)))) shadowMultiplier = 0.;
        radianceIn += GetBRDF(lightVec, V, N, light._colour.rgb, att * shadowMultiplier, ndl, ndv, material);
    }

    const uint spotLightCount = grid._countSpot;
    for (uint i = 0u; i < spotLightCount; ++i)
    {
        const Light light = dvd_LightSource[globalLightIndexList[lightIndexOffset + pointLightCount + i] + DIRECTIONAL_LIGHT_COUNT];
        const vec3 lightDir = light._positionWV.xyz - VAR._vertexWV.xyz;
        const vec3 lightVec = normalize(lightDir);

        const float ndl = GetNdotL(N, lightVec);
        const int shadowIndex = light._options.y;
        float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierSpot(shadowIndex, TanAcosNdL(ndl), positionDx, positionDy) : 1.f;

        const vec3  spotDirectionWV = normalize(light._directionWV.xyz);
        const float theta = dot(lightVec, normalize(-spotDirectionWV));
        const float att = spotAttenuation(light, length(lightDir), theta);

        if (light._options.w != 0 && any(equal(occluders,uvec4(1u + globalLightIndexList[lightIndexOffset + pointLightCount + i] + DIRECTIONAL_LIGHT_COUNT)))) shadowMultiplier = 0.;
        radianceIn += GetBRDF(lightVec, V, N, light._colour.rgb, att * shadowMultiplier, ndl, ndv, material);
    }
#endif //SHADING_MODE_FLAT

    return radianceIn;
}

vec3 computeViewDirectionWV()
{
    return normalize( mat3( dvd_ViewMatrix ) * normalize( dvd_CameraPosition - VAR._vertexW.xyz ) );
}

#endif //_LIGHTING_CALC_FRAG_
