// Copyright (c) 2026 DIVIDE-Studio
#pragma once
#ifndef DVD_CHARACTER_CONTROLLER_SYSTEM_H_
#define DVD_CHARACTER_CONTROLLER_SYSTEM_H_

#include "ECSSystem.h"
#include "Core/Headers/PlatformContextComponent.h"
#include "ECS/Components/Headers/CharacterControllerComponent.h"

namespace Divide
{
    class CharacterControllerSystem final : public PlatformContextComponent,
                                            public ECSSystem<CharacterControllerSystem, CharacterControllerComponent>
    {
        using Parent = ECSSystem<CharacterControllerSystem, CharacterControllerComponent>;

    public:
        CharacterControllerSystem(ECS::ECSEngine& parentEngine, PlatformContext& context);

        /// Creates missing characters and applies tuning edits
        void OnFrameStart() override;
        /// Before every physics tick: teleports characters whose nodes were moved by anything but the controller
        void syncExistingCharacters();
        [[nodiscard]] bool hasComponents();

        /// An inactive (retained) scene destroys its characters; they are created again once it is active
        void sceneActive(bool state);

        /// Puts every character on its node's pending pose with zero velocity and cleared ground state
        void onSimulationReset();

    private:
        bool _sceneActive = true;
    };
}

#endif //DVD_CHARACTER_CONTROLLER_SYSTEM_H_
