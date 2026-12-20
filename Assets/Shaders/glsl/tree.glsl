--Vertex

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "vbInputData.vert"
#define VEGETATION_TREE_DRAW
#include "vegetationData.cmn"
#include "lightingDefaults.vert"
#include "vegetationWind.cmn"
#include "vegetationCanopy.cmn"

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
    return TREE_CANOPY_VISIBILITY(TREE_CANOPY_CORE_DISTANCE(axisRatio, TREE_CANOPY_RISE(vertex.y / treeHeight)));
}
#endif //ENABLE_VERTEX_OCCLUSION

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
#if defined(ENABLE_VERTEX_OCCLUSION)
    // Taken where the leaf grows: before the scale that hides a culled instance and before the wind carries it off.
    VAR._vertexOcclusion = treeCanopyVisibility(dvd_Vertex.xyz, data.data.y, data.data.w);
#endif //ENABLE_VERTEX_OCCLUSION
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
    setClipPlanes();
#endif

    const vec4 clipPosition = dvd_ProjectionMatrix * VAR._vertexWV;
    gl_Position = clipPosition;
#if defined(HAS_VELOCITY)
    // STUBBED: TODO: Implement vegetation velocity support with previous instance and deformation state.
    VAR._prevVertexWVP = dvd_PrevViewProjectionMatrix * VAR._vertexW;
#endif //HAS_VELOCITY
}
