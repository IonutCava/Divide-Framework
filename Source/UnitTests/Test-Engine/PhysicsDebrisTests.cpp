// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "JoltTestWorld.h"

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/Headers/Ray.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"
#include "Physics/Jolt/Headers/JoltRayTest.h"
#include "Physics/Jolt/Headers/JoltWaterVolumes.h"

#include <ECS/Engine.h>
#include <ECS/EntityManager.h>

namespace Divide
{
    namespace
    {
        constexpr U32 SETTLED_TICKS = 180u;

        class BoxSceneNode final : public SceneNode
        {
        public:
            BoxSceneNode()
                : SceneNode( ResourceDescriptorBase{ "DebrisTestSceneNode" }, SceneNodeType::TYPE_BOX_3D, 0u )
            {
                setBounds( BoundingBox{ float3{ -0.5f }, float3{ 0.5f } } );
            }
        };

        /// A unit box node with a rigid body component, outside any scene graph
        class BoxNode
        {
        public:
            explicit BoxNode( PlatformContext& context, const SceneNodeType type = SceneNodeType::TYPE_BOX_3D )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name                    = "DebrisTestNode";
                descriptor._componentMask           = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::RIGID_BODY );
                descriptor._usageContext            = NodeUsageContext::NODE_DYNAMIC;
                descriptor._nodeHandle._handle      = Handle<SceneNode>{ ._generation = 0u, ._index = 0u };
                descriptor._nodeHandle._nodePtr     = &_sceneNode;
                descriptor._nodeHandle._type        = type;
                descriptor._nodeHandle._deleter     = [] {};
                _entity = _engine.GetEntityManager()->CreateEntity<SceneGraphNode>( context, nullptr, descriptor );
                _node   = static_cast<SceneGraphNode*>( _engine.GetEntityManager()->GetEntity( _entity ) );
            }

            ~BoxNode()
            {
                _engine.GetEntityManager()->DestroyAndRemoveEntity( _entity );
            }

            BoxNode( const BoxNode& ) = delete;
            BoxNode& operator=( const BoxNode& ) = delete;

            [[nodiscard]] SceneGraphNode& node() const noexcept { return *_node; }
            [[nodiscard]] RigidBodyComponent& body() const { return *_node->get<RigidBodyComponent>(); }

        private:
            BoxSceneNode _sceneNode;
            ECS::ECSEngine _engine;
            ECS::EntityId _entity{ ECS::INVALID_ENTITY_ID };
            SceneGraphNode* _node = nullptr;
        };
    }

    TEST_CASE( "Debris collides with static bodies only", "[physics][jolt][debris]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;

        SECTION( "It rests on static ground" )
        {
            world.addGround();
            const U32 debris = world.addBox( JoltTestBodyKind::DEBRIS, { 0.f, 2.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            CHECK( world.position( debris ).y == Catch::Approx( 0.5f ).margin( 0.03f ) );
            CHECK_FALSE( world.bodies().isActive( debris ) );
        }

        SECTION( "Moving bodies and other debris pass through it" )
        {
            world.addGround();
            const U32 resting = world.addBox( JoltTestBodyKind::DEBRIS, { 0.f, 0.5f, 0.f }, float3{ 0.5f } );
            const U32 moving  = world.addBox( JoltTestBodyKind::MOVING, { 0.f, 3.f, 0.f }, float3{ 0.5f } );
            const U32 falling = world.addBox( JoltTestBodyKind::DEBRIS, { 0.f, 5.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            for ( const U32 id : { resting, moving, falling } )
            {
                CHECK( world.position( id ).x == Catch::Approx( 0.f ).margin( 0.01f ) );
                CHECK( world.position( id ).y == Catch::Approx( 0.5f ).margin( 0.03f ) );
            }
        }

        SECTION( "A sensor reports a moving body but no debris" )
        {
            world.addBox( JoltTestBodyKind::SENSOR, { 0.f, 0.f, 0.f }, float3{ 1.f } );
            world.addBox( JoltTestBodyKind::DEBRIS, { 0.f, 0.f, 0.f }, float3{ 0.5f } );
            CHECK( world.bodies().tickCountingContacts( 5u ) == 0u );

            world.addBox( JoltTestBodyKind::MOVING, { 0.f, 0.f, 0.f }, float3{ 0.5f } );
            CHECK( world.bodies().tickCountingContacts( 5u ) > 0u );
        }
    }

    TEST_CASE( "Debris floats in water and falls again when the water goes", "[physics][jolt][debris][water]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        world.addBox( JoltTestBodyKind::FIXED, { 0.f, -10.5f, 0.f }, { 50.f, 0.5f, 50.f } );
        const U32 debris = world.addBox( JoltTestBodyKind::DEBRIS, { 0.f, -2.f, 0.f }, float3{ 0.5f } );

        JoltWaterVolumes volumes;
        const U32 slot = volumes.acquire();
        PhysicsFluidSettings fluid{};
        fluid._linearDrag = Config::Physics::MAX_FLUID_DRAG;
        REQUIRE( volumes.update( slot, BoundingBox( float3{ -5.f, -10.f, -5.f }, float3{ 5.f, 0.f, 5.f } ), fluid ) );

        CHECK( world.bodies().tickInWater( volumes, 1200u ) > 0u );
        CHECK( world.position( debris ).y == Catch::Approx( 0.5f - 1.f / 1.1f ).margin( 0.05f ) );
        CHECK_FALSE( world.bodies().isActive( debris ) );

        volumes.setActive( slot, false );
        CHECK( world.bodies().tickInWater( volumes, 300u ) == 0u );
        CHECK( world.position( debris ).y == Catch::Approx( -9.5f ).margin( 0.05f ) );
    }

    TEST_CASE( "Characters neither push nor stand on debris", "[physics][jolt][debris][character]" )
    {
        using Box   = PhysicsJoltRayTestAccess::CharacterProbeBox;
        using Setup = PhysicsJoltRayTestAccess::CharacterProbeSetup;

        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;

        Setup setup{};
        setup._boxes        = { Box{ ._center = { 0.f, -0.5f, 0.f }, ._halfExtents = { 50.f, 0.5f, 50.f } } };
        setup._walkVelocity = { 0.f, 0.f, 3.f };
        const auto alone = PhysicsJoltRayTestAccess::probeCharacter( world.jolt(), setup );
        REQUIRE( alone._valid );

        // One in the way and one overhead that lands on the walking character
        setup._boxes.push_back( Box{ ._center = { 0.f, 0.5f, 2.f }, ._dynamic = true, ._debris = true } );
        setup._boxes.push_back( Box{ ._center = { 0.f, 4.f, 3.f }, ._dynamic = true, ._debris = true } );
        const auto withDebris = PhysicsJoltRayTestAccess::probeCharacter( world.jolt(), setup );
        REQUIRE( withDebris._valid );

        CHECK( withDebris._finalPosition == alone._finalPosition );
        CHECK( withDebris._finalVelocity == alone._finalVelocity );
        CHECK( withDebris._ticksUnsupported == alone._ticksUnsupported );
        CHECK( withDebris._dynamicBoxEnd.x == Catch::Approx( withDebris._dynamicBoxStart.x ).margin( 0.01f ) );
        CHECK( withDebris._dynamicBoxEnd.z == Catch::Approx( withDebris._dynamicBoxStart.z ).margin( 0.01f ) );
    }

    TEST_CASE( "Rays and blasts miss debris unless the caller asks", "[physics][jolt][debris][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        const BoxNode box{ world.context() };
        box.body().physicsCollisionGroup( PhysicsGroup::GROUP_DEBRIS );
        const std::unique_ptr<PhysicsAsset> asset{ world.jolt().createRigidActor( &box.node(), box.body() ) };
        REQUIRE( asset != nullptr );
        REQUIRE( asset->isInWorld() );

        Ray ray{};
        ray._direction = float4{ 1.f, 0.f, 0.f, 0.f };
        PhysicsRayQueryScratch scratch;
        vector<SGNRayResult> hits;

        // Starting outside the box, and inside it with a range that begins later
        for ( const float2 originAndStart : { float2{ -3.f, 0.f }, float2{ 0.f, 0.25f } } )
        {
            CAPTURE( originAndStart.x, originAndStart.y );
            ray._origin = float4{ originAndStart.x, 0.f, 0.f, 1.f };
            const float2 range{ originAndStart.y, 10.f };

            CHECK( world.jolt().intersect( ray, range, hits, scratch ) == PhysicsQueryStatus::EXECUTED );
            CHECK( hits.empty() );
            CHECK( world.jolt().intersect( ray, range, hits, scratch, PhysicsQueryScope::WITH_DEBRIS ) == PhysicsQueryStatus::EXECUTED );
            REQUIRE( hits.size() == 1u );
            CHECK( hits.front().sgnGUID == box.node().getGUID() );
            CHECK( hits.front().inside == ( originAndStart.y > 0.f ) );
        }

        CHECK( world.jolt().applyRadialImpulse( float3{ 1.f, 0.f, 0.f }, 8.f, 20'000.f, 40.f ) == 0u );

        // The same node as an ordinary dynamic body
        asset->physicsCollisionGroup( PhysicsGroup::GROUP_DYNAMIC );
        CHECK( world.jolt().intersect( ray, float2{ 0.25f, 10.f }, hits, scratch ) == PhysicsQueryStatus::EXECUTED );
        CHECK( hits.size() == 1u );
        CHECK( world.jolt().applyRadialImpulse( float3{ 1.f, 0.f, 0.f }, 8.f, 20'000.f, 40.f ) == 1u );
    }

    TEST_CASE( "Bodies wake when their neighbour turns into debris or back, not when debris comes or goes", "[physics][jolt][debris]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        // The node's unit box stands on this at the origin
        world.addBox( JoltTestBodyKind::FIXED, { 0.f, -1.f, 0.f }, { 50.f, 0.5f, 50.f } );
        const BoxNode node{ world.context() };

        const auto create = [&world, &node]( const PhysicsGroup group )
        {
            node.body().physicsCollisionGroup( group );
            std::unique_ptr<PhysicsAsset> asset{ world.jolt().createRigidActor( &node.node(), node.body() ) };
            REQUIRE( asset != nullptr );
            return asset;
        };

        SECTION( "A box falls when the one below it turns into debris" )
        {
            const std::unique_ptr<PhysicsAsset> lower = create( PhysicsGroup::GROUP_DYNAMIC );
            const U32 upper = world.addBox( JoltTestBodyKind::MOVING, { 0.f, 1.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            REQUIRE_FALSE( world.bodies().isActive( upper ) );
            REQUIRE( world.position( upper ).y == Catch::Approx( 1.f ).margin( 0.05f ) );

            lower->physicsCollisionGroup( PhysicsGroup::GROUP_DEBRIS );
            CHECK( world.bodies().isActive( upper ) );
            world.tick( SETTLED_TICKS );
            CHECK( world.position( upper ).y == Catch::Approx( 0.f ).margin( 0.03f ) );
        }

        SECTION( "A box beside debris sleeps on while the debris appears and disappears" )
        {
            const U32 box = world.addBox( JoltTestBodyKind::MOVING, { 0.6f, 0.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            REQUIRE_FALSE( world.bodies().isActive( box ) );

            std::unique_ptr<PhysicsAsset> debris = create( PhysicsGroup::GROUP_DEBRIS );
            CHECK_FALSE( world.bodies().isActive( box ) );
            world.tick( SETTLED_TICKS );
            debris.reset();
            CHECK_FALSE( world.bodies().isActive( box ) );
        }

        SECTION( "Debris that turns solid wakes and pushes out a sleeping box it overlaps" )
        {
            const std::unique_ptr<PhysicsAsset> debris = create( PhysicsGroup::GROUP_DEBRIS );
            const U32 box = world.addBox( JoltTestBodyKind::MOVING, { 0.6f, 0.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            REQUIRE_FALSE( world.bodies().isActive( box ) );

            const PhysicsGroup solidGroup = GENERATE( PhysicsGroup::GROUP_STATIC, PhysicsGroup::GROUP_DYNAMIC );
            CAPTURE( to_base( solidGroup ) );
            debris->physicsCollisionGroup( solidGroup );
            // Before any tick, so that only the switch itself can have woken it
            CHECK( world.bodies().isActive( box ) );
            world.tick( SETTLED_TICKS );
            // Two moving bodies share the way out
            CHECK( world.position( box ).x > ( solidGroup == PhysicsGroup::GROUP_STATIC ? 0.9f : 0.65f ) );
        }
    }

    TEST_CASE( "Tree trunk colliders refuse to become debris", "[physics][jolt][debris][vegetation]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        const BoxNode box{ world.context() };
        const BoxNode vegetation{ world.context(), SceneNodeType::TYPE_VEGETATION };

        vegetation.body().physicsCollisionGroup( PhysicsGroup::GROUP_DEBRIS );
        CHECK( vegetation.body().physicsCollisionGroup() == PhysicsGroup::GROUP_STATIC );

        // The box lends its shape, because no test builds a planted chunk
        const std::unique_ptr<PhysicsAsset> trunk{ world.jolt().createRigidActor( &box.node(), vegetation.body() ) };
        REQUIRE( trunk != nullptr );
        const U32 resting = world.addBox( JoltTestBodyKind::MOVING, { 0.f, 1.f, 0.f }, float3{ 0.5f } );
        world.tick( SETTLED_TICKS );
        REQUIRE_FALSE( world.bodies().isActive( resting ) );

        trunk->physicsCollisionGroup( PhysicsGroup::GROUP_DEBRIS );
        CHECK_FALSE( world.bodies().isActive( resting ) );
        world.tick( SETTLED_TICKS );
        CHECK( world.position( resting ).y == Catch::Approx( 1.f ).margin( 0.05f ) );
    }

    TEST_CASE( "Debris nodes are not picked and raise no collision callbacks", "[physics][debris]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        const BoxNode first{ context };
        const BoxNode second{ context };

        U32 callbacks = 0u;
        const auto count = [&callbacks]( const RigidBodyComponent& ) noexcept { ++callbacks; };
        first.body().onCollisionCbk( count );
        second.body().onCollisionCbk( count );

        first.body().onCollision( second.body() );
        CHECK( callbacks == 1u );
        CHECK( first.body().isPickedByBounds( false ) );

        first.body().physicsCollisionGroup( PhysicsGroup::GROUP_DEBRIS );
        first.body().onCollision( second.body() );
        second.body().onCollision( first.body() );
        CHECK( callbacks == 1u );
        CHECK_FALSE( first.body().isPickedByBounds( false ) );
        CHECK_FALSE( first.body().isPickedByBounds( true ) );
        CHECK( second.body().isPickedByBounds( true ) );
    }
} // namespace Divide
