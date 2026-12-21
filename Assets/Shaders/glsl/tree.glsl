--Vertex

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "vbInputData.vert"
#define VEGETATION_TREE_DRAW
#include "vegetationData.cmn"
#include "lightingDefaults.vert"
#include "vegetationWind.cmn"
#include "windGust.cmn"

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

void main(void){

    const NodeTransformData nodeData = fetchInputData();
    VAR._SelectionFlag = dvd_SelectionFlag(nodeData);
    VAR._LoDLevel = dvd_LoDLevel(nodeData);

    const VegetationData data = TreeData(VEGETATION_INSTANCE_INDEX);

    float scale = data.positionAndScale.w;
    const bool isCulled = data.data.z < 0.f;
    const uint swayBand = isCulled ? 3u : uint(data.data.z);

#if defined(HAS_CULLING_OUT)
    gl_CullDistance[0] = isCulled ? -0.01f : 0.01f;
#else
    if (isCulled) {
        scale = 0.f;
    }
#endif


    dvd_Vertex.xyz = rotate_vertex_position(dvd_Vertex.xyz * scale, data.orientationQuad);
#if !defined(VEGETATION_WIND_DISABLED)
    if (TREE_WIND_ENABLED(data.data.x) && TREE_WIND_ANIMATED(swayBand, dvd_Vertex.y)) {
        dvd_Vertex.xyz += treeWindOffset(dvd_Vertex.xyz, data.positionAndScale.xyz, data.data.w * scale);
    }
#endif //!VEGETATION_WIND_DISABLED

    VAR._vertexW = (dvd_Vertex + vec4(data.positionAndScale.xyz, 0.0f));

    VAR._vertexWV = dvd_ViewMatrix * VAR._vertexW;

#if !defined(SHADOW_PASS)
    computeLightVectors(data.orientationQuad, vec3(scale));
    setClipPlanes();
#endif

    const vec4 clipPosition = dvd_ProjectionMatrix * VAR._vertexWV;
    gl_Position = clipPosition;
#if defined(HAS_VELOCITY)
    // STUBBED: TODO: Implement vegetation velocity support with previous instance and deformation state.
    VAR._prevVertexWVP = dvd_PrevViewProjectionMatrix * VAR._vertexW;
#endif //HAS_VELOCITY
}
