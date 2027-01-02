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
#define HAZE_DIRECT_LIGHT_SHARE 0.6f // The rest comes from the sky

struct Haze
{
    vec3 sunGlow;
    float amount; // 0 = none
    float cloudVisibility; // What the clouds leave of the sunlight on it
};

float getHazeAmount( in vec3 cameraToPoint )
{
    const float b = dvd_fogDetails._colourAndDensity.a;
    const float c = dvd_fogDetails._colourSunScatter.a;
    const float pointDistance = length( cameraToPoint );
    const float rayDir = cameraToPoint.y / max( pointDistance, M_EPSILON );
    const float cameraExponent = -dvd_CameraPosition.y * b;
    const float pointExponent = -( dvd_CameraPosition.y + cameraToPoint.y ) * b;
    const float opticalHeight = b * cameraToPoint.y;
    // Fog must stay finite: SSR feeds the lit colour back, so one NaN/Inf here persists as black pixels.
    // Factor out the larger exponent so each term stays finite; capping the scale only matters once fog saturates.
    // Small optical heights use the series of (1 - exp(-x)) / x instead of dividing by a near-zero rayDir.
    const float peakExponent = max( cameraExponent, pointExponent );
    return abs( opticalHeight ) > 1e-3f
         ? c * exp( min( peakExponent, 80.f ) ) * ( exp( cameraExponent - peakExponent ) - exp( pointExponent - peakExponent ) ) / rayDir
         : c * exp( min( cameraExponent, 80.f ) ) * pointDistance * b * ( 1.f - 0.5f * opticalHeight );
}

// Sunlight scattered to the camera by the haze behind the volumetric march, which has added the nearer part
vec3 getHazeSunGlow( in vec3 cameraToPoint, in float hazeAmount, in float cloudVisibility )
{
    const vec3 sunlight = dvd_fogDetails._colourSunScatter.rgb;
    const float pointDistance = length( cameraToPoint );
    if ( sunlight == vec3( 0.f ) || pointDistance <= dvd_HazeGlowStart )
    {
        return vec3( 0.f );
    }

    const float nearHaze = getHazeAmount( cameraToPoint * ( dvd_HazeGlowStart / pointDistance ) );
    const float scattered = max( exp( -nearHaze ) - exp( -hazeAmount ), 0.f );
    return sunlight * ( getHazeSunPhase( cameraToPoint / pointDistance ) * scattered * cloudVisibility );
}

// The haze between the camera and this pixel
Haze getHaze()
{
    Haze haze;
    haze.sunGlow = vec3( 0.f );
    haze.amount = 0.f;
    haze.cloudVisibility = 1.f;
    if ( dvd_fogDetails._colourAndDensity.a > M_EPSILON )
    {
        const vec3 cameraToPoint = VAR._vertexW.xyz - dvd_CameraPosition;
        haze.amount = getHazeAmount( cameraToPoint );
        haze.cloudVisibility = getHazeCloudVisibility( cameraToPoint, haze.amount );
        haze.sunGlow = getHazeSunGlow( cameraToPoint, haze.amount, haze.cloudVisibility );
    }
    return haze;
}

vec3 ApplyHaze( in vec3 rgb, in Haze haze )
{
    const vec3 fogColour = dvd_fogDetails._colourAndDensity.rgb * mix( 1.f, haze.cloudVisibility, HAZE_DIRECT_LIGHT_SHARE );
    return mix( rgb, fogColour, Saturate( haze.amount ) ) + haze.sunGlow;
}

#define ApplyFog(R) ApplyHaze(R, getHaze())
#endif //NO_FOG

// The lit colour is stored in half floats, whose largest finite value is 65504. The highlight of a bright light on
// a mirror-like surface exceeds that, and an infinity written here turns into NaN in the bloom chain and in the
// history SSR reads back. The ceiling leaves room for blending and filtering to add several such pixels together.
#define MAX_LIT_RADIANCE 16384.f

vec4 getPixelColour(in vec4 albedo, in NodeMaterialData materialData, in vec3 normalWV,
                    in PBRMaterial material, in vec3 viewVec, in IBLGradients gradients,
                    in vec4 positionDx, in vec4 positionDy) {
    const float NdotV = max(dot(normalWV, viewVec), 0.f);

    vec3 radianceOut = vec3(0.f);
#if defined(MAIN_DISPLAY_PASS)
#if defined(MATERIAL_DEBUG_VIEWS)
    if (getDebugColour(material, materialData, VAR._texCoord, normalWV, positionDx, positionDy, gradients, radianceOut))
    {
#if !defined( TRANSPARENCY_PASS ) && !defined( OIT_PASS )
        // A distinct alpha rejects sky, overlays and mixed coverage in smoke captures.
        if ( DEBUG_ENCODES_DATA( dvd_MaterialDebugFlag ) )
        {
            return vec4( radianceOut, 173.f / 255.f );
        }
#endif
        return vec4(radianceOut, DebugColourAlpha(albedo.a));
    }
#endif //MATERIAL_DEBUG_VIEWS
#endif //MAIN_DISPLAY_PASS

#if !defined(MAIN_DISPLAY_PASS) || !defined(PRE_PASS)
    radianceOut += ApplyIBL(material, viewVec, normalWV, NdotV, VAR._vertexW.xyz, dvd_ProbeIndex(materialData), positionDx, positionDy, gradients);
#endif //!MAIN_DISPLAY_PASS || !PRE_PASS

    radianceOut = getLightContribution(material, normalWV, viewVec, dvd_ReceivesShadows(materialData), positionDx, positionDy, radianceOut);
    radianceOut = min(radianceOut, vec3(MAX_LIT_RADIANCE));
    radianceOut = ApplyFog(radianceOut);

    return vec4(radianceOut, albedo.a);
}

#endif //_BRDF_FRAG_
