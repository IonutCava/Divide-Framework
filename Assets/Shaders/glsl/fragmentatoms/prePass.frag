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

void writeGBuffer(in NodeMaterialData data, in float normalDerivativesSq, in mat2 pixelXZ) {
#if defined(MAIN_DISPLAY_PASS)
    float normalVariation = 0.f;
    vec3 normalWV = getNormalWV(data, vec3(VAR._texCoord, 0), normalVariation);
    float roughness = getUnfilteredRoughness(data, VAR._texCoord, normalVariation);
    applyRainGBuffer(data, normalWV, roughness, pixelXZ);
    roughness = applySpecularAA(roughness, normalDerivativesSq);

    writeGBuffer(normalWV, roughness);
#endif //MAIN_DISPLAY_PASS
}

void writeGBuffer(in NodeMaterialData data) {
    writeGBuffer(data, vertexNormalDerivativesSq(), rainPixelXZ());
}

#endif //_PRE_PASS_FRAG_
