--Compute
// Copyright (c) 2026 DIVIDE-Studio
// Averages the sky light over every fixed direction a probe looks in. Runs only when the sky light changes.
#include "giVolumes.cmn"
#include "giCapture.cmn"

DESCRIPTOR_SET_RESOURCE(PER_DRAW, TEX_0) uniform samplerCubeArray s_sky;

#define SAMPLES 4

layout(local_size_x = 64) in;
void main()
{
    const int id = int(gl_GlobalInvocationID.x);
    if (id >= GI_SKY_ELEMENTS)
    {
        return;
    }
    const int width = id < GI_SKY_FINE ? GI_COARSE : GI_FINE;
    const int pixel = id - (width == GI_COARSE ? 0 : GI_SKY_FINE);
    const vec2 centre = faceUV(pixel % (width * width), width);
    // The mip whose texels match one sample's share of the face
    const float lod = max(log2(float(textureSize(s_sky, 0).x) / float(width * SAMPLES)), 0.f);
    vec3 light = vec3(0.f);
    float total = 0.f;
    for (int i = 0; i < SAMPLES * SAMPLES; ++i)
    {
        const vec3 v = faceVector(pixel / (width * width), centre + faceUV(i, SAMPLES) / float(width));
        const float weight = pow(dot(v, v), -1.5f);
        light += textureLod(s_sky, vec4(v, SKY_LIGHT_LAYER_IDX), lod).rgb * weight;
        total += weight;
    }
    giProbes[id] = uvec4(floatBitsToUint(light / total), 0u);
}
