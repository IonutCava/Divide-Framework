// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/AnimationSystem.h"

#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "Geometry/Shapes/Headers/SubMesh.h"

namespace Divide {
    namespace
    {
        void UpdatePoseBounds( AnimationComponent& comp )
        {
            BoundsComponent* const bounds = comp.parentSGN() != nullptr ? comp.parentSGN()->get<BoundsComponent>() : nullptr;
            if ( bounds == nullptr )
            {
                // A component added later starts without the box, even if the clip stays the same
                comp.resetPoseBounds();
                return;
            }

            BoundingBox poseBounds;
            if ( comp.takePoseBounds( poseBounds ) )
            {
                bounds->setLocalBoundsOverride( poseBounds );
            }
        }
    } // namespace

    AnimationSystem::AnimationSystem(ECS::ECSEngine& parentEngine, PlatformContext& context)
        : PlatformContextComponent(context)
        , ECSSystem(parentEngine)
    {
    }

    void AnimationSystem::PreUpdate(const F32 dt)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Parent::PreUpdate(dt);

        for (AnimationComponent* comp : _componentCache)
        {
            if ( _simulating && !comp->_simulationStart )
            {
                comp->capturePlayback();
            }
            else if ( !comp->_characterSettingsApplied )
            {
                comp->applyCharacterRootSettings();
            }

            if (comp->animationIndex() == U32_MAX)
            {
                comp->playAnimation(0);
            }

            comp->_parentTimeStamp += comp->playAnimations() ? static_cast<D64>( dt ) * comp->animationSpeed() : 0.0;
        }
    }

    void AnimationSystem::Update(const F32 dt)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Parent::Update(dt);

        for (AnimationComponent* comp : _componentCache)
        {
            const SceneAnimator* animator = comp->animator();

            if (!animator)
            {
                continue;
            }

            if ( comp->_sampledReverse != comp->playInReverse() ||
                 !COMPARE( comp->_parentTimeStamp, comp->_currentTimeStamp ) )
            {
                comp->_currentTimeStamp = comp->_parentTimeStamp;
                const D64 timeStampSec = Time::MillisecondsToSeconds<D64>( comp->_currentTimeStamp ) + comp->timeOffset();

                if ( comp->animationIndex() != U32_MAX )
                {
                    comp->_holdingFrame   = false;
                    comp->_sampledReverse = comp->playInReverse();
                    comp->_frameIndex     = animator->frameIndexForTimeStamp( comp->animationIndex(),
                                                                              timeStampSec,
                                                                              !comp->_sampledReverse );
                }
            }
        }

        advanceBlendedPoses( dt );

        // The bounds system runs after this one, so the box and the drawn pose change in the same update
        for ( AnimationComponent* const comp : _componentCache )
        {
            const Animation::PoseKey pose     = comp->renderedPose();
            const Animation::PoseKey lastPose = std::exchange( comp->_observedPose, pose );
            comp->_frameTicked                = lastPose.valid() && lastPose != pose;
            UpdatePoseBounds( *comp );
        }
    }

    void AnimationSystem::advanceBlendedPoses( const F32 dt )
    {
        for ( AnimationComponent* const comp : _componentCache )
        {
            Animation::BlendedPose* const pose = comp->activeBlend();
            if ( pose == nullptr )
            {
                continue;
            }

            if ( pose->leader() == nullptr )
            {
                pose->leader( comp );
            }
            if ( pose->leader() != comp )
            {
                // The parts share the pose, so only one of them may move it
                continue;
            }

            pose->advance
            ( {
                ._baseSeconds  = comp->clipSeconds(),
                ._deltaSeconds = comp->playAnimations() ? Time::MillisecondsToSeconds<D64>( dt ) : 0.0,
                ._speed        = comp->animationSpeed(),
                ._baseClip     = comp->animationIndex(),
                ._reverse      = comp->playInReverse()
            } );
        }
    }

    void AnimationSystem::PostUpdate(const F32 dt)
    {
        Parent::PostUpdate(dt);
        for (AnimationComponent* const comp : _componentCache)
        {
            comp->emitAnimationEvents( [comp]( ECS::CustomEvent&& event )
            {
                comp->parentSGN()->SendEvent( MOV( event ) );
            } );
        }
    }

    void AnimationSystem::requestSkinPalettes( Animation::SkinPaletteTable& tableInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        // Components can be removed between the last update and this call
        refreshComponentCache();
        for ( AnimationComponent* const comp : _componentCache )
        {
            if ( comp->animator() != nullptr )
            {
                comp->requestSkinPalette( tableInOut );
            }
        }
    }

    void AnimationSystem::placeSkinPalettes( const U32 currentBase, const U32 previousBase )
    {
        for ( AnimationComponent* const comp : _componentCache )
        {
            if ( comp->animator() != nullptr )
            {
                comp->placeSkinPalettes( currentBase, previousBase );
            }
        }
    }

    std::span<AnimationComponent* const> AnimationSystem::components()
    {
        refreshComponentCache();
        return { _componentCache.data(), _componentCache.size() };
    }

    bool AnimationSystem::saveCache(const SceneGraphNode* sgn, ByteBuffer& outputBuffer)
    {
        if (Parent::saveCache(sgn, outputBuffer))
        {
            const AnimationComponent* aComp = sgn->GetComponent<AnimationComponent>();
            if (aComp != nullptr && !aComp->saveCache(outputBuffer))
            {
                return false;
            }

            return true;
        }

        return false;
    }

    bool AnimationSystem::loadCache(SceneGraphNode* sgn, ByteBuffer& inputBuffer)
    {
        if (Parent::loadCache(sgn, inputBuffer))
        {
            AnimationComponent* aComp = sgn->GetComponent<AnimationComponent>();
            if (aComp != nullptr && !aComp->loadCache(inputBuffer))
            {
                return false;
            }
            return true;
        }

        return false;
    }

    void AnimationSystem::onSimulationBegin() noexcept
    {
        _simulating = true;
        refreshComponentCache();
        for ( AnimationComponent* comp : _componentCache )
        {
            comp->capturePlayback();
        }
    }

    void AnimationSystem::onSimulationReset()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        _simulating = false;
        refreshComponentCache();
        for ( AnimationComponent* comp : _componentCache )
        {
            if ( comp->parentSGN()->isDetached() )
            {
                continue;
            }

            if ( comp->_simulationStart )
            {
                const auto& start = *comp->_simulationStart;
                comp->playAnimations( start._playing );
                comp->setPlaybackDirection( start._reverse );
                comp->animationSpeed( start._speed );
                comp->timeOffset( start._offset );
                const U32 startIndex = start._clip == U32_MAX ? 0u : start._clip;
                if ( comp->animationIndex() != U32_MAX && comp->animationIndex() != startIndex )
                {
                    comp->playAnimation( startIndex );
                }
                comp->_simulationStart.reset();
            }

            if ( comp->_blendedPose != nullptr )
            {
                comp->leaveBlendedPose();
                comp->markLocalChange();
            }
            // Every sibling is switched back by this loop, so a pending change must not fan out again
            comp->_resyncAllSiblings = false;
            comp->resetTimers( 0.0 );

            // Bounds follow the restored clip now; the queued AnimationChanged would otherwise wait for a later tick
            if ( comp->takeAnimationChange() )
            {
                SceneGraphNode* node = comp->parentSGN();
                if ( comp->_animationIndex != U32_MAX && node != nullptr && node->getNode().type() == SceneNodeType::TYPE_SUBMESH )
                {
                    Attorney::SubMeshMeshSceneGraphNode::onAnimationChange( node->getNode<SubMesh>(),
                                                                            node,
                                                                            comp->_animationIndex,
                                                                            false,
                                                                            comp->_playInReverse );
                }
            }
        }
    }

    void AnimationSystem::toggleAnimationState(const bool state) noexcept
    {
        AnimationComponent::GlobalAnimationState(state);
    }

    bool AnimationSystem::getAnimationState() const noexcept
    {
        return AnimationComponent::GlobalAnimationState();
    }

}//namespace Divide
