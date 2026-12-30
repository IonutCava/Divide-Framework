--Vertex

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#define COMPUTE_TBN
#include "vbInputData.vert"
#define VEGETATION_GRASS_DRAW
#include "vegetationData.cmn"
#include "valueNoise.cmn"
#include "groundVariation.cmn"
#include "sceneData.cmn"
#include "lightingDefaults.vert"
#include "vegetationWind.cmn"
#include "grassWind.cmn"
#include "grassSlope.cmn"
#include "vegetationCameraPush.cmn"

VegetationData GrassData(in uint instanceID) {
    return grassData[dvd_InstanceDataOffset + instanceID];
}

layout(location = ATTRIB_FREE_START + 0) flat out uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat out vec3  _variation;
layout(location = ATTRIB_FREE_START + 2)      out float _alphaFactor;
// xy: the clump root's coordinates in the ground colour map. z: how strongly its foot fades into the ground.
layout(location = ATTRIB_FREE_START + 3) flat out vec3  _groundBlend;
// The gust at the clump's root: 0 in a lull, 1 in a full gust
layout(location = ATTRIB_FREE_START + 4) flat out float _gust;
// The ground variation at the clump's root, so grass and the ground under it turn dry together
layout(location = ATTRIB_FREE_START + 5) flat out vec3  _groundTint;

// xy: world XZ of the ground colour map's first corner. zw: one over its world size.
uniform vec4 dvd_grassGroundUV;
// x: share of the card's height that fades into the ground. y: strength of the fade at the root. z: contact occlusion at the root.
// w: how far the card's picture moves up, as a share of the depth its foot is buried.
uniform vec4 dvd_grassRootBlend;
// Camera distances between which the foot's fade lets go, because the ground there takes the grass's colour instead
uniform vec2 dvd_grassRootFade;

// How much of the wind and the view lean each billboard layer follows, four layers per vector. Stiff plants follow less.
uniform vec4 dvd_grassLayerBend[GRASS_LAYER_BEND_VECTORS];
// Height of each billboard layer's cards as a multiple of what the clump's scale gives them, packed like the bends.
// The clump's scale still sets the width.
uniform vec4 dvd_grassLayerHeight[GRASS_LAYER_BEND_VECTORS];

// Feature sizes in metres of the two noise octaves that pick lush and dry patches
#define GRASS_PATCH_SIZE_LARGE 23.f
#define GRASS_PATCH_SIZE_SMALL 7.f
// Per-clump height range. The cull sphere's radius covers the card's top corner, which leaves room for the stretch.
#define GRASS_HEIGHT_STRETCH_MIN 0.85f
#define GRASS_HEIGHT_STRETCH_MAX 1.15f
// How far the normal leans out towards a card's edges, so each clump shades like a rounded tuft rather than flat cards
#define GRASS_NORMAL_ROUNDING 0.6f

// The height in the card's picture that a vertex shows. The picture starts at the blades' uneven feet, which a sunken card
// would bury, leaving the ground to cut its solid middle in a straight line. Moving the picture up by the buried height keeps
// the tips where they are. cardHeight is the clump's. Its cards are a little taller or lower than that, so their pictures
// start within about 2 cm of the ground. Heights below the picture are negative and show the sampler's transparent border.
// The result is linear in cardFraction, so every LoD draws the same picture.
float grassFootPictureHeight(in float cardFraction, in float sink, in float cardHeight) {
    const float buried = min(dvd_grassRootBlend.w * sink / max(cardHeight, 1e-4f), 0.5f);
    return cardFraction - (1.f - cardFraction) * buried / (1.f - buried);
}

// What turns a card's surface, gathered once per vertex and evaluated at every row the bend traces
struct GrassBend {
    // Tip turn spread evenly up the blade: the view lean and the camera push
    vec2 evenTurn;
    // The wind's tip turns (grassWind.cmn)
    GrassWindTurn wind;
};

// The turn of the blade's surface at a fraction of its height, pointing the way it bends. The stem stays stiffer than
// the tip and only the upper blade flutters.
vec2 grassSurfaceTurn(in GrassBend bend, in float fraction) {
    vec2 turn = bend.evenTurn * fraction;
#if !defined(VEGETATION_WIND_DISABLED)
    turn += bend.wind.steadyTurn * grassWindSteadyProfile(fraction) + bend.wind.flutterTurn * grassWindFlutterProfile(fraction);
#endif //!VEGETATION_WIND_DISABLED
    const float angle = length(turn);
    return angle > M_PI ? turn * (M_PI / angle) : turn;
}

// The blade's direction once its surface has turned by turn
vec3 grassBladeDirection(in vec2 turn) {
    const float angle = length(turn);
    if (angle < 1e-5f) {
        return vec3(0.f, 1.f, 0.f);
    }
    const vec2 direction = turn * (sin(angle) / angle);
    return vec3(direction.x, cos(angle), direction.y);
}

// Bends the card from its still root one row at a time. Each row points the way the surface has turned at its middle
// without stretching, so the blade curves more where the turn changes fastest. The vertex's sideways offset (half the
// card width) turns rigidly with the surface at its row, so the card keeps its width. Rows are traced the same way for
// every LoD, so coarser LoDs pass through the same points. GRASS_BEND_REACH bounds how far any vertex moves.
// rotation receives the surface's turn at the vertex, so normals and tangents can follow the bend.
vec3 grassBladeBend(in vec3 rootW, in vec3 vertexW, in float cardFraction, in GrassBend bend, out vec4 rotation) {
    const vec3 fromRoot = vertexW - rootW;
    const uint rows = uint(round(cardFraction * float(GRASS_CARD_SEGMENTS)));
    vec3 centreline = vec3(0.f);
    for (uint row = 0u; row < rows; ++row) {
        centreline += grassBladeDirection(grassSurfaceTurn(bend, (float(row) + 0.5f) / float(GRASS_CARD_SEGMENTS)));
    }
    // rootW is the card's centre, at the height the card's base has under the vertex, and fromRoot.y the height of the
    // vertex's row above it
    const vec3 bentCentre = centreline * (fromRoot.y / float(max(rows, 1u)));
    const vec3 sideways = vec3(fromRoot.x, 0.f, fromRoot.z);

    rotation = vec4(0.f, 0.f, 0.f, 1.f);
    const vec2 surfaceTurn = grassSurfaceTurn(bend, cardFraction);
    const float surfaceAngle = length(surfaceTurn);
    if (surfaceAngle < 1e-4f) {
        return rootW + bentCentre + sideways;
    }

    const vec2 direction = surfaceTurn / surfaceAngle;
    const vec3 axis = vec3(direction.y, 0.f, -direction.x);
    // Turning drops an edge that reaches along the bend by reach * sin(turn). A short, wide or offset card would sink
    // that edge below its base, so it turns only until it reaches the base height.
    const float edgeReach = dot(direction, sideways.xz);
    const float turn = edgeReach > 1e-4f ? min(surfaceAngle, asin(Saturate(bentCentre.y / edgeReach))) : surfaceAngle;
    const vec3 bentSideways = sideways * cos(turn) + cross(axis, sideways) * sin(turn) + axis * (dot(axis, sideways) * (1.f - cos(turn)));

    rotation = vec4(axis * sin(0.5f * surfaceAngle), cos(0.5f * surfaceAngle));
    return rootW + bentCentre + bentSideways;
}

// Nearby clumps lean away from the camera, so close cards fan out instead of showing their edges
vec2 grassViewLeanTurn(in vec3 rootW, in float cameraDistance) {
    const vec2 away = rootW.xz - dvd_CameraPosition.xz;
    const float awayLength = length(away);
    if (awayLength < 1e-3f) {
        return vec2(0.f);
    }
    return away * (GRASS_VIEW_LEAN(cameraDistance) / awayLength);
}

#if defined(GRASS_FLAT_LAYERS)
// How far a flat card lifts off the ground along its normal, in metres. It grows with the camera distance, where the
// terrain's tessellation coarsens and could otherwise rise through the card, up to a lift that never shows as floating.
#define GRASS_FLAT_LIFT(CAMERA_DISTANCE) min(0.02f + 0.002f * (CAMERA_DISTANCE), 0.1f)
// Half a texel of a picture 512 texels high. It keeps a flat card's picture off the sampler's transparent border.
#define GRASS_FLAT_PICTURE_INSET (0.5f / 512.f)

// Lays a flat layer's clump on the ground (decision 0054). Only the mesh's first card draws: as wide as it stands, as
// long as it stands tall, centred on the root and still. The other cards collapse outside the clip volume. cardSide runs
// from -1 to 1 across the card before any mirroring.
void grassFlatCard(in VegetationData data, in float scale, in float cardSide) {
    if (dvd_Tangent.x < GRASS_FLAT_CARD_MIN_TANGENT_X) {
        gl_Position = vec4(2.f, 2.f, 2.f, 1.f);
        return;
    }

    // Nothing bows a flat card, and it has no root to fade into the ground
    _gust = 0.f;
    _groundBlend.z = 0.f;

    const float halfLength = 0.5f * dvd_grassLayerHeight[_layer >> 2u][_layer & 3u];
    const vec3 offset = vec3(cardSide, 0.f, (2.f * VAR._texCoord.t - 1.f) * halfLength) * scale + vec3(0.f, GRASS_FLAT_LIFT(data.data.w), 0.f);
    VAR._vertexW = vec4(QuaternionRotate(data.orientationQuad, offset) + data.positionAndScale.xyz, 1.f);
    VAR._texCoord.t = mix(GRASS_FLAT_PICTURE_INSET, 1.f - GRASS_FLAT_PICTURE_INSET, VAR._texCoord.t);

    setClipPlanes();
    VAR._vertexWV = dvd_ViewMatrix * VAR._vertexW;
    // The card's normal faces up the clump's axis, which follows the ground's normal
    computeLightVectors(data.orientationQuad, vec3(scale));
    gl_Position = dvd_ProjectionMatrix * VAR._vertexWV;
#if defined(HAS_VELOCITY)
    VAR._prevVertexWVP = dvd_PrevViewProjectionMatrix * VAR._vertexW;
#endif //HAS_VELOCITY
}
#endif //GRASS_FLAT_LAYERS

void main() {
    VegetationData data = GrassData(VEGETATION_INSTANCE_INDEX);
    if (data.data.z < 0.f) {
        gl_Position = vec4(2.f, 2.f, 2.f, 1.f);
        return;
    }

    const NodeTransformData nodeData = fetchInputData();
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
#if !defined(SHADOW_PASS) && !defined(PRE_PASS)
    _groundTint = groundVariationTint(groundPatches(rootXZ), vec2(1.f));
#else //!SHADOW_PASS && !PRE_PASS
    // Only the colour pass reads it
    _groundTint = vec3(1.f);
#endif //!SHADOW_PASS && !PRE_PASS
    float scale = data.positionAndScale.w * Saturate(data.data.z);

    _alphaFactor = Saturate(data.data.z);

    _layer = uint(data.data.x);
    VAR._LoDLevel = uint(data.data.y);
    _groundBlend = vec3((rootXZ - dvd_grassGroundUV.xy) * dvd_grassGroundUV.zw,
                        dvd_grassRootBlend.y * (1.f - smoothstep(dvd_grassRootFade.x, dvd_grassRootFade.y, data.data.w)));
    VAR._viewAttached = 0u;
#if defined(GRASS_FLAT_LAYERS)
    if ((GRASS_FLAT_LAYERS & (1u << _layer)) != 0u) {
        grassFlatCard(data, scale, cardSide);
        return;
    }
#endif //GRASS_FLAT_LAYERS

    // The card's V runs from 0 at the root to 1 at the tip.
    const float cardFraction = VAR._texCoord.t;
    // Near clumps sway, flutter, lean away from the view and take the camera push. Far ones only bow with the gusts.
    const bool nearLoD = GRASS_LOD_BENDS(VAR._LoDLevel);
#if !defined(VEGETATION_WIND_DISABLED)
    _gust = windGust(rootXZ);
    const bool animate = cardFraction > 0.f;
#else //!VEGETATION_WIND_DISABLED
    _gust = 0.f;
    const bool animate = nearLoD && cardFraction > 0.f;
#endif //!VEGETATION_WIND_DISABLED

    const float layerHeight = heightStretch * dvd_grassLayerHeight[_layer >> 2u][_layer & 3u];
    dvd_Vertex.y *= layerHeight;
    dvd_Vertex.xyz *= scale;
    // Small clumps sink a little. Large ones stay rooted instead of rising off the ground.
    const float sink = max(1.f - scale, 0.f) * scale * 0.25f;
    dvd_Vertex.y -= sink;
    VAR._texCoord.t = grassFootPictureHeight(cardFraction, sink, scale * layerHeight);
    // The card's foot follows the ground. Its blades grow along the clump's axis, turned towards straight up on a slope.
    const vec3 axis = QuaternionRotate(data.orientationQuad, vec3(0.f, 1.f, 0.f));
    const vec3 growth = grassGrowthDirection(axis);
    // Tufts keep all of the card's blades, drawn together towards the clump's root
    dvd_Vertex.xz *= grassTuftWidth(axis, cardFraction);
    const vec3 foot = QuaternionRotate(data.orientationQuad, vec3(dvd_Vertex.x, 0.f, dvd_Vertex.z));
    VAR._vertexW = vec4(data.positionAndScale.xyz + foot + growth * dvd_Vertex.y, 1.f);
    // The shortest turn from the clump's axis to where its blades grow, for the normals
    const vec4 uprightRotation = normalize(vec4(cross(axis, growth), 1.f + dot(axis, growth)));

    vec4 bendRotation = vec4(0.f, 0.f, 0.f, 1.f);
    if (animate) {
        // The wind, the camera push and the view lean add up to one bend per card, traced up its rows
        const vec3 rootW = data.positionAndScale.xyz;
        // Upright blades rise from the ground under them, up or down the slope from the clump's root
        const vec3 footW = rootW + vec3(0.f, axis == growth ? 0.f : foot.y, 0.f);
        GrassBend bend;
        bend.evenTurn = nearLoD ? grassViewLeanTurn(rootW, data.data.w) : vec2(0.f);
        bend.wind.steadyTurn = vec2(0.f);
        bend.wind.flutterTurn = vec2(0.f);
#if !defined(VEGETATION_WIND_DISABLED)
        // The card's own axis tells the clump's cards apart. Every vertex of a card shares it.
        const ivec2 cardCell = clumpCell + ivec2(round(dvd_Tangent.xz * 64.f));
        const float cardSeed = hashCell(cardCell);
        if (nearLoD) {
            // The columns between a card's edges are groups of blades that move on their own near the camera
            const int column = int(round((0.5f * cardSide + 0.5f) * float(GRASS_CARD_COLUMNS)));
            const float bladeWeight = column > 0 && column < GRASS_CARD_COLUMNS
                                          ? 1.f - smoothstep(GRASS_WIND_BLADE_FADE.x, GRASS_WIND_BLADE_FADE.y, data.data.w)
                                          : 0.f;
            bend.wind = grassWindNear(_gust, cardSeed, cardSide, hashCell(cardCell + ivec2(column * 131, 977)), bladeWeight);
        } else {
            bend.wind = grassWindFar(_gust, cardSeed);
        }
#endif //!VEGETATION_WIND_DISABLED
        // Stiff plants follow the wind and the view lean less. The camera push bends every layer alike.
        const float layerBend = dvd_grassLayerBend[_layer >> 2u][_layer & 3u];
        bend.evenTurn *= layerBend;
        bend.wind.steadyTurn *= layerBend;
        bend.wind.flutterTurn *= layerBend;
#if !defined(SHADOW_PASS)
        if (nearLoD) {
            bend.evenTurn += grassCameraPushTurn(rootW);
        }
#endif //!SHADOW_PASS
        VAR._vertexW.xyz = grassBladeBend(footW, VAR._vertexW.xyz, cardFraction, bend, bendRotation);
    }

#if !defined(SHADOW_PASS)
    setClipPlanes();
#endif //!SHADOW_PASS

    VAR._vertexWV = dvd_ViewMatrix * VAR._vertexW;
    computeLightVectors(QuaternionDot(bendRotation, QuaternionDot(uprightRotation, data.orientationQuad)), vec3(scale));
    VAR._normalWV = normalize(VAR._normalWV + GRASS_NORMAL_ROUNDING * cardSide * VAR._tbnWV[0]);

    const vec4 clipPosition = dvd_ProjectionMatrix * VAR._vertexWV;
    gl_Position = clipPosition;
#if defined(HAS_VELOCITY)
    // STUBBED: TODO: Implement vegetation velocity support with previous instance and deformation state.
    VAR._prevVertexWVP = dvd_PrevViewProjectionMatrix * VAR._vertexW;
#endif //HAS_VELOCITY
}

-- Fragment.Colour

#if !defined(PRE_PASS) && (!defined(ALPHA_TEST_PASS) || defined(ALPHA_TEST_DEPTH_READY))
// Forced early tests would write depth before an alpha test could discard the fragment
layout(early_fragment_tests) in;
#endif //!PRE_PASS && (!ALPHA_TEST_PASS || ALPHA_TEST_DEPTH_READY)

#include "groundLighting.cmn"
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
layout(location = ATTRIB_FREE_START + 3) flat in vec3  _groundBlend;
layout(location = ATTRIB_FREE_START + 4) flat in float _gust;
layout(location = ATTRIB_FREE_START + 5) flat in vec3  _groundTint;

// x: stiffness. y: how much brighter the upper blades of a bowed clump read in a full gust (see grassWind.cmn).
uniform vec4 dvd_grassWind[3];
// Gust strength at which the gust highlight leaves the blades' colour unchanged, and the card heights between which it grows
#define GRASS_GUST_HIGHLIGHT_NEUTRAL 0.35f
#define GRASS_GUST_HIGHLIGHT_RISE vec2(0.15f, 0.8f)

#include "grassSurface.frag"

#if !defined(PRE_PASS)
// Thin blades transmit sunlight, which the surface BRDF of a single-sided card cannot produce.
// A layer's sheen is added here too, so it shares the transmission's shadow lookup.
vec3 grassTransmission(in vec3 diffuseColour, in vec3 viewVec, in bool receivesShadows, in vec4 positionDx, in vec4 positionDy)
{
    vec3 transmitted = vec3(0.f);
#if defined(GRASS_SHEEN_LAYERS)
    vec3 sheen = vec3(0.f);
#endif //GRASS_SHEEN_LAYERS
    for (uint lightIdx = 0u; lightIdx < DIRECTIONAL_LIGHT_COUNT; ++lightIdx)
    {
        const Light light = dvd_LightSource[lightIdx];
        const vec3 lightVec = normalize(-light._directionWV.xyz);
        const int shadowIndex = light._options.y;
        // A blade is lit from either side, so the bias uses a fixed mid angle instead of the card normal.
        // Without a shading normal the shadow lookup always moves towards the light, as it should for a two-sided card.
        float shadowMultiplier = shadowIndex >= 0 && receivesShadows ? getShadowMultiplierDirectional(shadowIndex, TanAcosNdL(0.5f), vec3(0.f), positionDx, positionDy) : 1.f;
        shadowMultiplier *= receivesShadows && IsShadedByClouds(light) ? getCloudShadow(VAR._vertexW.xyz, lightVec) : 1.f;
        const float forward = pow(Saturate(dot(-viewVec, lightVec)), GRASS_TRANSMISSION_FORWARD_POWER);
        const float transmission = GRASS_TRANSMISSION_DIFFUSE + GRASS_TRANSMISSION_FORWARD * forward;
        transmitted += light._colour.rgb * (transmission * shadowMultiplier);
#if defined(GRASS_SHEEN_LAYERS)
        sheen += light._colour.rgb * grassSheenLight(viewVec, lightVec) * shadowMultiplier;
#endif //GRASS_SHEEN_LAYERS
    }
#if defined(GRASS_SHEEN_LAYERS)
    return diffuseColour * transmitted / M_PI + sheen;
#else //GRASS_SHEEN_LAYERS
    return diffuseColour * transmitted / M_PI;
#endif //GRASS_SHEEN_LAYERS
}
#endif //!PRE_PASS

void main (void){
    const vec4 positionDx = dFdx(VAR._vertexW);
    const vec4 positionDy = dFdy(VAR._vertexW);
    // Before any alpha discard: Specular AA needs defined screen-space derivatives.
    const float normalDerivativesSq = vertexNormalDerivativesSq();
    readGrassSurfaceMaps( VAR._texCoord );
    NodeMaterialData data = dvd_Materials[MATERIAL_IDX];

    vec4 albedo = texture(texDiffuse0, vec3(VAR._texCoord, _layer));
#if defined(ALPHA_TEST_DEPTH_READY)
    // Its depth pass already cut the blades out
    albedo.a = 1.f;
#elif defined(ALPHA_TEST_PASS)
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
    // Blades bowed by a gust turn their broad faces up, which read lighter than the edges of upright blades. This scales
    // the blade's own colour. A layer's sheen is added later from the blade's hue alone, so a gust never brightens it.
    // It grows with the wind up to a strength of one: grass in still air, or with its wind switched off, keeps its colour.
#if !defined(VEGETATION_WIND_DISABLED)
#if defined(GRASS_FLAT_LAYERS)
    // No gust bows a flat card
    if (!GRASS_LAYER_FLAT(_layer))
#endif //GRASS_FLAT_LAYERS
    {
        albedo.rgb *= 1.f + dvd_grassWind[2].y * min(length(dvd_windDetails.xz), 1.f) * (_gust - GRASS_GUST_HIGHLIGHT_NEUTRAL) *
                            smoothstep(GRASS_GUST_HIGHLIGHT_RISE.x, GRASS_GUST_HIGHLIGHT_RISE.y, VAR._texCoord.t);
    }
#endif //!VEGETATION_WIND_DISABLED
    prepareGrassRootBlend(VAR._texCoord);
    // After the root blend, whose ground colours carry no variation of their own
    albedo.rgb = grassRootAlbedo(albedo.rgb) * _groundTint;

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

    const vec3 normalWV = grassNormalWV();
#if defined(GRASS_SHEEN_LAYERS) && !defined(PRE_PASS)
    albedo.rgb *= prepareGrassSheen(VAR._texCoord, albedo.rgb, normalWV, normalDerivativesSq);
#endif //GRASS_SHEEN_LAYERS && !PRE_PASS
    const vec3 viewVec = computeViewDirectionWV();
    const float NdotV = max(dot(normalWV, viewVec), 0.f);
    PBRMaterial material = initMaterialProperties(data, albedo.rgb, VAR._texCoord, normalWV, NdotV, normalDerivativesSq);
    // The blades of a tuft turn every way, so the one normal of a standing card would mirror a light in all of them at
    // once and wash the card out at grazing angles. Standing cards drop that highlight. A layer with a sheen returns
    // softer sunlight in its place.
#if defined(GRASS_FLAT_LAYERS)
    if (!GRASS_LAYER_FLAT(_layer))
#endif //GRASS_FLAT_LAYERS
    {
        material._F0  = vec3( 0.f );
        material._F90 = 0.f;
    }
    const IBLGradients gradients = IBL_GRADIENTS(vec3(0.f), vec2(0.f));

#if !defined(PRE_PASS)
    // Added with the emissive light, so the radiance clamp and fog apply to it like the rest of the lighting
    // The foot is ground, which passes no light on, and so is the ground behind a flat card, which keeps only its sheen
#if defined(GRASS_FLAT_LAYERS)
    const bool passesLight = !GRASS_LAYER_FLAT(_layer);
#else //GRASS_FLAT_LAYERS
    const bool passesLight = true;
#endif //GRASS_FLAT_LAYERS
#if defined(GRASS_SHEEN_LAYERS)
    const bool hasSheen = any(greaterThan(_grassSheen.rgb, vec3(0.f)));
#else //GRASS_SHEEN_LAYERS
    const bool hasSheen = false;
#endif //GRASS_SHEEN_LAYERS
    if (passesLight || hasSheen)
    {
        const vec3 passedColour = passesLight ? material._diffuseColour : vec3(0.f);
        material._emissive += (1.f - grassRootFade()) * grassTransmission(passedColour, viewVec, dvd_ReceivesShadows(data), positionDx, positionDy);
    }
#endif //!PRE_PASS

    writeScreenColour(getPixelColour(albedo, data, normalWV, material, viewVec, gradients, positionDx, positionDy), vec3(0.f), normalWV);
}

--Fragment.PrePass

#if defined(ALPHA_TEST_DEPTH_PASS)
#include "alphaTestDepth.frag"
#else //ALPHA_TEST_DEPTH_PASS
#define USE_CUSTOM_TEXTURE_OMR
#include "prePass.frag"
#endif //ALPHA_TEST_DEPTH_PASS
#include "texturing.frag"

layout(location = ATTRIB_FREE_START + 0) flat in uint  _layer;
layout(location = ATTRIB_FREE_START + 1) flat in vec3  _variation;
layout(location = ATTRIB_FREE_START + 2)      in float _alphaFactor;
layout(location = ATTRIB_FREE_START + 3) flat in vec3  _groundBlend;

#if !defined(ALPHA_TEST_DEPTH_PASS)
#include "grassSurface.frag"
#endif //!ALPHA_TEST_DEPTH_PASS

#if defined(ALPHA_TEST_DEPTH_PASS)
void main() {
    // The distance fade thins coverage instead of moving the cutoff, which would shrink the blades.
    writeAlphaTestedDepth(alphaTestFade(alphaTestCoverage(texture(texDiffuse0, vec3(VAR._texCoord, _layer)).a), _alphaFactor));
}
#else //ALPHA_TEST_DEPTH_PASS
void main() {
    const float normalDerivativesSq = vertexNormalDerivativesSq();
    readGrassSurfaceMaps( VAR._texCoord );
    if (texture(texDiffuse0, vec3(VAR._texCoord, _layer)).a * _alphaFactor < ALPHA_DISCARD_THRESHOLD) {
        discard;
    }
    prepareGrassRootBlend(VAR._texCoord);
    const NodeMaterialData data = dvd_Materials[MATERIAL_IDX];
    writeGBuffer(grassNormalWV(), getRoughness(data, VAR._texCoord, 0.f, normalDerivativesSq));
}
#endif //ALPHA_TEST_DEPTH_PASS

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
