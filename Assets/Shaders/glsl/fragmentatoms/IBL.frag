// Copyright (c) 2026 DIVIDE-Studio

#ifndef _IMAGE_BASED_LIGHTING_FRAG_
#define _IMAGE_BASED_LIGHTING_FRAG_

#if defined(NODE_PREVIEW_STUDIO)
#undef NO_REFLECTIONS
#undef NO_IBL
#undef NO_ENV_MAPPING
#undef SKY_LIGHT_SHARE
#endif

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

#if !defined(NODE_PREVIEW_STUDIO)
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
#endif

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

#if !defined(NODE_PREVIEW_STUDIO)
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
#else //!NODE_PREVIEW_STUDIO
vec4 getHorizonSky( in vec3 cameraToPoint )
{
    return vec4( 0.f );
}
#endif //!NODE_PREVIEW_STUDIO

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

#if !defined(NODE_PREVIEW_STUDIO)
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
#endif

#if defined(NODE_PREVIEW_STUDIO)
#define IsLitByScene() (dvd_previewLight.w > 0.f)
#define SkyLookup(DIRECTION) vec4(DIRECTION, float(SKY_LIGHT_LAYER_IDX))
#define SCENE_LIGHT_WHITE 1.5f // Brightness of a white card that faces the sun, before the tone curve

// The preview has no automatic exposure, so it measures the light on that card
float getSceneLightExposure()
{
    const vec3 toSun = vec3( -dvd_sunDirection.x, abs( dvd_sunDirection.y ), -dvd_sunDirection.z );
    const vec3 light = textureLod( texEnvIrradiance, SkyLookup( toSun ), 0.f ).rgb + dvd_previewLight.rgb * INV_M_PI;
    return SCENE_LIGHT_WHITE / max( dot( light, vec3( 0.2126f, 0.7152f, 0.0722f ) ), M_EPSILON );
}

vec3 getSceneIrradiance( in vec3 normalW, in IBLGradients gradients )
{
    return textureGrad( texEnvIrradiance, SkyLookup( normalW ), gradients._normalDx, gradients._normalDy ).rgb;
}
#endif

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

// Only the main view reads a planar reflection, which was rendered for its camera.
#if defined(USE_PLANAR_REFLECTOR) && defined(MAIN_DISPLAY_PASS) && !defined(SKIP_REFLECT_REFRACT) && !defined(NO_IBL)

#if defined(USE_ROUGH_PLANAR_REFLECTION)
vec3 SamplePlanarReflection(in float roughness, in vec3 normalWV, in vec3 faceNormalWV)
{
    const vec2 shift = getPlanarReflectionShift(normalWV.xy - faceNormalWV.xy);
    const vec2 uv = dvd_screenPositionNormalised + shift;
    const float sharpness = textureLod(texReflect, uv, getPlanarReflectionLevel(roughness)).a; // Of the objects inside the lobe
    const float contactRoughness = getPlanarContactRoughness(roughness, sharpness);
    return textureLod(texReflect, uv, getPlanarReflectionLevel(contactRoughness)).rgb;
}
#define getReflectorWeight getRoughPlanarReflectionWeight
#else //USE_ROUGH_PLANAR_REFLECTION
#define SamplePlanarReflection(Mr,N,Nf) SampleScreenTexture(texReflect).rgb
#define getReflectorWeight getPlanarReflectionWeight
#endif //USE_ROUGH_PLANAR_REFLECTION

// The pass mirrored this view about the node's local +Y face, so a point there is reflected at its own screen position.
vec3 ApplyPlanarReflection(in float roughness, in vec3 normalWV, in vec3 reflectedRadiance)
{
    if (textureSize(texReflect, 0).x <= 1) // The default texture: no reflection this frame
    {
        return reflectedRadiance;
    }

    const vec4 rotation = dvd_Transforms[TRANSFORM_IDX]._transform._rotation;
    const vec3 mirrorNormalW = QuaternionRotate(rotation, vec3(0.f, 1.f, 0.f));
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
    const float occlusion = min(material._occlusion, GetScreenSpaceAO());
#if defined(ENABLE_VERTEX_OCCLUSION)
    // Kept out of the material's own occlusion, which FLAT and TOON also put on direct light.
    return occlusion * VAR._vertexOcclusion;
#else //ENABLE_VERTEX_OCCLUSION
    return occlusion;
#endif //ENABLE_VERTEX_OCCLUSION
}

#define AMBIENT_DIRECT_LIGHT_SHARE 0.6f // The rest comes from the sky

#if !defined(NODE_PREVIEW_STUDIO)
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
#endif //!NODE_PREVIEW_STUDIO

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
#if !defined(NODE_PREVIEW_STUDIO)
vec4 getReflectionLookup(in float roughness, in vec3 viewDirectionWV, in vec3 normalWV, in vec3 positionW, in uint probeID)
{
    return vec4(GetCubeReflectionDirection(viewDirectionWV, normalWV, positionW, probeID, roughness), float(probeID));
}
#endif

#if defined(NODE_PREVIEW_STUDIO)
vec3 studioSoftBox( in vec2 uv, in vec2 centre, in vec2 halfSize, in float blur, in vec3 colour )
{
    const vec2  edge          = abs( uv - centre ) - halfSize;
    const float distanceToBox = length( max( edge, vec2( 0.f ) ) ) + min( max( edge.x, edge.y ), 0.f );
    return colour * ( 1.f - smoothstep( -blur, blur, distanceToBox ) );
}

vec3 studioEnvironment( in vec3 direction, in float roughness )
{
    const vec3  d        = normalize( direction );
    const float heading  = dot( d.xz, d.xz ) > 0.f ? atan( d.x, d.z ) : 0.f; // atan( 0, 0 ) is undefined
    const vec2  uv       = vec2( heading / ( 2.f * M_PI ) + 0.5f, asin( clamp( d.y, -1.f, 1.f ) ) / M_PI + 0.5f );
    const float blur     = 0.012f + roughness * 0.16f;
    vec3        radiance = mix( vec3( 0.075f, 0.09f, 0.12f ), vec3( 0.42f, 0.49f, 0.60f ), smoothstep( -0.35f, 0.72f, d.y ) );
    radiance += studioSoftBox( uv, vec2( 0.35f, 0.67f ), vec2( 0.16f, 0.055f ), blur, vec3( 4.0f, 3.65f, 3.15f ) );
    radiance += studioSoftBox( uv, vec2( 0.76f, 0.52f ), vec2( 0.075f, 0.19f ), blur, vec3( 2.1f, 2.65f, 3.5f ) );
    radiance += studioSoftBox( uv, vec2( 0.08f, 0.43f ), vec2( 0.035f, 0.12f ), blur, vec3( 1.5f, 1.65f, 1.9f ) );
    return radiance;
}
#endif

#if !defined(NODE_PREVIEW_STUDIO)
// Only the sky light is hidden by overhead geometry. Local probes capture their own surroundings.
float getSkyVisibility(in uint probeID, in vec4 positionDx, in vec4 positionDy)
{
    return probeID == SKY_LIGHT_LAYER_IDX ? getWorldAO(positionDx, positionDy) : 1.f;
}
#endif

#if defined(SHADING_MODE_PBR)

#if defined(NODE_PREVIEW_STUDIO)
vec3 ApplyIBL( in PBRMaterial material,
               in vec3 viewDirectionWV,
               in vec3 normalWV,
               in float NdotV,
               in vec3 positionW,
               in uint probeID,
               in vec4 positionDx,
               in vec4 positionDy,
               in IBLGradients gradients )
{
    const float occlusion           = getIndirectOcclusion( material );
    const vec3  normalW             = normalize( mat3( dvd_InverseViewMatrix ) * normalWV );
    const vec3  fresnel             = computeFresnelSchlickRoughness( NdotV, material._F0, material._F90, material._roughness );
    if ( IsLitByScene() )
    {
        const float mip         = material._roughness * REFLECTION_PROBE_MIP_COUNT;
        const vec3  reflectionW = normalize( mat3( dvd_InverseViewMatrix ) * reflect( -viewDirectionWV, normalWV ) );
        const vec3  reflected   = textureLod( texEnvPrefiltered, SkyLookup( reflectionW ), mip ).rgb;
        const vec2  envBRDF     = textureGrad( texBRDFLut, vec2( NdotV, material._roughness ), gradients._brdfDx, gradients._brdfDy ).rg;
        return combineIBL( material._diffuseColour,                                                   //diffuseColour
                           material._F0,                                                              //F0
                           material._F90,                                                             //F90
                           fresnel,                                                                   //fresnel
                           envBRDF,                                                                   //envBRDF
                           getSceneIrradiance( normalW, gradients ),                                  //irradiance
                           reflected * getSpecularOcclusion( NdotV, occlusion, material._roughness ), //reflectedRadiance
                           occlusion );                                                               //occlusion
    }

    const vec3  reflectionDirection = normalize( mat3( dvd_InverseViewMatrix ) * GetSpecularDominantDir( normalWV, reflect( -viewDirectionWV, normalWV ), material._roughness ) );
    const vec3  irradiance          = mix( vec3( 0.12f, 0.13f, 0.15f ), vec3( 0.42f, 0.46f, 0.52f ), Saturate( normalW.y * 0.5f + 0.5f ) );
    const vec3  reflectedRadiance   = studioEnvironment( reflectionDirection, material._roughness );
    const vec3  diffuse             = material._diffuseColour * irradiance;
    const vec3  specular            = reflectedRadiance * fresnel;
    return ( diffuse + specular ) * occlusion;
}
#else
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
    reflectedRadiance = ApplyPlanarReflection(material._roughness, normalWV, reflectedRadiance);

    const vec2 envBRDF = textureGrad(texBRDFLut, vec2(viewNdotV, material._roughness), gradients._brdfDx, gradients._brdfDy).rg;

    const vec3 fresnel = computeFresnelSchlickRoughness(viewNdotV, material._F0, material._F90, material._roughness);
    return combineIBL(material._diffuseColour, material._F0, material._F90, fresnel, envBRDF, irradiance, reflectedRadiance, occlusion);
}
#endif

#else //SHADING_MODE_PBR

vec3 ApplyIBL(in PBRMaterial material, in vec3 viewDirectionWV, in vec3 normalWV, in float NdotV, in vec3 positionW,
              in uint probeID, in vec4 positionDx, in vec4 positionDy, in IBLGradients gradients)
{
#if defined(NODE_PREVIEW_STUDIO)
    const vec3 normalW             = normalize( mat3( dvd_InverseViewMatrix ) * normalWV );
    if ( IsLitByScene() )
    {
        return getSceneIrradiance( normalW, gradients ) * material._diffuseColour * getIndirectOcclusion( material );
    }

    const vec3 reflectionDirection = normalize( mat3( dvd_InverseViewMatrix ) * reflect( -viewDirectionWV, normalWV ) );
    const vec3 irradiance          = mix( vec3( 0.12f, 0.13f, 0.15f ), vec3( 0.42f, 0.46f, 0.52f ), Saturate( normalW.y * 0.5f + 0.5f ) );
    const vec3 specular            = studioEnvironment( reflectionDirection, material._roughness ) * material._F0;
    return ( material._diffuseColour * irradiance + specular ) * getIndirectOcclusion( material );
#else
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
#endif //NODE_PREVIEW_STUDIO
}

#endif //SHADING_MODE_PBR

#else //NO_ENV_MAPPING || NO_IBL

#define ApplyIBL(M,V,N,nDv,P,ID,DX,DY,G) getIBLAmbient(M, P)

#endif //SHADING_MODE_FLAT

#endif //_IMAGE_BASED_LIGHTING_FRAG_
