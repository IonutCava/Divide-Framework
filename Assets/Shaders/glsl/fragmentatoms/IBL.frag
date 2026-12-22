// Copyright (c) 2026 DIVIDE-Studio

#ifndef _IMAGE_BASED_LIGHTING_FRAG_
#define _IMAGE_BASED_LIGHTING_FRAG_

#if defined(NO_POST_FX)
#if !defined(NO_SSAO)
#define NO_SSAO
#endif //!NO_SSAO

#if !defined(NO_SSR)
#define NO_SSR
#endif //!NO_SSR

#endif //NO_POST_FX

#if defined(NO_REFLECTIONS)
#if !defined(NO_IBL)
#define NO_IBL
#endif //NO_IBL
#if !defined(NO_SSR)
#define NO_SSR
#endif //NO_SSR
#if !defined(NO_ENV_MAPPING)
#define NO_ENV_MAPPING
#endif //NO_ENV_MAPPING
#endif //NO_REFLECTIONS

#include "shadowMapping.frag"
#include "iblComposition.cmn"

//Global sky light layer index: SKY_LIGHT_LAYER_IDX
// eg: vec4 skyIrradiance = texture(texEnvIrradiance, vec4(coords, SKY_LIGHT_LAYER_IDX));
DESCRIPTOR_SET_RESOURCE(PER_FRAME, ENV_PREFILTERED) uniform samplerCubeArray texEnvPrefiltered;
DESCRIPTOR_SET_RESOURCE(PER_FRAME, ENV_IRRADIANCE) uniform samplerCubeArray texEnvIrradiance;
DESCRIPTOR_SET_RESOURCE(PER_FRAME, BRDF_LUT) uniform sampler2D texBRDFLut;

DESCRIPTOR_SET_RESOURCE(PER_PASS, SSR_SAMPLE) uniform sampler2D texSSR;

struct ProbeData
{
    vec4 _positionW;
    vec4 _halfExtents;
};

DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_FRAME, PROBE_DATA, std140) uniform dvd_ProbeBlock
{
    ProbeData dvd_Probes[GLOBAL_PROBE_COUNT];
};

struct IBLGradients
{
    vec3 _normalDx;
    vec3 _normalDy;
    vec2 _brdfDx;
    vec2 _brdfDy;
};

#if !defined(NO_ENV_MAPPING) && !defined(NO_IBL)
#define IBL_GRADIENTS(N, B) IBLGradients(dFdx(N), dFdy(N), dFdx(B), dFdy(B))
#else
#define IBL_GRADIENTS(N, B) IBLGradients(vec3(0.f), vec3(0.f), vec2(0.f), vec2(0.f))
#endif

#define IsProbeEnabled(P) (uint(P._positionW.w) == 1u)

// A Fresnel term that dampens rough specular reflections.
// https://seblagarde.wordpress.com/2011/08/17/hello-world/

// F90 is the reflectance at grazing angles: 1, or a glTF dielectric's specular factor
vec3 computeFresnelSchlickRoughness(in float cosTheta, in vec3 F0, in float F90, in float roughness)
{
    return F0 + (max(vec3(F90 * (1.f - roughness)), F0) - F0) * pow(Saturate(1.f - cosTheta), 5.f);
}

vec3 computeFresnelSchlickRoughness(in vec3 H, in vec3 V, in vec3 F0, in float F90, in float roughness)
{
    return computeFresnelSchlickRoughness( Saturate( dot( H, V ) ), F0, F90, roughness);
}

//ref: https://github.com/urho3d/Urho3D/blob/master/bin/CoreData/Shaders/GLSL/IBL.glsl
vec3 GetSpecularDominantDir(in vec3 normal, in vec3 reflection, in float roughness)
{
    const float smoothness = 1.f - roughness;
    const float lerpFactor = smoothness * (sqrt(smoothness) + roughness);
    return mix(normal, reflection, lerpFactor);
}

vec3 GetCubeReflectionDirection(in vec3 viewDirectionWV, in vec3 normalWV, in vec3 positionW, in uint probeID, in float roughness)
{
    const vec3 reflectionWV = reflect(-viewDirectionWV, normalWV);

    if (probeID != SKY_LIGHT_LAYER_IDX) 
    {
        const ProbeData probe = dvd_Probes[probeID];

        //Box Projected Cube Environment Mapping by Bartosz Czuba
        const vec3 nrdir = normalize(mat3(dvd_InverseViewMatrix) * GetSpecularDominantDir(normalWV, reflectionWV, roughness));
        const vec3 EnvBoxHalfSize = probe._halfExtents.xyz;
        const vec3 boxMin = probe._positionW.xyz - EnvBoxHalfSize;
        const vec3 boxMax = probe._positionW.xyz + EnvBoxHalfSize;
        const vec3 exitDistances = vec3(
            nrdir.x == 0.f ? 1e30f : ((nrdir.x > 0.f ? boxMax.x : boxMin.x) - positionW.x) / nrdir.x,
            nrdir.y == 0.f ? 1e30f : ((nrdir.y > 0.f ? boxMax.y : boxMin.y) - positionW.y) / nrdir.y,
            nrdir.z == 0.f ? 1e30f : ((nrdir.z > 0.f ? boxMax.z : boxMin.z) - positionW.z) / nrdir.z
        );
        const float fa = min(min(exitDistances.x, exitDistances.y), exitDistances.z);
        return (positionW + nrdir * fa) - probe._positionW.xyz;
    }

    return normalize(mat3(dvd_InverseViewMatrix) * reflectionWV);
}

// SSR rays belong to the opaque depth/normal surface, not overlapping transparent or alpha-tested fragments.
#if defined(NO_SSR) || defined(NO_IBL) || defined(OIT_PASS) || defined(TRANSPARENCY_PASS) || defined(ALPHA_TEST_PASS)

#define ApplySSR(Mr,R) (R)

#else  //NO_SSR || NO_IBL

// A screen-space hit is a sharper sample of the same reflected radiance the probes approximate, so it replaces
// that radiance and nothing else. Pass in reflected radiance only: the caller still applies its own Fresnel weight.
vec3 ApplySSR(in float roughness, in vec3 reflectedRadiance)
{
    const vec4 ssr = SampleScreenTexture(texSSR);
    const float weight = getSSRWeight(ssr.a, roughness);
    // Skip the blend at zero weight: a non-finite history sample times zero is still NaN.
    return weight > 0.f ? mix(reflectedRadiance, ssr.rgb, weight) : reflectedRadiance;
}

#endif  //NO_SSR || NO_IBL

// Only the main view reads a planar reflector's target: the reflection pass rendered it for that camera.
#if defined(USE_PLANAR_REFLECTOR) && defined(MAIN_DISPLAY_PASS) && !defined(SKIP_REFLECT_REFRACT) && !defined(NO_IBL)

#if defined(USE_ROUGH_PLANAR_REFLECTION)
// Normal maps shift the lookup, and the final roughness picks the filtered level, so both vary over one surface. The level's
// alpha tells how far away the objects inside the lobe are: near ones blur less.
vec3 SamplePlanarReflection(in float roughness, in vec3 normalWV, in vec3 faceNormalWV)
{
    const vec2 shift = getPlanarReflectionShift(normalWV.xy - faceNormalWV.xy);
    const vec2 uv = dvd_screenPositionNormalised + shift;
    const float sharpness = textureLod(texReflect, uv, getPlanarReflectionLevel(roughness)).a;
    const float contactRoughness = getPlanarContactRoughness(roughness, sharpness);
    return textureLod(texReflect, uv, getPlanarReflectionLevel(contactRoughness)).rgb;
}
#define getReflectorWeight getRoughPlanarReflectionWeight
#else //USE_ROUGH_PLANAR_REFLECTION
#define SamplePlanarReflection(Mr,N,Nf) SampleScreenTexture(texReflect).rgb
#define getReflectorWeight getPlanarReflectionWeight
#endif //USE_ROUGH_PLANAR_REFLECTION

// The pass mirrored this view about the node's local +Y face (PlanarReflector::FacePlane), so a point on
// that face finds its reflection at its own screen position. Like a screen-space hit, the image traced its own
// visibility and replaces the reflected radiance. Other faces keep their radiance, as do draws without a reflection this
// frame: RenderingComponent then binds the 1x1 default texture. A reflection target is only that narrow when the render
// resolution is (GFXDevice::PlanarTargetResolution).
vec3 ApplyPlanarReflection(in float roughness, in vec3 normalWV, in vec3 reflectedRadiance)
{
    if (textureSize(texReflect, 0).x <= 1)
    {
        return reflectedRadiance;
    }

    const vec3 mirrorNormalW = QuaternionRotate(dvd_Transforms[TRANSFORM_IDX]._transform._rotation, vec3(0.f, 1.f, 0.f));
    const vec3 faceNormalWV = normalize(VAR._normalWV);
    const vec3 faceNormalW = normalize(mat3(dvd_InverseViewMatrix) * faceNormalWV);
    const float weight = getReflectorWeight(dot(faceNormalW, mirrorNormalW), roughness);
    return weight > 0.f ? mix(reflectedRadiance, SamplePlanarReflection(roughness, normalWV, faceNormalWV), weight) : reflectedRadiance;
}

#else //USE_PLANAR_REFLECTOR && MAIN_DISPLAY_PASS

#define ApplyPlanarReflection(Mr,N,R) (R)

#endif //USE_PLANAR_REFLECTOR && MAIN_DISPLAY_PASS

// Alpha-tested grass/canopies are absent from the depth pre-pass that feeds SSAO, so sampling
// the buffer would darken them with occlusion from terrain and other surfaces behind them.
#if defined(NO_SSAO) || defined(OIT_PASS) || defined(TRANSPARENCY_PASS) || defined(ALPHA_TEST_PASS)

#define GetScreenSpaceAO() 1.f

#else  //NO_SSAO

#define GetScreenSpaceAO() SampleScreenTexture(texSSAO).r

#endif  //NO_SSAO

// Occlusion only ever attenuates indirect light. Direct light has its own visibility term: the shadow maps.
float getIndirectOcclusion(in PBRMaterial material)
{
    return min(material._occlusion, GetScreenSpaceAO());
}

// Flat stand-in for bounced light where no probe data applies. It must not be added on top of probe lighting.
vec3 getIBLAmbient(in PBRMaterial material)
{
    return dvd_AmbientColour.rgb * material._diffuseColour * getIndirectOcclusion(material);
}

#if defined(SHADING_MODE_FLAT)

// Unlit: FLAT takes no indirect light, whether or not probes, world AO or IBL apply.
#define ApplyIBL(M,V,N,nDv,P,ID,DX,DY,G) vec3(0.f)

#elif !defined(NO_ENV_MAPPING) && !defined(NO_IBL)
vec4 getReflectionLookup(in float roughness, in vec3 viewDirectionWV, in vec3 normalWV, in vec3 positionW, in uint probeID)
{
    return vec4(GetCubeReflectionDirection(viewDirectionWV, normalWV, positionW, probeID, roughness), float(probeID));
}

// Only the sky light is hidden by overhead geometry. Local probes capture their own surroundings.
float getSkyVisibility(in uint probeID, in vec4 positionDx, in vec4 positionDy)
{
    return probeID == SKY_LIGHT_LAYER_IDX ? getWorldAO(positionDx, positionDy) : 1.f;
}

#if defined(SHADING_MODE_PBR)

vec3 ApplyIBL(in PBRMaterial material, in vec3 viewDirectionWV, in vec3 normalWV, in float NdotV, in vec3 positionW,
              in uint probeID, in vec4 positionDx, in vec4 positionDy, in IBLGradients gradients)
{
    // Overhead geometry hides the sky. Until local probes or GI cover those places, the flat ambient term stands in.
    // The two blend by how much sky is visible: a hard switch turns faint partial cover into bands.
    const float skyVisibility = getSkyVisibility(probeID, positionDx, positionDy);
    vec3 irradiance = dvd_AmbientColour.rgb;
    vec3 reflectedRadiance = dvd_AmbientColour.rgb;
    if (skyVisibility > 0.f)
    {
        const vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
        const vec4 reflectionLookup = getReflectionLookup(material._roughness, viewDirectionWV, normalWV, positionW, probeID);

        const vec3 probeIrradiance = textureGrad(texEnvIrradiance, vec4(normalW, float(probeID)), gradients._normalDx, gradients._normalDy).rgb;
        const vec3 probeRadiance = textureLod(texEnvPrefiltered, reflectionLookup, material._roughness * REFLECTION_PROBE_MIP_COUNT).rgb;
        irradiance = mix(irradiance, probeIrradiance, skyVisibility);
        reflectedRadiance = mix(reflectedRadiance, probeRadiance, skyVisibility);
    }

    const float occlusion = getIndirectOcclusion(material);
    // A screen-space hit already traced visibility, so occlusion only applies to the probe radiance it replaces.
    reflectedRadiance = ApplySSR(material._roughness, reflectedRadiance * getSpecularOcclusion(NdotV, occlusion, material._roughness));
    reflectedRadiance = ApplyPlanarReflection(material._roughness, normalWV, reflectedRadiance);

    const vec2 envBRDF = textureGrad(texBRDFLut, vec2(NdotV, material._roughness), gradients._brdfDx, gradients._brdfDy).rg;

    const vec3 fresnel = computeFresnelSchlickRoughness(NdotV, material._F0, material._F90, material._roughness);
    return combineIBL(material._diffuseColour, material._F0, material._F90, fresnel, envBRDF, irradiance, reflectedRadiance, occlusion);
}

#else //SHADING_MODE_PBR

vec3 ApplyIBL(in PBRMaterial material, in vec3 viewDirectionWV, in vec3 normalWV, in float NdotV, in vec3 positionW,
              in uint probeID, in vec4 positionDx, in vec4 positionDy, in IBLGradients gradients)
{
    const float skyVisibility = getSkyVisibility(probeID, positionDx, positionDy);
    vec3 irradiance = dvd_AmbientColour.rgb;
    if (skyVisibility > 0.f)
    {
        const vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
        const vec3 probeIrradiance = textureGrad(texEnvIrradiance, vec4(normalW, float(probeID)), gradients._normalDx, gradients._normalDy).rgb;
        irradiance = mix(irradiance, probeIrradiance, skyVisibility);
    }

    return irradiance * material._diffuseColour * getIndirectOcclusion(material);
}

#endif //SHADING_MODE_PBR

#else //NO_ENV_MAPPING || NO_IBL

#define ApplyIBL(M,V,N,nDv,P,ID,DX,DY,G) getIBLAmbient(M)

#endif //SHADING_MODE_FLAT

#endif //_IMAGE_BASED_LIGHTING_FRAG_
