// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"
#include "Core/Headers/Application.h"
#include "Utility/Headers/XMLNode.h"
#include "Core/Headers/PlatformContext.h"
#include "Geometry/Animations/Headers/GreyboxCharacter.h"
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
        component.requestSkinPalette(table);
        component.placeSkinPalettes(0u, Animation::SkinPaletteTable::INVALID_OFFSET);
        CHECK(component.skinPaletteOffset() == 0u);
        CHECK(component.previousSkinPaletteOffset() == 0u);
        const std::span<const float4> palette = table.buildAll();
        REQUIRE(palette.size() == 4u);
        CHECK(palette[0] == float4(1.f, 0.f, 0.f, 0.f));
    }

    TEST_CASE("Animation updates report changes to the rendered pose", "[animation][render_smoke]")
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        Application app;
        PlatformContext context{ app };
        ECS::ECSEngine engine;
        Animation::GreyboxCharacter character = Animation::BuildGreyboxCharacter({});
        SceneAnimator animator{ false };
        Attorney::SceneAnimatorTestAccess::RegisterAnimations(animator, MOV(character._clips));
        REQUIRE(animator.init(context, MOV(character._root)));

        AnimationComponent component{ nullptr, context };
        AnimationSystem system{ engine, context };
        CHECK( component.frameCount() == 0 );
        component.setAnimator(&animator);
        Attorney::AnimationSystemTestAccess::SetComponents(system, { &component });

        const bool previousGlobalState = system.getAnimationState();
        SCOPE_EXIT
        {
            system.toggleAnimationState(previousGlobalState);
        };
        system.toggleAnimationState(true);

        const auto step = [&system](const F32 milliseconds)
        {
            system.PreUpdate(milliseconds);
            system.Update(milliseconds);
        };

        // Nothing was drawn before the first update
        step(16.f);
        CHECK_FALSE(component.frameTicked());
        // Shorter than the time between two baked frames
        step(5.f);
        CHECK(component.frameTicked());
        step(0.f);
        CHECK_FALSE(component.frameTicked());

        SECTION("Pausing holds the pose, and resuming moves it")
        {
            const bool isGlobal = GENERATE(false, true);
            const auto play = [&](const bool state)
            {
                isGlobal ? system.toggleAnimationState(state) : component.playAnimations(state);
            };
            play(false);
            step(16.f);
            CHECK_FALSE(component.frameTicked());
            play(true);
            step(16.f);
            CHECK(component.frameTicked());
        }

        SECTION("A moving pose is reported once per drawn frame")
        {
            U32 reports = 0u;
            const auto tick = [&]
            {
                step(16.f);
                REQUIRE(component.frameTicked());
                Attorney::AnimationSystemTestAccess::EmitEvents(component, [&reports](const ECS::CustomEvent& event)
                {
                    reports += event._type == ECS::CustomEvent::Type::AnimationUpdated ? 1u : 0u;
                });
            };

            Animation::SkinPaletteTable table;
            const auto draw = [&]
            {
                table.beginFrame();
                component.requestSkinPalette(table);
            };

            tick();
            tick();
            CHECK(reports == 1u);
            draw();
            CHECK(reports == 1u);
            tick();
            tick();
            CHECK(reports == 2u);
        }

        SECTION("A clip change and a timer reset are changes")
        {
            REQUIRE(component.playAnimation(1u));
            step(0.f);
            CHECK(component.frameTicked());
            component.resetTimers(100.0);
            step(0.f);
            CHECK(component.frameTicked());
        }

        SECTION("Playing whole loops is no change")
        {
            component.resetTimers(0.0);
            step(0.f);
            component.resetTimers(animator.clips()[0].duration() * 3000.0);
            step(0.f);
            CHECK_FALSE(component.frameTicked());
        }
    }
}
