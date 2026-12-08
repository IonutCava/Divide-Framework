// Copyright (c) 2026 DIVIDE-Studio

#ifndef _PARALLAX_FRAG_
#define _PARALLAX_FRAG_

// Parallax occlusion mapping: a linear march through a height map followed by one secant refinement.
//
// heightChannel picks the texel component that holds the height, for example vec4(0, 0, 0, 1) for alpha. Height 1 is
// the surface and 0 the deepest point. viewTS is the direction from the surface to the eye in tangent space, with z
// along the normal. heightScale is the UV distance the deepest point appears to shift by when seen at 45 degrees.
// The caller passes the UV gradients, so the march may run in non-uniform control flow. The step count goes from
// maxSteps at grazing angles to minSteps head-on; 0 steps or a scale of 0 returns uv unchanged.
vec2 ParallaxOcclusionUV(sampler2DArray heightMap, const float layer, const vec4 heightChannel,
                         const vec2 uv, const vec2 dUVdx, const vec2 dUVdy,
                         const vec3 viewTS, const float heightScale, const int minSteps, const int maxSteps)
{
    const float facing = clamp(abs(viewTS.z), 0.f, 1.f);
    const int steps = int(mix(float(maxSteps), float(minSteps), facing) + 0.5f);
    if (steps <= 0 || heightScale <= 0.f)
    {
        return uv;
    }

    const float layerStep = 1.f / float(steps);
    // Limit the shift at grazing angles, where viewTS.z approaches 0.
    const vec2 uvStep = (viewTS.xy / max(facing, 0.05f)) * heightScale * layerStep;

    vec2 currentUV = uv;
    float currentLayer = 0.f;
    float currentDepth = 1.f - dot(textureGrad(heightMap, vec3(currentUV, layer), dUVdx, dUVdy), heightChannel);
    vec2 previousUV = currentUV;
    float previousLayer = currentLayer;
    float previousDepth = currentDepth;

    for (int i = 0; i < steps && currentLayer < currentDepth; ++i)
    {
        previousUV = currentUV;
        previousLayer = currentLayer;
        previousDepth = currentDepth;

        currentUV -= uvStep;
        currentLayer += layerStep;
        currentDepth = 1.f - dot(textureGrad(heightMap, vec3(currentUV, layer), dUVdx, dUVdy), heightChannel);
    }

    // Intersect the ray with the straight line between the last two height samples.
    const float before = previousDepth - previousLayer;
    const float after = currentDepth - currentLayer;
    const float span = before - after;
    const float t = span > 1e-6f ? clamp(before / span, 0.f, 1.f) : 0.f;
    return mix(previousUV, currentUV, t);
}

#endif //_PARALLAX_FRAG_
