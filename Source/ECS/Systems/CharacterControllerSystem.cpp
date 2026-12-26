// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/CharacterControllerSystem.h"

#include "Core/Headers/PlatformContext.h"
#include "Physics/Headers/PXDevice.h"
#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide
{
    CharacterControllerSystem::CharacterControllerSystem(ECS::ECSEngine& parentEngine, PlatformContext& context)
        : PlatformContextComponent(context),
          ECSSystem(parentEngine)
    {
    }

    void CharacterControllerSystem::OnFrameStart()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Parent::OnFrameStart();
        if (!_sceneActive)
        {
            return;
        }

        PXDevice& pfx = context().pfx();
        for (CharacterControllerComponent* comp : _componentCache)
        {
            if (PhysicsCharacter* character = CharacterControllerComponent::Attorney::character(*comp))
            {
                character->syncSettings();
            }
            else if (comp->parentSGN()->get<TransformComponent>() != nullptr)
            {
                CharacterControllerComponent::Attorney::character(*comp, pfx.createCharacter(comp->parentSGN(), *comp));
            }
        }
    }

    bool CharacterControllerSystem::hasComponents()
    {
        refreshComponentCache();
        return !_componentCache.empty();
    }

    void CharacterControllerSystem::syncExistingCharacters()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );

        if (!_sceneActive)
        {
            return;
        }

        refreshComponentCache();
        for (CharacterControllerComponent* comp : _componentCache)
        {
            if (PhysicsCharacter* character = CharacterControllerComponent::Attorney::character(*comp))
            {
                character->syncPoseFromSceneNode();
            }
        }
    }

    void CharacterControllerSystem::sceneActive(const bool state)
    {
        if (_sceneActive == state)
        {
            return;
        }

        _sceneActive = state;
        if (!state)
        {
            refreshComponentCache();
            for (CharacterControllerComponent* comp : _componentCache)
            {
                CharacterControllerComponent::Attorney::character(*comp, nullptr);
            }
        }
    }

    void CharacterControllerSystem::onSimulationReset()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );

        refreshComponentCache();
        for ( CharacterControllerComponent* comp : _componentCache )
        {
            if ( PhysicsCharacter* character = CharacterControllerComponent::Attorney::character( *comp ) )
            {
                character->resetSimulationState();
            }
            CharacterControllerComponent::Attorney::ResetPublishedState( *comp );
        }
    }
}
