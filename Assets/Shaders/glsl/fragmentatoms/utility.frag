// Copyright (c) 2026 DIVIDE-Studio

#ifndef _UTILITY_FRAG_
#define _UTILITY_FRAG_

#include "nodeDataInput.cmn"
#include "normalPacking.cmn"

#define overlay(X, Y) (((X) < 0.5f) ? (2.f * (X) * (Y)) : (1.f - 2.f * (1.f - (X)) * (1.f - (Y))))

vec3 overlayVec(in vec3 base, in vec3 blend)
{
    return vec3(overlay(base.r, blend.r),
                overlay(base.g, blend.g),
                overlay(base.b, blend.b));
}

vec3 WorldSpacePos(in vec2 texCoords, in float depthIn, in mat4 invProjMatrix, in mat4 invView) {
    return (invView * vec4( ViewSpacePos( texCoords, depthIn, invProjMatrix ), 1.f)).xyz;
}

#define Luminance(RGB) max(dot((RGB), vec3(0.299f, 0.587f, 0.114f)), 0.0001f)
#define LevelOfGrey(C) vec4(C.rgb * vec3(0.299f, 0.587f, 0.114f), C.a)

#define detail__gamma 2.2f
#define detail__gamma__inv  1.0f / detail__gamma

vec3 ToLinear(in vec3 sRGBCol) { return pow(sRGBCol, vec3(detail__gamma)); }
vec4 ToLinear(in vec4 sRGBCol) { return vec4(ToLinear(sRGBCol.rgb), sRGBCol.a); }
vec3 ToSRGB(in vec3 linearCol) { return pow(linearCol, vec3(detail__gamma__inv)); }
vec4 ToSRGB(in vec4 linearCol) { return vec4(ToSRGB(linearCol.rgb), linearCol.a); }
#define dvd_screenPositionNormalised (gl_FragCoord.xy / dvd_ViewPort.zw)
#define SampleScreenTexture(S) textureGrad((S), dvd_screenPositionNormalised, \
                                           vec2(1.f / dvd_ViewPort.z, 0.f), vec2(0.f, 1.f / dvd_ViewPort.w))

// Accurate variants from Frostbite notes:
// https://seblagarde.files.wordpress.com/2015/07/course_notes_moving_frostbite_to_pbr_v32.pdf
vec3 ToLinearAccurate(in vec3 sRGBCol) {
    const vec3 linearRGBLo = sRGBCol / 12.92f; 
    const vec3 linearRGBHi = pow((sRGBCol + 0.055f) / 1.055f, vec3(2.4f));
    
    return vec3((sRGBCol.r <= 0.04045f) ? linearRGBLo.r : linearRGBHi.r,
                (sRGBCol.g <= 0.04045f) ? linearRGBLo.g : linearRGBHi.g,
                (sRGBCol.b <= 0.04045f) ? linearRGBLo.b : linearRGBHi.b);
}

vec4 ToLinearAccurate(in vec4 sRGBCol) { return vec4(ToLinearAccurate(sRGBCol.rgb), sRGBCol.a); }

vec3 ToSRGBAccurate(in vec3 linearCol) {
    const vec3 sRGBLo = linearCol * 12.92f;
    const vec3 sRGBHi = (pow(abs(linearCol), vec3(1.f / 2.4f)) * 1.055f) - 0.055f;

    return vec3((linearCol.r <= 0.0031308f) ? sRGBLo.r : sRGBHi.r,
                (linearCol.g <= 0.0031308f) ? sRGBLo.g : sRGBHi.g,
                (linearCol.b <= 0.0031308f) ? sRGBLo.b : sRGBHi.b);
}

vec4 ToSRGBAccurate(in vec4 linearCol) { return vec4(ToSRGBAccurate(linearCol.rgb), linearCol.a); }

float computeDepth(in vec4 posWV, in mat4 projMatrix, in vec2 zPlanes) {
    const vec4 clip_space_pos = projMatrix * posWV;
    return zPlanes.x + (zPlanes.y - zPlanes.x) * (clip_space_pos.z / clip_space_pos.w);
}

#define IsInScreenRect(COORDS) all(bvec4(COORDS.x >= 0.f, COORDS.x <= 1.f, COORDS.y >= 0.f, COORDS.y <= 1.f))
#define IsInFrustum(COORDS)  (COORDS.z >= 0.f && COORDS.z <= 1.f && IsInScreenRect(COORDS.xy))

// Exponent-bit test instead of isnan/isinf: Vulkan drivers may assume NaN/Inf never occur and fold those away.
bool IsFinite(in float x) { return (floatBitsToUint(x) & 0x7F800000u) != 0x7F800000u; }
bool IsFinite(in vec3 v)  { return IsFinite(v.x) && IsFinite(v.y) && IsFinite(v.z); }

#define packVec2(X, Y) uintBitsToFloat(packHalf2x16(vec2((X), (Y))))
vec2 unpackVec2(in uint pckd)  { return unpackHalf2x16(pckd); }
vec2 unpackVec2(in float pckd) { return unpackHalf2x16(floatBitsToUint(pckd)); }

#endif //_UTILITY_FRAG_
