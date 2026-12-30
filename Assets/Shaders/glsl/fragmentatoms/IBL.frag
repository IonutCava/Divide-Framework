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

#include "lightInput.cmn"
#include "shadowMapping.frag"
#include "cloudShadow.frag"
#include "iblComposition.cmn"
#include "skyGround.cmn"
#include "skyHorizon.cmn"
#if defined(ENABLE_VERTEX_OCCLUSION) || defined(ENABLE_VERTEX_TRANSMISSION)
#include "crownLight.frag"
#endif //ENABLE_VERTEX_OCCLUSION || ENABLE_VERTEX_TRANSMISSION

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

#define HORIZON_SAMPLE_HEIGHT 0.01f // Just clear of the ground in the sky light
#define HORIZON_SAMPLE_SPREAD 0.035f // So far apart that only one of the two samples can meet the sun's disc

vec4 getSkyLightAtHorizon( in vec2 headingXZ )
{
    return textureLod( texEnvPrefiltered, vec4( headingXZ.x, HORIZON_SAMPLE_HEIGHT, headingXZ.y, float( SKY_LIGHT_LAYER_IDX ) ), 0.f );
}

// rgb: colour of the visible sky at the horizon behind a point. a: 0 in a scene without a sky, else 1
vec4 getHorizonSky( in vec3 cameraToPoint )
{
    const vec2 heading = normalize( cameraToPoint.xz );
    const vec2 aside   = HORIZON_SAMPLE_SPREAD * vec2( -heading.y, heading.x );
    const vec4 horizon = min( getSkyLightAtHorizon( heading - aside ), getSkyLightAtHorizon( heading + aside ) );
    // The sky light is captured now and then, and a scene can make it brighter at night than the visible sky
    return horizon.a > 0.f ? vec4( horizon.rgb * ( skyHorizonLight( -GetSunFWDDirection().y ) / horizon.a ), 1.f ) : vec4( 0.f );
}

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
    const float occlusion = min(material._occlusion, GetScreenSpaceAO());
#if defined(ENABLE_VERTEX_OCCLUSION)
    // Kept out of the material's own occlusion, which FLAT and TOON also put on direct light.
    return occlusion * VAR._vertexOcclusion;
#else //ENABLE_VERTEX_OCCLUSION
    return occlusion;
#endif //ENABLE_VERTEX_OCCLUSION
}

#define AMBIENT_DIRECT_LIGHT_SHARE 0.6f // The rest comes from the sky

// Share of the light that gets through the clouds to the ground around a point
float getGroundLight( in vec3 positionW )
{
    const vec3 toLightWV = getCloudShadedLightDirectionWV();
    return toLightWV != vec3( 0.f ) ? getCloudShadow( positionW, toLightWV ) : 1.f;
}

// Flat stand-in for bounced light where no probe data applies. It must not be added on top of probe lighting.
vec3 getFlatAmbient( in float groundLight )
{
    return dvd_AmbientColour.rgb * mix( 1.f, groundLight, AMBIENT_DIRECT_LIGHT_SHARE );
}

vec3 getIBLAmbient( in PBRMaterial material, in vec3 positionW )
{
    return getFlatAmbient( getGroundLight( positionW ) ) * material._diffuseColour * getIndirectOcclusion(material);
}

// The sky light captures its ground as fully lit
vec3 getGroundRadianceLostToClouds( in float groundLight )
{
    const vec3 lit = SKY_GROUND_RADIANCE( dvd_groundAlbedo.rgb, dvd_sunColour.rgb * dvd_sunIntensity, abs( dvd_sunDirection.y ), vec3( 0.f ) );
    return lit * ( 1.f - groundLight );
}

#define GROUND_SHARE_OF_IRRADIANCE(NORMAL_Y) (0.5f - 0.5f * (NORMAL_Y))

#if defined(SHADING_MODE_FLAT)

// Unlit: FLAT takes no indirect light, whether or not probes, world AO or IBL apply.
#define ApplyIBL(M,V,N,nDv,P,ID,DX,DY,G) vec3(0.f)

#elif defined(SKY_LIGHT_SHARE)

// For surfaces that face up. Foliage cards do so from both sides, so a normal flipped for a back face turns up again.
vec3 getSharedSkyLight( in PBRMaterial material, in vec3 normalWV, in vec3 positionW )
{
    const vec3  normalW       = normalize( mat3( dvd_InverseViewMatrix ) * normalWV );
    const vec3  upNormalW     = normalW.y < 0.f ? -normalW : normalW;
    const vec3  skyIrradiance = textureLod( texEnvIrradiance, vec4( upNormalW, float( SKY_LIGHT_LAYER_IDX ) ), 0.f ).rgb;
    const float shade         = 1.f - SKY_LIGHT_OPENNESS( positionW );
    const float skyShare      = mix( SKY_LIGHT_SHARE, DUSK_SKY_LIGHT_SHARE, SKY_FILL( shade ) ) * worldAOSkyVisibility( positionW, WORLD_AO_DEPTH_BIAS );
    const float groundLight   = getGroundLight( positionW );
    const vec3  lostLight     = getGroundRadianceLostToClouds( groundLight ) * GROUND_SHARE_OF_IRRADIANCE( upNormalW.y );
    const vec3  skyLight      = max( skyIrradiance - lostLight, vec3( 0.f ) );
    const vec3  irradiance    = mix( getFlatAmbient( groundLight ), skyLight, skyShare );
    return irradiance * material._diffuseColour * getIndirectOcclusion( material ) * ( 1.f - CROWN_SHADE_NOW( shade ) );
}

#define ApplyIBL(M,V,N,nDv,P,ID,DX,DY,G) getSharedSkyLight( M, N, P )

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
#if defined(USE_SHARED_FACE_NORMAL)
    // The face in view can lie behind a normal that both faces share. N.V would clamp to zero there and give the
    // reflection its full grazing-angle strength. The reflection takes the normal with its part along the view
    // direction turned to the viewer: that reflects like the front and, unlike a flip, stays continuous where the
    // normal is side-on. The irradiance keeps the shared normal.
    const float signedNdotV = dot(normalWV, viewDirectionWV);
    const vec3 viewNormalWV = normalWV - 2.f * min(signedNdotV, 0.f) * viewDirectionWV;
    const float viewNdotV = abs(signedNdotV);
#else //USE_SHARED_FACE_NORMAL
    const vec3 viewNormalWV = normalWV;
    const float viewNdotV = NdotV;
#endif //USE_SHARED_FACE_NORMAL
    const float groundLight = probeID == SKY_LIGHT_LAYER_IDX ? getGroundLight( positionW ) : 1.f;
    const vec3 flatAmbient  = getFlatAmbient( groundLight );
    vec3 irradiance         = flatAmbient;
    vec3 reflectedRadiance  = irradiance;
    if (skyVisibility > 0.f)
    {
        const vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
        const vec4 reflectionLookup = getReflectionLookup(material._roughness, viewDirectionWV, viewNormalWV, positionW, probeID);

        const vec3 probeIrradiance = textureGrad(texEnvIrradiance, vec4(normalW, float(probeID)), gradients._normalDx, gradients._normalDy).rgb;
        const vec3 probeRadiance = textureLod(texEnvPrefiltered, reflectionLookup, material._roughness * REFLECTION_PROBE_MIP_COUNT).rgb;
        const vec3 lostRadiance = getGroundRadianceLostToClouds( groundLight );
        const float irradianceShare = GROUND_SHARE_OF_IRRADIANCE( normalW.y );
        const float radianceShare = mix( SKY_GROUND_WEIGHT( reflectionLookup.y ), irradianceShare, material._roughness );
        irradiance = mix( irradiance, max( probeIrradiance - lostRadiance * irradianceShare, vec3( 0.f ) ), skyVisibility );
        reflectedRadiance = mix( reflectedRadiance, max( probeRadiance - lostRadiance * radianceShare, vec3( 0.f ) ), skyVisibility );
    }
#if defined(ENABLE_VERTEX_OCCLUSION)
    irradiance = getCrownIrradiance( flatAmbient, irradiance, VAR._vertexSkyShare );
    reflectedRadiance *= VAR._vertexSkyShare * VAR._vertexSkyShare;
#endif //ENABLE_VERTEX_OCCLUSION
#if defined(ENABLE_VERTEX_TRANSMISSION)
    const float underside     = getLeafUnderside( viewDirectionWV ) * VAR._vertexTransmission;
    const vec3 lightFromAbove = textureLod( texEnvIrradiance, vec4( WORLD_Y_AXIS, float( probeID ) ), 0.f ).rgb * skyVisibility;
    irradiance         = mix( irradiance, dot( lightFromAbove, CROWN_LIGHT_WEIGHTS ) * LEAF_UNDERSIDE_LIGHT, underside );
    reflectedRadiance *= mix( 1.f, LEAF_UNDERSIDE_REFLECTION, underside );
#endif //ENABLE_VERTEX_TRANSMISSION

    const float occlusion = getIndirectOcclusion(material);
    // A screen-space hit already traced visibility, so occlusion only applies to the probe radiance it replaces.
    reflectedRadiance = ApplySSR(material._roughness, reflectedRadiance * getSpecularOcclusion(viewNdotV, occlusion, material._roughness));

    const vec2 envBRDF = textureGrad(texBRDFLut, vec2(viewNdotV, material._roughness), gradients._brdfDx, gradients._brdfDy).rg;

    const vec3 fresnel = computeFresnelSchlickRoughness(viewNdotV, material._F0, material._F90, material._roughness);
    return combineIBL(material._diffuseColour, material._F0, material._F90, fresnel, envBRDF, irradiance, reflectedRadiance, occlusion);
}

#else //SHADING_MODE_PBR

vec3 ApplyIBL(in PBRMaterial material, in vec3 viewDirectionWV, in vec3 normalWV, in float NdotV, in vec3 positionW,
              in uint probeID, in vec4 positionDx, in vec4 positionDy, in IBLGradients gradients)
{
    const float skyVisibility = getSkyVisibility(probeID, positionDx, positionDy);
    const float groundLight = probeID == SKY_LIGHT_LAYER_IDX ? getGroundLight( positionW ) : 1.f;
    vec3 irradiance         = getFlatAmbient( groundLight );
    if (skyVisibility > 0.f)
    {
        const vec3 normalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
        const vec3 probeIrradiance = textureGrad(texEnvIrradiance, vec4(normalW, float(probeID)), gradients._normalDx, gradients._normalDy).rgb;
        const vec3 lostIrradiance = getGroundRadianceLostToClouds( groundLight ) * GROUND_SHARE_OF_IRRADIANCE( normalW.y );
        irradiance = mix( irradiance, max( probeIrradiance - lostIrradiance, vec3( 0.f ) ), skyVisibility );
    }

    return irradiance * material._diffuseColour * getIndirectOcclusion(material);
}

#endif //SHADING_MODE_PBR

#else //NO_ENV_MAPPING || NO_IBL

#define ApplyIBL(M,V,N,nDv,P,ID,DX,DY,G) getIBLAmbient(M, P)

#endif //SHADING_MODE_FLAT

#endif //_IMAGE_BASED_LIGHTING_FRAG_
