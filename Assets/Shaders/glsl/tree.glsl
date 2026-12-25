--Vertex

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "vbInputData.vert"
#define VEGETATION_TREE_DRAW
#include "vegetationData.cmn"
#include "lightingDefaults.vert"
#include "vegetationWind.cmn"
#include "vegetationCanopy.cmn"
#include "valueNoise.cmn"

VegetationData TreeData(in uint instanceID) {
    return treeData[dvd_InstanceDataOffset + instanceID];
}

vec3 rotate_vertex_position(vec3 position, vec4 q) {
    const vec3 v = position.xyz;
    return v + 2.0f * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

#if !defined(VEGETATION_WIND_DISABLED)
vec2 treeWindSway(in vec3 vertex, in vec3 rootW, in float treeHeight) {
    const float time = dvd_windDetails.w * MSToSeconds(dvd_GameTimeMS);
    const vec2 wind = dvd_windDetails.xz;
    const float gustPhase = time * TREE_WIND_GUST_RATE - dot(rootW.xz, wind) * TREE_WIND_GUST_WAVE;
    const float flutterPhase = time * TREE_WIND_FLUTTER_RATE + dot(vertex, vec3(1.f, 0.7f, 1.3f)) * (TREE_WIND_FLUTTER_WAVE / treeHeight);
    const vec2 sway = wind * TREE_WIND_ALONG(gustPhase, flutterPhase) + vec2(-wind.y, wind.x) * TREE_WIND_ACROSS(gustPhase);
    // The cull padding (TREE_WIND_PADDING) assumes the bend never exceeds the one at the tree's recorded height.
    return sway * (treeHeight * TREE_WIND_BEND(min(vertex.y / treeHeight, 1.f)));
}
#endif //!VEGETATION_WIND_DISABLED

#if defined(ENABLE_VERTEX_OCCLUSION)
// vertex is upright and relative to the root, in the mesh units of the recorded cull radius and height.
float treeCanopyVisibility(in vec3 vertex, in float cullRadius, in float treeHeight)
{
    const float axisRatio = length(vertex.xz) / TREE_CANOPY_RADIUS(cullRadius, treeHeight);
    const float heightRatio = vertex.y / treeHeight;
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

// One colour per tree. The limbs of a crown differ a little too.
vec3 treeTint(in vec3 vertex, in vec3 rootW, in float treeHeight)
{
    const float seed   = hashCell(ivec2(floor(rootW.xz * 4.f)));
    const float bright = fract(seed * 29.f);
#if defined(TREE_CANOPY_LEAVES)
    const float hue  = fract(seed * 13.f);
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
    const float axisRatio = length(vertex.xz) / TREE_CANOPY_RADIUS(cullRadius, treeHeight);
    return TREE_LEAF_TRANSMISSION(TREE_CANOPY_CORE_DISTANCE(axisRatio, TREE_CANOPY_RISE(vertex.y / treeHeight)));
}
#endif //ENABLE_VERTEX_TRANSMISSION

#if defined(TREE_CANOPY_LEAVES) && !defined(SHADOW_PASS)
// Turns the leaf's normal towards the canopy's direction. vertex is upright and relative to the root, in mesh units.
void bendNormalToCanopy(in vec3 vertex, in float cullRadius, in float treeHeight)
{
    const vec2 axisOffset = vertex.xz / TREE_CANOPY_RADIUS(cullRadius, treeHeight);
    const float heightRatio = vertex.y / treeHeight;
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


    dvd_Vertex.xyz = rotate_vertex_position(dvd_Vertex.xyz, data.orientationQuad);
#if defined(TREE_CANOPY_LEAVES) && !defined(SHADOW_PASS)
    const vec3 canopyVertex = dvd_Vertex.xyz;
#endif //TREE_CANOPY_LEAVES && !SHADOW_PASS
#if defined(ENABLE_VERTEX_OCCLUSION)
    // Taken where the leaf grows: before the scale that hides a culled instance and before the wind carries it off.
    VAR._vertexOcclusion = treeCanopyVisibility(dvd_Vertex.xyz, data.data.y, data.data.w);
#endif //ENABLE_VERTEX_OCCLUSION
#if defined(ENABLE_VERTEX_TINT)
    VAR._vertexTint = treeTint(dvd_Vertex.xyz, data.positionAndScale.xyz, data.data.w);
#endif //ENABLE_VERTEX_TINT
#if defined(ENABLE_VERTEX_TRANSMISSION)
    VAR._vertexTransmission = treeLeafTransmission(dvd_Vertex.xyz, data.data.y, data.data.w);
#endif //ENABLE_VERTEX_TRANSMISSION
    dvd_Vertex.xyz *= scale;
#if !defined(VEGETATION_WIND_DISABLED)
    if (TREE_WIND_ENABLED(data.data.x) && TREE_WIND_ANIMATED(swayBand, dvd_Vertex.y)) {
        dvd_Vertex.xz += treeWindSway(dvd_Vertex.xyz, data.positionAndScale.xyz, data.data.w * scale);
    }
#endif //!VEGETATION_WIND_DISABLED

    VAR._vertexW = (dvd_Vertex + vec4(data.positionAndScale.xyz, 0.0f));

    VAR._vertexWV = dvd_ViewMatrix * VAR._vertexW;

#if !defined(SHADOW_PASS)
    computeLightVectors(data.orientationQuad, vec3(scale));
#if defined(TREE_CANOPY_LEAVES)
    bendNormalToCanopy(canopyVertex, data.data.y, data.data.w);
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
