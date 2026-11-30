// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include <ECS/Component.h>
#include <ECS/ComponentManager.h>
#include <ECS/Engine.h>
#include <ECS/EntityManager.h>

namespace Divide
{
    namespace
    {
        struct ComponentTestEntity final : ECS::Entity<ComponentTestEntity>
        {
        };

        struct DestructorCountingComponent final : ECS::Component<DestructorCountingComponent>
        {
            explicit DestructorCountingComponent(I32& destroyedCount) noexcept
                : _destroyedCount(destroyedCount)
            {
            }

            ~DestructorCountingComponent() override
            {
                ++_destroyedCount;
            }

            void OnData([[maybe_unused]] const ECS::CustomEvent& data) override
            {
            }

            I32& _destroyedCount;
        };
    }

    TEST_CASE( "Removing a single component runs its destructor", "[ecs]" )
    {
        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<ComponentTestEntity>();

        I32 destroyedCount = 0;
        engine.GetComponentManager()->AddComponent<DestructorCountingComponent>( entityId, destroyedCount );
        REQUIRE( destroyedCount == 0 );

        engine.GetComponentManager()->RemoveComponent<DestructorCountingComponent>( entityId );
        CHECK( destroyedCount == 1 );
        CHECK( engine.GetComponentManager()->GetComponent<DestructorCountingComponent>( entityId ) == nullptr );
    }
} //namespace Divide
