// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#ifndef _LIGHTING_CALC_FRAG_
#define _LIGHTING_CALC_FRAG_

#if !defined(NODE_PREVIEW_STUDIO)
#include "lightInput.cmn"
#endif

#include "IBL.frag"

#if defined(SHADING_MODE_PBR)
#include "pbr.frag"
#else //SHADING_MODE_PBR...
#include "specialBRDFs.frag"
#endif //SHADING_MODE_PBR..

// Same as "Saturate(tan(acos(ndl)))" but maybe faster?
#define TanAcosNdL(NdL) (Saturate(sqrt(1.f - Squared(NdL)) / NdL))
#define GetNdotL(N, L) clamp(dot(N, L), M_EPSILON, 1.f)

#define SpotConeIntensity(theta, cosInner, cosOuter) (((cosInner) > (cosOuter)) ? Saturate(((theta) - (cosOuter)) / ((cosInner) - (cosOuter))) : step((cosOuter), (theta)))

#if !defined(NODE_PREVIEW_STUDIO)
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
#endif

vec3 getLightContribution(in PBRMaterial material, in vec3 N, in vec3 V, in bool receivesShadows,
                          in vec4 positionDx, in vec4 positionDy, vec3 radianceIn)
{
    radianceIn += material._emissive;

#if defined(NODE_PREVIEW_STUDIO)
    const float ndv = max(abs(dot(N, V)), M_EPSILON);
    const mat3 worldToView = mat3(dvd_ViewMatrix);
    const vec3 keyDirection = normalize(worldToView * vec3(-0.45f, 0.72f, 0.52f));
    const vec3 fillDirection = normalize(worldToView * vec3(0.62f, 0.35f, 0.70f));
    const vec3 rimDirection = normalize(worldToView * vec3(0.12f, 0.82f, -0.56f));
#if defined(SHADING_MODE_FLAT)
    radianceIn += material._diffuseColour * (vec3(1.0f, 0.91f, 0.78f) * max(dot(N, keyDirection), 0.f) * 0.76f);
    radianceIn += material._diffuseColour * (vec3(0.62f, 0.76f, 1.0f) * max(dot(N, fillDirection), 0.f) * 0.37f);
    radianceIn += material._diffuseColour * (vec3(1.0f) * max(dot(N, rimDirection), 0.f) * 0.54f);
#else
    radianceIn += GetBRDF(keyDirection, V, N, vec3(1.0f, 0.91f, 0.78f), 2.4f, GetNdotL(N, keyDirection), ndv, material);
    radianceIn += GetBRDF(fillDirection, V, N, vec3(0.62f, 0.76f, 1.0f), 1.15f, GetNdotL(N, fillDirection), ndv, material);
    radianceIn += GetBRDF(rimDirection, V, N, vec3(1.0f, 1.0f, 1.0f), 1.7f, GetNdotL(N, rimDirection), ndv, material);
#endif
#elif defined(SHADING_MODE_FLAT)
    radianceIn += material._diffuseColour * material._occlusion * (receivesShadows ? getShadowMultiplier(N, positionDx, positionDy) : 1.f);
#else //SHADING_MODE_FLAT

    const float ndv = abs(dot(N, V)) + M_EPSILON;
    for ( uint lightIdx = 0u; lightIdx < DIRECTIONAL_LIGHT_COUNT; ++lightIdx )
    {
        const Light light = dvd_LightSource[lightIdx];
        const vec3 lightVec = normalize(-light._directionWV.xyz);
        const float ndl = GetNdotL(N, lightVec);
        const int shadowIndex = light._options.y;
        const float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierDirectional(shadowIndex, TanAcosNdL(ndl), positionDx, positionDy) : 1.f;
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
        const float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierPoint(shadowIndex, TanAcosNdL(ndl), positionDx, positionDy) : 1.f;

        const float att = Saturate(1.f - (Squared(length(lightDir)) / Squared(light._positionWV.w)));
        radianceIn += GetBRDF(lightVec, V, N, light._colour.rgb, Squared(att) * shadowMultiplier, ndl, ndv, material);
    }

    const uint spotLightCount = grid._countSpot;
    for (uint i = 0u; i < spotLightCount; ++i)
    {
        const Light light = dvd_LightSource[globalLightIndexList[lightIndexOffset + pointLightCount + i] + DIRECTIONAL_LIGHT_COUNT];
        const vec3 lightDir = light._positionWV.xyz - VAR._vertexWV.xyz;
        const vec3 lightVec = normalize(lightDir);

        const float ndl = GetNdotL(N, lightVec);
        const int shadowIndex = light._options.y;
        const float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierSpot(shadowIndex, TanAcosNdL(ndl), positionDx, positionDy) : 1.f;

        const vec3  spotDirectionWV = normalize(light._directionWV.xyz);
        const float cosOuterConeAngle = light._colour.w;
        const float cosInnerConeAngle = light._directionWV.w;

        const float theta = dot(lightVec, normalize(-spotDirectionWV));
        const float intensity = SpotConeIntensity(theta, cosInnerConeAngle, cosOuterConeAngle);

        const float radius = mix(SpotConeSlantHeight(light), light._positionWV.w, 1.f - intensity);
        const float att = Saturate(1.0f - (Squared(length(lightDir)) / Squared(radius))) * intensity;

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
