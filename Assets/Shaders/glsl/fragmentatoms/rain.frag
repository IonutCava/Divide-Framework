// Copyright (c) 2026 DIVIDE-Studio

#ifndef _RAIN_FRAG_
#define _RAIN_FRAG_

// Scene rain. Surfaces that world AO leaves open to the sky get wet: porous materials darken, roughness drops, flat ground
// ripples and water runs down walls. The prepass writes the wet normal and roughness, so lighting and screen-space
// reflections both see them. The main pass only darkens the diffuse colour. Where it also evaluates the decals
// (RAIN_AFTER_DECALS), the prepass leaves the surface dry and the main pass wets it on top of them.

#include "sceneData.cmn"

#if !defined(DISABLE_WORLD_AO) && defined(MAIN_DISPLAY_PASS)

#include "worldAO.frag"

#define RAIN_ENABLED() (dvd_RainIntensity > 0.f)

// depthPass.glsl and material.glsl must agree on this
#if defined(SCENE_NORMALS_FORWARD_ONLY) && !defined(NO_DECALS) && MAX_DECALS_PER_CLUSTER > 0
#define RAIN_AFTER_DECALS
#endif //SCENE_NORMALS_FORWARD_ONLY && !NO_DECALS && MAX_DECALS_PER_CLUSTER > 0

// Hashes whole cells, so neighbouring cells agree at their shared corners on every compiler.
vec3 rainHash3(in vec2 cell)
{
    uvec3 h = uvec3(ivec2(cell), 0x9e37) * uvec3(0x9e3779b9u, 0x85ebca6bu, 0xc2b2ae35u);
    h = uvec3(h.x ^ h.y ^ h.z) * uvec3(0x7feb352du, 0x846ca68bu, 0x27d4eb2fu);
    h ^= h >> 15u;
    h *= 0x7feb352du;
    h ^= h >> 16u;
    return vec3(h >> 8u) * (1.f / 16777216.f);
}

float rainValueNoise(in vec2 p)
{
    const vec2 i = floor(p);
    const vec2 f = p - i;
    const vec2 u = f * f * (3.f - 2.f * f);
    return mix(mix(rainHash3(i).x, rainHash3(i + vec2(1.f, 0.f)).x, u.x),
               mix(rainHash3(i + vec2(0.f, 1.f)).x, rainHash3(i + vec2(1.f, 1.f)).x, u.x), u.y);
}

// Faces the camera on double-sided materials, like the shading normal, so the underside of a thin roof stays dry.
vec3 rainGeometricNormalW(in NodeMaterialData data)
{
    const float side = dvd_IsDoubleSided(data) && !gl_FrontFacing ? -1.f : 1.f;
    return normalize(mat3(dvd_InverseViewMatrix) * VAR._normalWV) * side;
}

// Wetness in [0, 1] and how much of it is flat, standing water rather than a film on a wall.
float rainWetness(in vec3 positionW, in vec3 geometricNormalW, out float flatness)
{
    flatness = smoothstep(0.55f, 0.85f, geometricNormalW.y);
    // Undersides stay dry
    const float exposed = smoothstep(-0.5f, -0.05f, geometricNormalW.y);
    if (exposed <= 0.f)
    {
        return 0.f;
    }
    // Walls look a little outside themselves so that their own top does not cover them
    const vec3 probe = positionW + geometricNormalW * mix(0.12f, 0.02f, Saturate(geometricNormalW.y));
    return exposed * smoothstep(0.f, 0.45f, dvd_RainIntensity) * worldAOSkyVisibility(probe, 0.12f);
}

// Take the derivatives before an alpha discard: GLSL makes them undefined after it.
mat2 rainPixelXZ()
{
    if (!RAIN_ENABLED())
    {
        return mat2(0.f);
    }
    return mat2(dFdx(VAR._vertexW.xz), dFdy(VAR._vertexW.xz));
}

#if defined(WET_PUDDLES)
// Breaks up the painted edge of a puddle in world space. Small scales fade first where a pixel spans a long strip of ground.
float puddleShoreRoughness(in float roughness, in vec2 p, in float footprint)
{
    const mat2 turn = mat2(0.8f, 0.6f, -0.6f, 0.8f);
    const vec2 q = turn * (p * vec2(1.9f, 1.25f));
    const float banks = rainValueNoise(q) - 0.5f;
    const float lobes = rainValueNoise(turn * q * 3.7f + vec2(7.2f, 2.4f)) - 0.5f;
    const float grit = rainValueNoise(p * 21.f) - 0.5f;
    const float relief = banks * 0.42f + lobes * 0.28f * (1.f - smoothstep(0.032f, 0.11f, footprint))
                       + grit * 0.14f * (1.f - smoothstep(0.009f, 0.035f, footprint));
    const float ridge = smoothstep(0.09f, 0.27f, relief);
    return clamp(roughness + (relief + 0.23f * ridge) * (1.f - smoothstep(0.12f, 0.36f, footprint)), 0.035f, 1.f);
}
#endif //WET_PUDDLES

// Expanding rings from drops that land on a jittered grid. Returns the height gradient in world XZ.
vec2 rainRippleGradient(in vec2 p, in float timeS, in mat2 pixelXZ, in float footprintSq)
{
    const float cellSize = 0.2f;
    const float ringWidth = 0.012f;
    const float phaseScale = 2.35f;
    const float waveNumber = phaseScale / ringWidth;
    const vec2 base = floor(p / cellSize);
    vec2 gradient = vec2(0.f);
    for (int y = -1; y <= 1; ++y)
    {
        for (int x = -1; x <= 1; ++x)
        {
            const vec2 cell = base + vec2(x, y);
            const vec3 h = rainHash3(cell);
            const vec2 centre = (cell + 0.15f + 0.7f * h.xy) * cellSize;
            const float period = 0.55f + 0.5f * h.z;
            const float age = fract(timeS / period + h.x * 7.13f);
            const float radius = age * 0.11f;
            const vec2 offset = p - centre;
            const float distance = length(offset);
            const float ring = (distance - radius) / ringWidth;
            // Eases in, so a new ring never pops into view, and dies out as it spreads
            const float amplitude = max(1.f - 2.f * age, 0.f) * smoothstep(0.f, 0.09f, age) * (1.5f + 1.9f * age)
                                  * step(h.y, 0.2f + 0.45f * dvd_RainIntensity);
            if (amplitude > 0.f && abs(ring) < 6.f)
            {
                const vec2 radial = offset / max(distance, 1e-5f);
                const vec2 radialStep = radial * pixelXZ;
                const float radialSq = dot(radialStep, radialStep);
                // At a grazing angle the long axis can follow the crest. Its ends still cross the curved wave even when
                // the first derivative is zero.
                const float tangentSq = max(footprintSq - radialSq, 0.f);
                const float bend = sqrt(distance * distance + 0.25f * tangentSq) - distance;
                const float phaseSq = waveNumber * waveNumber * (radialSq + 4.f * bend * bend);
                // Gaussian approximation of a tent filter (variance 1/6 pixel squared)
                const float exponent = 0.35f * ring * ring + phaseSq / 12.f;
                const float centreFade = smoothstep(0.f, max(0.25f * footprintSq, 1e-8f), distance * distance);
                gradient += radial * (amplitude * centreFade * cos(ring * phaseScale) * exp(-exponent));
            }
        }
    }
    return gradient;
}

// Uneven vertical sheets of water, moving down. axis is a position along a horizontal world axis.
float rainWallStreaks(in float axis, in float height, in float timeS)
{
    return smoothstep(0.35f, 0.85f, rainValueNoise(vec2(axis * 9.f, height * 0.6f + timeS * 1.4f)) *
                                    (0.6f + 0.4f * rainValueNoise(vec2(axis * 2.3f, height * 0.15f))));
}

// Prepass: turns the normal and roughness wet before they are written to the scene normals target.
// Filter the roughness for specular AA after this: wetting sharpens the highlight, and thin wet edges would flicker.
void applyRainGBuffer(in NodeMaterialData data, inout vec3 normalWV, inout float roughness, in mat2 pixelXZ)
{
    if (!RAIN_ENABLED())
    {
        return;
    }
    const vec3 positionW = VAR._vertexW.xyz;
    const vec3 geometricNormalW = rainGeometricNormalW(data);
    float flatness = 0.f;
    const float wetness = rainWetness(positionW, geometricNormalW, flatness);
    if (wetness <= 0.f)
    {
        return;
    }

    const float timeS = MSToSeconds(dvd_GameTimeMS);
    vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
    if (flatness > 0.f)
    {
        const float footprintSq = dot(pixelXZ[0], pixelXZ[0]) + dot(pixelXZ[1], pixelXZ[1]);
#if defined(WET_PUDDLES)
        roughness = mix(roughness, puddleShoreRoughness(roughness, positionW.xz, sqrt(footprintSq)), wetness * flatness);
#endif //WET_PUDDLES
        // Smooth areas of the material read as standing water: flatten them and let the rings show
        const float puddle = (1.f - smoothstep(0.12f, 0.5f, roughness)) * flatness * wetness;
        normalW = normalize(mix(normalW, geometricNormalW, puddle));
        const vec2 gradient = rainRippleGradient(positionW.xz, timeS, pixelXZ, footprintSq) * (0.25f + 0.75f * puddle) * flatness * wetness;
        normalW = normalize(normalW + vec3(-gradient.x, 0.f, -gradient.y) * 0.2f);
        roughness = mix(roughness, min(roughness, 0.035f), puddle);
        roughness = mix(roughness, roughness * 0.3f + 0.04f, flatness * wetness * 0.9f);
    }
    if (flatness < 1.f)
    {
        // Blend two fixed projections. A direction taken from the normal would scramble the streaks on curved walls.
        const vec2 facing = Squared(geometricNormalW.xz);
        const float streaks = mix(rainWallStreaks(positionW.x, positionW.y, timeS), rainWallStreaks(positionW.z, positionW.y, timeS),
                                  facing.x / max(facing.x + facing.y, 1e-6f));
        const float wallWet = (1.f - flatness) * wetness * (0.45f + 0.55f * streaks);
        roughness = mix(roughness, roughness * 0.35f + 0.05f, wallWet);
    }
    normalWV = normalize(mat3(dvd_ViewMatrix) * normalW);
}

// Main pass: porous surfaces absorb more light when wet.
float rainDiffuseScale(in NodeMaterialData data)
{
    if (!RAIN_ENABLED())
    {
        return 1.f;
    }
    float flatness = 0.f;
    const float wetness = rainWetness(VAR._vertexW.xyz, rainGeometricNormalW(data), flatness);
    return mix(1.f, mix(0.68f, 0.62f, flatness), wetness);
}

#else //!DISABLE_WORLD_AO && MAIN_DISPLAY_PASS

#define RAIN_ENABLED() false
#define rainPixelXZ() mat2(0.f)
#define applyRainGBuffer(DATA, NORMAL, ROUGHNESS, PIXEL_XZ)
#define rainDiffuseScale(DATA) 1.f

#endif //!DISABLE_WORLD_AO && MAIN_DISPLAY_PASS

#if defined(MAIN_DISPLAY_PASS)
// Folds the decals and then the water into the material's unfiltered roughness. Returns it filtered for specular AA.
float applyDecalAndRainRoughness(in NodeMaterialData data, inout vec3 normalWV, in DecalChannel1 decalRoughness, in float unfiltered, in float normalDerivativesSq)
{
    float roughness = Saturate(DecalApply1(decalRoughness, applySpecularAA(unfiltered, normalDerivativesSq)));
    if (RAIN_ENABLED())
    {
        // Decals get wet too. Add only what the water changes, so sheltered surfaces look the same in the rain
        const float dry = Saturate(DecalApply1(decalRoughness, unfiltered));
        float wet = dry;
        applyRainGBuffer(data, normalWV, wet, rainPixelXZ());
        roughness += applySpecularAA(wet, normalDerivativesSq) - applySpecularAA(dry, normalDerivativesSq);
        roughness = clamp(roughness, wet, 1.f);
    }
    return roughness;
}
#endif //MAIN_DISPLAY_PASS

#endif //_RAIN_FRAG_
