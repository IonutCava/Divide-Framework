-- Fragment

// Copyright (c) 2026 DIVIDE-Studio

#if !defined(ALPHA_TEST_PASS)
// Forced early tests would write depth before an alpha test could discard the fragment
layout(early_fragment_tests) in;
#endif //!ALPHA_TEST_PASS

#include "output.frag"
#include "BRDF.frag"
#include "decals.frag"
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

    const vec3 texCoord = vec3( VAR._texCoord, 0 );

#if defined(ALPHA_TEST_PASS)
    // Cut out before fetching colour: most of a foliage card is discarded
    const float coverage = alphaTestCoverage(getAlpha(data, texCoord), dvd_AlphaCutoff(data));
    if (coverage <= 0.f)
    {
        discard;
    }
    vec4 albedo = vec4(getTextureColour(data, texCoord).rgb, coverage);
#else //ALPHA_TEST_PASS
    vec4 albedo = getAlbedo(data, texCoord);
#endif //ALPHA_TEST_PASS

#if defined(OIT_PASS) || defined(TRANSPARENCY_PASS)
    if (!TRANSPARENT_HAS_COVERAGE(albedo.a))
    {
        discard;
    }
#endif

    const DecalResult decals = evaluateDecals( data, VAR._vertexW.xyz, getNormalWV( data, texCoord ), positionDx.xyz, positionDy.xyz );
    albedo.rgb = DecalApply3( decals._albedo, albedo.rgb );
    const vec3 normalWV = decals._normalWV;
    const vec3 viewVec = computeViewDirectionWV();
    const float NdotV = max(dot(normalWV, viewVec), 0.f);
    const PBRMaterial material = initMaterialProperties(data, albedo.rgb, VAR._texCoord, normalWV, NdotV, normalDerivativesSq,
                                                        decals._roughness, decals._metalness, decals._occlusion, decals._emissive);
    const vec3 iblNormalW = normalize(mat3(dvd_InverseViewMatrix) * normalWV);
    const vec2 iblBRDFCoords = vec2(NdotV, material._roughness);
    const IBLGradients gradients = IBL_GRADIENTS(iblNormalW, iblBRDFCoords);

#if defined(USE_ALPHA_DISCARD)
    if (albedo.a < dvd_AlphaCutoff(data))
    {
        discard;
    }
#endif
    writeScreenColour( getPixelColour( albedo, data, normalWV, material, viewVec, gradients, positionDx, positionDy ), vec3( 0.f ), normalWV );
}
