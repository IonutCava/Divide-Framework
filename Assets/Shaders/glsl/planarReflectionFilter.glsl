-- Compute.Resample

// Copyright (c) 2026 DIVIDE-Studio

#include "iblComposition.cmn"
#include "depthConvention.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D captureImage;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D captureDepth;
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_DRAW, IMAGE_0, rgba16f) uniform ACCESS_W image2D targetImage;

// How sharply the object at a point of the image reflects. An orthographic view has no planeDistance: everything counts as far.
float getContactSharpness(in vec2 uv)
{
    const ivec2 size = textureSize(captureDepth, 0);
    const float depth = texelFetch(captureDepth, clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1), 0).r;
    // Both are distances along the view axis. For each unit of it, the view ray gets this much closer to the plane.
    const vec3 ray = vec3((uv * 2.f - 1.f) * tanHalfFoV, -1.f);
    const float approach = -dot(planeNormalV, ray);
    // Above the horizon of the mirror plane the ray never reaches it. That and the sky are as far as anything gets.
    if (planeDistance <= 0.f || approach <= 0.f || IS_SKY_DEPTH(depth))
    {
        return 1.f;
    }
    return getPlanarContactSharpness(planeDistance / approach, ToLinearDepth(depth, zPlanes));
}

// Copies the capture to the size of the target, with the contact sharpness in alpha. Texels outside the reflection repeat the
// closest one inside it, so averages of texels, such as the mip chain, never mix in the clear colour.
layout(local_size_x = LOCAL_SIZE, local_size_y = LOCAL_SIZE, local_size_z = 1) in;
void main()
{
    const ivec2 texel = ivec2(gl_GlobalInvocationID.xy);
    const ivec2 size = imageSize(targetImage);
    if (any(greaterThanEqual(texel, size)))
    {
        return;
    }

    const vec2 halfCaptureTexel = 0.5f / vec2(textureSize(captureImage, 0));
    const vec2 uv = clamp((vec2(texel) + 0.5f) / vec2(size), coveredArea.xy + halfCaptureTexel, coveredArea.zw - halfCaptureTexel);

    // Averages the 2x2 capture texels under a texel of a half-size target. In a full-size one, all four reads hit the same texel.
    const vec2 offset = 0.25f / vec2(size);
    const float sharpness = 0.25f * (getContactSharpness(uv + vec2(-offset.x, -offset.y)) +
                                     getContactSharpness(uv + vec2( offset.x, -offset.y)) +
                                     getContactSharpness(uv + vec2(-offset.x,  offset.y)) +
                                     getContactSharpness(uv + vec2( offset.x,  offset.y)));
    imageStore(targetImage, texel, vec4(textureLod(captureImage, uv, 0.f).rgb, sharpness));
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

// How much of a read from a mip level falls inside the reflection. The rest is made up of repeated texels.
float getCoverage(in vec2 uv, in float lod)
{
    const vec2 texels = vec2(textureSize(sourceImage, 0)) * exp2(-lod);
    const vec2 inside = min(uv - coveredArea.xy, coveredArea.zw - uv) * texels + 0.5f;
    return Saturate(inside.x) * Saturate(inside.y);
}

// The probes' prefilter (irradianceCalc.glsl) must assume that the surface faces the viewer. Here the plane and the view ray of
// each texel are known, so the lobe keeps its shape and stretches at grazing angles. Like the probes, it treats everything as
// far away. Alpha averages the contact sharpness of what the lobe reflects, from which the surface picks a sharper level for
// near objects (getPlanarContactRoughness).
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
    float coveredWeight = 0.f;
    float totalWeight = 0.f;
    const float lastLod = float(textureQueryLevels(sourceImage) - 1);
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

        // A sample stands for a wider part of the image where the lobe is thin, so it reads a smaller mip there
        const float NoH = Saturate(dot(N, H));
        const float pdf = D_GGX(NoH, roughness) * NoH / (4.f * VoH) + 0.001f;
        const float sampleSolidAngle = 1.f / (float(NUM_SAMPLES) * pdf);
        const float lod = clamp(0.5f * log2(sampleSolidAngle / getTexelSolidAngle(imagePlane, texelArea)), 0.f, lastLod);

        // The same weight as the BRDF lookup table this image is multiplied with (irradianceCalc.glsl)
        const float weight = V_SmithGGXCorrelated(NoV, NoL, roughness) * VoH * NoL / max(NoH, 0.001f);
        totalWeight += weight;

        const float covered = weight * getCoverage(sampleUV, lod);
        if (covered > 0.f)
        {
            sum += textureLod(sourceImage, sampleUV, lod) * covered;
            coveredWeight += covered;
        }
    }

    // Samples outside the reflection count for nothing: the rest share their weight
    if (coveredWeight > 0.001f * totalWeight)
    {
        return sum / coveredWeight;
    }
    // The whole lobe missed the reflection: fall back to the average of all of it
    return textureLod(sourceImage, uv, lastLod);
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
