--Vertex

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#define COMPUTE_TBN
#include "vbInputData.vert"
#define VEGETATION_GRASS_DRAW
#include "vegetationData.cmn"
#include "valueNoise.cmn"
#include "sceneData.cmn"
#include "lightingDefaults.vert"
#include "vegetationWind.cmn"
#include "vegetationCameraPush.cmn"

VegetationData GrassData(in uint instanceID) {
    return grassData[dvd_InstanceDataOffset + instanceID];
}

layout(location = ATTRIB_FREE_START + 0) flat out uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat out vec3  _variation;
layout(location = ATTRIB_FREE_START + 2)      out float _alphaFactor;

// Feature sizes in metres of the two noise octaves that pick lush and dry patches
#define GRASS_PATCH_SIZE_LARGE 23.f
#define GRASS_PATCH_SIZE_SMALL 7.f
// Per-clump height range. The cull sphere's radius covers the card's top corner, which leaves room for the stretch.
#define GRASS_HEIGHT_STRETCH_MIN 0.85f
#define GRASS_HEIGHT_STRETCH_MAX 1.15f
// How far the normal leans out towards a card's edges, so each clump shades like a rounded tuft rather than flat cards
#define GRASS_NORMAL_ROUNDING 0.6f

#if !defined(VEGETATION_WIND_DISABLED)
// The wind's tip turn. The gust rolls across the field from the clump's root. Each card lags it by its own share and
// sways at its own strength, so the cards of a clump move apart. The flutter ripples up the card's rows, out of step
// between the card's two edges, so the card twists like a tuft of blades instead of swinging as one sheet.
// cardSeed is a [0, 1) hash per card and cardSide is -1 at the card's left edge and 1 at its right.
vec2 grassWindTurn(in vec3 rootW, in float cardFraction, in float cardSeed, in float cardSide) {
    const float time = dvd_windDetails.w * MSToSeconds(dvd_GameTimeMS);
    const vec2 wind = dvd_windDetails.xz;
    const float gustPhase = time * GRASS_WIND_GUST_RATE - dot(rootW.xz, wind) * GRASS_WIND_GUST_WAVE - cardSeed * GRASS_WIND_CARD_GUST_SPREAD;
    const float flutterPhase = time * GRASS_WIND_FLUTTER_RATE + (rootW.x + rootW.z) * GRASS_WIND_FLUTTER_WAVE + cardSeed * M_PI * 2.f +
                               cardSide * (0.5f * GRASS_WIND_EDGE_PHASE) - cardFraction * GRASS_WIND_FLUTTER_TRAVEL;
    const float strength = mix(GRASS_WIND_CARD_MIN_STRENGTH, 1.f, fract(cardSeed * 7.f));
    return (strength * GRASS_WIND_TURN) * (wind * GRASS_WIND_ALONG(gustPhase, flutterPhase) + vec2(-wind.y, wind.x) * GRASS_WIND_ACROSS(gustPhase));
}
#endif //!VEGETATION_WIND_DISABLED

// Nearby clumps lean away from the camera, so close cards fan out instead of showing their edges
vec2 grassViewLeanTurn(in vec3 rootW, in float cameraDistance) {
    const vec2 away = rootW.xz - dvd_CameraPosition.xz;
    const float awayLength = length(away);
    if (awayLength < 1e-3f) {
        return vec2(0.f);
    }
    return away * (GRASS_VIEW_LEAN(cameraDistance) / awayLength);
}

void main() {
    VegetationData data = GrassData(VEGETATION_INSTANCE_INDEX);
    if (data.data.z < 0.f) {
        gl_Position = vec4(2.f, 2.f, 2.f, 1.f);
        return;
    }

    const NodeTransformData nodeData = fetchInputData();
    VAR._SelectionFlag = dvd_SelectionFlag(nodeData);
    // World-space patches, so the colour does not repeat with the placement pattern of each chunk
    const vec2 rootXZ = data.positionAndScale.xz;
    const float patches = 0.65f * valueNoise(rootXZ / GRASS_PATCH_SIZE_LARGE) + 0.35f * valueNoise(rootXZ / GRASS_PATCH_SIZE_SMALL);
    // Clumps stand about a metre apart, so a 1/16 m cell gives each its own hashes
    const ivec2 clumpCell = ivec2(floor(rootXZ * 16.f));
    // Each clump stretches its height and may mirror its cards, so the four card textures do not read as repeated copies
    const float heightStretch = mix(GRASS_HEIGHT_STRETCH_MIN, GRASS_HEIGHT_STRETCH_MAX, hashCell(clumpCell + ivec2(0, 7919)));
    const bool mirrored = hashCell(clumpCell + ivec2(7919, 0)) < 0.5f;
    // -1 at the card's left edge and 1 at its right, before any mirroring
    const float cardSide = 2.f * VAR._texCoord.s - 1.f;
    if (mirrored)
    {
        VAR._texCoord.s = 1.f - VAR._texCoord.s;
    }
    _variation = vec3(smoothstep(0.35f, 0.8f, patches), hashCell(clumpCell), mirrored ? -1.f : 1.f);
    float scale = data.positionAndScale.w * Saturate(data.data.z);

    _alphaFactor = Saturate(data.data.z);

    _layer = uint(data.data.x);
    VAR._LoDLevel = uint(data.data.y);

    // The card's V runs from 0 at the root to 1 at the tip.
    const float cardFraction = VAR._texCoord.t;
    const bool animate = GRASS_LOD_BENDS(VAR._LoDLevel) && cardFraction > 0.f;

    dvd_Vertex.y *= heightStretch;
    dvd_Vertex.xyz *= scale;
    dvd_Vertex.y -= (1.f - scale) * 0.25f;
    dvd_Vertex.xyz = QuaternionRotate(data.orientationQuad, dvd_Vertex.xyz);
    VAR._vertexW = dvd_Vertex + vec4(data.positionAndScale.xyz, 0.0f);

    vec4 bendRotation = vec4(0.f, 0.f, 0.f, 1.f);
    if (animate) {
        // The wind, the camera push and the view lean add up to one arc, so the rows of a card curve smoothly
        const vec3 rootW = data.positionAndScale.xyz;
        vec2 tipTurn = grassViewLeanTurn(rootW, data.data.w);
#if !defined(VEGETATION_WIND_DISABLED)
        // The card's own axis tells the clump's cards apart. Every vertex of a card shares it.
        const float cardSeed = hashCell(clumpCell + ivec2(round(dvd_Tangent.xz * 64.f)));
        tipTurn += grassWindTurn(rootW, cardFraction, cardSeed, cardSide);
#endif //!VEGETATION_WIND_DISABLED
#if !defined(SHADOW_PASS)
        tipTurn += grassCameraPushTurn(rootW);
#endif //!SHADOW_PASS
        VAR._vertexW.xyz = grassArcBend(rootW, VAR._vertexW.xyz, cardFraction, tipTurn, bendRotation);
    }

#if !defined(SHADOW_PASS)
    setClipPlanes();
#endif //!SHADOW_PASS

    VAR._vertexWV = dvd_ViewMatrix * VAR._vertexW;
    computeLightVectors(QuaternionDot(bendRotation, data.orientationQuad), vec3(scale));
    VAR._normalWV = normalize(VAR._normalWV + GRASS_NORMAL_ROUNDING * cardSide * VAR._tbnWV[0]);

    const vec4 clipPosition = dvd_ProjectionMatrix * VAR._vertexWV;
    gl_Position = clipPosition;
#if defined(HAS_VELOCITY)
    // STUBBED: TODO: Implement vegetation velocity support with previous instance and deformation state.
    VAR._prevVertexWVP = dvd_PrevViewProjectionMatrix * VAR._vertexW;
#endif //HAS_VELOCITY
}

-- Fragment.Colour

#if !defined(PRE_PASS) && !defined(ALPHA_TEST_PASS)
// Forced early tests would write depth before an alpha test could discard the fragment
layout(early_fragment_tests) in;
#endif //!PRE_PASS && !ALPHA_TEST_PASS

#define NO_REFLECTIONS
//#define DEBUG_LODS

#define GRASS_LUSH_TINT vec3(0.9f, 1.f, 0.88f)
#define GRASS_DRY_TINT vec3(1.06f, 1.f, 0.78f)
// Share of sunlight a blade passes on in every direction, plus the share scattered forward towards a viewer facing the sun
#define GRASS_TRANSMISSION_DIFFUSE 0.12f
#define GRASS_TRANSMISSION_FORWARD 0.55f
#define GRASS_TRANSMISSION_FORWARD_POWER 6.f

#define USE_CUSTOM_TEXTURE_OMR
#include "BRDF.frag"
#include "output.frag"
#include "transparentCoverage.cmn"
#if defined(ALPHA_TEST_PASS)
#include "alphaTest.frag"
#endif //ALPHA_TEST_PASS

layout(location = ATTRIB_FREE_START + 0) flat in uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat in vec3  _variation;
layout(location = ATTRIB_FREE_START + 2)      in float _alphaFactor;

#include "grassSurface.frag"

#if !defined(PRE_PASS)
// Thin blades transmit sunlight, which the surface BRDF of a single-sided card cannot produce
vec3 grassTransmission(in vec3 diffuseColour, in vec3 viewVec, in bool receivesShadows, in vec4 positionDx, in vec4 positionDy)
{
    vec3 transmitted = vec3(0.f);
    for (uint lightIdx = 0u; lightIdx < DIRECTIONAL_LIGHT_COUNT; ++lightIdx)
    {
        const Light light = dvd_LightSource[lightIdx];
        const vec3 lightVec = normalize(-light._directionWV.xyz);
        const int shadowIndex = light._options.y;
        // A blade is lit from either side, so the bias uses a fixed mid angle instead of the card normal
        const float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierDirectional(shadowIndex, TanAcosNdL(0.5f), positionDx, positionDy) : 1.f;
        const float forward = pow(Saturate(dot(-viewVec, lightVec)), GRASS_TRANSMISSION_FORWARD_POWER);
        const float transmission = GRASS_TRANSMISSION_DIFFUSE + GRASS_TRANSMISSION_FORWARD * forward;
        transmitted += light._colour.rgb * (transmission * shadowMultiplier);
    }
    return diffuseColour * transmitted / M_PI;
}
#endif //!PRE_PASS

void main (void){
    const vec4 positionDx = dFdx(VAR._vertexW);
    const vec4 positionDy = dFdy(VAR._vertexW);
    // Before any alpha discard: Specular AA needs defined screen-space derivatives.
    const float normalDerivativesSq = vertexNormalDerivativesSq();
    NodeMaterialData data = dvd_Materials[MATERIAL_IDX];

    vec4 albedo = texture(texDiffuse0, vec3(VAR._texCoord, _layer));
#if defined(ALPHA_TEST_PASS)
    // The distance fade thins coverage instead of moving the cutoff, which would shrink the blades.
    albedo.a = alphaTestFade(alphaTestCoverage(albedo.a), _alphaFactor);
    if (albedo.a <= 0.f)
    {
        discard;
    }
#else //ALPHA_TEST_PASS
    albedo.a *= _alphaFactor;
    if (!TRANSPARENT_HAS_COVERAGE(albedo.a))
    {
        discard;
    }
#endif //ALPHA_TEST_PASS

    // Dry patches shift towards straw and each clump varies its brightness a little
    albedo.rgb *= mix(GRASS_LUSH_TINT, GRASS_DRY_TINT, _variation.x) * (0.85f + 0.3f * _variation.y);

#if defined(DEBUG_LODS)
    if (VAR._LoDLevel == 0) {
        albedo.rgb = vec3(1.f, 0.f, 0.f);
    } else if (VAR._LoDLevel == 1) {
        albedo.rgb = vec3(0.f, 1.f, 0.f);
    } else if (VAR._LoDLevel == 2) {
        albedo.rgb = vec3(0.f, 0.f, 1.f);
    } else if (VAR._LoDLevel == 3) {
        albedo.rgb = vec3(1.f, 0.f, 1.f);
    } else {
        albedo.rgb = vec3(0.f, 1.f, 1.f);
    }
#endif //DEBUG_LODS

    const vec3 normalWV = grassNormalWV(VAR._texCoord);
    const vec3 viewVec = computeViewDirectionWV();
    const float NdotV = max(dot(normalWV, viewVec), 0.f);
    PBRMaterial material = initMaterialProperties(data, albedo.rgb, VAR._texCoord, normalWV, NdotV, normalDerivativesSq);
    const IBLGradients gradients = IBL_GRADIENTS(vec3(0.f), vec2(0.f));

#if !defined(PRE_PASS)
    // Added with the emissive light, so the radiance clamp and fog apply to it like the rest of the lighting
    material._emissive += grassTransmission(material._diffuseColour, viewVec, dvd_ReceivesShadows(data), positionDx, positionDy);
#endif //!PRE_PASS

    writeScreenColour(getPixelColour(albedo, data, normalWV, material, viewVec, gradients, positionDx, positionDy), vec3(0.f), normalWV);
}

--Fragment.PrePass

#define USE_CUSTOM_TEXTURE_OMR
#include "prePass.frag"
#include "texturing.frag"

layout(location = ATTRIB_FREE_START + 0) flat in uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat in vec3  _variation;
layout(location = ATTRIB_FREE_START + 2)      in float _alphaFactor;

#include "grassSurface.frag"

void main() {
    const float normalDerivativesSq = vertexNormalDerivativesSq();
    if (texture(texDiffuse0, vec3(VAR._texCoord, _layer)).a * _alphaFactor < ALPHA_DISCARD_THRESHOLD) {
        discard;
    }
    const NodeMaterialData data = dvd_Materials[MATERIAL_IDX];
    writeGBuffer(grassNormalWV(VAR._texCoord), getRoughness(data, VAR._texCoord, 0.f, normalDerivativesSq));
}

--Fragment.Shadow.VSM

layout(location = ATTRIB_FREE_START + 0) flat in uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat in vec3  _variation;
layout(location = ATTRIB_FREE_START + 2)      in float _alphaFactor;

#include "texturing.frag"
#include "vsm.frag"
#include "alphaTest.frag"

#if defined(ALPHA_TO_COVERAGE)
// Alpha-to-coverage reads the alpha of output 0. The two-channel moments target ignores it.
layout(location = 0) out vec4 _colourOut;
#else //ALPHA_TO_COVERAGE
layout(location = 0) out vec2 _colourOut;
#endif //ALPHA_TO_COVERAGE

void main(void) {
    const vec2 moments = computeMoments();
    const float coverage = alphaTestCoverage(texture(texDiffuse0, vec3(VAR._texCoord, _layer)).a);
    if (coverage <= 0.f) {
        discard;
    }

#if defined(ALPHA_TO_COVERAGE)
    _colourOut = vec4(moments, 0.f, coverage);
#else //ALPHA_TO_COVERAGE
    _colourOut = moments;
#endif //ALPHA_TO_COVERAGE
}
