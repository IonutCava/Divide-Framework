--Compute

// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#if defined(CULL_TREES)
uniform float dvd_treeVisibilityDistance;
uniform uint dvd_treeInstanceCount;
// 1 when trees sway in this pass. Written into each visible draw entry's data.x.
uniform uint dvd_treeWindAnimated;

#   define MAX_INSTANCES MAX_TREE_INSTANCES
#   define Data treeData
#   define dvd_visibilityDistance dvd_treeVisibilityDistance
#   define dvd_instanceCount dvd_treeInstanceCount
#else
uniform vec4 dvd_grassExtents;
uniform float dvd_grassVisibilityDistance;
uniform uint dvd_grassInstanceCount;
// 0 disables the near-camera instance boost.
uniform float dvd_grassNearDensityRadius;

#   define MAX_INSTANCES MAX_GRASS_INSTANCES
#   define Data grassData
#   define Extents dvd_grassExtents
#   define dvd_visibilityDistance dvd_grassVisibilityDistance
#   define dvd_instanceCount dvd_grassInstanceCount
#endif

uniform vec3 dvd_cameraPosition;

#include "utility.cmn"
#include "frustumCulling.cmn"
#include "vegetationData.cmn"
#include "grassInstanceMetadata.cmn"
#include "sceneData.cmn"
#include "waterData.cmn"
#include "vegetationWind.cmn"
#include "vegetationCameraPush.cmn"
#include "vegetationDensity.cmn"
#if defined(OCCLUSION_PASS)
uniform mat4 dvd_occlusionViewProjection;
#define viewProjectionMatrix dvd_occlusionViewProjection
#include "HiZCullingAlgorithm.cmn"
#endif

vec3 rotate_vertex_position(vec3 position, vec4 q) {
    vec3 v = position.xyz;
    return v + 2.0f * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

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
uniform uvec4 dvd_treeRangeOffsets;
uniform uvec4 dvd_treeRangeCounts;
#define DrawData treeDrawData
#define VisibleCounts treeVisibleCounts
#else
#define DrawData grassDrawData
#define VisibleCounts grassVisibleCounts
#endif

shared uint s_sourceCount;
shared uint s_visibleCount;
shared uint s_duplicateCount;

// One workgroup per tree species or grass chunk. Occlusion recompacts the previous result in place.
void main(void) {
    const uint localIndex = gl_LocalInvocationIndex;
#if defined(CULL_TREES)
    const uint species = gl_WorkGroupID.x;
    const uint rangeOffset = dvd_treeRangeOffsets[species];
    const uint countIndex = (dvd_terrainChunkOffset * MAX_VEGETATION_TREE_MESHES) + species;
    const uint rangeCount = dvd_treeRangeCounts[species];
#else
    const uint rangeOffset = 0u;
    const uint countIndex = dvd_terrainChunkOffset;
    const uint rangeCount = dvd_grassInstanceCount;
#endif
    const uint drawBase = (dvd_terrainChunkOffset * MAX_INSTANCES) + rangeOffset;

    if (localIndex == 0u) {
#if defined(OCCLUSION_PASS)
        s_sourceCount = min(VisibleCounts[countIndex], rangeCount);
#else
        s_sourceCount = rangeCount;
#endif
        s_visibleCount = 0u;
    }
    barrier();
    const uint sourceCount = min(s_sourceCount, uint(MAX_INSTANCES) - min(rangeOffset, uint(MAX_INSTANCES)));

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
                const float radius = treeRadius + TREE_WIND_PADDING(treeRadius, length(dvd_windDetails.xz));
#else
                const float scale = abs(instance.positionAndScale.w);
                const vec4 extents = Extents * scale;
                const float windPadding = 0.075f * (3.f * abs(dvd_windDetails.x) + 1.5f * abs(dvd_windDetails.z) + 0.128f);
                const float radius = (extents.w + extents.w * windPadding + 0.5f + 0.25f * (1.f + scale)) * (1.f + grassCameraPushFactor()) + GRASS_NEAR_DENSITY_OFFSET;
#endif
                visible = !HiZCull(instance.positionAndScale.xyz, radius);
            }
#else
            instance = Data[drawBase + idx];
            if (!IsUnderWater(instance.positionAndScale.xyz)) {
#if defined(CULL_TREES)
                const float treeRadius = instance.data.y * abs(instance.positionAndScale.w);
                const float radius = treeRadius + TREE_WIND_PADDING(treeRadius, length(dvd_windDetails.xz));
                const vec3 positionW = instance.positionAndScale.xyz;
                const float dist = distance(positionW.xz, dvd_cameraPosition.xz);
                if (dvd_visibilityDistance > 0.f && dist <= dvd_visibilityDistance && SphereInFrustum(positionW, radius)) {
                    instance.data.x = float(dvd_treeWindAnimated);
                    instance.data.z = dist > (dvd_visibilityDistance * 0.33f) ? 2.0f : 1.0f;
                    visible = true;
                }
#else
                const vec4 extents = Extents * abs(instance.positionAndScale.w);
                const vec3 positionW = rotate_vertex_position(vec3(0.f, extents.y * 0.5f, 0.f), instance.orientationQuad) + instance.positionAndScale.xyz;
                const float dist = distance(positionW.xz, dvd_cameraPosition.xz);
                if (dvd_visibilityDistance > 0.f && dist <= dvd_visibilityDistance && SphereInFrustum(positionW, extents.w + (extents.w + extents.y * 0.5f) * grassCameraPushFactor())) {
                    instance.data.z = max(1.f - smoothstep(dvd_visibilityDistance * 0.85f, dvd_visibilityDistance * 0.995f, dist), 0.05f);
                    // Preserve the original modulo-3/modulo-4 colour variation after reordering.
                    instance.data.y = float(GRASS_PACK_METADATA(uint(getLoD(dist)), idx));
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
    uint visibleCount = s_visibleCount;
#if !defined(CULL_TREES) && !defined(OCCLUSION_PASS)
    if (localIndex == 0u) {
        s_duplicateCount = 0u;
    }
    // Make the compaction writes above visible to the duplicate pass that reads them below.
    memoryBarrierBuffer();
    barrier();
    // Fill the slots culling left empty with extra copies of grass near the camera. No extra storage.
    const uint headroom = sourceCount > visibleCount ? sourceCount - visibleCount : 0u;
    if (headroom > 0u && dvd_grassNearDensityRadius > 0.f) {
        for (uint idx = localIndex; idx < visibleCount; idx += WORK_GROUP_SIZE) {
            const VegetationData entry = DrawData[drawBase + idx];
            if (distance(entry.positionAndScale.xz, dvd_cameraPosition.xz) <= dvd_grassNearDensityRadius) {
                const float seed = dot(entry.positionAndScale.xz + float(dvd_terrainChunkOffset), vec2(12.9898f, 78.233f));
                const float hash = fract(sin(seed) * 43758.5453f);
                const float angle = hash * 6.2831853f;
                const float offsetDistance = 0.12f + 0.23f * fract(hash * 7.13f);
                const uint duplicateSlot = atomicAdd(s_duplicateCount, 1u);
                if (duplicateSlot < headroom) {
                    VegetationData copy = entry;
                    copy.positionAndScale.x += cos(angle) * offsetDistance;
                    copy.positionAndScale.z += sin(angle) * offsetDistance;
                    copy.positionAndScale.w *= 0.8f + 0.2f * fract(hash * 3.71f);
                    copy.orientationQuad = QuaternionDot(copy.orientationQuad, vec4(0.f, sin(angle * 0.5f), 0.f, cos(angle * 0.5f)));
                    DrawData[drawBase + visibleCount + duplicateSlot] = copy;
                }
            }
        }
    }
    barrier();
    visibleCount += min(s_duplicateCount, headroom);
#endif
    // Draws without a patched instance count still see the stale tail as culled.
    for (uint idx = visibleCount + localIndex; idx < sourceCount; idx += WORK_GROUP_SIZE) {
        DrawData[drawBase + idx].data.z = -1.f;
    }
    if (localIndex == 0u) {
        VisibleCounts[countIndex] = visibleCount;
    }
}
