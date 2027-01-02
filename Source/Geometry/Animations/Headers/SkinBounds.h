// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_SKIN_BOUNDS_H_
#define DVD_ANIMATION_SKIN_BOUNDS_H_

#include "JointBounds.h"
#include "PoseEvaluation.h"
#include "Core/Math/Headers/Ray.h"

namespace Divide
{
    struct DualQuaternion;
} // namespace Divide

namespace Divide::Animation
{
    /// Boxes that bound one submesh in any pose of its skin palette. Shared by every instance of the submesh.
    struct SkinBounds
    {
        struct Entry
        {
            /// Joint space to mesh space in the bind pose
            mat4<F32> _bind;
            /// In joint space, around every vertex the palette entry influences
            BoundingBox _box{};
            /// In joint space, around the vertices the palette entry influences most. Empty when there are none.
            BoundingBox _hitBox{};
            U64 _hitTag{ 0u };
            U32 _paletteIndex{ 0u };
        };

        [[nodiscard]] bool empty() const noexcept { return _entries.empty(); }
        [[nodiscard]] bool hasHitVolumes() const noexcept;

        vector<Entry> _entries;
        /// Vertices without an influence, where the skinning shader leaves them. Empty when every vertex has one.
        BoundingBox _unskinned{};
        /// Around the whole of each clip, by clip index. Empty until they are measured.
        vector<BoundingBox> _clipBounds;
        /// Around every pose that any mix of the clips can produce
        BoundingBox _blendBounds{};
        /// Mesh-space distance added on every side, for skinning that can move a vertex outside the posed boxes
        F32 _padding{ 0.f };
    };

    /// Takes one vertex at a time so it can read straight from a vertex buffer. Adding a vertex again changes nothing.
    class SkinBoundsBuilder
    {
    public:
        explicit SkinBoundsBuilder( std::span<const mat4<F32>> inverseBind );

        void add( const float3& position, const vec4<U8>& boneIndices, const vec4<U8>& packedWeights ) noexcept;
        /// hitTags holds one tag per palette entry, or nothing to leave every hit volume untagged
        void finish( F32 padding, std::span<const U64> hitTags, SkinBounds& boundsOut );

    private:
        /// A bind transform without an inverse is replaced by identity, which keeps that entry's box in mesh space
        vector<mat4<F32>> _inverseBind;
        vector<mat4<F32>> _bind;
        JointBoundsBuilder _joints;
        BoundingBox _unskinned{};
    };

    /// Mesh-space bounds of the pose in a skin palette, padding included
    [[nodiscard]] BoundingBox PoseSkinBounds( const SkinBounds& bounds, std::span<const mat4<F32>> palette ) noexcept;

    /// Parent-relative joint transforms and the skin palette that they give
    struct SkinnedPose
    {
        std::span<const JointTransform> _local{};
        std::span<const mat4<F32>> _palette{};
    };

    /// Mesh-space bounds of both poses and of every blend that BlendPoses makes between them, padding included
    [[nodiscard]] BoundingBox TweenSkinBounds( const SkinBounds& bounds,
                                               const Skeleton& skeleton,
                                               const SkinnedPose& from,
                                               const SkinnedPose& to ) noexcept;

    /// Mesh-space bounds from the reach of each joint throughout a clip, including between samples.
    [[nodiscard]] BoundingBox ClipSkinBounds( const SkinBounds& bounds, const Skeleton& skeleton, const AnimationClip& clip );
    /// Mesh-space bounds of every pose that crossfades and layers can make from these clips and the bind pose. A blended joint can
    /// turn any way, so everything below the first joint that turns gets a box as wide as its reach.
    [[nodiscard]] BoundingBox BlendSkinBounds( const SkinBounds& bounds, const Skeleton& skeleton, std::span<const AnimationClip> clips );

    struct HitVolumeHit
    {
        RayResult _ray{};
        U64 _tag{ 0u };
        U32 _paletteIndex{ 0u };
    };

    /// The nearest posed hit volume along a mesh-space ray. Distances are in units of the ray direction's length.
    [[nodiscard]] std::optional<HitVolumeHit> IntersectHitVolumes( const SkinBounds& bounds,
                                                                   std::span<const mat4<F32>> palette,
                                                                   const IntersectionRay& ray,
                                                                   float2 range ) noexcept;

    /// Moves a ray into the space that a matrix maps from. Distances along it do not change, whatever the matrix scale.
    /// Returns false if the matrix has no inverse.
    [[nodiscard]] bool ToLocalRay( const IntersectionRay& ray, const mat4<F32>& toWorld, IntersectionRay& localOut ) noexcept;

    /// CPU reference of the vertex shader's dual-quaternion path (boneTransforms.vert)
    [[nodiscard]] float3 SkinPosition( const float3& position,
                                       const vec4<U8>& boneIndices,
                                       const vec4<U8>& packedWeights,
                                       std::span<const DualQuaternion> palette ) noexcept;

    /// How far dual-quaternion skinning moves a vertex outside the box around the positions its joints would each give it.
    /// Posed skin bounds always contain that box, so the largest result over a set of poses is their padding.
    [[nodiscard]] F32 DualQuaternionOvershoot( const float3& position,
                                               const vec4<U8>& boneIndices,
                                               const vec4<U8>& packedWeights,
                                               std::span<const mat4<F32>> matrixPalette,
                                               std::span<const DualQuaternion> dualQuaternionPalette ) noexcept;

} // namespace Divide::Animation

#endif //DVD_ANIMATION_SKIN_BOUNDS_H_
