// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/AnimationSystem.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"

namespace Divide {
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
            if ( !comp->_characterSettingsApplied )
            {
                // Runs once the scene has loaded, so the character root's settings have been read from XML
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
            comp->_frameTicked = false;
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
                    comp->_sampledReverse = comp->playInReverse();
                    comp->_frameIndex     = animator->frameIndexForTimeStamp( comp->animationIndex(),
                                                                              timeStampSec,
                                                                              !comp->_sampledReverse );
                }
            }

            const U32 currentFrame = comp->renderedFrameIndex();
            comp->_frameTicked = currentFrame != comp->_lastObservedFrameIndex;
            comp->_lastObservedFrameIndex = currentFrame;

            // The bounds system runs after this one, so the box and the drawn frame change in the same update
            BoundingBox poseBounds;
            if ( comp->takePoseBounds( poseBounds ) && comp->parentSGN() != nullptr )
            {
                if ( BoundsComponent* const bounds = comp->parentSGN()->get<BoundsComponent>() )
                {
                    bounds->setLocalBoundsOverride( poseBounds );
                }
            }
        }
    }

    void AnimationSystem::PostUpdate(const F32 dt)
    {
        Parent::PostUpdate(dt);
        for (AnimationComponent* const comp : _componentCache)
        {
            if (comp->frameTicked())
            {
                comp->parentSGN()->SendEvent(
                    ECS::CustomEvent
                    {
                        ._type = ECS::CustomEvent::Type::AnimationUpdated,
                        ._sourceCmp = comp
                    }
                );
            }

            comp->emitAnimationEvents( [comp]( ECS::CustomEvent&& event )
            {
                comp->parentSGN()->SendEvent( MOV( event ) );
            } );
        }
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

    void AnimationSystem::toggleAnimationState(const bool state) noexcept
    {
        AnimationComponent::GlobalAnimationState(state);
    }

    bool AnimationSystem::getAnimationState() const noexcept
    {
        return AnimationComponent::GlobalAnimationState();
    }

}//namespace Divide
