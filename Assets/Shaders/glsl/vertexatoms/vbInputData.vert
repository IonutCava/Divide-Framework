#ifndef _VB_INPUT_DATA_VERT_
#define _VB_INPUT_DATA_VERT_

#include "vertexDefault.vert"
#include "nodeBufferedInput.cmn"
#include "depthConvention.cmn"
#if defined(USE_GPU_SKINNING)
#include "boneTransforms.vert"
#endif // USE_GPU_SKINNING

#define UnpackVec3(VAL) (2.f * fract(vec3(1.f, 256.f, 65536.f) * VAL) - 1.f)

NodeTransformData fetchInputData()
{
    ComputeIndirectionData();
    const NodeTransformData nodeData = dvd_Transforms[TRANSFORM_IDX];

#if defined(HAS_TEXCOORD_ATTRIBUTE)
    VAR._texCoord = inTexCoordData;
#else //HAS_TEXCOORD_ATTRIBUTE
    VAR._texCoord = vec2(0, 0);
#endif //HAS_TEXCOORD_ATTRIBUTE

#if defined(HAS_POSITION_ATTRIBUTE)
    dvd_Vertex = vec4(inVertexData, 1.f);
#else //HAS_POSITION_ATTRIBUTE
    dvd_Vertex = vec4(0.f, 0.f, 0.f, 1.f);
#endif //HAS_POSITION_ATTRIBUTE

#if defined(HAS_NORMAL_ATTRIBUTE)
    dvd_Normal = UnpackVec3(inNormalData);
#else //HAS_NORMAL_ATTRIBUTE
    dvd_Normal = vec3(0.f, 0.f, 1.f);
#endif //HAS_NORMAL_ATTRIBUTE

#if defined(ENABLE_TBN)
#if defined(HAS_TANGENT_ATTRIBUTE)
    // The magnitude is the packed tangent. The sign bit is the bitangent handedness (VertexBuffer::modifyTangentValue).
    dvd_Tangent = UnpackVec3(abs(inTangentData));
    dvd_TangentSign = floatBitsToInt(inTangentData) < 0 ? -1.f : 1.f;
#else //HAS_TANGENT_ATTRIBUTE
    dvd_Tangent = vec3(1.f, 0.f, 0.f);
    dvd_TangentSign = 1.f;
#endif //HAS_TANGENT_ATTRIBUTE
#endif //ENABLE_TBN
#if !defined(DEPTH_PASS)
#if defined(HAS_COLOR_ATTRIBUTE)
    dvd_Colour = inColourData;
#else //HAS_COLOR_ATTRIBUTE
    dvd_Colour = vec4(1.f);
#endif //HAS_COLOR_ATTRIBUTE
#endif //!DEPTH_PASS && HAS_COLOR_ATTRIBUTE
#if defined(USE_SECOND_UV)
    VAR._texCoord1 = inTexCoord1Data;
#endif //USE_SECOND_UV
#if defined(USE_VERTEX_COLOUR)
    // Depth passes read it too: its alpha cuts and blends like the material's
    VAR._vertexColour = inColourData;
#endif //USE_VERTEX_COLOUR

#if defined(USE_GPU_SKINNING)

#if defined(HAS_BONE_WEIGHT_ATTRIBUTE)
    dvd_BoneWeight = inBoneWeightData;
#else //HAS_BONE_WEIGHT_ATTRIBUTE
    dvd_BoneWeight = vec4(0.0);
#endif //HAS_BONE_WEIGHT_ATTRIBUTE

#if defined(HAS_BONE_INDICE_ATTRIBUTE) 
    const uint boneCount = dvd_BoneCount( nodeData ); 
    const uint dvd_CurrentAnimationFrame = dvd_AnimationFrame( nodeData );
    const uint dvd_PreviousAnimationFrame = dvd_CurrentAnimationFrame > 0 ? dvd_CurrentAnimationFrame - 1 : 0;
    dvd_CurrentAnimationOffset  = (boneCount * dvd_CurrentAnimationFrame); 
    dvd_PreviousAnimationOffset = (boneCount * dvd_PreviousAnimationFrame);
    dvd_BoneIndices = inBoneIndiceData;
#else //HAS_BONE_INDICE_ATTRIBUTE
    dvd_CurrentAnimationOffset = 0u;
    dvd_PreviousAnimationOffset = 0u; 
    dvd_BoneIndices = uvec4(0);
#endif //HAS_BONE_INDICE_ATTRIBUTE

    applyBoneTransforms( dvd_CurrentAnimationOffset );
#endif //USE_GPU_SKINNING

    return nodeData;
}

vec4 computeData(in NodeTransformData data)
{
    VAR._LoDLevel  = dvd_LoDLevel(data);
    VAR._SelectionFlag = dvd_SelectionFlag(data);
    VAR._vertexW   = Transform(dvd_Vertex, data._transform);
    VAR._vertexWV  = dvd_ViewMatrix * VAR._vertexW;

#if defined(HAS_VELOCITY)
#if defined(HAS_POSITION_ATTRIBUTE)
    vec4 inputVertex = vec4( inVertexData, 1.f );
#else //HAS_POSITION_ATTRIBUTE
    vec4 inputVertex = vec4( 0.f, 0.f, 0.f, 1.f );
#endif //HAS_POSITION_ATTRIBUTE

#if defined(USE_GPU_SKINNING)
    inputVertex = applyBoneTransforms( inputVertex, dvd_PreviousAnimationOffset );
#endif //USE_GPU_SKINNING

    VAR._prevVertexWVP = dvd_PrevViewProjectionMatrix * Transform(inputVertex, data._prevTransform);
#endif //HAS_VELOCITY

    vec4 clipPosition = dvd_ProjectionMatrix * VAR._vertexWV;
    const float viewProjectionScale = data._transform._position.w;
    if (viewProjectionScale > 0.f)
    {
        VAR._SelectionFlag |= VIEW_ATTACHED_FLAG;
#if defined(HAS_VELOCITY)
        // The node moves with the screen, so it has no velocity there. Its stored transform can also be from long before.
        VAR._prevVertexWVP = clipPosition;
#endif //HAS_VELOCITY
        clipPosition.xy *= viewProjectionScale;
        clipPosition.z = VIEW_ATTACHED_CLIP_Z(clipPosition.w);
    }
    return clipPosition;
}

#endif //_VB_INPUT_DATA_VERT_
