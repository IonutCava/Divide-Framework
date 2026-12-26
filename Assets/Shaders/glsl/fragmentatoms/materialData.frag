// Copyright (c) 2026 DIVIDE-Studio

#ifndef _MATERIAL_DATA_FRAG_
#define _MATERIAL_DATA_FRAG_

#include "decalMath.cmn"

#if defined(MAIN_DISPLAY_PASS) && !defined(PRE_PASS) && !defined(OIT_PASS) && !defined(TRANSPARENCY_PASS) && !defined(ALPHA_TEST_PASS)
#define USE_SCENE_NORMALS
// With RELIEF_FORWARD_ONLY the pre-pass skips the relief march, so its normals and roughness lack the relief.
#if defined( RELIEF_FORWARD_ONLY )
#define SHADE_RELIEF_NORMALS
#else
#define SURFACE_NORMALS_FROM_PRE_PASS
#endif
#endif

#if defined(SHADING_MODE_PBR_MR) || defined(SHADING_MODE_PBR_SG)
#define SHADING_MODE_PBR
#endif //SHADING_MODE_PBR_MR || SHADING_MODE_PBR_SG
#if defined(NO_POST_FX)
#if !defined(NO_FOG)
#define NO_FOG
#endif //!NO_FOG
#endif //NO_POST_FX

struct PBRMaterial
{
    vec4  _specular;
    vec3  _diffuseColour;
    vec3 _F0;
    float _F90;
    vec3  _emissive;
    float _occlusion;
    float _metallic;
    float _roughness;
#if defined(SHADING_MODE_PBR)
    float _a;
#endif //SHADING_MODE_PBR
};

#if !defined(MAIN_DISPLAY_PASS)

#if !defined(NO_SSAO)
#define NO_SSAO
#endif //!NO_SSAO

#if !defined(NO_FOG)
#define NO_FOG
#endif //!NO_FOG
#else//!MAIN_DISPLAY_PASS
#if !defined(PRE_PASS)
DESCRIPTOR_SET_RESOURCE(PER_PASS, SCENE_NORMALS) uniform sampler2D texSceneNormals;
#if defined(SCENE_NORMALS_MSAA)
DESCRIPTOR_SET_RESOURCE(PER_PASS, SCENE_NORMALS_MS) uniform sampler2DMS texSceneNormalsMS;
#endif //SCENE_NORMALS_MSAA
#endif //PRE_PASS
#endif //!MAIN_DISPLAY_PASS

#include "utility.frag"
#include "texturing.frag"

#if defined(USE_SECOND_UV) || defined(USE_TEXTURE_TRANSFORM)
// The UV a texture slot samples: the material's UV set for the slot, then its transform (MaterialExtensions.h)
vec3 slotUV(in vec3 uv, in uint slot) {
    vec3 ret = uv;
#if defined(USE_SECOND_UV)
    if (((dvd_UVSetMask(dvd_Materials[MATERIAL_IDX]) >> slot) & 1u) != 0u) {
        ret.xy = VAR._texCoord1;
    }
#endif //USE_SECOND_UV
#if defined(USE_TEXTURE_TRANSFORM)
    const uint blockOffset = dvd_ExtensionOffset(dvd_Materials[MATERIAL_IDX]);
    const uint transformMask = floatBitsToUint(dvd_MaterialExtensions[blockOffset].y);
    if (((transformMask >> slot) & 1u) != 0u) {
        const uint idx = blockOffset + 1u + 2u * uint(bitCount(transformMask & ((1u << slot) - 1u)));
        const vec3 row0 = dvd_MaterialExtensions[idx].xyz;
        const vec3 row1 = dvd_MaterialExtensions[idx + 1u].xyz;
        ret.xy = vec2(dot(row0.xy, ret.xy) + row0.z, dot(row1.xy, ret.xy) + row1.z);
    }
#endif //USE_TEXTURE_TRANSFORM
    return ret;
}
#define SLOT_UV(UV, SLOT) slotUV(UV, SLOT)
#else //USE_SECOND_UV || USE_TEXTURE_TRANSFORM
#define SLOT_UV(UV, SLOT) (UV)
#endif //USE_SECOND_UV || USE_TEXTURE_TRANSFORM

#if defined( MESH_POM )
#include "meshParallax.frag"
void prepareMeshParallax()
{
    const vec2 heightUV = SLOT_UV( vec3( VAR._texCoord, 0.f ), TEXTURE_SLOT_HEIGHTMAP ).xy;
    g_meshHitPixels = meshHitPixels( heightUV, VAR._vertexWV.xyz, VAR._normalWV, dvd_ParallaxFactor( MATERIAL_IDX ) );
}
#define SAMPLE_MATERIAL_SLOT sampleMeshSlot
#else
#define SAMPLE_MATERIAL_SLOT texture
#endif

#if defined(USE_TRANSMISSION)
// KHR_materials_transmission factor. Its section follows the header, the transforms, and any dielectric specular entry (MaterialExtensions::BuildBlock).
// Until the block is built the material points at the empty header at offset 0, whose feature bits are clear
float getTransmission(in NodeMaterialData matData) {
    const uint blockOffset = dvd_ExtensionOffset(matData);
    const uvec2 header = floatBitsToUint(dvd_MaterialExtensions[blockOffset].xy);
    if ((header.x & MATERIAL_EXTENSION_TRANSMISSION) == 0u) {
        return 0.f;
    }
    uint offset = blockOffset + 1u + 2u * uint(bitCount(header.y));
    if ((header.x & MATERIAL_EXTENSION_DIELECTRIC_SPECULAR) != 0u) {
        offset += 1u;
    }
    return dvd_MaterialExtensions[offset].x;
}
#endif //USE_TRANSMISSION
#include "pbrTerms.cmn"

#if defined(COMPUTE_TBN)
#include "bumpMapping.frag"
#endif //COMPUTE_TBN

#if defined(ENABLE_ANCHORED_POSITION)
#include "groundedSurface.frag"
#else //ENABLE_ANCHORED_POSITION
#define groundedAlbedo(ALBEDO) ALBEDO
#define groundedRoughness(ROUGHNESS) ROUGHNESS
#define groundedNormalWV(NORMAL) NORMAL
#define groundedSheen() 1.f
#endif //ENABLE_ANCHORED_POSITION

#if !defined(NO_SSAO)
DESCRIPTOR_SET_RESOURCE(PER_PASS, SSAO_SAMPLE) uniform sampler2D texSSAO;
#endif //NO_SSAO

#if !defined(PRE_PASS)
#if defined(SCENE_NORMALS_MSAA)
#if defined(TERRAIN_SURFACE_NORMAL)
vec3 GetTerrainSurfaceNormalWV();
#define SCENE_SURFACE_NORMAL_WV() GetTerrainSurfaceNormalWV()
#else //TERRAIN_SURFACE_NORMAL
#define SCENE_SURFACE_NORMAL_WV() normalize(VAR._normalWV)
#endif //TERRAIN_SURFACE_NORMAL

vec4 _private_sceneNormals = vec4(0.f);
bool _private_sceneNormalsRead = false;

// Reads the normal and roughness this surface wrote. The resolved texture blends every surface in the pixel, and that
// blend can catch a highlight none of them has. Coverage ignores depth, so a covered sample may belong to a nearer
// surface: where the samples differ, keep the one written at this fragment's view distance, then the one closest to the
// geometric normal.
vec4 sampleTexSceneNormals()
{
    if (_private_sceneNormalsRead)
    {
        return _private_sceneNormals;
    }
    _private_sceneNormalsRead = true;

    const ivec2 pixel = ivec2(gl_FragCoord.xy);
    const uint coverage = uint(gl_SampleMaskIn[0]);
    const int firstSample = max(findLSB(coverage), 0);
    _private_sceneNormals = texelFetch(texSceneNormalsMS, pixel, firstSample);

    const int sampleCount = textureSamples(texSceneNormalsMS);
    bool mixed = false;
    for (int i = firstSample + 1; i < sampleCount && !mixed; ++i)
    {
        mixed = (coverage & (1u << i)) != 0u && any(notEqual(texelFetch(texSceneNormalsMS, pixel, i), _private_sceneNormals));
    }
    if (!mixed)
    {
        return _private_sceneNormals;
    }

    const vec3 surfaceNormal = SCENE_SURFACE_NORMAL_WV();
    const float viewDistance = min(1.f / gl_FragCoord.w, 65504.f);
    float bestScore = -10.f;
    for (int i = firstSample; i < sampleCount; ++i)
    {
        const vec4 data = texelFetch(texSceneNormalsMS, pixel, i);
        if ((coverage & (1u << i)) == 0u || dot(data.rgb, data.rgb) <= 0.f)
        {
            continue;
        }
        // The prepass flips the normals of double-sided surfaces, so compare the axis and ignore the sign
        float score = abs(dot(unpackNormal(data.rg), surfaceNormal));
        // The prepass stores a distance of 0 for nodes without local shadows: that sample could be this surface's own.
        // The tolerance covers the target's half-float precision.
        if (data.a > 0.f)
        {
            score += abs(data.a - viewDistance) <= viewDistance * 0.002f ? 2.f : -2.f;
        }
        if (score > bestScore)
        {
            _private_sceneNormals = data;
            bestScore = score;
        }
    }
    return _private_sceneNormals;
}
#else //SCENE_NORMALS_MSAA
#define sampleTexSceneNormals() SampleScreenTexture(texSceneNormals)
#endif //SCENE_NORMALS_MSAA
#endif //!PRE_PASS

#if defined(USE_CUSTOM_TEXTURE_OMR)
void getTextureOMR(in bool usePacked, in vec3 uv, in uvec3 texOps, inout vec3 OMR);
#else //USE_CUSTOM_TEXTURE_OMR
#if defined(NO_OMR_TEX)
#define getTextureOMR(usePacked, uv, texOps, OMR)
#else //NO_OMR_TEX
// A packed texture uses the glTF metallic-roughness layout: G = roughness and B = metallic, each scaling the material factor.
// Occlusion always comes from the red channel of the occlusion slot, which may hold the same image.
void getTextureOMR(in bool usePacked, in vec3 uv, in uvec3 texOps, inout vec3 OMR) {
#if !defined(NO_OCCLUSION_TEX) && defined(USE_OCCLUSION_TEXTURE)
    if (texOps.x != TEX_NONE) {
        OMR.r = SAMPLE_MATERIAL_SLOT(texOcclusion, SLOT_UV(uv, TEXTURE_SLOT_OCCLUSION)).r;
    }
#endif //!NO_OCCLUSION_TEX && USE_OCCLUSION_TEXTURE
#if defined(USE_METALNESS_TEXTURE)
    if (usePacked) {
        OMR.gb *= SAMPLE_MATERIAL_SLOT(texMetalness, SLOT_UV(uv, TEXTURE_SLOT_METALNESS)).bg;
    }
    else 
#endif //USE_METALNESS_TEXTURE
    {
#if !defined(NO_METALNESS_TEX) && defined(USE_METALNESS_TEXTURE)
        if (texOps.y != TEX_NONE) {
            OMR.g = SAMPLE_MATERIAL_SLOT(texMetalness, SLOT_UV(uv, TEXTURE_SLOT_METALNESS)).r;
        }
#endif //NO_METALNESS_TEX && USE_METALNESS_TEXTURE
#if !defined(NO_ROUGHNESS_TEX) && defined(USE_ROUGHNESS_TEXTURE)
        if (texOps.z != TEX_NONE) {
            OMR.b = SAMPLE_MATERIAL_SLOT(texRoughness, SLOT_UV(uv, TEXTURE_SLOT_ROUGHNESS)).r;
        }
#endif //!NO_ROUGHNESS_TEX && USE_ROUGHNESS_TEXTURE
    }
}
#endif //NO_OMR_TEX
#endif //USE_CUSTOM_TEXTURE_OMR

vec4 ApplyTexOperation(in vec4 a, in vec4 b, in uint texOperation) {
    //hot pink to easily spot it in a crowd
    vec4 retColour = a;

    // Read from the second texture (if any)
    switch (texOperation) {
        
        default             : retColour = vec4(0.7743f, 0.3188f, 0.5465f, 1.f);               break;
        case TEX_NONE       : /*NOP*/                                                         break;
        case TEX_MULTIPLY   : retColour *= b;                                                 break;
        case TEX_ADD        : retColour.rgb += b.rgb; retColour.a *= b.a;                     break;
        case TEX_SUBTRACT   : retColour -= b;                                                 break;
        case TEX_DIVIDE     : retColour /= b;                                                 break;
        case TEX_SMOOTH_ADD : retColour = (retColour + b) - (retColour * b);                  break;
        case TEX_SIGNED_ADD : retColour += b - 0.5f;                                          break;
        case TEX_DECAL      : retColour  = vec4(mix(retColour.rgb, b.rgb, b.a), retColour.a); break;
        case TEX_REPLACE    : retColour  = b;                                                 break;
    }

    return retColour;
}

// Specular-glossiness input: rgb is F0, alpha scales the glossiness factor (KHR_materials_pbrSpecularGlossiness texture layout)
#if defined(USE_CUSTOM_SPECULAR)
vec4 getSpecular(in NodeMaterialData matData, in vec3 uv);
#else //USE_CUSTOM_SPECULAR
vec4 getSpecular(in NodeMaterialData matData, in vec3 uv) {
    vec4 specData = vec4(dvd_Specular(matData), 1.f);

#if defined(USE_SPECULAR_TEXTURE)
    const uint texOp = dvd_TexOpSpecular(matData);
    if (texOp != TEX_NONE) {
        specData = ApplyTexOperation(specData, SAMPLE_MATERIAL_SLOT(texSpecular, SLOT_UV(uv, TEXTURE_SLOT_SPECULAR)), texOp);
    }
#endif //USE_SPECULAR_TEXTURE

    return specData;
}
#endif //USE_CUSTOM_SPECULAR

#if defined(USE_CUSTOM_EMISSIVE)
vec3 getEmissiveColour(in NodeMaterialData matData, in vec3 uv);
#else //USE_CUSTOM_EMISSIVE
vec3 getEmissiveColour(in NodeMaterialData matData, in vec3 uv) {
#if defined(USE_EMISSIVE_TEXTURE)
    const uint texOp = dvd_TexOpEmissive(matData);
    if (texOp != TEX_NONE)
    {
        // The emissive colour is the factor of the texture, as in glTF. It may exceed one to make the texture bloom.
        return SAMPLE_MATERIAL_SLOT(texEmissive, SLOT_UV(uv, TEXTURE_SLOT_EMISSIVE)).rgb * dvd_EmissiveColour(matData);
    }
#endif //USE_EMISSIVE_TEXTURE

    return dvd_EmissiveColour(matData);
}
#endif //USE_CUSTOM_EMISSIVE

#if defined(SHADING_MODE_PBR_SG)
float SpecularGlossinessRoughness(in NodeMaterialData matData, in vec4 specular) {
    return 1.f - Saturate(dvd_SpecularGloss(matData).y * specular.a);
}
#endif //SHADING_MODE_PBR_SG

#if defined(USE_SPECULAR_AA)
// Uses the interpolated vertex normal: the derivatives of a normal map change from pixel to pixel and show up as noise.
// Call before any conditional discard: GLSL makes derivatives undefined after a nonuniform discard.
float vertexNormalDerivativesSq()
{
    const vec3 normalWV = normalize(VAR._normalWV);
    const vec3 dNdx = dFdx(normalWV);
    const vec3 dNdy = dFdy(normalWV);
    return dot(dNdx, dNdx) + dot(dNdy, dNdy);
}

float applySpecularAA(in float roughness, in float normalDerivativesSq)
{
    return FilterRoughness(roughness, normalDerivativesSq);
}
#else //USE_SPECULAR_AA
#define vertexNormalDerivativesSq() 0.f
#define applySpecularAA(roughness, normalDerivativesSq) roughness
#endif //USE_SPECULAR_AA

float getRoughness(in NodeMaterialData matData, in vec2 uv, in float normalVariation, in float normalDerivativesSq) {
    float roughness = 0.f;

#if defined(SHADING_MODE_PBR_SG)
    roughness = SpecularGlossinessRoughness(matData, getSpecular(matData, vec3(uv, 0)));
#else  //SHADING_MODE_PBR_SG
    vec3 OMR = dvd_OMR(matData);
    getTextureOMR(dvd_UsePackedOMR(matData), vec3(uv, 0), dvd_TexOperationsB(matData).xyz, OMR.rgb);
    roughness = groundedRoughness(OMR.b);
#endif //SHADING_MODE_PBR_SG
    roughness = mix(roughness, 1.f, normalVariation);

    return applySpecularAA(roughness, normalDerivativesSq);
}

#if defined( SHADE_RELIEF_NORMALS )
// Set by getNormalWV. The pre-pass applies the same variation when it owns the roughness.
float g_reliefNormalVariation = 0.f;
#endif

// The decal pairs (decalMath.cmn) apply after the material's own values are read and before the BRDF inputs derive from them
PBRMaterial initMaterialProperties(in NodeMaterialData matData, in vec3 albedo, in vec2 uv, in vec3 N, in float nDotV, in float normalDerivativesSq,
                                   in DecalChannel1 decalRoughness, in DecalChannel1 decalMetalness,
                                   in DecalChannel1 decalOcclusion, in DecalChannel3 decalEmissive) {
    PBRMaterial material;
    material._emissive = DecalApply3(decalEmissive, getEmissiveColour(matData, vec3(uv, 0)));
    material._specular = getSpecular(matData, vec3(uv, 0));

    vec3 OMR = dvd_OMR(matData);

    getTextureOMR(dvd_UsePackedOMR(matData), vec3(uv, 0), dvd_TexOperationsB(matData).xyz, OMR.rgb);
    // glTF occlusionTexture.strength: 1 + strength * (occlusion - 1)
    material._occlusion = mix(1.f, OMR.r, dvd_OcclusionStrength(matData));

#if defined( SURFACE_NORMALS_FROM_PRE_PASS )
    material._roughness = sampleTexSceneNormals().b;
#else
#if defined(SHADING_MODE_PBR_SG)
    float roughness = SpecularGlossinessRoughness( matData, material._specular );
#else //SHADING_MODE_PBR_SG
    float roughness = groundedRoughness( OMR.b );
#endif //SHADING_MODE_PBR_SG
#if defined( SHADE_RELIEF_NORMALS )
    roughness = mix( roughness, 1.f, g_reliefNormalVariation );
#endif
    material._roughness = applySpecularAA( roughness, normalDerivativesSq );
#endif

    material._occlusion = Saturate(DecalApply1(decalOcclusion, material._occlusion));
    material._roughness = Saturate(DecalApply1(decalRoughness, material._roughness));

    const vec3 albedoIn = albedo + dvd_Ambient(matData);

#if defined(SHADING_MODE_PBR_SG)
    material._metallic = Saturate(DecalApply1(decalMetalness, 0.f));
    const vec3 specularF0 = material._specular.rgb;
    material._F0 = mix(specularF0, albedoIn, material._metallic);
    material._F90 = 1.f;
    material._diffuseColour = mix(albedoIn * (1.f - max(specularF0.r, max(specularF0.g, specularF0.b))), vec3(0.f), material._metallic);
#else //SHADING_MODE_PBR_SG
    material._metallic = Saturate(DecalApply1(decalMetalness, OMR.g));

#if defined(USE_DIELECTRIC_SPECULAR)
    // The section follows the header and the transforms (MaterialExtensions::BuildBlock). Until the block is built the
    // material points at the empty header at offset 0, whose feature bits are clear
    const uint blockOffset = dvd_ExtensionOffset(matData);
    const uvec2 header = floatBitsToUint(dvd_MaterialExtensions[blockOffset].xy);
    float dielectricSpecularFactor = 1.f;
    vec3 dielectricSpecular = vec3(0.04f);
    if ((header.x & MATERIAL_EXTENSION_DIELECTRIC_SPECULAR) != 0u) {
        const vec4 specularSection = dvd_MaterialExtensions[blockOffset + 1u + 2u * uint(bitCount(header.y))];
        dielectricSpecularFactor = specularSection.w;
        // The colour may exceed 1 and the IOR is unbounded, so only their product is clamped
        dielectricSpecular = min(specularSection.xyz, vec3(1.f)) * dielectricSpecularFactor;
    }
#else //USE_DIELECTRIC_SPECULAR
    const float dielectricSpecularFactor = 1.f;
    const vec3 dielectricSpecular = vec3(0.04f);
#endif //USE_DIELECTRIC_SPECULAR
    const vec3 black = vec3(0.f);

    // glTF weighs a dielectric's diffuse by the strongest channel of its specular reflectance
    const float dielectricSpecularMax = max(dielectricSpecular.r, max(dielectricSpecular.g, dielectricSpecular.b));
    material._diffuseColour = mix(albedoIn * (1.f - dielectricSpecularMax), black, material._metallic);
    material._F0 = mix(dielectricSpecular, albedoIn, material._metallic);
    material._F90 = mix(dielectricSpecularFactor, 1.f, material._metallic);
    material._F0 *= groundedSheen();
    material._F90 *= groundedSheen();
#endif //SHADING_MODE_PBR_SG

    return material;
}

PBRMaterial initMaterialProperties(in NodeMaterialData matData, in vec3 albedo, in vec2 uv, in vec3 N, in float nDotV, in float normalDerivativesSq) {
    return initMaterialProperties(matData, albedo, uv, N, nDotV, normalDerivativesSq,
                                  DecalChannel1Identity(), DecalChannel1Identity(),
                                  DecalChannel1Identity(), DecalChannel3Identity());
}


#if defined(ENABLE_TBN)
#define getTBNWV() VAR._tbnWV
#else //ENABLE_TBN
#define getTBNWV() mat3(WORLD_X_AXIS, WORLD_Z_AXIS, WORLD_Y_AXIS)
#endif //ENABLE_TBN

vec4 getTextureColour(in NodeMaterialData data, in vec3 uv) {
    vec4 colour = dvd_BaseColour(data);

    const uvec2 texOps = dvd_TexOperationsA(data).xy;

#if defined(USE_UNIT0_TEXTURE)
    if (texOps.x != TEX_NONE) {
        colour = ApplyTexOperation(colour, SAMPLE_MATERIAL_SLOT(texDiffuse0, SLOT_UV(uv, TEXTURE_SLOT_UNIT0)), texOps.x);
    }
#endif //USE_UNIT0_TEXTURE
#if defined(USE_UNIT1_TEXTURE)
    if (texOps.y != TEX_NONE) {
        colour = ApplyTexOperation(colour, SAMPLE_MATERIAL_SLOT(texDiffuse1, SLOT_UV(uv, TEXTURE_SLOT_UNIT1)), texOps.y);
    }
#endif //USE_UNIT1_TEXTURE
#if defined(USE_VERTEX_COLOUR)
    colour *= VAR._vertexColour;
#endif //USE_VERTEX_COLOUR
#if defined(ENABLE_VERTEX_TINT)
    colour.rgb *= VAR._vertexTint;
#endif //ENABLE_VERTEX_TINT
    colour.rgb = groundedAlbedo(colour.rgb);

    return colour;
}

#if defined(HAS_TRANSPARENCY)

float getMaterialAlpha(in NodeMaterialData data, in vec3 uv)
{
#if defined(USE_OPACITY_TEXTURE)
    if (dvd_TexOpOpacity(data) != TEX_NONE)
    {
        return dvd_UseOpacityAlphaChannel(data) ? SAMPLE_MATERIAL_SLOT(texOpacityMap, SLOT_UV(uv, TEXTURE_SLOT_OPACITY)).a : SAMPLE_MATERIAL_SLOT(texOpacityMap, SLOT_UV(uv, TEXTURE_SLOT_OPACITY)).r;
    }
#endif //USE_OPACITY_TEXTURE
#if defined(USE_UNIT0_TEXTURE)
    if (dvd_UseAlbedoTextureAlphaChannel(data) && dvd_TexOpUnit0(data) != TEX_NONE)
    {
        return SAMPLE_MATERIAL_SLOT(texDiffuse0, SLOT_UV(uv, TEXTURE_SLOT_UNIT0)).a;
    }
    // A replacing texture discards the base colour, alpha included
    if (dvd_TexOpUnit0(data) == TEX_REPLACE)
    {
        return 1.f;
    }
#endif //USE_UNIT0_TEXTURE
    return dvd_BaseColour(data).a;
}

float getAlpha(in NodeMaterialData data, in vec3 uv)
{
#if defined(OPAQUE_ALPHA)
    // Transparency is off and only transmission blends the material: base, texture and vertex alpha stay ignored
    return 1.f;
#elif defined(USE_VERTEX_COLOUR)
    return getMaterialAlpha(data, uv) * VAR._vertexColour.a;
#else //USE_VERTEX_COLOUR
    return getMaterialAlpha(data, uv);
#endif //USE_VERTEX_COLOUR
}

vec4 getAlbedo(in NodeMaterialData data, in vec3 uv)
{
    vec4 albedo = getTextureColour(data, uv);
    albedo.a = getAlpha(data, uv);
    return albedo;
}
#else //HAS_TRANSPARENCY
#define getAlbedo getTextureColour
#endif //HAS_TRANSPARENCY

#if defined(MAIN_DISPLAY_PASS)
vec3 getNormalMap(in sampler2DArray tex, in vec3 uv) {
    return normalize(2.f * SAMPLE_MATERIAL_SLOT(tex, uv).rgb - 1.f);
}

vec3 getNormalMap(in sampler2DArray tex, in vec3 uv, out float normalVariation) {
    const vec3 normalMap = 2.f * SAMPLE_MATERIAL_SLOT(tex, uv).rgb - 1.f;
    const float normalMap_Mip = textureQueryLod(tex, uv.xy).x;
    const float normalMap_Length = length(normalMap);

    // Try to reduce specular aliasing by increasing roughness when minified normal maps have high variation.
    const float variation = 1.f - pow(normalMap_Length, 8.f);
    const float minification = Saturate(normalMap_Mip - 2.f);

    normalVariation = Saturate(variation * minification);

    return normalMap / normalMap_Length;
}
#else //MAIN_DISPLAY_PASS
vec3 getNormalMap(in sampler2DArray tex, in vec3 uv) {
    return normalize(2.f * SAMPLE_MATERIAL_SLOT(tex, uv).rgb - 1.f);
}
vec3 getNormalMap(in sampler2DArray tex, in vec3 uv, out float normalVariation) {
    normalVariation = 0.f;
    return normalize(2.f * SAMPLE_MATERIAL_SLOT(tex, uv).rgb - 1.f);
}
#endif //MAIN_DISPLAY_PASS

vec3 getNormalWV(in NodeMaterialData data, in vec3 uv, out float normalVariation) {
    normalVariation = 0.f;
#if defined( SURFACE_NORMALS_FROM_PRE_PASS )
    return normalize(unpackNormal(sampleTexSceneNormals().rg));
#else
    vec3 normalWV = VAR._normalWV;
#if defined(COMPUTE_TBN)
    if (dvd_BumpMethod(MATERIAL_IDX) != BUMP_NONE) {
        // glTF normalTexture.scale multiplies the tangent-space X and Y
        const float normalScale = dvd_NormalScale(data);
        const vec3 normalData = normalize(getNormalMap(texNormalMap, SLOT_UV(uv, TEXTURE_SLOT_NORMALMAP), normalVariation) * vec3(normalScale, normalScale, 1.f));
        normalWV = getTBNWV() * normalData;
    }
#endif //COMPUTE_TBN
#if defined(USE_SHARED_FACE_NORMAL)
    // The vertex stage supplies one normal for both faces of the surface
    return normalize(normalWV);
#elif defined(OIT_PASS) || defined(TRANSPARENCY_PASS) || defined(ALPHA_TEST_PASS)
    return normalize(normalWV) * (2.f * float(gl_FrontFacing) - 1.f);
#else
    return groundedNormalWV(normalize(normalWV) * (dvd_IsDoubleSided(data) ? (2.f * float(gl_FrontFacing) - 1.f) : 1.f));
#endif
#endif
}

vec3 getNormalWV(in NodeMaterialData data, in vec3 uv) {
    float variation = 0.f;
    const vec3 normalWV = getNormalWV( data, uv, variation );
#if defined( SHADE_RELIEF_NORMALS )
    g_reliefNormalVariation = variation;
#endif
    return normalWV;
}
#endif //_MATERIAL_DATA_FRAG_
