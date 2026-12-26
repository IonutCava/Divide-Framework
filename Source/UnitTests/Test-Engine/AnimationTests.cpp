// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/Application.h"
#include "Utility/Headers/XMLNode.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Systems/Headers/AnimationSystem.h"
#include "Geometry/Animations/Headers/SceneAnimator.h"

namespace Divide
{
    namespace Attorney
    {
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
    }

    TEST_CASE("An inactive animation does not prevent later components from updating", "[animation][render_smoke]")
    {
        platformInitRunListener::PlatformInit();

        Application app;
        PlatformContext context{ app };
        ECS::ECSEngine engine;
        SceneAnimator animator{ false };
        AnimationComponent first{ nullptr, context };
        AnimationComponent second{ nullptr, context };
        AnimationSystem system{ engine, context };

        second.setAnimator(&animator);
        second.playAnimations(false);
        second.resetTimers(100.0);
        Attorney::AnimationSystemTestAccess::SetComponents(system, { &first, &second });

        SECTION("A component without an animator is skipped")
        {
            system.Update(0.f);
            CHECK(Attorney::AnimationSystemTestAccess::CurrentTimeStamp(second) == 100.0);
        }

        SECTION("A component with an unchanged timestamp is skipped")
        {
            first.setAnimator(&animator);
            first.playAnimations(false);
            first.resetTimers(0.0);
            system.Update(0.f);
            REQUIRE(Attorney::AnimationSystemTestAccess::CurrentTimeStamp(first) == 0.0);
            REQUIRE(Attorney::AnimationSystemTestAccess::CurrentTimeStamp(second) == 100.0);

            second.resetTimers(200.0);
            system.Update(0.f);
            CHECK(Attorney::AnimationSystemTestAccess::CurrentTimeStamp(second) == 200.0);
        }
    }

    TEST_CASE("Paused and reversed animations stay that way after a save and load", "[animation][serialization]")
    {
        platformInitRunListener::PlatformInit();

        Application app;
        PlatformContext context{ app };
        AnimationComponent animation{ nullptr, context };

        XML::Document file;
        animation.playAnimations(false);
        animation.playInReverse(true);
        animation.saveToXML(file.root());
        animation.playAnimations(true);
        animation.playInReverse(false);
        animation.loadFromXML(file.root());
        CHECK_FALSE(animation.playAnimations());
        CHECK(animation.playInReverse());
    }

    TEST_CASE("A playing component whose animator has no clips updates without a clip", "[animation]")
    {
        platformInitRunListener::PlatformInit();

        Application app;
        PlatformContext context{ app };
        ECS::ECSEngine engine;
        SceneAnimator animator{ false };
        AnimationComponent component{ nullptr, context };
        AnimationSystem system{ engine, context };

        component.setAnimator(&animator);
        Attorney::AnimationSystemTestAccess::SetComponents(system, { &component });

        system.PreUpdate(16.f);
        REQUIRE(component.animationIndex() == U32_MAX);
        system.Update(16.f);
        CHECK(component.frameIndex()._curr == 0);
        CHECK(component.getBoneBuffer() == nullptr);
    }

    TEST_CASE("Animation updates report changes to the rendered frame", "[animation][render_smoke]")
    {
        platformInitRunListener::PlatformInit();

        Application app;
        PlatformContext context{ app };
        ECS::ECSEngine engine;
        SceneAnimator animator{ false };
        AnimationComponent component{ nullptr, context };
        AnimationSystem system{ engine, context };
        CHECK( component.frameCount() == 0 );
        component.setAnimator(&animator);
        CHECK( component.frameCount() == 0 );
        component.resetTimers(100.0);
        Attorney::AnimationSystemTestAccess::SetCurrentTimeStamp(component, 100.0);
        Attorney::AnimationSystemTestAccess::SetComponents(system, { &component });

        const bool previousGlobalState = system.getAnimationState();
        SCOPE_EXIT
        {
            system.toggleAnimationState(previousGlobalState);
        };
        system.toggleAnimationState(true);

        Attorney::AnimationSystemTestAccess::SetFrame(component, { ._curr = 0, ._prev = 9, ._next = 1 });
        system.Update(0.f);
        CHECK_FALSE(component.frameTicked());

        Attorney::AnimationSystemTestAccess::SetFrame(component, { ._curr = 3, ._prev = 2, ._next = 4 });
        system.Update(0.f);
        CHECK(component.frameTicked());
        system.Update(0.f);
        CHECK_FALSE(component.frameTicked());

        SECTION("The drawn pose follows the rendered frame")
        {
            CHECK(component.advanceDrawnPose(1u) == 3u);
            Attorney::AnimationSystemTestAccess::SetFrame(component, { ._curr = 7, ._prev = 6, ._next = 8 });
            CHECK(component.advanceDrawnPose(2u) == 3u);
            CHECK(component.advanceDrawnPose(3u) == 7u);
        }

        SECTION("Wrapping in either direction is a change")
        {
            Attorney::AnimationSystemTestAccess::SetFrame(component, { ._curr = 0, ._prev = 9, ._next = 1 });
            system.Update(0.f);
            CHECK(component.frameTicked());
            Attorney::AnimationSystemTestAccess::SetFrame(component, { ._curr = 9, ._prev = 0, ._next = 8 });
            system.Update(0.f);
            CHECK(component.frameTicked());
        }

        SECTION("Component pause and resume hold the rendered frame")
        {
            component.playAnimations(false);
            system.Update(0.f);
            CHECK_FALSE(component.frameTicked());
            CHECK(component.renderedFrameIndex() == 3u);
            component.playAnimations(true);
            system.Update(0.f);
            CHECK_FALSE(component.frameTicked());
            CHECK(component.renderedFrameIndex() == 3u);
        }

        SECTION("Global pause and resume hold the rendered frame")
        {
            system.toggleAnimationState(false);
            system.Update(0.f);
            CHECK_FALSE(component.frameTicked());
            CHECK(component.renderedFrameIndex() == 3u);
            system.toggleAnimationState(true);
            system.Update(0.f);
            CHECK_FALSE(component.frameTicked());
        }

        SECTION("Timer reset preserves the previous observed frame")
        {
            component.resetTimers(100.0);
            Attorney::AnimationSystemTestAccess::SetCurrentTimeStamp(component, 100.0);
            system.Update(0.f);
            CHECK(component.frameTicked());
        }
    }

    TEST_CASE( "The previous pose is the one drawn in the previous frame", "[animation][render_smoke]" )
    {
        constexpr U32 CLIP = 2u;

        DrawnPoseHistory pose{};

        // Nothing was drawn before the first draw, so there is no pose change to report
        CHECK( pose.advance( CLIP, 5u, 1u ) == 5u );

        SECTION( "A first draw on any clip or render frame has no pose change" )
        {
            CHECK( DrawnPoseHistory{}.advance( 0u, 5u, 0u ) == 5u );
            CHECK( DrawnPoseHistory{}.advance( 0u, 5u, 1u ) == 5u );
            CHECK( DrawnPoseHistory{}.advance( U32_MAX, 5u, 1u ) == 5u );
        }

        SECTION( "Playing forwards reports the last frame, even when baked frames are skipped" )
        {
            CHECK( pose.advance( CLIP, 6u, 2u ) == 5u );
            CHECK( pose.advance( CLIP, 9u, 3u ) == 6u );
        }

        SECTION( "A held or paused frame has no pose change" )
        {
            CHECK( pose.advance( CLIP, 6u, 2u ) == 5u );
            CHECK( pose.advance( CLIP, 6u, 3u ) == 6u );
            CHECK( pose.advance( CLIP, 6u, 4u ) == 6u );
        }

        SECTION( "Playing in reverse reports the later frame" )
        {
            CHECK( pose.advance( CLIP, 4u, 2u ) == 5u );
            CHECK( pose.advance( CLIP, 3u, 3u ) == 4u );
        }

        SECTION( "Looping reports the frame on the other side of the wrap" )
        {
            CHECK( pose.advance( CLIP, 0u, 2u ) == 5u );
            CHECK( pose.advance( CLIP, 5u, 3u ) == 0u );
        }

        SECTION( "Another clip's frame is never reported" )
        {
            CHECK( pose.advance( CLIP + 1u, 0u, 2u ) == 0u );
            CHECK( pose.advance( CLIP + 1u, 1u, 3u ) == 0u );
            CHECK( pose.advance( CLIP, 3u, 4u ) == 3u );
        }

        SECTION( "Every split-screen view in a render frame gets the same previous pose" )
        {
            CHECK( pose.advance( CLIP, 6u, 2u ) == 5u );
            CHECK( pose.advance( CLIP, 6u, 2u ) == 5u );
            CHECK( pose.advance( CLIP, 7u, 3u ) == 6u );
            CHECK( pose.advance( CLIP, 7u, 3u ) == 6u );
        }

        SECTION( "A node that was not drawn in the previous frame has no pose change" )
        {
            CHECK( pose.advance( CLIP, 9u, 7u ) == 9u );
            CHECK( pose.advance( CLIP, 8u, 8u ) == 9u );
        }
    }
}
