-- Fragment

// Copyright (c) 2026 DIVIDE-Studio

#if defined( POM_DEPTH_OFFSET )
#include "depthConvention.cmn"
// Relief only recedes.
layout( DEPTH_RECEDING_LAYOUT ) out float gl_FragDepth;
#elif !defined(ALPHA_TEST_PASS) || defined(ALPHA_TEST_DEPTH_READY)
// Forced early tests would write depth before an alpha test could discard the fragment
layout(early_fragment_tests) in;
#endif //!ALPHA_TEST_PASS || ALPHA_TEST_DEPTH_READY

#include "output.frag"
#include "BRDF.frag"
#include "decals.frag"
#include "rain.frag"
#include "transparentCoverage.cmn"
#if defined(ALPHA_TEST_PASS)
#include "alphaTest.frag"
#endif //ALPHA_TEST_PASS

void main (void) {
    const vec4 positionDx = dFdx(VAR._vertexW);
    const vec4 positionDy = dFdy(VAR._vertexW);
    // Before any alpha discard: Specular AA needs defined screen-space derivatives.
    const float normalDerivativesSq = vertexNormalDerivativesSq();
    NodeMaterialData data = dvd_Materials[MATERIAL_IDX];

#if defined( MESH_POM )
    prepareMeshParallax();
#endif
    const vec3 texCoord = vec3( VAR._texCoord, 0 );

#if defined(ALPHA_TEST_DEPTH_READY)
    // Its depth pass already cut this geometry out
    vec4 albedo = vec4(getTextureColour(data, texCoord).rgb, 1.f);
#elif defined( ALPHA_TEST_PASS ) && defined( HAS_TRANSPARENCY )
    // Cut out before fetching colour: most of a foliage card is discarded
    const float coverage = alphaTestCoverage(getAlpha(data, texCoord), dvd_AlphaCutoff(data));
    #if !defined( MESH_POM )
    if (coverage <= 0.f)
    {
        discard;
    }
    #endif
    vec4 albedo = vec4(getTextureColour(data, texCoord).rgb, coverage);
#else //ALPHA_TEST_PASS
    vec4 albedo = getAlbedo(data, texCoord);
#endif //ALPHA_TEST_PASS

#if !defined( MESH_POM ) && ( defined(OIT_PASS) || defined(TRANSPARENCY_PASS) )
    if (!TRANSPARENT_HAS_COVERAGE(albedo.a))
    {
        discard;
    }
#endif

    const DecalResult decals = evaluateDecals( data, VAR._vertexW.xyz, getNormalWV( data, texCoord ), positionDx.xyz, positionDy.xyz );
    albedo.rgb = DecalApply3( decals._albedo, albedo.rgb );
    vec3 normalWV = decals._normalWV;
#if defined(USE_SCENE_NORMALS) && defined(RAIN_AFTER_DECALS)
    float rainRoughness = 0.f;
    if (RAIN_ENABLED())
    {
        rainRoughness = applyDecalAndRainRoughness(data, normalWV, decals._roughness, sampleTexSceneNormals().b, normalDerivativesSq);
    }
#endif //USE_SCENE_NORMALS && RAIN_AFTER_DECALS
    const vec3 viewVec = computeViewDirectionWV();
    const float NdotV = max(dot(normalWV, viewVec), 0.f);
    PBRMaterial material = initMaterialProperties(data, albedo.rgb, VAR._texCoord, normalWV, NdotV, normalDerivativesSq,
                                                  decals._roughness, decals._metalness, decals._occlusion, decals._emissive);
#if defined(USE_SCENE_NORMALS) && defined(RAIN_AFTER_DECALS)
    if (RAIN_ENABLED())
    {
        material._roughness = rainRoughness;
    }
#endif //USE_SCENE_NORMALS && RAIN_AFTER_DECALS
#if !defined(OIT_PASS) && !defined(TRANSPARENCY_PASS) && !defined(ALPHA_TEST_PASS)
    material._diffuseColour *= rainDiffuseScale(data);
#endif //!OIT_PASS && !TRANSPARENCY_PASS && !ALPHA_TEST_PASS
#if defined(USE_TRANSMISSION)
    // KHR_materials_transmission: the transmitted share of a dielectric does not scatter diffusely, and the background
    // shows through it tinted by the base colour. Specular reflection is unchanged
    const float transmission = getTransmission(data);
    material._diffuseColour *= 1.f - transmission;
    const vec3 transmissionCoefficient = transmission * (1.f - material._metallic) * albedo.rgb;
#else //USE_TRANSMISSION
    const vec3 transmissionCoefficient = vec3(0.f);
#endif //USE_TRANSMISSION
    const vec3 iblNormalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
#if defined(USE_SHARED_FACE_NORMAL)
    // Reflections look the BRDF table up at |N.V| where the face in view lies behind the shared normal (ApplyIBL), so
    // the lookup's footprint comes from the same coordinate. The clamped N.V is constant there.
    const vec2 iblBRDFCoords = vec2(abs(dot(normalWV, viewVec)), material._roughness);
#else //USE_SHARED_FACE_NORMAL
    const vec2 iblBRDFCoords = vec2(NdotV, material._roughness);
#endif //USE_SHARED_FACE_NORMAL
    const IBLGradients gradients = IBL_GRADIENTS(iblNormalW, iblBRDFCoords);

// Each displaced slot needs the original quad derivatives, including cutout edges.
#if defined( POM_CLIP_UV ) || defined( POM_CURVATURE )
    if ( g_meshClipped )
    {
        discard;
    }
#endif
#if defined( POM_DEPTH_OFFSET )
    gl_FragDepth = gl_FragCoord.z;
    // Held items write a reserved depth range (decision 0055)
    if ( g_meshDepthOffset > 0.f && VAR._viewAttached == 0u )
    {
        const vec3 hitWV = VAR._vertexWV.xyz - viewVec * g_meshDepthOffset;
        gl_FragDepth = DEPTH_FARTHEST( gl_FragCoord.z, computeDepth( vec4( hitWV, 1.f ), dvd_ProjectionMatrix, DEPTH_RANGE ) );
    }
#endif
#if defined( MESH_POM ) && defined( ALPHA_TEST_PASS ) && defined( HAS_TRANSPARENCY ) && !defined( ALPHA_TEST_DEPTH_READY )
    if ( coverage <= 0.f )
    {
        discard;
    }
#elif defined( MESH_POM ) && ( defined( OIT_PASS ) || defined( TRANSPARENCY_PASS ) )
    if ( !TRANSPARENT_HAS_COVERAGE( albedo.a ) )
    {
        discard;
    }
#endif
#if defined(USE_ALPHA_DISCARD)
    if (albedo.a < dvd_AlphaCutoff(data))
    {
        discard;
    }
#endif
#if defined(USE_TRANSMISSION)
    vec4 litColour = getPixelColour( albedo, data, normalWV, material, viewVec, gradients, positionDx, positionDy );
    // Both blend paths divide the lit colour by the coverage left after transmission, so cap it below MAX_LIT_RADIANCE after that division
    litColour.rgb = min(litColour.rgb, vec3(MAX_LIT_RADIANCE * transmissionCoverage(transmissionCoefficient)));
    writeScreenColour( litColour, transmissionCoefficient, normalWV );
#else //USE_TRANSMISSION
    writeScreenColour( getPixelColour( albedo, data, normalWV, material, viewVec, gradients, positionDx, positionDy ), transmissionCoefficient, normalWV );
#endif //USE_TRANSMISSION
}
