// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_ANIMATION_TEST_ACCESS_H_
#define DVD_TEST_ANIMATION_TEST_ACCESS_H_

#include "ECS/Systems/Headers/AnimationSystem.h"
#include "Geometry/Animations/Headers/BlendedPose.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"

namespace Divide::Attorney
{
    class SceneAnimatorTestAccess
    {
    public:
        static void RegisterAnimations( SceneAnimator& animatorInOut,
                                        vector<std::unique_ptr<AnimEvaluator>>&& animations )
        {
            SceneAnimatorMeshImporter::registerAnimations( animatorInOut, animations );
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
        template<typename Emit>
        static void EmitEvents( AnimationComponent& componentInOut, const Emit& emit )
        {
            componentInOut.emitAnimationEvents( emit );
        }

        static bool Crossfade( const std::span<AnimationComponent* const> parts, const std::string_view name, const F32 seconds )
        {
            return AnimationComponent::CrossfadeParts( parts, name, seconds );
        }

        static bool PlayLayer( const std::span<AnimationComponent* const> parts,
                               const U8 layer,
                               const std::string_view name,
                               const AnimationComponent::LayerSettings& settings )
        {
            return AnimationComponent::PlayLayerOnParts( parts, layer, name, settings );
        }

        static bool SetPose( const std::span<AnimationComponent* const> parts, const std::span<const Animation::JointTransform> localPose )
        {
            return AnimationComponent::SetPoseOnParts( parts, localPose );
        }

        static void ClearPose( AnimationComponent& componentInOut )
        {
            componentInOut._livePose.reset();
        }

        [[nodiscard]] static std::span<const mat4<F32>> RenderedPalette( const AnimationComponent& component )
        {
            return component.renderedPalette();
        }

        [[nodiscard]] static Animation::PoseKey RenderedPose( const AnimationComponent& component ) noexcept
        {
            return component.renderedPose();
        }

        static void StopLayer( const std::span<AnimationComponent* const> parts, const U8 layer, const F32 fadeSeconds )
        {
            AnimationComponent::StopLayerOnParts( parts, layer, fadeSeconds );
        }

        static void SetDirection( AnimationComponent& componentInOut, const bool reverse )
        {
            componentInOut.setPlaybackDirection( reverse );
        }

        [[nodiscard]] static std::optional<ECS::CustomEvent> TakeChange( AnimationComponent& componentInOut )
        {
            return componentInOut.takeAnimationChange();
        }

        static void SetComponents( AnimationSystem& systemInOut, const vector<AnimationComponent*>& components )
        {
            systemInOut._componentCache = components;
        }

        [[nodiscard]] static D64 CurrentTimeStamp( const AnimationComponent& component ) noexcept
        {
            return component._currentTimeStamp;
        }

        static void SetCurrentTimeStamp( AnimationComponent& componentInOut, const D64 value ) noexcept
        {
            componentInOut._currentTimeStamp = value;
        }
    };
} // namespace Divide::Attorney

#endif //DVD_TEST_ANIMATION_TEST_ACCESS_H_
