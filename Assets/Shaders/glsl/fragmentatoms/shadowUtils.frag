// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#ifndef _SHADOW_UTILS_FRAG_
#define _SHADOW_UTILS_FRAG_

#if !defined(DISABLE_SHADOW_MAPPING) || !defined(DISABLE_WORLD_AO)

//dvd_shadowLightDetails:  x = local source radius in metres (directional unused), y =  arrayOffset, z - bias, w - strength

struct PointShadowProperties
{
    vec4  dvd_shadowLightDetails;
    vec4  dvd_shadowLightPosition;
};

struct SpotShadowProperties
{
    vec4  dvd_shadowLightDetails;
    vec4  dvd_shadowLightPosition;
    mat4  dvd_shadowLightVP;
    vec4  dvd_shadowLightScattering; // radiance, squared bounding sphere radius
    vec4  dvd_shadowLightDirection; // world direction, inner cosine
    vec4  dvd_shadowLightCone; // outer cosine, range, slant height, bounding sphere offset along direction
};

struct CSMShadowProperties
{
    vec4  dvd_shadowLightDetails;
    // x = penumbra width per metre of occluder distance, y = blocker search distance in metres, z = penumbra cap in metres (0 = hard), w = 1 when the blur wrote the caster depths
    vec4  dvd_shadowLightSoftness;
    // xyz = volumetric in-scatter colour (zero = no scattering), w = 1 when scattering
    vec4  dvd_shadowLightScattering;
    // xyz = world-space light travel direction, w = 1 when the clouds shade the light
    vec4  dvd_shadowLightDirection;
    vec4  dvd_shadowLightPosition[MAX_CSM_SPLITS_PER_LIGHT];
    mat4  dvd_shadowLightVP[MAX_CSM_SPLITS_PER_LIGHT];
};

DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_FRAME, LIGHT_SHADOW, std430) coherent ACCESS_R buffer dvd_ShadowBlock
{
    PointShadowProperties dvd_PointShadowTransforms[MAX_SHADOW_CASTING_POINT_LIGHTS];
    SpotShadowProperties dvd_SpotShadowTransforms[MAX_SHADOW_CASTING_SPOT_LIGHTS];
    CSMShadowProperties dvd_CSMShadowTransforms[MAX_SHADOW_CASTING_DIR_LIGHTS];
    vec4 dvd_CSMCameraViewDepthRow;
    mat4 dvd_WorldAOVPMatrix[WORLD_AO_LEVEL_COUNT];
    // x = texel size in metres (zero until the level has rendered), y = depth range per metre of height
    vec4 dvd_WorldAOLevelDetails[WORLD_AO_LEVEL_COUNT];
    uint dvd_ScatteringSpotMask;
};

#endif //!DISABLE_SHADOW_MAPPING || !DISABLE_WORLD_AO

#if !defined(DISABLE_SHADOW_MAPPING)

// find the appropriate depth map to look up in based on the depth of this fragment
int getCSMSlice(in vec4 props[MAX_CSM_SPLITS_PER_LIGHT]) {
    const float fragDepth = dot(dvd_CSMCameraViewDepthRow, VAR._vertexW) / VAR._vertexW.w;

    for (int split = 0; split < MAX_CSM_SPLITS_PER_LIGHT; ++split) {
        if (props[split].w > 0.f && fragDepth > -props[split].w) {
            return split;
        }
    }
    return MAX_CSM_SPLITS_PER_LIGHT;
}

#endif //DISABLE_SHADOW_MAPPING

#endif //_SHADOW_UTILS_FRAG_
