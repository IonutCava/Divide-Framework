// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_ANIMATION_TEST_ACCESS_H_
#define DVD_TEST_ANIMATION_TEST_ACCESS_H_

#include "ECS/Systems/Headers/AnimationSystem.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"

namespace Divide::Attorney
{
    class SceneAnimatorTestAccess
    {
    public:
        static void RegisterAnimations( SceneAnimator& animator, vector<std::unique_ptr<AnimEvaluator>>&& animations )
        {
            for ( std::unique_ptr<AnimEvaluator>& animation : animations )
            {
                insert( animator._animationNameToID, _ID( animation->name().c_str() ), to_U32( animator._animations.size() ) );
                animator._animations.emplace_back( MOV( animation ) );
            }
        }
    };

    class AnimationSystemTestAccess
    {
    public:
        static void SetDirection(AnimationComponent& component,
                                 const bool reverse)
        {
            component.setPlaybackDirection(reverse);
        }

        static auto TakeChange(AnimationComponent& component)
        {
            return component.takeAnimationChange();
        }

        static void SetComponents( AnimationSystem& system, const vector<AnimationComponent*>& components )
        {
            system._componentCache = components;
        }

        [[nodiscard]] static D64 CurrentTimeStamp( const AnimationComponent& component ) noexcept
        {
            return component._currentTimeStamp;
        }

        static void SetCurrentTimeStamp( AnimationComponent& component, const D64 value ) noexcept
        {
            component._currentTimeStamp = value;
        }

        static void SetFrame( AnimationComponent& component, const AnimEvaluator::FrameIndex frame ) noexcept
        {
            component._frameIndex = frame;
        }
    };
} // namespace Divide::Attorney

#endif //DVD_TEST_ANIMATION_TEST_ACCESS_H_
