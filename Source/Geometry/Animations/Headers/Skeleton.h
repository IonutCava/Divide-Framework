// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_SKELETON_H_
#define DVD_ANIMATION_SKELETON_H_

#include "Bone.h"

namespace Divide::Animation
{
    using JointIndex = U16;
    constexpr JointIndex INVALID_JOINT = U16_MAX;

    /// Parent-relative unless a function name says otherwise
    struct JointTransform
    {
        quatf  _rotation{};
        float3 _translation{ 0.f };
        float3 _scale{ 1.f };
    };

    /// Full-precision normalization. quatf::normalize uses an approximate reciprocal square root, and its error compounds along joint chains.
    [[nodiscard]] quatf NormalizedRotation( const quatf& rotation ) noexcept;

    /// Builds the engine matrix that applies scale, then rotation, then translation
    [[nodiscard]] mat4<F32> ToMatrix( const JointTransform& transform ) noexcept;

    /// A negative determinant is stored as a negative x scale. Returns false if the matrix has shear or a zero scale axis.
    [[nodiscard]] bool DecomposeJointMatrix( const mat4<F32>& matrix, JointTransform& out ) noexcept;

    /// Rewrites a transform with negative scale in DecomposeJointMatrix's form, so that equal matrices blend without collapsing:
    /// an odd number of negative axes becomes a negative x scale, an even number becomes positive scale and a 180 degree rotation.
    void CanonicalizeReflection( JointTransform& transform ) noexcept;

    struct SkeletonBuildStats
    {
        size_t _sourceNodeCount{ 0u };
        size_t _shearedJointCount{ 0u };
    };

    class Skeleton;
    /// Keeps a node if it is skinned, animated (its name hash is in animatedNameHashes) or an ancestor of a kept node.
    [[nodiscard]] bool BuildSkeleton( const Bone& root, std::span<const U64> animatedNameHashes, Skeleton& out, SkeletonBuildStats& statsOut );

    /// Joints are sorted parent-first. Palette index p is the bone index stored in the vertices.
    class Skeleton
    {
    public:
        [[nodiscard]] size_t jointCount() const noexcept { return _parents.size(); }
        [[nodiscard]] size_t paletteSize() const noexcept { return _paletteJoints.size(); }
        [[nodiscard]] bool empty() const noexcept { return _parents.empty(); }

        [[nodiscard]] std::span<const JointIndex>     parents()       const noexcept { return { _parents.data(), _parents.size() }; }
        [[nodiscard]] std::span<const U64>            nameHashes()    const noexcept { return { _nameHashes.data(), _nameHashes.size() }; }
        [[nodiscard]] std::span<const string>         names()         const noexcept { return { _names.data(), _names.size() }; }
        [[nodiscard]] std::span<const JointTransform> bindPose()      const noexcept { return { _bindPose.data(), _bindPose.size() }; }
        [[nodiscard]] std::span<const JointIndex>     paletteJoints() const noexcept { return { _paletteJoints.data(), _paletteJoints.size() }; }
        [[nodiscard]] std::span<const mat4<F32>>      inverseBind()   const noexcept { return { _inverseBind.data(), _inverseBind.size() }; }

        [[nodiscard]] JointIndex findJoint( U64 nameHash ) const noexcept;

        void clear() noexcept;

    private:
        friend bool BuildSkeleton( const Bone& root, std::span<const U64> animatedNameHashes, Skeleton& out, SkeletonBuildStats& statsOut );

        vector<mat4<F32>>      _inverseBind;
        vector<JointTransform> _bindPose;
        vector<string>         _names;
        vector<U64>            _nameHashes;
        vector<JointIndex>     _parents;
        vector<JointIndex>     _paletteJoints;
    };

} // namespace Divide::Animation

#endif //DVD_ANIMATION_SKELETON_H_
