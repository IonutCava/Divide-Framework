// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#ifndef _LIGHTING_CALC_FRAG_
#define _LIGHTING_CALC_FRAG_

#include "lightInput.cmn"
#include "spotAttenuation.cmn"

#include "IBL.frag"

#if defined(SHADING_MODE_PBR)
#include "pbr.frag"
#else //SHADING_MODE_PBR...
#include "specialBRDFs.frag"
#endif //SHADING_MODE_PBR..

// Same as "Saturate(tan(acos(ndl)))" but maybe faster?
#define TanAcosNdL(NdL) (Saturate(sqrt(1.f - Squared(NdL)) / NdL))
#define GetNdotL(N, L) clamp(dot(N, L), M_EPSILON, 1.f)

void rectangleAxes(in Light light, out vec3 halfU, out vec3 halfV)
{
    const vec3 right = vec3(unpackHalf2x16(uint(light._options.z)), intBitsToFloat(light._options.w));
    const vec3 up = normalize(cross(right, light._directionWV.xyz));
    halfU = cross(light._directionWV.xyz, up) * light._colour.w;
    halfV = up * light._directionWV.w;
}

float pointVisibility(in Light light, in float ndl, in vec4 positionDx, in vec4 positionDy, in vec3 halfU, in vec3 halfV)
{
    return getShadowMultiplierPoint(light._options.y, TanAcosNdL(ndl), positionDx, positionDy,
                                    mat3(dvd_InverseViewMatrix) * halfU, mat3(dvd_InverseViewMatrix) * halfV);
}

// Signed solid angle from the perpendicular foot to a corner on the emitter plane.
float rectangleCorner(in float x, in float y, in float height)
{
    return atan(x * y, height * sqrt(x * x + y * y + height * height));
}

vec3 rectangleContribution(in Light light, in vec3 toCentre, in vec3 halfU, in vec3 halfV, in vec3 N, in vec3 V,
                           in float ndv, in PBRMaterial material)
{
    const float height = -dot(light._directionWV.xyz, toCentre);
    if (height <= 1e-5f)
    {
        return vec3(0.f);
    }

    // Integrate projected emitter area / distance squared exactly over each quadrant.
    // GetBRDF already includes the receiver cosine. No punctual attenuation is added.
    const vec2 extent = vec2(light._colour.w, light._directionWV.w);
    const vec2 centre = vec2(dot(toCentre, halfU), dot(toCentre, halfV)) / extent;
    float omega[9];
    for (int i = 0; i < 9; ++i)
    {
        const vec2 corner = centre + extent * vec2(i % 3 - 1, i / 3 - 1);
        omega[i] = rectangleCorner(corner.x, corner.y, height);
    }
    vec3 result = vec3(0.f);
    for (int i = 0; i < 4; ++i)
    {
        const int base = i + i / 2;
        const float angle = max(0.f, omega[base] + omega[base + 4] - omega[base + 1] - omega[base + 3]);
        const vec2 p = vec2(i % 2, i / 2) - 0.5f;
        const vec3 L = normalize(toCentre + p.x * halfU + p.y * halfV);
        const float ndl = dot(N, L);
        if (ndl > 0.f)
        {
            result += GetBRDF(L, V, N, light._colour.rgb, angle, min(ndl, 1.f), ndv, material);
        }
    }
    return result;
}

// The mask holds what the main view's camera sees. Reflections, blended surfaces and previews keep the cascades alone.
#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS) && !defined(OIT_PASS) && !defined(TRANSPARENCY_PASS) && !defined(NO_SSAO)
// How much of the mask a surface takes. A shader can define its own share before it includes this.
#if !defined(SCREEN_SPACE_SHADOW_SHARE)
#if defined(ALPHA_TEST_DEPTH_READY)
// Leaves and blades are thin and pass light on, and their crossed cards stand in for more detail than they hold. At full
// strength the cards would darken each other in hard-edged patches.
#define SCREEN_SPACE_SHADOW_SHARE 0.25f
#else //ALPHA_TEST_DEPTH_READY
#define SCREEN_SPACE_SHADOW_SHARE 1.f
#endif //ALPHA_TEST_DEPTH_READY
#endif //!SCREEN_SPACE_SHADOW_SHARE
#define GetScreenSpaceShadow(LIGHT) (HasScreenSpaceShadow(LIGHT) ? mix(1.f, SampleScreenTexture(texSSAO).g, SCREEN_SPACE_SHADOW_SHARE) : 1.f)
#else //MAIN_DISPLAY_PASS...
#define GetScreenSpaceShadow(LIGHT) 1.f
#endif //MAIN_DISPLAY_PASS...

// Cascades and contact shadows often see the same occluder, so the darker one wins instead of both adding up
float directionalVisibility(in Light light, in float tanAcosNdL, in vec4 positionDx, in vec4 positionDy)
{
    return min(getShadowMultiplierDirectional(light._options.y, tanAcosNdL, positionDx, positionDy), GetScreenSpaceShadow(light));
}

float getShadowMultiplier(in vec3 normalWV, in vec4 positionDx, in vec4 positionDy)
{
    float ret = 1.f;

    for (int lightIdx = 0; lightIdx < DIRECTIONAL_LIGHT_COUNT; ++lightIdx)
    {
        const Light light = dvd_LightSource[lightIdx];

        const vec3 lightVec = normalize(-light._directionWV.xyz);
        ret *= (light._options.y >= 0 ? directionalVisibility(light, TanAcosNdL(GetNdotL(normalWV, lightVec)), positionDx, positionDy) : 1.f);
    }

    const uint cluster = GetClusterIndex(gl_FragCoord);
    const uint lightIndexOffset = lightGrid[cluster]._offset;

    const uint lightCountPoint = lightGrid[cluster]._countPoint;
    for (int i = 0; i < lightCountPoint; ++i)
    {
        const Light light = dvd_LightSource[globalLightIndexList[lightIndexOffset + i] + DIRECTIONAL_LIGHT_COUNT];
        if (light._options.y >= 0)
        {
            vec3 halfU = vec3(0.f);
            vec3 halfV = vec3(0.f);
            const vec3 lightDir = light._positionWV.xyz - VAR._vertexWV.xyz;
            if (light._colour.w > 0.f)
            {
                if (dot(lightDir, lightDir) >= Squared(light._positionWV.w) || dot(light._directionWV.xyz, lightDir) >= 0.f)
                {
                    continue;
                }
                rectangleAxes(light, halfU, halfV);
            }
            const float ndl = GetNdotL(normalWV, normalize(lightDir));
            ret *= pointVisibility(light, ndl, positionDx, positionDy, halfU, halfV);
        }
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

    const float ndv = abs(dot(N, V)) + M_EPSILON;
    for ( uint lightIdx = 0u; lightIdx < DIRECTIONAL_LIGHT_COUNT; ++lightIdx )
    {
        const Light light = dvd_LightSource[lightIdx];
        const vec3 lightVec = normalize(-light._directionWV.xyz);
        const float ndl = GetNdotL(N, lightVec);
        const float shadowMultiplier = light._options.y >= 0 && receivesShadows ? directionalVisibility(light, TanAcosNdL(ndl), positionDx, positionDy) : 1.f;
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
        const float distanceSq = dot(lightDir, lightDir);
        const float rangeSq = Squared(light._positionWV.w);
        if (distanceSq >= rangeSq)
        {
            continue;
        }
        if (light._colour.w > 0.f)
        {
            if (dot(light._directionWV.xyz, lightDir) < 0.f)
            {
                vec3 halfU, halfV;
                rectangleAxes(light, halfU, halfV);
                // Maximum receiver cosine numerator over the four quadrature points.
                if (dot(N, lightDir) + 0.5f * (abs(dot(N, halfU)) + abs(dot(N, halfV))) <= 0.f)
                {
                    continue;
                }
                const float visibility = shadowIndex >= 0 && receivesShadows ? pointVisibility(light, ndl, positionDx, positionDy, halfU, halfV) : 1.f;
                if (visibility > 0.f)
                {
                    const float fade = 1.f - smoothstep(0.64f * rangeSq, rangeSq, distanceSq);
                    radianceIn += rectangleContribution(light, lightDir, halfU, halfV, N, V, ndv, material) * (fade * visibility);
                }
            }
            continue;
        }
        const float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? pointVisibility(light, ndl, positionDx, positionDy, vec3(0.f), vec3(0.f)) : 1.f;
        const float att = Saturate(1.f - distanceSq / rangeSq);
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

        const vec3  spotDirectionWV = normalize(light._directionWV.xyz);
        const float cosOuterConeAngle = light._colour.w;
        const float cosInnerConeAngle = light._directionWV.w;

        const float theta = dot(lightVec, -spotDirectionWV);
        const float att = SpotAttenuation(theta, cosInnerConeAngle, cosOuterConeAngle,
                                          light._positionWV.w, SpotConeSlantHeight(light), dot(lightDir, lightDir));

        if (att > 0.f)
        {
            const float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierSpot(shadowIndex, TanAcosNdL(ndl), positionDx, positionDy) : 1.f;
            radianceIn += GetBRDF(lightVec, V, N, light._colour.rgb, att * shadowMultiplier, ndl, ndv, material);
        }
    }
#endif //SHADING_MODE_FLAT

    return radianceIn;
}

vec3 computeViewDirectionWV()
{
    return normalize( mat3( dvd_ViewMatrix ) * normalize( dvd_CameraPosition - VAR._vertexW.xyz ) );
}

#endif //_LIGHTING_CALC_FRAG_
