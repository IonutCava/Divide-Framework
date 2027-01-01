--Compute

// Copyright (c) 2026 DIVIDE-Studio

// Skins whole meshes into the pool that every pass draws from (SkinnedVertexPool.h).
// One dispatch handles one mesh: x covers its vertices and y the poses it is needed in.

#define FIRST_JOB    uint(PushData0[0].x + 0.5f)
#define VERTEX_COUNT uint(PushData0[0].y + 0.5f)

// Position, packed normal, packed tangent, bone weights and bone indices. Matches SourceVertex in SkinnedVertexPool.cpp.
#define SOURCE_VERTEX_SIZE 7u

#define SKINNED_VERTEX_ACCESS ACCESS_W
#include "skinnedVertices.cmn"

DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_BATCH, SKIN_SOURCE_VERTICES, std430) COMP_ONLY_R buffer dvd_SkinSourceBlock
{
    uint dvd_SkinSource[];
};

// x = palette offset, y = first vertex in the pool
DESCRIPTOR_SET_RESOURCE_LAYOUT(PER_DRAW, SSBO_0, std430) COMP_ONLY_R buffer dvd_SkinningJobBlock
{
    uvec2 dvd_SkinningJobs[];
};

// boneTransforms.vert works on the same globals as in a vertex shader
#undef HAS_NORMAL_ATTRIBUTE
#undef HAS_TANGENT_ATTRIBUTE
#undef ENABLE_TBN
#define HAS_NORMAL_ATTRIBUTE
#define HAS_TANGENT_ATTRIBUTE
#define ENABLE_TBN

vec4 dvd_Vertex;
vec3 dvd_Normal;
vec3 dvd_Tangent;
float dvd_TangentSign;
vec4 dvd_BoneWeight;
uvec4 dvd_BoneIndices;

#include "boneTransforms.vert"

layout(local_size_x = WORK_GROUP_SIZE) in;
void main()
{
    const uint vertexIndex = gl_GlobalInvocationID.x;
    if (vertexIndex >= VERTEX_COUNT)
    {
        return;
    }

    const uint source = vertexIndex * SOURCE_VERTEX_SIZE;
    const uint indices = dvd_SkinSource[source + 6u];

    dvd_Vertex      = vec4(uintBitsToFloat(uvec3(dvd_SkinSource[source], dvd_SkinSource[source + 1u], dvd_SkinSource[source + 2u])), 1.f);
    dvd_Normal      = UnpackVec3(uintBitsToFloat(dvd_SkinSource[source + 3u]));
    // The sign is the bitangent handedness, which draws read from the vertex attribute. Only what the pose does to it is stored.
    dvd_TangentSign = 1.f;
    dvd_Tangent     = UnpackVec3(abs(uintBitsToFloat(dvd_SkinSource[source + 4u])));
    dvd_BoneWeight  = unpackUnorm4x8(dvd_SkinSource[source + 5u]);
    dvd_BoneIndices = uvec4(indices, indices >> 8u, indices >> 16u, indices >> 24u) & 0xFFu;

    const uvec2 job = dvd_SkinningJobs[FIRST_JOB + gl_WorkGroupID.y];
    applyBoneTransforms(job.x);
    // A vertex without bone weights ends up with no normal and no tangent, which cannot be packed
    if (!(dot(dvd_Normal, dvd_Normal) > 0.f))
    {
        dvd_Normal = WORLD_Y_AXIS;
    }
    if (!(dot(dvd_Tangent, dvd_Tangent) > 0.f))
    {
        dvd_Tangent = WORLD_X_AXIS;
    }

    const uint target = job.y + vertexIndex;
    const uint firstPositionWord = SKINNED_POSITION_WORD(target);
    const uvec3 position = floatBitsToUint(dvd_Vertex.xyz);
    dvd_SkinnedVertices[firstPositionWord]      = position.x;
    dvd_SkinnedVertices[firstPositionWord + 1u] = position.y;
    dvd_SkinnedVertices[firstPositionWord + 2u] = position.z;
    dvd_SkinnedVertices[SKINNED_TANGENT_FRAME_WORD(target)] = packTangentFrame(dvd_Normal, dvd_Tangent, dvd_TangentSign);
}
