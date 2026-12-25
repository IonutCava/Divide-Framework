// Copyright (c) 2026 DIVIDE-Studio

#ifndef _BRDF_FRAG_
#define _BRDF_FRAG_

#include "materialData.frag"
// Only the dedicated debug programs (Material::SelectDebugView) carry the debug views, which repeat the lighting code
#if defined(MATERIAL_DEBUG_VIEWS)
#include "debug.frag"
#else //MATERIAL_DEBUG_VIEWS
#include "lightingCalc.frag"
#endif //MATERIAL_DEBUG_VIEWS

//https://iquilezles.org/www/articles/fog/fog.htm
#if defined(NO_FOG)
#define ApplyFog(R) (R)
#else //NO_FOG
vec3 ApplyFog(in vec3 rgb) // original color of the pixel
{
    const float b = dvd_fogDetails._colourAndDensity.a;
    if (b > M_EPSILON) {
        const float c = dvd_fogDetails._colourSunScatter.a;
        const vec3 cameraToPoint = VAR._vertexW.xyz - dvd_CameraPosition;
        const float cameraDistance = length(cameraToPoint);
        const float rayDir = cameraToPoint.y / max(cameraDistance, M_EPSILON);
        const float cameraExponent = -dvd_CameraPosition.y * b;
        const float pointExponent = -VAR._vertexW.y * b;
        const float opticalHeight = b * cameraToPoint.y;
        // Fog must stay finite: SSR feeds the lit colour back, so one NaN/Inf here persists as black pixels.
        // Factor out the larger exponent so each term stays finite; capping the scale only matters once fog saturates.
        // Small optical heights use the series of (1 - exp(-x)) / x instead of dividing by a near-zero rayDir.
        const float peakExponent = max(cameraExponent, pointExponent);
        const float fogAmount = abs(opticalHeight) > 1e-3f
                              ? c * exp(min(peakExponent, 80.f)) * (exp(cameraExponent - peakExponent) - exp(pointExponent - peakExponent)) / rayDir
                              : c * exp(min(cameraExponent, 80.f)) * cameraDistance * b * (1.f - 0.5f * opticalHeight);
        return mix(rgb, dvd_fogDetails._colourAndDensity.rgb, Saturate(fogAmount));
    }

    return rgb;
}
#endif //NO_FOG

// The lit colour is stored in half floats, whose largest finite value is 65504. The highlight of a bright light on
// a mirror-like surface exceeds that, and an infinity written here turns into NaN in the bloom chain and in the
// history SSR reads back. The ceiling leaves room for blending and filtering to add several such pixels together.
#define MAX_LIT_RADIANCE 16384.f

vec4 getPixelColour(in vec4 albedo, in NodeMaterialData materialData, in vec3 normalWV,
                    in PBRMaterial material, in vec3 viewVec, in IBLGradients gradients,
                    in vec4 positionDx, in vec4 positionDy) {
    vec3 radianceOut = vec3(0.f);
#if defined(MATERIAL_DEBUG_VIEWS)
    // Material::DrawnByMaterialShaders routes normal and post-process views to the main program.
    getDebugColour( material,      //material
                    materialData,  //materialData
                    VAR._texCoord, //uv
                    normalWV,      //normalWV
                    positionDx,    //positionDx
                    positionDy,    //positionDy
                    gradients,     //gradients
                    radianceOut ); //debugColour
    return vec4( radianceOut, albedo.a );
#else
    const float NdotV = max( dot( normalWV, viewVec ), 0.f );
#if defined(MAIN_DISPLAY_PASS)
#if !defined(PRE_PASS)
    if (VAR._SelectionFlag != SELECTION_FLAG_NONE)
    {
        const vec3 selection_colors[4] = vec3[](
            vec3( 1.00f, 0.00f, 0.00f ), // HOVERED
            vec3( 0.75f, 0.25f, 0.00f ), // PARENT_HOVERED
            vec3( 0.00f, 1.00f, 0.00f ), // SELECTED
            vec3( 0.00f, 0.75f, 0.25f )  // PARENT_SELECTED
        );

        const float NdotV2 = max(dot(normalWV, viewVec), 0.f);
        radianceOut = mix( selection_colors[VAR._SelectionFlag - 1u], radianceOut, smoothstep(0.25f, 0.45f, NdotV2));
    }
    else
    {
        radianceOut += ApplyIBL(material, viewVec, normalWV, NdotV, VAR._vertexW.xyz, dvd_ProbeIndex(materialData), positionDx, positionDy, gradients);
    }
#endif //!PRE_PASS
#else // MAIN_DISPLAY_PASS
    radianceOut += ApplyIBL(material, viewVec, normalWV, NdotV, VAR._vertexW.xyz, dvd_ProbeIndex(materialData), positionDx, positionDy, gradients);
#endif //MAIN_DISPLAY_PASS

    radianceOut = getLightContribution(material, normalWV, viewVec, dvd_ReceivesShadows(materialData), positionDx, positionDy, radianceOut);
    radianceOut = min(radianceOut, vec3(MAX_LIT_RADIANCE));
    radianceOut = ApplyFog(radianceOut);

    return vec4(radianceOut, albedo.a);
#endif //MATERIAL_DEBUG_VIEWS
}

#endif //_BRDF_FRAG_
