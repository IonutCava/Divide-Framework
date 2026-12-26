--Fragment.SSAOCalc

// Copyright (c) 2026 DIVIDE-Studio

/*******************************************************************************
Copyright (C) 2013 John Chapman

This software is distributed freely under the terms of the MIT License.
See "license.txt" or "http://copyfree.org/licenses/mit/license.txt".
*******************************************************************************/
/*And: https://github.com/McNopper/OpenGL/blob/master/Example28/shader/ssao.frag.glsl */

#include "utility.frag"
#include "sceneData.cmn"
#include "ssaoResampling.cmn"

#define projectionMatrix PushData0
#define invProjectionMatrix PushData1

uniform vec2 SSAO_NOISE_SCALE;
uniform vec2 _zPlanes;
uniform float SSAO_RADIUS;
uniform float SSAO_BIAS;
uniform float SSAO_INTENSITY;
uniform float maxRange;
uniform float fadeStart;
uniform vec4 sampleKernel[SSAO_SAMPLE_COUNT];

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texNoise;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texDepthMap;

#if !defined(COMPUTE_HALF_RES)
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texNormals;
#else //!COMPUTE_HALF_RES
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texFullDepthMap;
#endif //!COMPUTE_HALF_RES

// This constant removes artifacts caused by neighbour fragments with minimal depth difference.
#define CAP_MIN_DISTANCE 0.0001f
// This constant avoids the influence of fragments, which are too far away.
#define CAP_MAX_DISTANCE 0.005f
// Depth-buffer precision falls with distance, so a fixed bias turns depth rounding steps
// into occlusion bands on distant, grazing surfaces. The bias also covers the view-space
// span of this many depth ulps; rasterising large triangles adds error beyond one ulp.
#define SSAO_DEPTH_ULP_MARGIN 16u
// Once the kernel radius projects to only a pixel or two, samples land on neighbouring
// pixels and measure depth rounding rather than occlusion, so the effect fades out.
#define SSAO_MIN_RADIUS_PX 1.f
#define SSAO_FULL_RADIUS_PX 3.f

// View-attached nodes, such as a first-person weapon, have parts of a few centimetres where the scene radius spans a room.
// Their kernel is a share of the distance to the eye, so it does not depend on how far the node is shrunk towards the eye.
#define SSAO_VIEW_ATTACHED_RADIUS 0.08f
#define SSAO_VIEW_ATTACHED_BIAS 0.004f

layout(location = 0) out float _ssaoOut;

// Attached nodes and the world never occlude each other: they only share the screen, not a space.
float SceneSampleZ(in float depth, in bool viewAttached)
{
    if (IsViewAttached(depth, projectionMatrix) != viewAttached)
    {
        return -_zPlanes.y;
    }
    return viewAttached ? -VIEW_ATTACHED_DISTANCE(depth) : ViewSpaceZ(depth, invProjectionMatrix);
}

//ref1: https://github.com/McNopper/OpenGL/blob/master/Example28/shader/ssao.frag.glsl
//ref2: https://github.com/itoral/vkdf/blob/9622f6a9e6602e06c5a42507202ad5a7daf917a4/data/spirv/ssao.deferred.frag.input
void main(void) {
    if (dvd_MaterialDebugFlag != DEBUG_NONE && 
        dvd_MaterialDebugFlag != DEBUG_SSAO)
    {
        _ssaoOut = 1.f;
        return;
    }

#if defined(COMPUTE_HALF_RES)
    const ivec2 fullSize = textureSize(texFullDepthMap, 0);
    const ivec2 halfSize = textureSize(texDepthMap, 0);
    const ivec2 halfPixel = min(ivec2(VAR._texCoord * vec2(halfSize)), halfSize - 1);
    const vec4 depthAndNormal = texelFetch(texDepthMap, halfPixel, 0);
    const int sampleOffset = int(depthAndNormal.a);
    const ivec2 sourcePixel = SSAO_DOWNSAMPLE_SOURCE_PIXEL(halfPixel, ivec2(sampleOffset & 1, sampleOffset >> 1), fullSize - 1);
    const vec2 sceneUV = SSAO_SOURCE_UV(vec2(sourcePixel), vec2(fullSize));
    const float sceneDepth = depthAndNormal.r;
    const vec2 encodedNormal = depthAndNormal.gb;
    // Kernel samples read the half-res depth, so the radius is measured in half-res texels
    const float screenHeight = float(halfSize.y);
#else
    const vec2 sceneUV = VAR._texCoord;
    const float sceneDepth = texture(texDepthMap, VAR._texCoord).r;
    const vec2 encodedNormal = texture(texNormals, VAR._texCoord).rg;
    const float screenHeight = float(textureSize(texDepthMap, 0).y);
#endif
    const float sceneRange = _zPlanes.y - _zPlanes.x;
    const float linDepth01 = ToLinearDepth( sceneDepth, _zPlanes ) / sceneRange;
    const bool viewAttached = IsViewAttached(sceneDepth, projectionMatrix);
    vec3 fragPos = ViewSpacePos(sceneUV, sceneDepth, invProjectionMatrix);
    if (viewAttached)
    {
        fragPos *= VIEW_ATTACHED_DISTANCE(sceneDepth) / -fragPos.z;
    }
    const float radius = viewAttached ? -fragPos.z * SSAO_VIEW_ATTACHED_RADIUS : SSAO_RADIUS;
    const float clipW = (projectionMatrix * vec4(fragPos, 1.f)).w;
    const float radiusPx = radius * abs(projectionMatrix[1][1]) * 0.5f * screenHeight / max(clipW, 1e-5f);
    const float radiusWeight = smoothstep(SSAO_MIN_RADIUS_PX, SSAO_FULL_RADIUS_PX, radiusPx);
    if ( linDepth01 <= maxRange && radiusWeight > 0.f )
    {
        const float depthStep = uintBitsToFloat(floatBitsToUint(sceneDepth) + SSAO_DEPTH_ULP_MARGIN);
        const float bias = viewAttached ? -fragPos.z * SSAO_VIEW_ATTACHED_BIAS
                                        : SSAO_BIAS + abs(ViewSpaceZ(depthStep, invProjectionMatrix) - ViewSpaceZ(sceneDepth, invProjectionMatrix));

        // Normal gathering.
        const vec3 normalView = normalize(unpackNormal(encodedNormal));
        // Calculate the rotation  for the kernel.
        const vec3 randomVector = texture(texNoise, VAR._texCoord * SSAO_NOISE_SCALE).rgb;
        // Using Gram-Schmidt process to get an orthogonal vector to the normal vector.
        // The resulting tangent is on the same plane as the random and normal vector. 
        // see http://en.wikipedia.org/wiki/Gram%E2%80%93Schmidt_process
        // Note: No division by <u,u> needed, as this is for normal vectors 1. 
        vec3 tangentView = normalize(randomVector - normalView * dot(randomVector, normalView));
        vec3 bitangentView = cross(normalView, tangentView);
        // Final matrix to reorient the kernel depending on the normal and the random vector.
        const mat3 kernelMatrix = mat3(tangentView, bitangentView, normalView);

        float occlusion = 0.f;
        // Go through the kernel samples and create occlusion factor.
        for (int i = 0; i < SSAO_SAMPLE_COUNT; ++i)
        {
            // Reorient sample vector in view space
            const vec3 sampleVector = kernelMatrix * sampleKernel[i].xyz;
            // Calculate sample point
            const vec3 samplePos = fragPos + (sampleVector * radius);
            // Project point and calculate NDC.
            // Convert sample XY to texture coordinate space and sample from the
            // depth map to obtain the scene depth at that XY coordinate
            const vec3 samplePointNDC = Homogenize(projectionMatrix * vec4(samplePos, 1.f));
            const vec2 samplePointUv = samplePointNDC.xy * 0.5f + 0.5f;

#if defined(COMPUTE_HALF_RES)
            const ivec2 samplePixel = clamp(ivec2(SSAO_HALF_SAMPLE_POSITION(samplePointUv, vec2(fullSize))), ivec2(0), halfSize - 1);
            const float sampleDepth = SceneSampleZ(texelFetch(texDepthMap, samplePixel, 0).r, viewAttached);
#else
            const float sampleDepth = SceneSampleZ(texture(texDepthMap, samplePointUv).r, viewAttached);
#endif

            // If the depth for that XY position in the scene is larger than
            // the sample's, then the sample is occluded by scene's geometry and
            // contributes to the occlussion factor.
            const float rangeCheck = smoothstep(0.f, 1.f, radius / abs(fragPos.z - sampleDepth));
            occlusion += (sampleDepth >= samplePos.z + bias ? 1.f : 0.f) * rangeCheck;
        }
        // We output ambient intensity in the range [0,1]
        _ssaoOut = Saturate(pow(1.f - radiusWeight * (occlusion / SSAO_SAMPLE_COUNT), SSAO_INTENSITY) + smoothstep(fadeStart * maxRange, maxRange, linDepth01));
    }else {
        _ssaoOut = 1.f;
    }
}

--Fragment.SSAOBlur

#include "utility.frag"

//ref: https://github.com/itoral/vkdf/blob/9622f6a9e6602e06c5a42507202ad5a7daf917a4/data/spirv/ssao-blur.deferred.frag.input
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texSSAO;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texDepthMap;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texNormal;

#define invProjectionMatrix PushData0
uniform vec2 _zPlanes;
uniform vec2 texelSize;
uniform float depthThreshold;
uniform float blurSharpness;
uniform int blurKernelSize;

//r - ssao
layout(location = 0) out vec2 _output;
#define _colourOut _output.r

/**
 * Does a simple blur pass over the input SSAO texture. To prevent the "halo"
 * effect at the edges of geometry caused by blurring together pixels with
 * and without occlusion, we only blur together pixels that have "similar"
 * depth values.
 */
void main() {
    const float linear_depth_ref = ViewSpaceZ(texture(texDepthMap, VAR._texCoord).r, invProjectionMatrix);
    const vec3 normal_ref = normalize(unpackNormal(texture(texNormal, VAR._texCoord).rg));

    int sample_count = 1;
    float result = texture(texSSAO, VAR._texCoord).r;
    const float depthDelta = depthThreshold * _zPlanes.y;

    for (int x = -blurKernelSize; x <= blurKernelSize; ++x) {
        for (int y = -blurKernelSize; y <= blurKernelSize; ++y) {
            if (x != 0 || y != 0) 
            {
                const vec2 tex_offset = min(vec2(1.0), max(vec2(0.0), VAR._texCoord + vec2(x, y) * texelSize));

                const float linear_depth = ViewSpaceZ(texture(texDepthMap, tex_offset).r, invProjectionMatrix);
                const vec3 normal = normalize(unpackNormal(texture(texNormal, tex_offset).rg));
                if (abs(linear_depth - linear_depth_ref) < depthDelta && dot(normal_ref, normal) > 0.75f)
                {
                    result += texture(texSSAO, tex_offset).r;
                    ++sample_count;
                }
            }
        }
    }

    _colourOut = Saturate(result / float(sample_count));
}


--Fragment.SSAOBlur.Nvidia

/* Copyright (c) 2014-2018, NVIDIA CORPORATION. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *  * Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *  * Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *  * Neither the name of NVIDIA CORPORATION nor the names of its
 *    contributors may be used to endorse or promote products derived
 *    from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS ``AS IS'' AND ANY
 * EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR
 * PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL THE COPYRIGHT OWNER OR
 * CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL,
 * EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO,
 * PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
 * PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY
 * OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "utility.frag"

//ref: https://github.com/itoral/vkdf/blob/9622f6a9e6602e06c5a42507202ad5a7daf917a4/data/spirv/ssao-blur.deferred.frag.input
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texSSAO;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texDepthMap;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texNormal;

#define projectionMatrix PushData0

uniform vec2 _zPlanes;
uniform vec2 texelSize;
uniform float depthThreshold;
uniform float blurSharpness;
uniform int blurKernelSize;

//r - ssao
#if defined(VERTICAL)
layout(location = 0) out vec2 _output;
#else
layout(location = 0) out vec4 _output;
#endif
#define _colourOut _output.r

//-------------------------------------------------------------------------

float TestZ(in float depth) {
    return ToLinearDepth( depth, _zPlanes );
}

float BlurFunction(in vec2 uv, in int r, in float center_c, in float center_d, in bool center_attached, in vec3 center_n, inout float w_total) {
    const float depth = texture(texDepthMap, uv).r;
    if (IsViewAttached(depth, projectionMatrix) != center_attached) {
        return 0.f;
    }

    const float d = TestZ(depth);
    const float c = texture(texSSAO, uv).r;
    const vec3  n = normalize(unpackNormal(texture(texNormal, uv).rg));

    const float depthDelta = depthThreshold * _zPlanes.y;
    if (abs(center_d - d) < depthDelta && dot(center_n, n) > 0.75f) {
        const float BlurSigma = blurKernelSize * 0.5f;
        const float BlurFalloff = 1.f / (2.f * BlurSigma * BlurSigma);

        float ddiff = (d - center_d) * blurSharpness;
        float w = exp2(-r * r * BlurFalloff - ddiff * ddiff);
        w_total += w;

        return c * w;
    }

    return 0.f;
}

void main() {
    const float center_c = texture(texSSAO, VAR._texCoord).r;
    const float center_depth = texture(texDepthMap, VAR._texCoord).r;
    const float center_d = TestZ(center_depth);
    const bool  center_attached = IsViewAttached(center_depth, projectionMatrix);
    const vec3  center_n = normalize(unpackNormal(texture(texNormal, VAR._texCoord).rg));

    float c_total = center_c;
    float w_total = 1.f;

#if defined(VERTICAL)
    const vec2 uvOffset = vec2(0.f, texelSize.y);
#else
    const vec2 uvOffset = vec2(texelSize.x, 0.f);
#endif
    
    for (int r = 1; r <= blurKernelSize; ++r)   {
        const vec2 uv = VAR._texCoord + uvOffset * r;
        c_total += BlurFunction(uv, r, center_c, center_d, center_attached, center_n, w_total);
    }

    for (int r = 1; r <= blurKernelSize; ++r)   {
        const vec2 uv = VAR._texCoord - uvOffset * r;
        c_total += BlurFunction(uv, r, center_c, center_d, center_attached, center_n, w_total);
    }

    _colourOut = c_total / w_total;
}


--Fragment.SSAOPassThrough

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texSSAO;

//r - ssao
layout(location = 0) out vec2 _output;

void main() {
#   define _colourOut (_output.r)
    _colourOut = texture(texSSAO, VAR._texCoord).r;
}

--Fragment.SSAODownsample

#include "ssaoResampling.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texDepthMap;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texNormal;

layout(location = 0) out vec4 _outColour;

int representativeDepthIndex(in vec4 samples) {
    const float center = dot(samples, vec4(0.25f));
    int rejected = 0;
    float maxDistance = abs(samples[0] - center);
    for (int i = 1; i < 4; ++i) {
        const float distance = abs(samples[i] - center);
        if (distance > maxDistance) {
            maxDistance = distance;
            rejected = i;
        }
    }

    const float retainedCenter = (samples.x + samples.y + samples.z + samples.w - samples[rejected]) / 3.0f;
    int best = rejected == 0 ? 1 : 0;
    float minDistance = abs(samples[best] - retainedCenter);
    for (int i = 0; i < 4; ++i) {
        const float distance = abs(samples[i] - retainedCenter);
        if (i != rejected && distance < minDistance) {
            minDistance = distance;
            best = i;
        }
    }
    return best;
}


void main()
{
   const ivec2 offsets[] = ivec2[](ivec2(0, 0),
                                   ivec2(0, 1),
                                   ivec2(1, 1),
                                   ivec2(1, 0));
   const ivec2 sourceSize = textureSize(texDepthMap, 0);
   const ivec2 targetSize = (sourceSize + 1) / 2;
   const ivec2 targetPixel = ivec2(VAR._texCoord * vec2(targetSize));
   const ivec2 sourceMax = sourceSize - 1;
   float d[4];
   vec2 pn[4];
   for (int i = 0; i < 4; ++i)
   {
       const ivec2 sourcePixel = SSAO_DOWNSAMPLE_SOURCE_PIXEL(targetPixel, offsets[i], sourceMax);
       d[i] = texelFetch(texDepthMap, sourcePixel, 0).r;
       pn[i] = texelFetch(texNormal, sourcePixel, 0).rg;
   }

   const int i = representativeDepthIndex(vec4(d[0], d[1], d[2], d[3]));
   _outColour = vec4(d[i], pn[i], float(offsets[i].x + offsets[i].y * 2));
}

--Fragment.SSAOUpsample

#include "utility.frag"
#include "ssaoResampling.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texSSAOLinear;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texDepthMap;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_2) uniform sampler2D texSSAONormalsDepth;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_3) uniform sampler2D texSSAONearest;

#define projectionMatrix PushData0

layout(location = 0) out float _ssaoOut;

void main()
{
    const ivec2 offsets[] = ivec2[](ivec2(0, 0),
                                    ivec2(0, 1),
                                    ivec2(1, 0),
                                    ivec2(1, 1));
    const ivec2 sourceSize = textureSize(texSSAONormalsDepth, 0);
    const ivec2 fullSize = textureSize(texDepthMap, 0);
    const vec2 halfPosition = SSAO_HALF_GRID_POSITION(VAR._texCoord * vec2(fullSize), vec2(fullSize), vec2(fullSize & ivec2(1)));
    const ivec2 base = ivec2(floor(halfPosition));
    const vec2 halfUV = SSAO_SOURCE_UV(halfPosition, vec2(sourceSize));
    const ivec2 sourceMax = sourceSize - 1;
    float d[4];
    float ao[4];
    vec3 n[4];
    for (int i = 0; i < 4; ++i)
    {
        const ivec2 sourcePixel = SSAO_CLAMP_SOURCE_PIXEL(base, offsets[i], ivec2(0), sourceMax);
        const vec3 depthAndNormal = texelFetch(texSSAONormalsDepth, sourcePixel, 0).rgb;
        d[i] = depthAndNormal.r;
        n[i] = unpackNormal(depthAndNormal.gb);
        ao[i] = texelFetch(texSSAONearest, sourcePixel, 0).r;
    }

    const float d0 = texture(texDepthMap, VAR._texCoord).r;
    const bool viewAttached = IsViewAttached(d0, projectionMatrix);
    bool sameSpace = true;
    int best_depth_idx = 0;
    float min_dist = 2.f;
    for (int i = 0; i < 4; ++i)
    {
        // Depths differ by less than 1, so a sample from the pixel's own space always wins
        const bool matches = IsViewAttached(d[i], projectionMatrix) == viewAttached;
        const float dist = abs(d0 - d[i]) + (matches ? 0.f : 1.f);
        sameSpace = sameSpace && matches;
        if (min_dist > dist)
        {
            min_dist = dist;
            best_depth_idx = i;
        }
    }

    float dot01 = dot(n[0], n[1]);
    float dot02 = dot(n[0], n[2]);
    float dot03 = dot(n[0], n[3]);

    float min_dot = min(dot01, min(dot02, dot03));
    float s = sameSpace ? step(0.997f, min_dot) : 0.f;

    _ssaoOut = mix(ao[best_depth_idx], texture(texSSAOLinear, halfUV).r, s);
}
