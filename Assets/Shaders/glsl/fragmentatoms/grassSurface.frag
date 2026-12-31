// Copyright (c) 2026 DIVIDE-Studio

#ifndef _GRASS_SURFACE_FRAG_
#define _GRASS_SURFACE_FRAG_

// The grass cards' surface maps. The including stage defines USE_CUSTOM_TEXTURE_OMR before it includes materialData.frag
// and declares the flat _layer and _variation inputs before it includes this.

// How far the blade normal map tilts the card normal across the card
#define GRASS_BLADE_NORMAL_STRENGTH 0.6f

vec3 _grassORM = vec3( 1.f ); // R = occlusion, G = roughness and B = metalness
vec2 _grassNormalTexel = vec2( 0.5f );

// Call before any discard: implicit derivatives are undefined after one
void readGrassSurfaceMaps( in vec2 uv )
{
#if defined(USE_METALNESS_TEXTURE)
    _grassORM = texture( texMetalness, vec3( uv, _layer ) ).rgb;
#endif //USE_METALNESS_TEXTURE
#if defined(USE_NORMALMAP_TEXTURE)
    _grassNormalTexel = texture( texNormalMap, vec3( uv, _layer ) ).rg;
#endif //USE_NORMALMAP_TEXTURE
}

// The cards' packed map uses the glTF layout: R = occlusion, G = roughness and B = metalness, the last two scaling the material factors
void getTextureOMR(in bool usePacked, in vec3 uv, in uvec3 texOps, inout vec3 OMR)
{
#if defined(USE_METALNESS_TEXTURE)
    OMR.r = _grassORM.r;
    OMR.gb *= _grassORM.bg;
#endif //USE_METALNESS_TEXTURE
}

// Both faces of a card share its normal, so a card seen from behind is lit like its front.
// The card normals face up, so the blade normal map only tilts them across the card, along its tangent.
vec3 grassNormalWV()
{
    vec3 normalWV = normalize(VAR._normalWV);
#if defined(USE_NORMALMAP_TEXTURE)
    // A mirrored card reads its texture right to left
    const float bladeTilt = (2.f * _grassNormalTexel.r - 1.f) * _variation.z;
    normalWV = normalize(normalWV + (GRASS_BLADE_NORMAL_STRENGTH * bladeTilt) * normalize(VAR._tbnWV[0]));
#endif //USE_NORMALMAP_TEXTURE
    return normalWV;
}

#endif //_GRASS_SURFACE_FRAG_
