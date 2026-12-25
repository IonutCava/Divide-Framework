--Compute

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#if defined(CULL_TREES)
uniform float dvd_treeVisibilityDistance;
uniform uint dvd_treeInstanceCount;
// 1 for each species that sways in this pass, four to a vector. Written into the whole part of each visible draw
// entry's data.x.
uniform uvec4 dvd_treeWindAnimated[TREE_RANGE_VECTORS];
// The distance each species is drawn to, four to a vector: dvd_treeVisibilityDistance or a nearer one of its own
uniform vec4 dvd_treeMeshDistances[TREE_RANGE_VECTORS];
// Furthest the wind moves any part of a tree, as a share of its cull radius per unit of wind strength
uniform float dvd_treeWindPadding;

#   define Data treeData
#   define dvd_visibilityDistance dvd_treeVisibilityDistance
#   define dvd_instanceCount dvd_treeInstanceCount
#else
uniform vec4 dvd_grassExtents;
uniform float dvd_grassVisibilityDistance;
uniform uint dvd_grassInstanceCount;
// The chunk's first entry in the grass buffers. Chunks are packed end to end, each as long as the clumps it placed.
uniform uint dvd_grassChunkBase;
// Largest turn the wind gives a blade's surface, in radians per unit of wind strength
uniform float dvd_grassWindMaxTurn;

#   define Data grassData
#   define Extents dvd_grassExtents
#   define dvd_visibilityDistance dvd_grassVisibilityDistance
#   define dvd_instanceCount dvd_grassInstanceCount
#endif

uniform vec3 dvd_cameraPosition;

#include "frustumCulling.cmn"
#include "vegetationData.cmn"
#include "sceneData.cmn"
#include "waterData.cmn"
#include "vegetationWind.cmn"
#if !defined(CULL_TREES)
#include "grassSlope.cmn"
#endif //!CULL_TREES
#include "vegetationCameraPush.cmn"
#if defined(OCCLUSION_PASS)
uniform mat4 dvd_occlusionViewProjection;
#define viewProjectionMatrix dvd_occlusionViewProjection
#include "HiZCullingAlgorithm.cmn"
#endif

vec3 rotate_vertex_position(vec3 position, vec4 q) {
    vec3 v = position.xyz;
    return v + 2.0f * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

#if !defined(CULL_TREES)
// How far grass.glsl's bend moves a clump's vertices, as a fraction of their distance from the root. The sway and the
// camera push each turn the blade's surface by no more than their largest turn; padding for them in turn covers both.
// Clumps past the bending LoDs only bow with the wind.
float grassBendReach(in float lod, in float dist) {
    const float windTurn = dvd_grassWindMaxTurn * length(dvd_windDetails.xz);
    if (!GRASS_LOD_BENDS(uint(lod))) {
        return GRASS_BEND_REACH(windTurn);
    }
    return (1.f + GRASS_BEND_REACH(windTurn + GRASS_VIEW_LEAN(dist))) * (1.f + grassCameraPushFactor()) - 1.f;
}
#endif //!CULL_TREES

float getLoD(in float dist) {
    if (dist < dvd_visibilityDistance * 0.15f) {
        return 0.f;
    } else if (dist < dvd_visibilityDistance * 0.35f) {
        return 1.f;
    } else if (dist < dvd_visibilityDistance * 0.85f) {
        return 2.f;
    }

    return 3.f;
}

layout(local_size_x = WORK_GROUP_SIZE) in;

#if defined(CULL_TREES)
// Each species' first entry in its chunk's tree buffers and its number of trees, four species to a vector
uniform uvec4 dvd_treeRangeOffsets[TREE_RANGE_VECTORS];
uniform uvec4 dvd_treeRangeCounts[TREE_RANGE_VECTORS];
#define DrawData treeDrawData
#define VisibleCounts treeVisibleCounts
#else
#define DrawData grassDrawData
#define VisibleCounts grassVisibleCounts
#endif

shared uint s_sourceCount;
shared uint s_visibleCount;

// One workgroup per tree species or grass chunk. Occlusion recompacts the previous result in place.
void main(void) {
    const uint localIndex = gl_LocalInvocationIndex;
#if defined(CULL_TREES)
    const uint species = gl_WorkGroupID.x;
    const uint rangeOffset = dvd_treeRangeOffsets[species / 4u][species % 4u];
    const uint countIndex = (dvd_terrainChunkOffset * MAX_VEGETATION_TREE_MESHES) + species;
    const uint rangeCount = dvd_treeRangeCounts[species / 4u][species % 4u];
    const float speciesDistance = dvd_treeMeshDistances[species / 4u][species % 4u];
    // Every chunk owns MAX_TREE_INSTANCES entries
    const uint drawBase = (dvd_terrainChunkOffset * MAX_TREE_INSTANCES) + rangeOffset;
    const uint capacity = uint(MAX_TREE_INSTANCES) - min(rangeOffset, uint(MAX_TREE_INSTANCES));
#else
    const uint countIndex = dvd_terrainChunkOffset;
    const uint rangeCount = dvd_grassInstanceCount;
    const uint drawBase = dvd_grassChunkBase;
    const uint capacity = rangeCount;
#endif

    if (localIndex == 0u) {
#if defined(OCCLUSION_PASS)
        s_sourceCount = min(VisibleCounts[countIndex], rangeCount);
#else
        s_sourceCount = rangeCount;
#endif
        s_visibleCount = 0u;
    }
    barrier();
    const uint sourceCount = min(s_sourceCount, capacity);

    for (uint roundBase = 0u; roundBase < sourceCount; roundBase += WORK_GROUP_SIZE) {
        const uint idx = roundBase + localIndex;
        bool visible = false;
        VegetationData instance;
        if (idx < sourceCount) {
#if defined(OCCLUSION_PASS)
            instance = DrawData[drawBase + idx];
            if (instance.data.z >= 0.f) {
#if defined(CULL_TREES)
                const float treeRadius = instance.data.y * abs(instance.positionAndScale.w);
                const float radius = treeRadius * (1.f + dvd_treeWindPadding * length(dvd_windDetails.xz));
#else
                const float scale = abs(instance.positionAndScale.w);
                vec4 extents = Extents * scale;
                extents.w *= grassUprightReach(rotate_vertex_position(vec3(0.f, 1.f, 0.f), instance.orientationQuad));
                // The first cull wrote the clump's LoD and camera distance
                const float radius = (extents.w + 0.5f + 0.25f * (1.f + scale)) * (1.f + grassBendReach(instance.data.y, instance.data.w));
#endif
                visible = !HiZCull(instance.positionAndScale.xyz, radius);
            }
#else
            instance = Data[drawBase + idx];
#if defined(CULL_TREES)
            const vec3 waterTestPos = instance.positionAndScale.xyz + vec3(0.f, instance.data.z * instance.positionAndScale.w, 0.f);
#else
            const vec3 waterTestPos = instance.positionAndScale.xyz;
#endif
            if (!IsUnderWater(waterTestPos)) {
#if defined(CULL_TREES)
                const float treeRadius = instance.data.y * abs(instance.positionAndScale.w);
                const float radius = treeRadius * (1.f + dvd_treeWindPadding * length(dvd_windDetails.xz));
                const vec3 positionW = instance.positionAndScale.xyz;
                const float dist = distance(positionW.xz, dvd_cameraPosition.xz);
                if (speciesDistance > 0.f && dist <= speciesDistance && SphereInFrustum(positionW, radius)) {
                    instance.data.x = float(dvd_treeWindAnimated[species / 4u][species % 4u]) + fract(instance.data.x);
                    // A species that ends before the others do grows out of the ground there instead of popping up
                    if (speciesDistance < dvd_visibilityDistance) {
                        instance.positionAndScale.w *= 1.f - smoothstep(speciesDistance * 0.8f, speciesDistance, dist);
                    }
                    instance.data.z = dist > (dvd_visibilityDistance * 0.33f) ? 2.0f : 1.0f;
                    visible = true;
                }
#else
                vec4 extents = Extents * abs(instance.positionAndScale.w);
                const vec3 axis = rotate_vertex_position(vec3(0.f, 1.f, 0.f), instance.orientationQuad);
                extents.w *= grassUprightReach(axis);
                const vec3 positionW = instance.positionAndScale.xyz + grassGrowthDirection(axis) * (extents.y * 0.5f);
                const float dist = distance(positionW.xz, dvd_cameraPosition.xz);
                const float lod = getLoD(dist);
                const float bendReach = grassBendReach(lod, dist);
                if (dvd_visibilityDistance > 0.f && dist <= dvd_visibilityDistance && SphereInFrustum(positionW, extents.w + (extents.w + extents.y * 0.5f) * bendReach)) {
                    instance.data.z = max(1.f - smoothstep(dvd_visibilityDistance * 0.85f, dvd_visibilityDistance * 0.995f, dist), 0.05f);
                    instance.data.y = lod;
                    instance.data.w = dist;
                    visible = true;
                }
#endif
            }
#endif
        }

        uint slot = 0u;
        if (visible) {
            slot = atomicAdd(s_visibleCount, 1u);
        }
        // Every read of this round completes before any write. Slots never pass the end of this round,
        // so later rounds only read entries that have not been overwritten.
        barrier();
        if (visible) {
            DrawData[drawBase + slot] = instance;
        }
    }

    barrier();
    const uint visibleCount = s_visibleCount;
    // Draws without a patched instance count still see the stale tail as culled.
    for (uint idx = visibleCount + localIndex; idx < sourceCount; idx += WORK_GROUP_SIZE) {
        DrawData[drawBase + idx].data.z = -1.f;
    }
    if (localIndex == 0u) {
        VisibleCounts[countIndex] = visibleCount;
    }
}
