// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/Application.h"
#include "Utility/Headers/XMLNode.h"
#include "Core/Headers/PlatformContext.h"
#include "Geometry/Animations/Headers/SkinPaletteTable.h"
#include "UnitTests/Test-Engine/AnimationTestAccess.h"

namespace Divide
{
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

        // The skinning shader still reads a palette, so the character stays in its bind pose
        Animation::SkinPaletteTable table;
        component.writeSkinPalettes(table);
        CHECK(component.skinPaletteOffset() == 0u);
        CHECK(component.previousSkinPaletteOffset() == 0u);
        REQUIRE(table.data().size() == 4u);
        CHECK(table.data()[0] == float4(1.f, 0.f, 0.f, 0.f));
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
}
