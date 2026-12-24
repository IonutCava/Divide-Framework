// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_POSE_EVALUATION_H_
#define DVD_ANIMATION_POSE_EVALUATION_H_

#include "AnimationClip.h"

namespace Divide::Animation
{
    /// Lerp for translation and scale, normalized lerp on the shorter arc for rotation
    [[nodiscard]] JointTransform Interpolate( const JointTransform& a, const JointTransform& b, F32 weight ) noexcept;

    /// Where a time falls between two samples of a clip
    struct ClipCursor
    {
        U32 _from{ 0u };
        U32 _to{ 0u };
        F32 _weight{ 0.f };
    };

    /// Wraps the time when looping and clamps it otherwise. Pass the mirrored time for reverse playback.
    [[nodiscard]] ClipCursor LocateTime( const AnimationClip& clip, D64 timeSeconds, bool loop ) noexcept;
    [[nodiscard]] JointTransform SampleJoint( const AnimationClip& clip, const ClipCursor& cursor, size_t joint ) noexcept;

    /// Wraps the time when looping and clamps it otherwise. Pass the mirrored time for reverse playback.
    void SampleClip( const AnimationClip& clip, D64 timeSeconds, bool loop, std::span<JointTransform> poseOut ) noexcept;

    /// weight 0 gives a, weight 1 gives b
    void BlendPoses( std::span<const JointTransform> a, std::span<const JointTransform> b, F32 weight, std::span<JointTransform> poseOut ) noexcept;
    /// Per-joint weights, for example an IK or ragdoll stage fading in on part of the skeleton
    void BlendPoses( std::span<const JointTransform> a, std::span<const JointTransform> b, std::span<const F32> jointWeights, std::span<JointTransform> poseOut ) noexcept;

    /// Recomputes the model transforms of joints firstJoint and later. Model transforms of earlier joints must be current.
    /// Joints are parent-first, so a stage that edits one joint's local transform can pass that joint.
    void LocalToModel( const Skeleton& skeleton, std::span<const JointTransform> localPose, std::span<mat4<F32>> modelOut, JointIndex firstJoint = 0u ) noexcept;

    /// The inverse of LocalToModel, for stages that produce model transforms, such as ragdoll bodies.
    /// Returns false if any joint's transform has shear that a joint transform cannot hold.
    [[nodiscard]] bool ModelToLocal( const Skeleton& skeleton, std::span<const mat4<F32>> model, std::span<JointTransform> localPoseOut ) noexcept;

    /// An unused palette entry gets the identity matrix
    void BuildSkinPalette( const Skeleton& skeleton, std::span<const mat4<F32>> model, std::span<mat4<F32>> paletteOut ) noexcept;

} // namespace Divide::Animation

#endif //DVD_ANIMATION_POSE_EVALUATION_H_
