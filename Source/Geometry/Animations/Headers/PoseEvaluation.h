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

    /// Time inside the clip: wrapped when looping and clamped otherwise
    [[nodiscard]] D64 TimeInClip( const AnimationClip& clip, D64 timeSeconds, bool loop ) noexcept;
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

    /// One clip at one time, and how much of the pose it makes up
    struct PoseSource
    {
        /// Null if there is no clip
        const AnimationClip* _clip{ nullptr };
        /// One weight per joint, or nothing to cover the whole skeleton. Only valid while the owner of the mask leaves it alone.
        std::span<const F32> _jointWeights{};
        ClipCursor _cursor{};
        F32 _weight{ 0.f };
    };

    /// Replaces the pose below it by the combined weight of its two clips, and mixes them by their share of it
    struct PoseLayer
    {
        PoseSource _current{};
        PoseSource _previous{};
    };

    /// The pose of a stack of layers, the lowest one first, over the bind pose. The reference for buildSkinPalettes.glsl, which has
    /// to give the same result (decision 0012, D2).
    void EvaluateLayers( const Skeleton& skeleton, std::span<const PoseLayer> layers, std::span<JointTransform> localPoseOut ) noexcept;

    /// Evaluates a stack of layers down to its skin palette, and keeps the memory for the next one
    class PoseEvaluator
    {
    public:
        void evaluate( const Skeleton& skeleton, std::span<const PoseLayer> layers );
        /// The same for a pose that is already known, with one parent-relative transform per joint
        void evaluate( const Skeleton& skeleton, std::span<const JointTransform> localPose );

        /// Both are valid until the next evaluate call
        [[nodiscard]] std::span<const mat4<F32>> model()   const noexcept { return { _model.data(), _model.size() }; }
        [[nodiscard]] std::span<const mat4<F32>> palette() const noexcept { return { _palette.data(), _palette.size() }; }

    private:
        vector<mat4<F32>> _model;
        vector<mat4<F32>> _palette;
        vector<JointTransform> _local;
    };

} // namespace Divide::Animation

#endif //DVD_ANIMATION_POSE_EVALUATION_H_
