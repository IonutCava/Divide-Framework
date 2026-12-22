// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_SKIN_BOUNDS_H_
#define DVD_ANIMATION_SKIN_BOUNDS_H_

#include "JointBounds.h"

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
            U32 _paletteIndex{ 0u };
        };

        [[nodiscard]] bool empty() const noexcept { return _entries.empty(); }

        vector<Entry> _entries;
        /// Vertices without an influence, where the skinning shader leaves them. Empty when every vertex has one.
        BoundingBox _unskinned{};
        /// Mesh-space distance added on every side, for skinning that can move a vertex outside the posed boxes
        F32 _padding{ 0.f };
    };

    /// Takes one vertex at a time so it can read straight from a vertex buffer. Adding a vertex again changes nothing.
    class SkinBoundsBuilder
    {
    public:
        SkinBoundsBuilder( std::span<const mat4<F32>> inverseBind, bool useDualQuaternions );

        void add( const float3& position, const vec4<U8>& boneIndices, const vec4<U8>& packedWeights ) noexcept;
        void finish( F32 padding, SkinBounds& boundsOut );

    private:
        /// A bind transform without an inverse is replaced by identity, which keeps that entry's box in mesh space
        vector<mat4<F32>> _inverseBind;
        vector<mat4<F32>> _bind;
        JointBoundsBuilder _joints;
        BoundingBox _unskinned{};
        bool _useDualQuaternions{ false };
    };

    /// Mesh-space bounds of the pose in a skin palette, padding included
    [[nodiscard]] BoundingBox PoseSkinBounds( const SkinBounds& bounds, std::span<const mat4<F32>> palette ) noexcept;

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
