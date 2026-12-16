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

    _colourOut = convertToSRGB != 0u ? vec4(ToSRGBAccurate(colour.rgb), colour.a) : colour;
#else
    gl_FragDepth = texture(tex, VAR._texCoord).r;
#endif
}

-- Fragment.ResolveGBuffer

#include "utility.frag"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform sampler2DMS normalsDataTex;

layout(location = 0) out vec3 _normalDataOut;

//ToDo: Move this to a compute shader! -Ionut
void main() {
    const ivec2 C = ivec2(gl_FragCoord.xy);
    const int sampleCount = textureSamples(normalsDataTex);

    vec3 avgNormalData = vec3(0.f);
    vec3 fallbackNormal = vec3(0.f, 0.f, 1.f);
    float avgRoughness = 0.f;
    float coveredSamples = 0.f;
    for (int s = 0; s < sampleCount; ++s)
    {
        const vec3 normalsIn = texelFetch(normalsDataTex, C, s).rgb;
        if (dot(normalsIn, normalsIn) > 0.f)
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
    }
    else
    {
        _normalDataOut = vec3(0.f);
    }
}
