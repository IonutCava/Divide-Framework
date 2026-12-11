// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_ANIMATION_GREYBOX_CHARACTER_H_
#define DVD_ANIMATION_GREYBOX_CHARACTER_H_

#include "AnimationEvaluator.h"

namespace Divide::Animation
{
    struct GreyboxCharacterDescriptor
    {
        U64 _seed{ 1u };
        F32 _clipDurationSeconds{ 2.f };
        F32 _keyRateHz{ 30.f };
        /// Skinned joints, clamped to [MIN_JOINTS, Config::MAX_BONE_COUNT_PER_NODE]
        U16 _jointCount{ 24u };
        /// Rings of four vertices along each bone, at least 2
        U8  _ringsPerJoint{ 3u };
        U8  _clipCount{ 2u };
        bool _animateScale{ false };
        /// Odd-numbered clips leave every fourth bone without a channel, like an upper-body or additive source clip
        bool _partialClips{ false };

        static constexpr U16 MIN_JOINTS = 7u;
    };

    /// Same structures the importer produces: a Bone tree with palette indices and offset matrices, clips and skinned vertices
    struct GreyboxCharacter
    {
        vector<std::unique_ptr<AnimEvaluator>> _clips;
        vector<float3>   _positions;
        vector<vec4<U8>> _boneIndices;
        vector<vec4<U8>> _boneWeights;
        vector<U32>      _indices;
        Bone_uptr _root;
        U16 _skinnedJointCount{ 0u };
    };

    /// Seeded, so the same descriptor gives the same character. Invalid duration, key rate, or key count is logged
    /// and returns an empty character. The tree has an unskinned scene root above "root", a spine whose last joint
    /// is "head", two legs, two arms and one unskinned, unanimated helper leaf.
    [[nodiscard]] GreyboxCharacter BuildGreyboxCharacter( const GreyboxCharacterDescriptor& descriptor );

} // namespace Divide::Animation

#endif //DVD_ANIMATION_GREYBOX_CHARACTER_H_
