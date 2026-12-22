--Vertex

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#define COMPUTE_TBN
#include "vbInputData.vert"
#define VEGETATION_GRASS_DRAW
#include "vegetationData.cmn"
#include "grassInstanceMetadata.cmn"
#include "sceneData.cmn"
#include "lightingDefaults.vert"
#include "vegetationWind.cmn"
#include "vegetationCameraPush.cmn"

VegetationData GrassData(in uint instanceID) {
    return grassData[dvd_InstanceDataOffset + instanceID];
}

layout(location = ATTRIB_FREE_START + 0) flat out uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat out uint  _instanceID;
layout(location = ATTRIB_FREE_START + 2)      out float _alphaFactor;

#define GRASS_DISPLACEMENT_DISTANCE 50.0f
#define GRASS_DISPLACEMENT_MAGNITUDE 0.5f

#if !defined(VEGETATION_WIND_DISABLED)
vec2 grassWindSway(in vec3 rootW, in vec3 vertexW, in float bend) {
    const float time = dvd_windDetails.w * MSToSeconds(dvd_GameTimeMS);
    const vec2 wind = dvd_windDetails.xz;
    const float gustPhase = time * GRASS_WIND_GUST_RATE - dot(rootW.xz, wind) * GRASS_WIND_GUST_WAVE;
    const float flutterPhase = time * GRASS_WIND_FLUTTER_RATE + (vertexW.x + vertexW.z) * GRASS_WIND_FLUTTER_WAVE;
    return bend * (wind * GRASS_WIND_ALONG(gustPhase, flutterPhase) + vec2(-wind.y, wind.x) * GRASS_WIND_ACROSS(gustPhase));
}
#endif //!VEGETATION_WIND_DISABLED

void main() {
    VegetationData data = GrassData(VEGETATION_INSTANCE_INDEX);
    if (data.data.z < 0.f) {
        gl_Position = vec4(2.f, 2.f, 2.f, 1.f);
        return;
    }

    const NodeTransformData nodeData = fetchInputData();
    VAR._SelectionFlag = dvd_SelectionFlag(nodeData);
    _instanceID = GRASS_METADATA_TINT(uint(data.data.y));
    float scale = data.positionAndScale.w * Saturate(data.data.z);

    _alphaFactor = Saturate(data.data.z);

    _layer = uint(data.data.x);
    VAR._LoDLevel = GRASS_METADATA_LOD(uint(data.data.y));

    // The card's V runs from 0 at the root to 1 at the tip.
    const float cardFraction = VAR._texCoord.t;
    const bool animate = VAR._LoDLevel < 2u && cardFraction > 0.f;

    dvd_Vertex.xyz *= scale;
    dvd_Vertex.y -= (1.f - scale) * 0.25f;
    dvd_Vertex.xyz = QuaternionRotate(data.orientationQuad, dvd_Vertex.xyz);
    VAR._vertexW = dvd_Vertex + vec4(data.positionAndScale.xyz, 0.0f);

    vec4 bendRotation = vec4(0.f, 0.f, 0.f, 1.f);
    if (animate) {
#if !defined(VEGETATION_WIND_DISABLED)
        VAR._vertexW.xz += grassWindSway(data.positionAndScale.xyz, VAR._vertexW.xyz, GRASS_WIND_BEND(max(dvd_Vertex.y, 0.f), cardFraction));
#endif //!VEGETATION_WIND_DISABLED
#if !defined(SHADOW_PASS)
        VAR._vertexW.xyz = grassCameraPushBend(data.positionAndScale.xyz, VAR._vertexW.xyz, cardFraction, bendRotation);
#endif //!SHADOW_PASS
#       if 1
            const vec2 viewDirection = normalize(VAR._vertexW.xz - dvd_CameraPosition.xz);
#       else
            const vec2 viewDirection = normalize(mat3(dvd_InverseViewMatrix) * vec3(0.f, 0.f, -1.f)).xz;
#       endif

        const float displacement = (GRASS_DISPLACEMENT_MAGNITUDE * (1.f - smoothstep(GRASS_DISPLACEMENT_DISTANCE, GRASS_DISPLACEMENT_DISTANCE * 1.5f, data.data.w)));
        VAR._vertexW.xz += viewDirection * (displacement * cardFraction * cardFraction);
    }

#if !defined(SHADOW_PASS)
    setClipPlanes();
#endif //!SHADOW_PASS

    VAR._vertexWV = dvd_ViewMatrix * VAR._vertexW;
    computeLightVectors(QuaternionDot(bendRotation, data.orientationQuad), vec3(scale));

    const vec4 clipPosition = dvd_ProjectionMatrix * VAR._vertexWV;
    gl_Position = clipPosition;
#if defined(HAS_VELOCITY)
    // STUBBED: TODO: Implement vegetation velocity support with previous instance and deformation state.
    VAR._prevVertexWVP = dvd_PrevViewProjectionMatrix * VAR._vertexW;
#endif //HAS_VELOCITY
}

-- Fragment.Colour

#if !defined(PRE_PASS) && (!defined(ALPHA_TEST_PASS) || defined(ALPHA_TEST_DEPTH_READY))
// Forced early tests would write depth before an alpha test could discard the fragment
layout(early_fragment_tests) in;
#endif //!PRE_PASS && (!ALPHA_TEST_PASS || ALPHA_TEST_DEPTH_READY)

#define NO_REFLECTIONS
//#define DEBUG_LODS

#include "BRDF.frag"
#include "output.frag"
#include "transparentCoverage.cmn"
#if defined(ALPHA_TEST_PASS)
#include "alphaTest.frag"
#endif //ALPHA_TEST_PASS

layout(location = ATTRIB_FREE_START + 0) flat in uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat in uint  _instanceID;
layout(location = ATTRIB_FREE_START + 2)      in float _alphaFactor;

void main (void){
    const vec4 positionDx = dFdx(VAR._vertexW);
    const vec4 positionDy = dFdy(VAR._vertexW);
    // Before any alpha discard: Specular AA needs defined screen-space derivatives.
    const float normalDerivativesSq = vertexNormalDerivativesSq();
    NodeMaterialData data = dvd_Materials[MATERIAL_IDX];

    vec4 albedo = texture(texDiffuse0, vec3(VAR._texCoord, _layer));
#if defined(ALPHA_TEST_DEPTH_READY)
    // Its depth pass already cut the blades out
    albedo.a = 1.f;
#elif defined(ALPHA_TEST_PASS)
    // The distance fade thins coverage instead of moving the cutoff, which would shrink the blades.
    albedo.a = alphaTestFade(alphaTestCoverage(albedo.a), _alphaFactor);
    if (albedo.a <= 0.f)
    {
        discard;
    }
#else //ALPHA_TEST_PASS
    albedo.a *= _alphaFactor;
    if (!TRANSPARENT_HAS_COVERAGE(albedo.a))
    {
        discard;
    }
#endif //ALPHA_TEST_PASS

    if (_instanceID % 3 == 0) {
        albedo.rgb = overlayVec(albedo.rgb, vec3(0.9f, 0.85f, 0.55f));
    } else if (_instanceID % 4 == 0) {
        albedo.rgb = overlayVec(albedo.rgb, vec3(0.75f, 0.65f, 0.45f));
    }

#if defined(DEBUG_LODS)
    if (VAR._LoDLevel == 0) {
        albedo.rgb = vec3(1.f, 0.f, 0.f);
    } else if (VAR._LoDLevel == 1) {
        albedo.rgb = vec3(0.f, 1.f, 0.f);
    } else if (VAR._LoDLevel == 2) {
        albedo.rgb = vec3(0.f, 0.f, 1.f);
    } else if (VAR._LoDLevel == 3) {
        albedo.rgb = vec3(1.f, 0.f, 1.f);
    } else {
        albedo.rgb = vec3(0.f, 1.f, 1.f);
    }
#endif //DEBUG_LODS

    const vec3 normalWV = getNormalWV(data, vec3(VAR._texCoord, 0));
    const vec3 viewVec = computeViewDirectionWV();
    const float NdotV = max(dot(normalWV, viewVec), 0.f);
    const PBRMaterial material = initMaterialProperties(data, albedo.rgb, VAR._texCoord, normalWV, NdotV, normalDerivativesSq);
    const IBLGradients gradients = IBL_GRADIENTS(vec3(0.f), vec2(0.f));

    writeScreenColour(getPixelColour(albedo, data, normalWV, material, viewVec, gradients, positionDx, positionDy), vec3(0.f), normalWV);
}

--Fragment.PrePass

#if defined(ALPHA_TEST_DEPTH_PASS)
#include "alphaTestDepth.frag"
#else //ALPHA_TEST_DEPTH_PASS
#include "prePass.frag"
#endif //ALPHA_TEST_DEPTH_PASS
#include "texturing.frag"

layout(location = ATTRIB_FREE_START + 0) flat in uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat in uint  _instanceID;
layout(location = ATTRIB_FREE_START + 2)      in float _alphaFactor;

#if defined(ALPHA_TEST_DEPTH_PASS)
void main() {
    // The distance fade thins coverage instead of moving the cutoff, which would shrink the blades.
    writeAlphaTestedDepth(alphaTestFade(alphaTestCoverage(texture(texDiffuse0, vec3(VAR._texCoord, _layer)).a), _alphaFactor));
}
#else //ALPHA_TEST_DEPTH_PASS
void main() {
    const float normalDerivativesSq = vertexNormalDerivativesSq();
    if (texture(texDiffuse0, vec3(VAR._texCoord, _layer)).a * _alphaFactor < ALPHA_DISCARD_THRESHOLD) {
        discard;
    }
    const NodeMaterialData data = dvd_Materials[MATERIAL_IDX];
    writeGBuffer(data, normalDerivativesSq);
}
#endif //ALPHA_TEST_DEPTH_PASS

--Fragment.Shadow.VSM

layout(location = ATTRIB_FREE_START + 0) flat in uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat in uint  _instanceID;
layout(location = ATTRIB_FREE_START + 2)      in float _alphaFactor;

#include "texturing.frag"
#include "vsm.frag"
#include "alphaTest.frag"

#if defined(ALPHA_TO_COVERAGE)
// Alpha-to-coverage reads the alpha of output 0. The two-channel moments target ignores it.
layout(location = 0) out vec4 _colourOut;
#else //ALPHA_TO_COVERAGE
layout(location = 0) out vec2 _colourOut;
#endif //ALPHA_TO_COVERAGE

void main(void) {
    const vec2 moments = computeMoments();
    const float coverage = alphaTestCoverage(texture(texDiffuse0, vec3(VAR._texCoord, _layer)).a);
    if (coverage <= 0.f) {
        discard;
    }

#if defined(ALPHA_TO_COVERAGE)
    _colourOut = vec4(moments, 0.f, coverage);
#else //ALPHA_TO_COVERAGE
    _colourOut = moments;
#endif //ALPHA_TO_COVERAGE
}
