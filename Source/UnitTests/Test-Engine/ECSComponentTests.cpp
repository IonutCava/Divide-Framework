// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include <ECS/Component.h>
#include <ECS/ComponentManager.h>
#include <ECS/Engine.h>
#include <ECS/EntityManager.h>
#include <ECS/System.h>
#include <ECS/SystemManager.h>

#include "ECS/Systems/Headers/ECSSystem.h"

namespace Divide
{
    namespace
    {
        struct ComponentTestEntity final : ECS::Entity<ComponentTestEntity>
        {
        };

        I32 g_probeComponentsDestroyed = 0;

        struct ConstructionProbeComponent final : ECS::Component<ConstructionProbeComponent>
        {
            explicit ConstructionProbeComponent( const I32 value ) noexcept
                : _value( value )
            {
            }

            ~ConstructionProbeComponent() override
            {
                ++g_probeComponentsDestroyed;
            }

            void OnData( [[maybe_unused]] const ECS::CustomEvent& data ) override
            {
            }

            I32 _value;
        };

        struct ConstructorComponentEntity final : ECS::Entity<ConstructorComponentEntity>
        {
            ConstructorComponentEntity()
            {
                _idInConstructor = GetEntityID();
                _component = AddComponent<ConstructionProbeComponent>( 42 );
            }

            ECS::EntityId _idInConstructor{ ECS::INVALID_ENTITY_ID };
            ConstructionProbeComponent* _component{ nullptr };
        };

        struct ThrowingEntity final : ECS::Entity<ThrowingEntity>
        {
            ThrowingEntity()
            {
                if ( UnitTests::ThrowingDoublesEnabled() )
                {
                    throw 1;
                }
            }
        };

        struct ThrowAfterComponentEntity final : ECS::Entity<ThrowAfterComponentEntity>
        {
            ThrowAfterComponentEntity()
            {
                AddComponent<ConstructionProbeComponent>( 1 );
                if ( UnitTests::ThrowingDoublesEnabled() )
                {
                    throw 1;
                }
            }
        };

        struct PlainEntity final : ECS::Entity<PlainEntity>
        {
        };

        // Constructs an unrelated entity directly, before the derived Entity<> base is built.
        struct EarlyEntityOwner
        {
            EarlyEntityOwner()
            {
                PlainEntity unrelated;
                _unrelatedId = unrelated.GetEntityID();
            }

            ECS::EntityId _unrelatedId{ ECS::INVALID_ENTITY_ID };
        };

        struct EarlyOwnerEntity final : EarlyEntityOwner, ECS::Entity<EarlyOwnerEntity>
        {
            EarlyOwnerEntity()
            {
                _idInConstructor = GetEntityID();
            }

            ECS::EntityId _idInConstructor{ ECS::INVALID_ENTITY_ID };
        };

        struct NestingEntity final : ECS::Entity<NestingEntity>
        {
            explicit NestingEntity( ECS::EntityManager& manager )
            {
                _idInConstructor = GetEntityID();
                _childId = manager.CreateEntity<ConstructorComponentEntity>();
                _idAfterChild = GetEntityID();
            }

            ECS::EntityId _idInConstructor{ ECS::INVALID_ENTITY_ID };
            ECS::EntityId _childId{ ECS::INVALID_ENTITY_ID };
            ECS::EntityId _idAfterChild{ ECS::INVALID_ENTITY_ID };
        };

        struct ConstructionProbeSystem final : ECS::System<ConstructionProbeSystem>
        {
            explicit ConstructionProbeSystem( [[maybe_unused]] ECS::ECSEngine& engine, const I32 value )
                : _value( value )
            {
            }

            ECS::ISystemSerializer& GetSerializer() override { return _serializer; }
            const ECS::ISystemSerializer& GetSerializer() const override { return _serializer; }

            ECS::ISystemSerializer _serializer;
            I32 _value;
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

        struct CacheProbeSystem final : ECSSystem<CacheProbeSystem, ConstructionProbeComponent>
        {
            explicit CacheProbeSystem( ECS::ECSEngine& engine )
                : ECSSystem( engine )
            {
            }

            [[nodiscard]] size_t cachedCount() const noexcept { return _componentCache.size(); }
            [[nodiscard]] I32 cachedValue( const size_t idx ) const { return _componentCache[idx]->_value; }
            void refresh() { refreshComponentCache(); }
        };
    }

    TEST_CASE( "A system refreshes its component cache after a removal inside the frame", "[ecs]" )
    {
        ECS::ECSEngine engine;
        CacheProbeSystem system( engine );
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<ComponentTestEntity>();
        engine.GetComponentManager()->AddComponent<ConstructionProbeComponent>( entityId, 7 );
        system.OnFrameStart();
        REQUIRE( system.cachedCount() == 1u );

        engine.GetComponentManager()->RemoveComponent<ConstructionProbeComponent>( entityId );
        system.refresh();
        CHECK( system.cachedCount() == 0u );

        system.refresh();
        CHECK( system.cachedCount() == 0u );
    }

    TEST_CASE( "A system finds every component left after most of them are removed", "[ecs]" )
    {
        static constexpr I32 COUNT    = 4 * COMPONENT_T_CHUNK_SIZE;
        const I32            keepFrom = GENERATE( 0, COUNT / 2, COUNT - 2, COUNT );

        ECS::ECSEngine engine;
        CacheProbeSystem system( engine );
        vector<ECS::EntityId> entities;
        for ( I32 i = 0; i < COUNT; ++i )
        {
            entities.push_back( engine.GetEntityManager()->CreateEntity<ComponentTestEntity>() );
            engine.GetComponentManager()->AddComponent<ConstructionProbeComponent>( entities.back(), i );
        }

        vector<I32> kept;
        for ( I32 i = 0; i < COUNT; ++i )
        {
            if ( i == keepFrom || i == keepFrom + 1 )
            {
                kept.push_back( i );
            }
            else
            {
                engine.GetComponentManager()->RemoveComponent<ConstructionProbeComponent>( entities[i] );
            }
        }

        system.refresh();
        REQUIRE( system.cachedCount() == kept.size() );
        vector<I32> found;
        for ( size_t i = 0u; i < system.cachedCount(); ++i )
        {
            found.push_back( system.cachedValue( i ) );
        }
        std::ranges::sort( found );
        CHECK( found == kept );
    }

    // A loading scene and the active scene each own an engine; neither one's frame start may hide a change from the other
    TEST_CASE( "Every engine's system sees a component change, whichever engine runs frame start first", "[ecs]" )
    {
        ECS::ECSEngine activeEngine;
        ECS::ECSEngine loadingEngine;
        CacheProbeSystem activeSystem( activeEngine );
        CacheProbeSystem loadingSystem( loadingEngine );
        activeSystem.OnFrameStart();
        loadingSystem.OnFrameStart();

        const ECS::EntityId entityId = loadingEngine.GetEntityManager()->CreateEntity<ComponentTestEntity>();
        loadingEngine.GetComponentManager()->AddComponent<ConstructionProbeComponent>( entityId, 7 );

        activeSystem.OnFrameStart();
        loadingSystem.OnFrameStart();

        CHECK( activeSystem.cachedCount() == 0u );
        CHECK( loadingSystem.cachedCount() == 1u );

        loadingEngine.GetComponentManager()->RemoveComponent<ConstructionProbeComponent>( entityId );
        activeSystem.OnFrameStart();
        loadingSystem.OnFrameStart();
        CHECK( loadingSystem.cachedCount() == 0u );
    }

    TEST_CASE( "Entity constructor can add components using its own id", "[ecs]" )
    {
        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<ConstructorComponentEntity>();

        auto* entity = static_cast<ConstructorComponentEntity*>( engine.GetEntityManager()->GetEntity( entityId ) );
        REQUIRE( entity != nullptr );
        CHECK( entity->_idInConstructor == entityId );
        CHECK( entity->GetEntityID() == entityId );
        REQUIRE( entity->_component != nullptr );
        CHECK( entity->_component->_value == 42 );
        CHECK( entity->_component->GetOwner() == entityId );
        CHECK( entity->_component->GetComponentId() != ECS::INVALID_COMPONENT_ID );
        CHECK( engine.GetComponentManager()->GetComponent<ConstructionProbeComponent>( entityId ) == entity->_component );
    }

    TEST_CASE( "Entity created inside an entity constructor keeps its own id", "[ecs]" )
    {
        ECS::ECSEngine engine;
        ECS::EntityManager& manager = *engine.GetEntityManager();
        const ECS::EntityId parentId = manager.CreateEntity<NestingEntity>( manager );

        auto* parent = static_cast<NestingEntity*>( manager.GetEntity( parentId ) );
        REQUIRE( parent != nullptr );
        CHECK( parent->_idInConstructor == parentId );
        CHECK( parent->_idAfterChild == parentId );
        CHECK( parent->_childId != parentId );

        auto* child = static_cast<ConstructorComponentEntity*>( manager.GetEntity( parent->_childId ) );
        REQUIRE( child != nullptr );
        CHECK( child->_idInConstructor == parent->_childId );
    }

    TEST_CASE( "Entity creation releases its id when the constructor throws", "[ecs]" )
    {
        ECS::ECSEngine engine;
        ECS::EntityManager& manager = *engine.GetEntityManager();

        CHECK_THROWS( manager.CreateEntity<ThrowingEntity>() );

        const ECS::EntityId entityId = manager.CreateEntity<ConstructorComponentEntity>();
        auto* entity = static_cast<ConstructorComponentEntity*>( manager.GetEntity( entityId ) );
        REQUIRE( entity != nullptr );
        CHECK( entity->_idInConstructor == entityId );
    }

    TEST_CASE( "Entity constructor exception releases components added during construction", "[ecs]" )
    {
        ECS::ECSEngine engine;
        ECS::EntityManager& manager = *engine.GetEntityManager();
        g_probeComponentsDestroyed = 0;

        CHECK_THROWS( manager.CreateEntity<ThrowAfterComponentEntity>() );
        CHECK( g_probeComponentsDestroyed == 1 );

        // the id is reused and must not inherit the stale component mapping
        const ECS::EntityId entityId = manager.CreateEntity<PlainEntity>();
        CHECK( engine.GetComponentManager()->GetComponent<ConstructionProbeComponent>( entityId ) == nullptr );
    }

    TEST_CASE( "Entity constructor rollback handles an absent component map row", "[ecs]" )
    {
        ECS::ECSEngine engine;
        ECS::EntityManager& manager = *engine.GetEntityManager();
        for ( size_t i = 0; i < ENITY_LUT_GROW; ++i )
        {
            manager.CreateEntity<PlainEntity>();
        }

        CHECK_THROWS( manager.CreateEntity<ThrowingEntity>() );
        const ECS::EntityId entityId = manager.CreateEntity<PlainEntity>();
        CHECK( entityId.index == ENITY_LUT_GROW );
        CHECK( manager.GetEntity( entityId ) != nullptr );
    }

    TEST_CASE( "Unrelated entity construction does not consume the pending entity context", "[ecs]" )
    {
        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<EarlyOwnerEntity>();

        auto* entity = static_cast<EarlyOwnerEntity*>( engine.GetEntityManager()->GetEntity( entityId ) );
        REQUIRE( entity != nullptr );
        CHECK( entity->_unrelatedId == ECS::INVALID_ENTITY_ID );
        CHECK( entity->_idInConstructor == entityId );
    }

    TEST_CASE( "Added components and systems are constructed before manager fields are set", "[ecs]" )
    {
        ECS::ECSEngine engine;
        const ECS::EntityId entityId = engine.GetEntityManager()->CreateEntity<ComponentTestEntity>();

        auto* component = engine.GetComponentManager()->AddComponent<ConstructionProbeComponent>( entityId, 7 );
        REQUIRE( component != nullptr );
        CHECK( component->_value == 7 );
        CHECK( component->GetOwner() == entityId );
        CHECK( component->GetComponentId() != ECS::INVALID_COMPONENT_ID );

        auto* system = engine.GetSystemManager()->AddSystem<ConstructionProbeSystem>( engine, 11 );
        REQUIRE( system != nullptr );
        CHECK( system->_value == 11 );
        CHECK( engine.GetSystemManager()->GetSystem<ConstructionProbeSystem>() == system );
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
