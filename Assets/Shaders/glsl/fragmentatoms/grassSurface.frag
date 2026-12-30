// Copyright (c) 2026 DIVIDE-Studio

#ifndef _GRASS_SURFACE_FRAG_
#define _GRASS_SURFACE_FRAG_

// The grass cards' surface maps. The including stage defines USE_CUSTOM_TEXTURE_OMR before it includes materialData.frag
// and declares the flat _layer, _variation and _groundBlend inputs before it includes this. Each stage calls
// prepareGrassRootBlend() before it reads the surface, so the colour pass and the G-buffer agree on the foot of a card.

// How far the blade normal map tilts the card normal across the card
#define GRASS_BLADE_NORMAL_STRENGTH 0.6f

// x: share of the card's height that fades into the ground. z: contact occlusion at the root. _groundBlend.z carries the fade's strength.
uniform vec4 dvd_grassRootBlend;

// How far this fragment has faded into the ground: the strength at the card's root, none from the blend height up
float _grassRootFade = 0.f;
// The ground under the clump: rgb = albedo, a = roughness
vec4 _grassGround = vec4(0.f);

void prepareGrassRootBlend(in vec2 uv)
{
#if defined(USE_UNIT1_TEXTURE)
    _grassRootFade = _groundBlend.z * (1.f - smoothstep(0.f, dvd_grassRootBlend.x, uv.t));
    if (_grassRootFade > 0.f)
    {
        _grassGround = textureLod(texDiffuse1, vec3(_groundBlend.xy, 0), 0.f);
    }
#endif //USE_UNIT1_TEXTURE
}

float grassRootFade()
{
    return _grassRootFade;
}

// The blade grows out of the ground's colour
vec3 grassRootAlbedo(in vec3 albedo)
{
    return mix(albedo, _grassGround.rgb, _grassRootFade);
}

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
    // The foot takes the ground's roughness, and the blades around it shade it
    OMR.b = mix(OMR.b, _grassGround.a, _grassRootFade);
    OMR.r *= 1.f - dvd_grassRootBlend.z * _grassRootFade;
}

// Both faces of a card share its normal, so a card seen from behind is lit like its front.
// The card normals face up, so the blade normal map only tilts them across the card, along its tangent.
vec3 grassNormalWV()
{
    vec3 normalWV = normalize(VAR._normalWV);
#if defined(USE_NORMALMAP_TEXTURE)
    // A mirrored card reads its texture right to left
    // The tilt fades out with the blade towards the ground
    const float bladeTilt = (2.f * _grassNormalTexel.r - 1.f) * _variation.z * (1.f - _grassRootFade);
    normalWV = normalize(normalWV + (GRASS_BLADE_NORMAL_STRENGTH * bladeTilt) * normalize(VAR._tbnWV[0]));
#endif //USE_NORMALMAP_TEXTURE
    return normalWV;
}

#endif //_GRASS_SURFACE_FRAG_
