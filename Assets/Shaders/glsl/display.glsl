--Fragment

#if !defined(DEPTH_ONLY)
#include "utility.frag"
#endif

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2D tex;
#if defined(DEPTH_ONLY)
#else //DEPTH_ONLY
layout(location = 0) out vec4 _colourOut;
#endif//DEPTH_ONLY

void main(void){
#if !defined(DEPTH_ONLY)
    const vec4 colour = texture(tex, VAR._texCoord);

    if (isUserInterface != 0u) {
        // The gamma curve applies to the colour itself, not to its product with alpha
        const vec3 straightColour = colour.a > 0.f ? min(colour.rgb / colour.a, vec3(1.f)) : vec3(0.f);
        _colourOut = vec4(ToLinearAccurate(straightColour) * colour.a, colour.a);
    } else {
        _colourOut = convertToSRGB != 0u ? vec4(ToSRGBAccurate(colour.rgb), colour.a) : colour;
    }
#else
    gl_FragDepth = texture(tex, VAR._texCoord).r;
#endif
}

-- Fragment.ResolveGBuffer

#include "utility.frag"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2DMS normalsDataTex;

layout(location = 0) out vec4 _normalDataOut;

//ToDo: Move this to a compute shader! -Ionut
void main() {
    const ivec2 C = ivec2(gl_FragCoord.xy);
    const int sampleCount = textureSamples(normalsDataTex);

    vec3 avgNormalData = vec3(0.f);
    vec3 fallbackNormal = vec3(0.f, 0.f, 1.f);
    float avgRoughness = 0.f;
    float nearestCaster = 65504.f;
    float farthestCaster = 0.f;
    float coveredSamples = 0.f;
    for (int s = 0; s < sampleCount; ++s)
    {
        const vec4 normalsIn = texelFetch(normalsDataTex, C, s);
        nearestCaster = min(nearestCaster, normalsIn.a);
        farthestCaster = max(farthestCaster, normalsIn.a);
        if (dot(normalsIn.rgb, normalsIn.rgb) > 0.f)
        {
            const vec3 unpackedNormal = unpackNormal(normalsIn.rg);
            if (coveredSamples == 0.f)
            {
                fallbackNormal = unpackedNormal;
            }
            avgNormalData += unpackedNormal;
            avgRoughness += normalsIn.b;
            coveredSamples += 1.f;
        }
    }
    if (coveredSamples > 0.f)
    {
        const float normalLenSq = dot(avgNormalData, avgNormalData);
        const vec3 resolvedNormal = normalLenSq > 1e-8f ? (avgNormalData * inversesqrt(normalLenSq)) : fallbackNormal;
        _normalDataOut.rg = packNormal(resolvedNormal);
        _normalDataOut.b = Saturate(avgRoughness / coveredSamples);
        // Reject depth discontinuities and mixed normals where two surfaces meet at the same depth.
        // Averaging disagreeing unit normals shortens the result.
        const bool sameDepth = farthestCaster - nearestCaster <= nearestCaster * (2.f / 1024.f);
        const bool sameNormal = normalLenSq >= 0.9999f * coveredSamples * coveredSamples;
        _normalDataOut.a = sameDepth && sameNormal ? nearestCaster : 0.f;
    }
    else
    {
        _normalDataOut = vec4(0.f);
    }
}

-- Fragment.HighlightFill

#include "overlayAlpha.cmn"

layout(location = TARGET_ALBEDO) out vec4 _colourOut;

void main()
{
    _colourOut = vec4(PushData0[0].rgb, OVERLAY_ALPHA);
}
