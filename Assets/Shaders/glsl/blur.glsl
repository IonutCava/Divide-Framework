--Geometry.GaussBlur

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "nodeDataInput.cmn"

layout(points, invocations = GS_MAX_INVOCATIONS) in;
layout(triangle_strip, max_vertices = 4) out;

layout(location = ATTRIB_FREE_START) out flat int _blurred;
layout(location = ATTRIB_FREE_START + 1) out vec3 _blurCoords[7];

void computeCoordsH(in float texCoordX, in float texCoordY, in int layer, in vec2 blurSizes[12]){
    vec2 blurSize = blurSizes[gl_InvocationID];

    _blurCoords[0] = vec3(texCoordX, texCoordY - 3.0 * blurSize.y, layer);
    _blurCoords[1] = vec3(texCoordX, texCoordY - 2.0 * blurSize.y, layer);
    _blurCoords[2] = vec3(texCoordX, texCoordY - 1.0 * blurSize.y, layer);
    _blurCoords[3] = vec3(texCoordX, texCoordY, layer);
    _blurCoords[4] = vec3(texCoordX, texCoordY + 1.0 * blurSize.y, layer);
    _blurCoords[5] = vec3(texCoordX, texCoordY + 2.0 * blurSize.y, layer);
    _blurCoords[6] = vec3(texCoordX, texCoordY + 3.0 * blurSize.y, layer);

    _blurred = 1;
}

void computeCoordsV(in float texCoordX, in float texCoordY, in int layer, in vec2 blurSizes[12] ){
    vec2 blurSize = blurSizes[gl_InvocationID];

    _blurCoords[0] = vec3(texCoordX - 3.0 * blurSize.x, texCoordY, layer);
    _blurCoords[1] = vec3(texCoordX - 2.0 * blurSize.x, texCoordY, layer);
    _blurCoords[2] = vec3(texCoordX - 1.0 * blurSize.x, texCoordY, layer);
    _blurCoords[3] = vec3(texCoordX, texCoordY, layer);
    _blurCoords[4] = vec3(texCoordX + 1.0 * blurSize.x, texCoordY, layer);
    _blurCoords[5] = vec3(texCoordX + 2.0 * blurSize.x, texCoordY, layer);
    _blurCoords[6] = vec3(texCoordX + 3.0 * blurSize.x, texCoordY, layer);

    _blurred = 1;
}

void BlurRoutine(in float texCoordX, in float texCoordY, in int layer) {
    const vec2 blurSizes[12] = vec2[12]( PushData0[2].xy,
                                         PushData0[2].zw,
                                         PushData0[3].xy,
                                         PushData0[3].zw,
                                         PushData1[0].xy,
                                         PushData1[0].zw,
                                         PushData1[1].xy,
                                         PushData1[1].zw,
                                         PushData1[2].xy,
                                         PushData1[2].zw,
                                         PushData1[3].xy,
                                         PushData1[3].zw );

    if (verticalBlur != 0u) {
        computeCoordsV(texCoordX, texCoordY, layer, blurSizes );
    } else {
        computeCoordsH(texCoordX, texCoordY, layer, blurSizes );
    }
}

void main() {
    if (gl_InvocationID < layerCount) {
        gl_Layer = gl_InvocationID + layerOffsetWrite;
        gl_Position = vec4(1.0, 1.0, 0.0, 1.0);
        BlurRoutine(1.0, 1.0, gl_InvocationID + layerOffsetRead);
        EmitVertex();

        gl_Layer = gl_InvocationID + layerOffsetWrite;
        gl_Position = vec4(-1.0, 1.0, 0.0, 1.0);
        BlurRoutine(0.0, 1.0, gl_InvocationID + layerOffsetRead);
        EmitVertex();

        gl_Layer = gl_InvocationID + layerOffsetWrite;
        gl_Position = vec4(1.0, -1.0, 0.0, 1.0);
        BlurRoutine(1.0, 0.0, gl_InvocationID + layerOffsetRead);
        EmitVertex();

        gl_Layer = gl_InvocationID + layerOffsetWrite;
        gl_Position = vec4(-1.0, -1.0, 0.0, 1.0);
        BlurRoutine(0.0, 0.0, gl_InvocationID + layerOffsetRead);
        EmitVertex();

        EndPrimitive();
    }
}

--Fragment.GaussBlur

#include "nodeDataInput.cmn"

layout(location = ATTRIB_FREE_START) in flat int _blurred;

layout(location = ATTRIB_FREE_START + 1) in vec3 _blurCoords[7];

// Only the shadow map generators use this blur, and their maps are layered
#define COORDS(X) _blurCoords[X]
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2DArray texScreen;

layout(location = 0) out vec4 _outColour;

#if defined(CSM_MOMENT_BLUR)
#include "csmShadow.cmn"

// The vertical pass copies the horizontal pass's unfiltered caster depths into the shadow map.
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2DArray texCasterDepth;
layout(location = 1) out float _outCasterDepth;

float unfilteredCasterDepth(in vec2 moments)
{
    const vec2 right = textureOffset(texScreen, COORDS(3), ivec2(1, 0)).rg;
    const vec2 left = textureOffset(texScreen, COORDS(3), ivec2(-1, 0)).rg;
    const vec2 up = textureOffset(texScreen, COORDS(3), ivec2(0, 1)).rg;
    const vec2 down = textureOffset(texScreen, COORDS(3), ivec2(0, -1)).rg;
    // The steeper side of each axis, so that a crease never passes for a partly covered texel
    const vec4 sides = abs(vec4(right.x, up.x, left.x, down.x) - moments.x);
    const vec2 slope = max(sides.xy, sides.zw);
    const vec2 farthestX = right.x > left.x ? right : left;
    const vec2 farthestY = up.x > down.x ? up : down;
    const vec2 farthest = farthestX.x > farthestY.x ? farthestX : farthestY;
    return CSM_STORED_CASTER_DEPTH(moments.x, moments.y - moments.x * moments.x, dot(slope, slope),
                                   CSM_SURFACE_REACH(farthest.x, farthest.y - farthest.x * farthest.x, moments.x));
}

vec3 weightedMoments(in int tap, in vec2 centre, in float spacingSq, in float gaussian)
{
    const vec2 moments = texture(texScreen, COORDS(tap)).rg;
    const float variance = moments.y - moments.x * moments.x;
    const float stepSq = CSM_BLUR_STEP_SQ(centre.y, variance, spacingSq);
    const float delta = CSM_BLUR_DEPTH_DELTA(moments.x, centre.x, variance, centre.y);
    const float offset = float(tap - 3);
    const float width = CSM_BLUR_DEPTH_WIDTH(float(textureSize(texScreen, 0).x));
    const float weight = gaussian * CSM_BLUR_WEIGHT(delta * delta, stepSq, offset * offset, width * width * spacingSq);
    return vec3(moments, 1.f) * weight;
}
#endif

void main(void)
{
    if (_blurred != 1)
    {
        _outColour = texture(texScreen, COORDS(0));
#if defined(CSM_MOMENT_BLUR)
        _outCasterDepth = _outColour.r;
#endif
        return;
    }

#if defined(CSM_MOMENT_BLUR)
    const vec2 centre = texture(texScreen, COORDS(3)).rg;
    _outCasterDepth = verticalBlur == 0u ? (softShadows != 0u ? unfilteredCasterDepth(centre) : centre.x)
                                         : texelFetch(texCasterDepth, ivec3(ivec2(gl_FragCoord.xy), int(COORDS(3).z + 0.5f)), 0).r;
    // Later cascades sample fractions of a texel, including when refreshed individually.
    const vec2 spacing = (COORDS(4).xy - COORDS(3).xy) * vec2(textureSize(texScreen, 0).xy);
    const float spacingSq = dot(spacing, spacing);
    const vec2 depthVariance = vec2(centre.x, centre.y - centre.x * centre.x);
    // Keep the centre unconditionally so an isolated caster retains both moments.
    vec3 sum = vec3(centre, 1.f) * 20.f;
    sum += weightedMoments(2, depthVariance, spacingSq, 15.f);
    sum += weightedMoments(4, depthVariance, spacingSq, 15.f);
    sum += weightedMoments(1, depthVariance, spacingSq, 6.f);
    sum += weightedMoments(5, depthVariance, spacingSq, 6.f);
    sum += weightedMoments(0, depthVariance, spacingSq, 1.f);
    sum += weightedMoments(6, depthVariance, spacingSq, 1.f);
    _outColour = vec4(sum.xy / sum.z, 0.f, 1.f);
#else
    _outColour  = texture(texScreen, COORDS(0)) * 0.015625f;
    _outColour += texture(texScreen, COORDS(1)) * 0.09375f;
    _outColour += texture(texScreen, COORDS(2)) * 0.234375f;
    _outColour += texture(texScreen, COORDS(3)) * 0.3125f;
    _outColour += texture(texScreen, COORDS(4)) * 0.234375f;
    _outColour += texture(texScreen, COORDS(5)) * 0.09375f;
    _outColour += texture(texScreen, COORDS(6)) * 0.015625f;
#endif
}

--Fragment.Generic

#include "nodeDataInput.cmn"

layout(location = 0) out vec4 _colourOut;

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;

// Weight of the tap 'offset' texels from the centre. The Gaussian reaches three standard deviations, where it has fallen to
// about 1% of the centre weight, so the kernel ends without a visible step.
float blurWeight(in int offset)
{
    if (gaussianWeights != 0u)
    {
        const float sigma = float(max(kernelSize, 1)) / 3.f;
        return exp(-0.5f * float(offset * offset) / (sigma * sigma));
    }

    return float(kernelSize + 1 - abs(offset));
}

void main()
{
    const vec2 texelSize = 1.f / vec2(textureSize(texScreen, 0).xy);
    const vec2 tapStep = verticalBlur != 0u ? vec2(0.f, texelSize.y) : vec2(texelSize.x, 0.f);

    vec4 colour = vec4(0.f);
    float weightSum = 0.f;
    for (int offset = -kernelSize; offset <= kernelSize; ++offset)
    {
        const float weight = blurWeight(offset);
        colour += texture(texScreen, VAR._texCoord + tapStep * float(offset)) * weight;
        weightSum += weight;
    }

    _colourOut = colour / weightSum;
}

--Fragment.ObjectMotionBlur

#include "utility.frag"

//ref: http://john-chapman-graphics.blogspot.com/2013/01/per-object-motion-blur.html
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D texScreen;
DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_1) uniform sampler2D texVelocity;

layout(location = 0) out vec4 _outColour;

void main(void) {
    const vec2 texelSize = 1.f / vec2(textureSize(texScreen, 0));
    const vec2 screenTexCoords = gl_FragCoord.xy * texelSize;
    const vec2 velocity = texture(texVelocity, screenTexCoords).rg * dvd_velocityScale;

    const float speed = length(velocity / texelSize);
    const int nSamples = clamp(int(speed), 1, dvd_maxSamples);

    _outColour = texture(texScreen, screenTexCoords);
    if (IsDebugPixel(_outColour.a))
    {
        return;
    }

    int usedSamples = 1;
    for (int i = 1; i < nSamples; ++i) {
        const vec2 offset = velocity * (float(i) / float(nSamples - 1) - 0.5f);
        const vec4 tap = texture(texScreen, screenTexCoords + offset);
        if (!IsDebugPixel(tap.a))
        {
            _outColour += tap;
            ++usedSamples;
        }
    }

    _outColour /= float(usedSamples);
    _outColour.a = 1.f;
}
