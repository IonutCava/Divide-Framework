// Copyright (c) 2026 DIVIDE-Studio

#ifndef _SKINNED_VERTEX_INPUT_VERT_
#define _SKINNED_VERTEX_INPUT_VERT_

#include "skinnedVertices.cmn"

vec3 readSkinnedPosition(in uint vertexIndex)
{
    const uint first = SKINNED_POSITION_WORD(vertexIndex);
    return uintBitsToFloat(uvec3(dvd_SkinnedVertices[first], dvd_SkinnedVertices[first + 1u], dvd_SkinnedVertices[first + 2u]));
}

// Replaces what applyBoneTransforms would calculate, under the same conditions
void readSkinnedVertex(in uint vertexIndex)
{
    dvd_Vertex = vec4(readSkinnedPosition(vertexIndex), 1.f);

#if (!defined(DEPTH_PASS) || (defined(PRE_PASS) && defined(MAIN_DISPLAY_PASS))) && defined(HAS_NORMAL_ATTRIBUTE)
    const uint tangentFrame = dvd_SkinnedVertices[SKINNED_TANGENT_FRAME_WORD(vertexIndex)];
    dvd_Normal = unpackTangentFrameNormal(tangentFrame);

#if defined(ENABLE_TBN) && defined(HAS_TANGENT_ATTRIBUTE)
    dvd_Tangent = unpackTangentFrameTangent(tangentFrame, dvd_Normal);
    dvd_TangentSign *= unpackTangentFrameSign(tangentFrame);
#endif //ENABLE_TBN && HAS_TANGENT_ATTRIBUTE

#endif //(!DEPTH_PASS || (PRE_PASS && MAIN_DISPLAY_PASS)) && HAS_NORMAL_ATTRIBUTE
}

#endif //_SKINNED_VERTEX_INPUT_VERT_
