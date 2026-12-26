// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_ANIMATION_TEST_ACCESS_H_
#define DVD_TEST_ANIMATION_TEST_ACCESS_H_

#include "ECS/Systems/Headers/AnimationSystem.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"

namespace Divide
{
    namespace Attorney
    {
        class SceneAnimatorTestAccess
        {
        public:
            static void RegisterAnimations( SceneAnimator& animator, vector<std::unique_ptr<AnimEvaluator>>&& animations )
            {
                for ( std::unique_ptr<AnimEvaluator>& animation : animations )
                {
                    animator._animations.emplace_back( MOV( animation ) );
                }
            }

            /// The skinning matrices of that moment, without the bake
            [[nodiscard]] static BoneMatrices PoseAt( SceneAnimator& animator, const U32 clip, const D64 seconds )
            {
                animator.calculate( clip, seconds * animator.animationSpeed( clip ) );
                BoneMatrices pose( animator._skeletonDepthCache, MAT4_IDENTITY );
                Collect( *animator._skeleton, MAT4_IDENTITY, pose );
                return pose;
            }

        private:
            static void Collect( const Bone& bone, const mat4<F32>& parent, BoneMatrices& poseOut )
            {
                const mat4<F32> global = bone._localTransform * parent;
                if ( bone._boneID != Bone::INVALID_BONE_IDX )
                {
                    poseOut[bone._boneID] = bone._offsetMatrix * global;
                }
                for ( const Bone_uptr& child : bone.children() )
                {
                    Collect( *child, global, poseOut );
                }
            }
        };

        class AnimationSystemTestAccess
        {
        public:
            static void SetComponents(AnimationSystem& system, const vector<AnimationComponent*>& components)
            {
                system._componentCache = components;
            }

            [[nodiscard]] static D64 CurrentTimeStamp(const AnimationComponent& component) noexcept
            {
                return component._currentTimeStamp;
            }

            static void SetCurrentTimeStamp(AnimationComponent& component, const D64 value) noexcept
            {
                component._currentTimeStamp = value;
            }

            static void SetFrame(AnimationComponent& component, const AnimEvaluator::FrameIndex frame) noexcept
            {
                component._frameIndex = frame;
            }
        };
    } // namespace Attorney
} // namespace Divide

#endif //DVD_TEST_ANIMATION_TEST_ACCESS_H_
