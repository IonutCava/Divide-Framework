--Vertex

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "vbInputData.vert"
#define VEGETATION_TREE_DRAW
#include "vegetationData.cmn"
#include "lightingDefaults.vert"
#include "vegetationWind.cmn"
#include "windGust.cmn"
#include "vegetationCanopy.cmn"
#include "skyOpenness.cmn"
#include "valueNoise.cmn"

VegetationData TreeData(in uint instanceID) {
    return treeData[dvd_InstanceDataOffset + instanceID];
}

vec3 rotate_vertex_position(vec3 position, vec4 q) {
    const vec3 v = position.xyz;
    return v + 2.0f * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

#if !defined(VEGETATION_WIND_DISABLED)
// How trees answer the wind, from the terrain descriptor's <treeWind>. Vegetation defines them (TreeWindSettings):
// TREE_WIND_TRUNK:  x: lean, z: sway, as shares of the tree's height per unit of wind strength in a full gust.
//                   y: share of the lean left in a lull. w: sway frequency (Hz).
// TREE_WIND_CANOPY: x: branch bob, z: leaf flutter, as shares of the tree's height. yw: their frequencies (Hz).
// TREE_WIND_VARIETY: how much trees differ in stiffness and rhythm.

// Share of the sway and the branch bob left in a lull, and of the leaf flutter
#define TREE_WIND_LULL_SWAY 0.4f
#define TREE_WIND_LULL_FLUTTER 0.25f
// Height of an average tree in metres. Taller trees swing slower, as the square root of their height.
#define TREE_WIND_REFERENCE_HEIGHT 10.f
// Distances from the trunk's axis, as shares of the tree's height, between which wood gives way to canopy
#define TREE_WIND_CANOPY_START 0.02f
#define TREE_WIND_CANOPY_END 0.2f
// Radians the limbs' phase runs on across a tree's height sideways and from the lowest to the highest, so limbs on
// opposite sides and at different heights bob out of step
#define TREE_WIND_LIMB_SPREAD vec2(11.f, 7.f)
#define TREE_WIND_LIMB_RISE 5.f
// Radians of flutter phase per metre, so neighbouring leaves tremble out of step
#define TREE_WIND_LEAF_WAVE vec3(5.3f, 7.1f, 6.7f)

// How far the wind moves a vertex, given relative to the tree's root. The whole tree leans with the gust at its root
// and swings about that lean at its own slow rhythm, bending most at the top. Limbs bob on their own away from the
// trunk, and leaves tremble in the gusts.
vec3 treeWindOffset(in vec3 vertex, in vec3 rootW, in float treeHeight) {
    const vec2 wind = dvd_windDetails.xz;
    const vec2 across = vec2(-wind.y, wind.x);
    const float gust = windGustBroad(rootW.xz);

    // Trees stand metres apart, so a quarter-metre cell gives each its own hash
    const float treeSeed = hashCell(ivec2(floor(rootW.xz * 4.f)));
    const float stiffSeed = fract(treeSeed * 7.f);
    const float limp = mix(1.f - TREE_WIND_VARIETY, 1.f + TREE_WIND_VARIETY, stiffSeed);
    const float swayHz = TREE_WIND_TRUNK.w * mix(1.f + TREE_WIND_VARIETY, 1.f - TREE_WIND_VARIETY, stiffSeed) *
                         inversesqrt(max(treeHeight, 1.f) / TREE_WIND_REFERENCE_HEIGHT);
    const float excite = mix(TREE_WIND_LULL_SWAY, 1.f, gust);
    // Every beat runs on its own whole number of cycles per clock period (windPhase), so none of them skips when the
    // render clock starts again
    const float swayOffset = 2.f * M_PI * treeSeed;
    const float alongShare = TREE_WIND_TRUNK.x * limp * mix(TREE_WIND_TRUNK.y, 1.f, gust) +
                             TREE_WIND_TRUNK.z * excite * (0.65f * sin(windPhase(swayHz, swayOffset)) +
                                                           0.35f * sin(windPhase(0.618f * swayHz, 0.618f * swayOffset + 2.1f)));
    const float acrossShare = 0.5f * TREE_WIND_TRUNK.z * excite * sin(windPhase(0.83f * swayHz, 0.83f * swayOffset + 4.f * treeSeed));

    // The root stays put, the trunk barely moves and the crown sways most. The cull padding (dvd_treeWindPadding)
    // assumes no part moves further than the top.
    const float heightRatio = Saturate(vertex.y / treeHeight);
    vec2 offset = (wind * alongShare + across * acrossShare) * (heightRatio * heightRatio * heightRatio);

    const float canopy = smoothstep(TREE_WIND_CANOPY_START, TREE_WIND_CANOPY_END, length(vertex.xz) / treeHeight) * heightRatio;
    const float branchOffset = 2.f * M_PI * treeSeed + dot(vertex.xz, TREE_WIND_LIMB_SPREAD) / treeHeight + TREE_WIND_LIMB_RISE * heightRatio;
    const float branch = TREE_WIND_CANOPY.x * excite * canopy;
    const float leafOffset = dot(vertex, TREE_WIND_LEAF_WAVE);
    const float leaf = TREE_WIND_CANOPY.z * mix(TREE_WIND_LULL_FLUTTER, 1.f, gust) * canopy;
    // Two beats at an irrational ratio move each limb along, across and up the wind, so it never bobs like a
    // metronome. The leaves do the same at their own rate.
    const vec2 bob = sin(vec2(windPhase(TREE_WIND_CANOPY.y, branchOffset), windPhase(0.618f * TREE_WIND_CANOPY.y, 0.618f * branchOffset + 2.1f)));
    const vec2 tremble = sin(vec2(windPhase(TREE_WIND_CANOPY.w, leafOffset), windPhase(1.37f * TREE_WIND_CANOPY.w, 1.37f * leafOffset + 2.f)));
    offset += wind * (branch * (0.65f * bob.x + 0.35f * bob.y) + leaf * tremble.x) +
              across * (0.5f * branch * bob.y + leaf * tremble.y);
    const float lift = length(wind) * (0.6f * branch * (0.35f * bob.x - 0.65f * bob.y) + leaf * tremble.x * tremble.y);

    return vec3(offset.x, lift, offset.y) * treeHeight;
}
#endif //!VEGETATION_WIND_DISABLED

#if defined(ENABLE_VERTEX_OCCLUSION)
// vertex is upright and relative to the root, in the mesh units of the recorded cull radius and height.
float treeCanopyVisibility(in vec3 vertex, in float cullRadius, in float treeHeight)
{
    const float radius = TREE_CANOPY_RADIUS(cullRadius, treeHeight);
    const float axisRatio = length(vertex.xz) / radius;
    const float heightRatio = TREE_CANOPY_HEIGHT_RATIO(vertex.y, radius, treeHeight);
    const float coreDistance = TREE_CANOPY_CORE_DISTANCE(axisRatio, TREE_CANOPY_RISE(heightRatio));
#if defined(TREE_CANOPY_LEAVES)
    return TREE_CANOPY_VISIBILITY(coreDistance);
#else //TREE_CANOPY_LEAVES
    return TREE_WOOD_VISIBILITY(heightRatio, coreDistance);
#endif //TREE_CANOPY_LEAVES
}
#endif //ENABLE_VERTEX_OCCLUSION

#if defined(ENABLE_VERTEX_TINT)
#define TREE_LEAF_TINT_DEEP vec3(0.78f, 0.93f, 0.84f)
#define TREE_LEAF_TINT_FRESH vec3(1.24f, 1.08f, 0.68f)
#define TREE_LEAF_TINT_LIMB_SHARE 0.3f
#define TREE_LEAF_BRIGHTNESS vec2(0.85f, 1.1f)
#define TREE_BARK_BRIGHTNESS vec2(0.86f, 1.12f)
#define SOLID_TINT_COOL vec3(0.93f, 1.f, 1.05f)
#define SOLID_TINT_WARM vec3(1.14f, 1.f, 0.82f)
#define SOLID_BRIGHTNESS vec2(0.65f, 1.18f)

// One colour per plant or rock. The limbs of a crown differ a little too.
vec3 instanceTint(in vec3 vertex, in vec3 rootW, in float treeHeight, in bool isSolid)
{
    const float seed   = hashCell(ivec2(floor(rootW.xz * 4.f)));
    const float hue    = fract(seed * 13.f);
    const float bright = fract(seed * 29.f);
    if (isSolid) {
        return mix(SOLID_TINT_COOL, SOLID_TINT_WARM, hue) * mix(SOLID_BRIGHTNESS.x, SOLID_BRIGHTNESS.y, bright);
    }
#if defined(TREE_CANOPY_LEAVES)
    const float limb = 0.5f + 0.5f * sin(dot(vertex / treeHeight, vec3(9.f, 6.f, 7.f)) + 2.f * M_PI * seed);
    return mix(TREE_LEAF_TINT_DEEP, TREE_LEAF_TINT_FRESH, mix(hue, limb, TREE_LEAF_TINT_LIMB_SHARE)) *
           mix(TREE_LEAF_BRIGHTNESS.x, TREE_LEAF_BRIGHTNESS.y, bright);
#else //TREE_CANOPY_LEAVES
    return vec3(mix(TREE_BARK_BRIGHTNESS.x, TREE_BARK_BRIGHTNESS.y, bright));
#endif //TREE_CANOPY_LEAVES
}
#endif //ENABLE_VERTEX_TINT

#if defined(ENABLE_VERTEX_TRANSMISSION)
// vertex is upright and relative to the root, in the mesh units of the recorded cull radius and height.
float treeLeafTransmission(in vec3 vertex, in float cullRadius, in float treeHeight)
{
    const float radius = TREE_CANOPY_RADIUS(cullRadius, treeHeight);
    const float heightRatio = TREE_CANOPY_HEIGHT_RATIO(vertex.y, radius, treeHeight);
    return TREE_LEAF_TRANSMISSION(TREE_CANOPY_CORE_DISTANCE(length(vertex.xz) / radius, TREE_CANOPY_RISE(heightRatio)));
}
#endif //ENABLE_VERTEX_TRANSMISSION

#if defined(TREE_CANOPY_LEAVES) && !defined(SHADOW_PASS)
// Turns the leaf's normal towards the canopy's direction. vertex is upright and relative to the root, in mesh units.
void bendNormalToCanopy(in vec3 vertex, in float cullRadius, in float treeHeight)
{
    const float radius = TREE_CANOPY_RADIUS(cullRadius, treeHeight);
    const vec2 axisOffset = vertex.xz / radius;
    const float heightRatio = TREE_CANOPY_HEIGHT_RATIO(vertex.y, radius, treeHeight);
    const vec2 outward = TREE_CANOPY_DIRECTION_OUT(axisOffset);
    const vec3 direction = vec3(outward.x, TREE_CANOPY_DIRECTION_UP(heightRatio), outward.y);
    const float ownShare = TREE_CANOPY_NORMAL_OWN_SHARE(TREE_CANOPY_CORE_DISTANCE(length(axisOffset), TREE_CANOPY_RISE(heightRatio)));
    // The direction has no length at one point on the trunk axis, where the lift cancels the drop under the core. That
    // point is in the core, so the own normal stands in.
    const vec3 canopyWV = mat3(dvd_ViewMatrix) * (direction / max(length(direction), 1e-4f));
    // The card's own normal counts on the canopy's side, so the two cannot cancel. The canopy's direction stands in if
    // they ever do.
    const vec3 ownWV = TREE_CANOPY_NORMAL_TURNS(dot(VAR._normalWV, canopyWV), ownShare) ? -VAR._normalWV : VAR._normalWV;
    const vec3 blendedWV = mix(canopyWV, ownWV, ownShare);
    const vec3 normalWV = dot(blendedWV, blendedWV) > 1e-6f ? normalize(blendedWV) : canopyWV;
#if defined(COMPUTE_TBN)
    // The tangent frame follows the normal, so normal maps keep adding their detail around it
    const float handedness = dot(cross(VAR._tbnWV[2], VAR._tbnWV[0]), VAR._tbnWV[1]) < 0.f ? -1.f : 1.f;
    vec3 tangentWV = VAR._tbnWV[0] - dot(VAR._tbnWV[0], normalWV) * normalWV;
    if (dot(tangentWV, tangentWV) < 1e-12f) {
        tangentWV = cross(VAR._tbnWV[1], normalWV);
    }
    tangentWV = normalize(tangentWV);
    VAR._tbnWV = mat3(tangentWV, cross(normalWV, tangentWV) * handedness, normalWV);
#endif //COMPUTE_TBN
    VAR._normalWV = normalWV;
}
#endif //TREE_CANOPY_LEAVES && !SHADOW_PASS

// In metres. Expects dvd_Vertex turned but not yet scaled.
float heightAboveGround(in VegetationData data, in float scale)
{
    if (data.data.w > 0.f) {
        return dvd_Vertex.y * scale;
    }
    // Solids are modelled upright
    const vec3 up = rotate_vertex_position(vec3(0.f, 1.f, 0.f), data.orientationQuad);
    return (dot(dvd_Vertex.xyz, up) + data.data.w) * scale;
}

void main(void){

    const NodeTransformData nodeData = fetchInputData();
    VAR._LoDLevel = dvd_LoDLevel(nodeData);
    VAR._viewAttached = 0u;

    const VegetationData data = TreeData(VEGETATION_INSTANCE_INDEX);

    float scale = data.positionAndScale.w;
    const bool isCulled = data.data.z < 0.f;
    const uint swayBand = isCulled ? 3u : uint(data.data.z);
    const bool isSolid = data.data.w <= 0.f; // Rocks and fallen wood

#if defined(HAS_CULLING_OUT)
    gl_CullDistance[0] = isCulled ? -0.01f : 0.01f;
#else
    if (isCulled) {
        scale = 0.f;
    }
#endif


    dvd_Vertex.xyz = rotate_vertex_position(dvd_Vertex.xyz, data.orientationQuad);
#if defined(TREE_CANOPY_LEAVES) && !defined(SHADOW_PASS)
    const vec3 canopyVertex = dvd_Vertex.xyz;
#endif //TREE_CANOPY_LEAVES && !SHADOW_PASS
#if defined(ENABLE_VERTEX_OCCLUSION)
    const float crownCover = fract(data.data.x);
    const float crownShade = CROWN_SHADE_NOW(crownCover);
    // Taken where the leaf grows: before the scale that hides a culled instance and before the wind carries it off.
    if (isSolid) {
        VAR._vertexOcclusion = GROUND_CONTACT_OPENNESS(heightAboveGround(data, scale));
    } else {
        VAR._vertexOcclusion = treeCanopyVisibility(dvd_Vertex.xyz, data.data.y, data.data.w);
    }
    VAR._vertexOcclusion = DUSK_OPENNESS(VAR._vertexOcclusion, SKY_FILL(crownCover)) *
                           CANOPY_SHADE_OPENNESS(crownShade * CANOPY_SHADE_AT_HEIGHT(heightAboveGround(data, scale)));
#if defined(TREE_CANOPY_LEAVES)
    VAR._vertexSkyShare = mix(1.f, CANOPY_LEAF_SKY_SHARE, crownShade);
#else //TREE_CANOPY_LEAVES
    VAR._vertexSkyShare = mix(1.f, CANOPY_WOOD_SKY_SHARE, crownShade);
#endif //TREE_CANOPY_LEAVES
#endif //ENABLE_VERTEX_OCCLUSION
#if defined(ENABLE_VERTEX_TINT)
    VAR._vertexTint = instanceTint(dvd_Vertex.xyz, data.positionAndScale.xyz, data.data.w, isSolid);
#endif //ENABLE_VERTEX_TINT
#if defined(ENABLE_ANCHORED_POSITION)
    VAR._anchoredPosition = vec4( dvd_Vertex.xyz * scale + data.positionAndScale.xyz, heightAboveGround( data, scale ) );
#endif //ENABLE_ANCHORED_POSITION
#if defined(ENABLE_VERTEX_TRANSMISSION)
    VAR._vertexTransmission = isSolid ? 0.f : treeLeafTransmission(dvd_Vertex.xyz, data.data.y, data.data.w);
#endif //ENABLE_VERTEX_TRANSMISSION
    dvd_Vertex.xyz *= scale;
#if !defined(VEGETATION_WIND_DISABLED)
    if (TREE_WIND_ENABLED(data.data.x) && TREE_WIND_ANIMATED(swayBand, dvd_Vertex.y)) {
        dvd_Vertex.xyz += treeWindOffset(dvd_Vertex.xyz, data.positionAndScale.xyz, data.data.w * scale);
    }
#endif //!VEGETATION_WIND_DISABLED

    VAR._vertexW = (dvd_Vertex + vec4(data.positionAndScale.xyz, 0.0f));

    VAR._vertexWV = dvd_ViewMatrix * VAR._vertexW;

#if !defined(SHADOW_PASS)
    computeLightVectors(data.orientationQuad, vec3(scale));
#if defined(TREE_CANOPY_LEAVES)
    if (!isSolid) {
        bendNormalToCanopy(canopyVertex, data.data.y, data.data.w);
    }
#endif //TREE_CANOPY_LEAVES
    setClipPlanes();
#endif

    const vec4 clipPosition = dvd_ProjectionMatrix * VAR._vertexWV;
    gl_Position = clipPosition;
#if defined(HAS_VELOCITY)
    // STUBBED: TODO: Implement vegetation velocity support with previous instance and deformation state.
    VAR._prevVertexWVP = dvd_PrevViewProjectionMatrix * VAR._vertexW;
#endif //HAS_VELOCITY
}
