-- Compute.Resample

// Copyright (c) 2026 DIVIDE-Studio

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D captureImage;
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_DRAW, IMAGE_0, rgba16f) uniform ACCESS_W image2D targetImage;

// Copies the capture to the size of the target. Alpha tells the filter which texels hold a reflection. Colour is zero where
// alpha is, so averages of texels, such as the mip chain, stay weighted by alpha.
layout(local_size_x = LOCAL_SIZE, local_size_y = LOCAL_SIZE, local_size_z = 1) in;
void main()
{
    const ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
    const ivec2 size = imageSize(targetImage);
    if (any(greaterThanEqual(texel, size)))
    {
        return;
    }

    const vec2 uv = (vec2(texel) + 0.5f) / vec2(size);
    const bool covered = all(greaterThanEqual(uv, coveredArea.xy)) && all(lessThanEqual(uv, coveredArea.zw));
    imageStore(targetImage, texel, covered ? vec4(textureLod(captureImage, uv, 0.f).rgb, 1.f) : vec4(0.f));
}

-- Compute.Filter

// Copyright (c) 2026 DIVIDE-Studio

#include "pbrHelpers.comp"
#include "iblComposition.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D sourceImage;
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_DRAW, IMAGE_0, rgba16f) uniform ACCESS_W image2D targetImage;

// Keeps rays that graze or miss the mirror plane, next to the horizon of a large one, just in front of it
#define MIN_NDOTV 0.01f

// The solid angle of one texel of the source's base level around a point of the image plane at depth 1
float getTexelSolidAngle(in vec2 imagePlane, in float texelArea)
{
    const float invDistanceSq = 1.f / (1.f + dot(imagePlane, imagePlane));
    return texelArea * invDistanceSq * sqrt(invDistanceSq);
}

// The probes' prefilter (irradianceCalc.glsl) must assume that the surface faces the viewer. Here the plane and the view ray of
// each texel are known, so the lobe keeps its shape and stretches at grazing angles. Like the probes, it treats everything as
// far away: the image holds no distances.
vec4 filterReflection(in vec2 uv, in float roughness)
{
    const vec2 texelSize = 2.f * tanHalfFoV / vec2(textureSize(sourceImage, 0));
    const float texelArea = texelSize.x * texelSize.y;

    // The view ray continues through the mirror into the reflected image, so V is its opposite
    const vec3 N = planeNormalV;
    vec3 V = -normalize(vec3((uv * 2.f - 1.f) * tanHalfFoV, -1.f));
    const float viewHeight = dot(N, V);
    if (viewHeight < MIN_NDOTV)
    {
        V = normalize(V + N * (MIN_NDOTV - viewHeight));
    }
    const float NoV = max(dot(N, V), MIN_NDOTV);

    vec4 sum = vec4(0.f);
    float totalWeight = 0.f;
    for (uint i = 0u; i < NUM_SAMPLES; ++i)
    {
        const vec3 H = importanceSampleGGX(hammersley(i, NUM_SAMPLES), roughness, N);
        const float VoH = dot(V, H);
        if (VoH <= 0.f)
        {
            continue;
        }
        const vec3 L = 2.f * VoH * H - V;
        const float NoL = dot(N, L);
        // Fold the reflected direction back through the mirror, to where the image shows what lies along it
        const vec3 imageDirection = L - 2.f * NoL * N;
        if (NoL <= 0.f || imageDirection.z >= 0.f)
        {
            continue;
        }

        const vec2 imagePlane = imageDirection.xy / -imageDirection.z;
        const vec2 sampleUV = (imagePlane / tanHalfFoV) * 0.5f + 0.5f;
        if (any(lessThan(sampleUV, vec2(0.f))) || any(greaterThan(sampleUV, vec2(1.f))))
        {
            continue;
        }

        // A sample stands for a wider part of the image where the lobe is thin, so it reads a smaller mip there
        const float NoH = Saturate(dot(N, H));
        const float pdf = D_GGX(NoH, roughness) * NoH / (4.f * VoH) + 0.001f;
        const float sampleSolidAngle = 1.f / (float(NUM_SAMPLES) * pdf);
        const float lod = max(0.5f * log2(sampleSolidAngle / getTexelSolidAngle(imagePlane, texelArea)), 0.f);

        // The same weight as the BRDF lookup table this image is multiplied with (irradianceCalc.glsl)
        const float weight = V_SmithGGXCorrelated(NoV, NoL, roughness) * VoH * NoL / max(NoH, 0.001f);
        sum += textureLod(sourceImage, sampleUV, lod) * weight;
        totalWeight += weight;
    }

    // Samples outside the reflection carry no alpha: the rest share their weight
    if (sum.a > 0.001f * totalWeight)
    {
        return vec4(sum.rgb / sum.a, 1.f);
    }
    // The whole lobe missed the reflection: fall back to the nearest part of it that a wide average finds
    const vec4 average = textureLod(sourceImage, uv, float(textureQueryLevels(sourceImage) - 1));
    return average.a > 0.f ? vec4(average.rgb / average.a, 1.f) : vec4(0.f);
}

layout(local_size_x = LOCAL_SIZE, local_size_y = LOCAL_SIZE, local_size_z = 1) in;
void main()
{
    const ivec2 texel = ivec2(gl_GlobalInvocationID.xy) + texelOffset;
    const ivec2 size = imageSize(targetImage);
    if (any(greaterThanEqual(texel, size)))
    {
        return;
    }

    const vec2 uv = (vec2(texel) + 0.5f) / vec2(size);
    const float roughness = getPlanarReflectionLevelRoughness(filterLevel);
    imageStore(targetImage, texel, filterReflection(uv, roughness));
}
