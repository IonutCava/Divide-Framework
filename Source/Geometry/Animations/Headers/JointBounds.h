// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_JOINT_BOUNDS_H_
#define DVD_ANIMATION_JOINT_BOUNDS_H_

#include "Skeleton.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"

namespace Divide::XML
{
    class Node;
} // namespace Divide::XML

namespace Divide::Animation
{
    /// Per palette entry, in joint space, built from the bind-pose vertices
    struct JointBounds
    {
        /// Every vertex the entry influences with a non-zero weight
        vector<BoundingBox> _cull;
        /// The vertices the entry influences most; a tie goes to the lower palette index
        vector<BoundingBox> _hit;
        /// Hit volume tag hash per palette entry; 0 means untagged
        vector<U64> _hitTags;
        size_t _unweightedVertexCount{ 0u };

        [[nodiscard]] size_t hitVolumeCount() const noexcept;
        [[nodiscard]] size_t byteSize() const noexcept;
    };

    [[nodiscard]] bool IsEmpty( const BoundingBox& box ) noexcept;

    /// Takes one vertex at a time so it can read straight from a vertex buffer
    class JointBoundsBuilder
    {
    public:
        explicit JointBoundsBuilder( std::span<const mat4<F32>> inverseBind );

        void add( const float3& position, const vec4<U8>& boneIndices, const vec4<U8>& packedWeights ) noexcept;
        void finish( JointBounds& out );

    private:
        std::span<const mat4<F32>> _inverseBind;
        vector<BoundingBox> _cull;
        vector<BoundingBox> _hit;
        size_t _unweightedVertexCount{ 0u };
    };

    /// The union of every palette entry's cull box posed with its joint's model transform
    void PoseBounds( const Skeleton& skeleton, const JointBounds& bounds, std::span<const mat4<F32>> model, BoundingBox& boundsOut ) noexcept;

    /// Bone-name-to-tag table from the model's import settings
    struct HitVolumeTable
    {
        struct Entry
        {
            string _bone;
            string _tag;
        };

        vector<Entry> _entries;
        /// Applies to joints without an entry. Empty leaves them untagged.
        string _defaultTag;
    };

    /// Reads the optional `<hitVolumes default="tag">` child of an import settings node, with one `<bone name="" tag=""/>` per entry.
    /// Returns the number of bone entries skipped because they have no name; the caller reports them.
    [[nodiscard]] U32 ReadHitVolumeTable( const XML::Node& importSettings, HitVolumeTable& tableOut );

    struct HitVolumeTagReport
    {
        /// Table bone names that match no joint: missing from the model, or pruned because they are neither skinned nor animated
        vector<string> _unknownBones;
        /// Table bone names that match a joint without a hit volume: it has no palette entry, or no vertex has it as its largest influence
        vector<string> _bonesWithoutHitVolume;
    };

    /// Writes JointBounds::_hitTags and returns the table entries the caller should report once. Reads JointBounds::_hit.
    [[nodiscard]] HitVolumeTagReport ResolveHitVolumeTags( const Skeleton& skeleton, const HitVolumeTable& table, JointBounds& bounds );

} // namespace Divide::Animation

#endif //DVD_ANIMATION_JOINT_BOUNDS_H_
