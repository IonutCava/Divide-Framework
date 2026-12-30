// Copyright (c) 2026 DIVIDE-Studio

#ifndef _GRASS_SURFACE_FRAG_
#define _GRASS_SURFACE_FRAG_

// The grass cards' surface maps. The including stage defines USE_CUSTOM_TEXTURE_OMR before it includes materialData.frag
// and declares the flat _layer, _variation and _groundBlend inputs before it includes this. Each stage calls
// prepareGrassRootBlend() before it uses the surface, so the colour pass and the G-buffer agree on the foot of a card.

// How far the blade normal map tilts the card normal across the card
#define GRASS_BLADE_NORMAL_STRENGTH 0.6f

#include "groundCover.cmn"
#include "groundVariation.cmn"

#if defined(GRASS_FLAT_LAYERS)
// Flat cards lie on the ground (decision 0054)
#define GRASS_LAYER_FLAT(LAYER) ((GRASS_FLAT_LAYERS & (1u << (LAYER))) != 0u)
#endif //GRASS_FLAT_LAYERS

// x: share of the card's height that fades into the ground. z: contact occlusion at the root. _groundBlend.z carries the fade's strength.
uniform vec4 dvd_grassRootBlend;

// How far this fragment has faded into the ground: the strength at the card's root, none from the blend height up
float _grassRootFade = 0.f;
// The ground under the clump: rgb = albedo, a = roughness
vec4 _grassGround = vec4(0.f);
vec2 _grassGroundVariationShare = vec2( 1.f ); // See groundVariationTint

void prepareGrassRootBlend(in vec2 uv)
{
#if defined(USE_UNIT1_TEXTURE)
    _grassRootFade = _groundBlend.z * (1.f - smoothstep(0.f, dvd_grassRootBlend.x, uv.t));
    if (_grassRootFade > 0.f)
    {
        _grassGround = textureLod(texDiffuse1, vec3(_groundBlend.xy, 0), 0.f);
#if defined(HAS_GROUND_COVER)
        const float cover = groundCover( VAR._vertexW.xyz );
        // Slice 1 is the same ground once the cover layer has taken over
        _grassGround = mix( _grassGround, textureLod( texDiffuse1, vec3( _groundBlend.xy, 1 ), 0.f ), cover );
        _grassGroundVariationShare = mix( vec2( 1.f ), GROUND_COVER_VARIATION, cover );
#endif //HAS_GROUND_COVER
    }
#endif //USE_UNIT1_TEXTURE
}

float grassRootFade()
{
    return _grassRootFade;
}

// The blade grows out of the ground's colour, and both vary with the patches of ground they stand on
vec3 grassRootAlbedo( in vec3 albedo, in vec2 patches )
{
    return mix( albedo * groundVariationTint( patches, vec2( 1.f ) ),
                _grassGround.rgb * groundVariationTint( patches, _grassGroundVariationShare ),
                _grassRootFade );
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

#if defined(GRASS_SHEEN_LAYERS)
// Per billboard layer. x: share of the grazing sunlight the sheen returns, zero for a layer without one. y: its roughness.
// z: how far it takes the blade's colour instead of the light's.
uniform vec4 dvd_grassLayerSheen[GRASS_SHEEN_LAYERS];

// Share of its light a blade gives up under a full-strength sheen, so the two together return no more than arrives
#define GRASS_SHEEN_BASE_LOSS 0.2f

// rgb: the sheen's colour times its strength. a: its roughness.
vec4 _grassSheen = vec4(0.f);
vec3 _grassSheenNormalWV = vec3(0.f, 1.f, 0.f);

// Card heights, as shares of the card, between which the sheen grows to its full strength
#define GRASS_SHEEN_RISE vec2(0.1f, 0.7f)
#if defined(GRASS_FLAT_LAYERS)
// A flat card has no free upper blades, so its sheen lies evenly across it
#define GRASS_SHEEN_HEIGHT(T) (GRASS_LAYER_FLAT(_layer) ? 1.f : smoothstep(GRASS_SHEEN_RISE.x, GRASS_SHEEN_RISE.y, T))
#else //GRASS_FLAT_LAYERS
#define GRASS_SHEEN_HEIGHT(T) smoothstep(GRASS_SHEEN_RISE.x, GRASS_SHEEN_RISE.y, T)
#endif //GRASS_FLAT_LAYERS

// Call once the root blend is prepared. Returns the share of its own light the blade keeps under the sheen.
float prepareGrassSheen(in vec2 uv, in vec3 albedo, in vec3 normalWV, in float normalDerivativesSq)
{
    const vec4 layerSheen = dvd_grassLayerSheen[_layer];
    // The foot is ground, which has no sheen, and the light catches the free upper blades most
    const float strength = layerSheen.x * (1.f - _grassRootFade) * GRASS_SHEEN_HEIGHT(uv.t);
    const vec3 bladeHue = albedo / max(max(albedo.r, max(albedo.g, albedo.b)), 1e-4f);
    // Specular AA widens the lobe where the card normals turn within a pixel, as it does for the surface highlight
    _grassSheen = vec4(strength * mix(vec3(1.f), bladeHue, layerSheen.z), min(applySpecularAA(layerSheen.y, normalDerivativesSq), 1.f));
    _grassSheenNormalWV = normalWV;
    return 1.f - GRASS_SHEEN_BASE_LOSS * strength;
}

// The share of a light the sheen returns: a soft lobe that peaks where the half vector lies along the surface, as light
// catching the edges and fuzz of blades does. Its visibility term stays finite at grazing angles, so the lobe never
// returns more than (2 + 1 / roughness) / (8 * PI) of the light and has no sharp peak to flicker.
vec3 grassSheenLight(in vec3 viewVec, in vec3 lightVec)
{
    const vec3 halfVec = viewVec + lightVec;
    const float halfLength = length(halfVec);
    const float NdotL = Saturate(dot(_grassSheenNormalWV, lightVec));
    if (halfLength < 1e-4f || NdotL <= 0.f)
    {
        return vec3(0.f);
    }
    const float NdotV = Saturate(dot(_grassSheenNormalWV, viewVec));
    const float NdotH = Saturate(dot(_grassSheenNormalWV, halfVec / halfLength));
    const float invRoughness = 1.f / _grassSheen.a;
    const float distribution = (2.f + invRoughness) * pow(max(1.f - NdotH * NdotH, 0.f), 0.5f * invRoughness) / (2.f * M_PI);
    const float visibility = 1.f / (4.f * max(NdotL + NdotV - NdotL * NdotV, 1e-3f));
    return _grassSheen.rgb * (distribution * visibility * NdotL);
}
#endif //GRASS_SHEEN_LAYERS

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
#if defined(GRASS_FLAT_LAYERS)
    // A flat card's relief runs along it too. The texture's V runs along the card, which lies along the tangent crossed
    // with the normal whatever the mesh's handedness.
    if (GRASS_LAYER_FLAT(_layer)) {
        const float lengthTilt = 2.f * _grassNormalTexel.g - 1.f;
        normalWV = normalize(normalWV + (GRASS_BLADE_NORMAL_STRENGTH * lengthTilt) * normalize(cross(VAR._tbnWV[0], VAR._normalWV)));
    }
#endif //GRASS_FLAT_LAYERS
#endif //USE_NORMALMAP_TEXTURE
    return normalWV;
}

#endif //_GRASS_SURFACE_FRAG_
