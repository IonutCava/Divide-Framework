// Copyright (c) 2026 DIVIDE-Studio

#ifndef _PRE_PASS_FRAG_
#define _PRE_PASS_FRAG_

#if !defined(PRE_PASS)
#   define PRE_PASS
#endif //!PRE_PASS

#include "nodeBufferedInput.cmn"
#include "velocityCalc.frag"
#include "utility.frag"

#define NO_OCCLUSION_TEX
#define NO_METALNESS_TEX
#include "materialData.frag"
#include "rain.frag"
#if defined( MAIN_DISPLAY_PASS ) && defined( DECAL_RECEIVER ) && !defined( SCENE_NORMALS_FORWARD_ONLY )
#include "decals.frag"
#endif

#if defined(MAIN_DISPLAY_PASS)
layout(location = TARGET_VELOCITY) out vec2 _velocityOut;
layout(location = TARGET_NORMALS)  out vec4 _normalsOut;
#endif //MAIN_DISPLAY_PASS

void writeGBuffer(in vec3 normalWV, in float roughness) {
#if defined(MAIN_DISPLAY_PASS)
    _velocityOut = velocityCalc();
    _normalsOut.rg = packNormal(normalWV);
    _normalsOut.b = roughness;
    // Perspective clip W is the view distance. Keep it paired with the undilated normal.
    _normalsOut.a = dvd_CastsLocalShadows(dvd_Transforms[TRANSFORM_IDX]) ? min(1.f / gl_FragCoord.w, 65504.f) : 0.f;
#endif //MAIN_DISPLAY_PASS
}

#if defined( MAIN_DISPLAY_PASS )
// Blends the decals' normals over the surface and returns their roughness
DecalChannel1 applyDecals( NodeMaterialData data, inout vec3 normalWV )
{
#if defined( HAS_DECALS )
    const DecalResult decals = evaluateDecals( data,
                                               VAR._vertexW.xyz,
                                               normalWV,
                                               dFdx( VAR._vertexW.xyz ),
                                               dFdy( VAR._vertexW.xyz ) );
    normalWV = decals._normalWV;
    return decals._roughness;
#else
    return DecalChannel1Identity();
#endif
}

void writeGBuffer( NodeMaterialData data, vec3 normalWV, float roughness )
{
    const DecalChannel1 decalRoughness = applyDecals( data, normalWV );
    writeGBuffer( normalWV, Saturate( DecalApply1( decalRoughness, roughness ) ) );
}
#endif

void writeGBuffer(in NodeMaterialData data, in float normalDerivativesSq) {
#if defined(MAIN_DISPLAY_PASS)
    float normalVariation = 0.f;
    vec3 normalWV = getNormalWV(data, vec3(VAR._texCoord, 0), normalVariation);
    const float unfiltered = getUnfilteredRoughness( data, VAR._texCoord, normalVariation );
    const DecalChannel1 decalRoughness = applyDecals( data, normalWV );
    float roughness = Saturate( DecalApply1( decalRoughness, applySpecularAA( unfiltered, normalDerivativesSq ) ) );
    if ( RAIN_ENABLED() )
    {
        // Decals get wet too. Add only what the water changes, so sheltered surfaces look the same in the rain
        const float dry = Saturate( DecalApply1( decalRoughness, unfiltered ) );
        float wet = dry;
        applyRainGBuffer( data, normalWV, wet, rainPixelXZ() );
        roughness += applySpecularAA( wet, normalDerivativesSq ) - applySpecularAA( dry, normalDerivativesSq );
        roughness = clamp( roughness, wet, 1.f );
    }

    writeGBuffer( normalWV, roughness );
#endif //MAIN_DISPLAY_PASS
}

void writeGBuffer(in NodeMaterialData data) {
    writeGBuffer(data, vertexNormalDerivativesSq());
}

#endif //_PRE_PASS_FRAG_
