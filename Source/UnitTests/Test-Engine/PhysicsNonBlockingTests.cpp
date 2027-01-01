// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"
#include "BoxTestNode.h"
#include "JoltTestWorld.h"

#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Core/Math/Headers/Ray.h"
#include "Physics/Jolt/Headers/JoltFluidVolumes.h"
#include "Physics/Jolt/Headers/JoltRayTest.h"

namespace Divide
{
    namespace
    {
        constexpr U32 SETTLED_TICKS = 180u;
    }

    TEST_CASE( "Non-blocking bodies collide with static bodies only", "[physics][jolt][non_blocking]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;

        SECTION( "One rests on static ground" )
        {
            world.addGround();
            const U32 passable = world.addBox( JoltTestBodyKind::NON_BLOCKING, { 0.f, 2.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            CHECK( world.position( passable ).y == Catch::Approx( 0.5f ).margin( 0.03f ) );
            CHECK_FALSE( world.bodies().isActive( passable ) );
        }

        SECTION( "Moving bodies and other non-blocking bodies pass through one" )
        {
            world.addGround();
            const U32 resting = world.addBox( JoltTestBodyKind::NON_BLOCKING, { 0.f, 0.5f, 0.f }, float3{ 0.5f } );
            const U32 moving  = world.addBox( JoltTestBodyKind::MOVING, { 0.f, 3.f, 0.f }, float3{ 0.5f } );
            const U32 falling = world.addBox( JoltTestBodyKind::NON_BLOCKING, { 0.f, 5.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            for ( const U32 id : { resting, moving, falling } )
            {
                CHECK( world.position( id ).x == Catch::Approx( 0.f ).margin( 0.01f ) );
                CHECK( world.position( id ).y == Catch::Approx( 0.5f ).margin( 0.03f ) );
            }
        }

        SECTION( "A sensor reports a moving body but no non-blocking one" )
        {
            world.addBox( JoltTestBodyKind::SENSOR, { 0.f, 0.f, 0.f }, float3{ 1.f } );
            world.addBox( JoltTestBodyKind::NON_BLOCKING, { 0.f, 0.f, 0.f }, float3{ 0.5f } );
            CHECK( world.bodies().tickCountingContacts( 5u ) == 0u );

            world.addBox( JoltTestBodyKind::MOVING, { 0.f, 0.f, 0.f }, float3{ 0.5f } );
            CHECK( world.bodies().tickCountingContacts( 5u ) > 0u );
        }
    }

    TEST_CASE( "A non-blocking body floats in a fluid and falls again when the fluid goes", "[physics][jolt][non_blocking][fluid]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        world.addBox( JoltTestBodyKind::FIXED, { 0.f, -10.5f, 0.f }, { 50.f, 0.5f, 50.f } );
        const U32 passable = world.addBox( JoltTestBodyKind::NON_BLOCKING, { 0.f, -2.f, 0.f }, float3{ 0.5f } );

        JoltFluidVolumes volumes;
        const U32 slot = volumes.acquire();
        PhysicsFluidSettings fluid{};
        fluid._linearDrag = Config::Physics::MAX_FLUID_DRAG;
        REQUIRE( volumes.update( slot, BoundingBox( float3{ -5.f, -10.f, -5.f }, float3{ 5.f, 0.f, 5.f } ), fluid ) );

        CHECK( world.bodies().tickInFluid( volumes, 1200u ) > 0u );
        CHECK( world.position( passable ).y == Catch::Approx( 0.5f - 1.f / 1.1f ).margin( 0.05f ) );
        CHECK_FALSE( world.bodies().isActive( passable ) );

        volumes.setActive( slot, false );
        CHECK( world.bodies().tickInFluid( volumes, 300u ) == 0u );
        CHECK( world.position( passable ).y == Catch::Approx( -9.5f ).margin( 0.05f ) );
    }

    TEST_CASE( "Characters neither push nor stand on non-blocking bodies", "[physics][jolt][non_blocking][character]" )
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
        setup._boxes.push_back( Box{ ._center = { 0.f, 0.5f, 2.f }, ._dynamic = true, ._nonBlocking = true } );
        setup._boxes.push_back( Box{ ._center = { 0.f, 4.f, 3.f }, ._dynamic = true, ._nonBlocking = true } );
        const auto withNonBlocking = PhysicsJoltRayTestAccess::probeCharacter( world.jolt(), setup );
        REQUIRE( withNonBlocking._valid );

        CHECK( withNonBlocking._finalPosition == alone._finalPosition );
        CHECK( withNonBlocking._finalVelocity == alone._finalVelocity );
        CHECK( withNonBlocking._ticksUnsupported == alone._ticksUnsupported );
        CHECK( withNonBlocking._dynamicBoxEnd.x == Catch::Approx( withNonBlocking._dynamicBoxStart.x ).margin( 0.01f ) );
        CHECK( withNonBlocking._dynamicBoxEnd.z == Catch::Approx( withNonBlocking._dynamicBoxStart.z ).margin( 0.01f ) );
    }

    TEST_CASE( "Rays, casts and blasts miss non-blocking bodies unless the caller asks", "[physics][jolt][non_blocking][raycast]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        const BoxTestNode box{ world.context() };
        box.body().physicsCollisionGroup( PhysicsGroup::GROUP_NON_BLOCKING );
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
            CHECK( world.jolt().intersect( ray, range, hits, scratch, PhysicsQueryScope::WITH_NON_BLOCKING ) == PhysicsQueryStatus::EXECUTED );
            REQUIRE( hits.size() == 1u );
            CHECK( hits.front().sgnGUID == box.node().getGUID() );
            CHECK( hits.front().inside == ( originAndStart.y > 0.f ) );
        }

        // A ray and a sphere, again starting outside and inside
        for ( const F32 radius : { 0.f, 0.25f } )
        {
            for ( const F32 originX : { -3.f, 0.f } )
            {
                CAPTURE( radius, originX );
                ray._origin = float4{ originX, 0.f, 0.f, 1.f };
                PhysicsCast query{ ._ray = ray, ._range = { 0.f, 10.f }, ._radius = radius };
                CHECK_FALSE( world.jolt().castClosest( query )._hit.has_value() );
                query._scope = PhysicsQueryScope::WITH_NON_BLOCKING;
                const std::optional<PhysicsCastHit> hit = world.jolt().castClosest( query )._hit;
                REQUIRE( hit.has_value() );
                CHECK( hit->_nodeGUID == box.node().getGUID() );
            }
        }

        CHECK( world.jolt().applyRadialImpulse( float3{ 1.f, 0.f, 0.f }, 8.f, 20'000.f, 40.f ) == 0u );

        // The same node as an ordinary dynamic body
        asset->physicsCollisionGroup( PhysicsGroup::GROUP_DYNAMIC );
        CHECK( world.jolt().intersect( ray, float2{ 0.25f, 10.f }, hits, scratch ) == PhysicsQueryStatus::EXECUTED );
        CHECK( hits.size() == 1u );
        CHECK( world.jolt().applyRadialImpulse( float3{ 1.f, 0.f, 0.f }, 8.f, 20'000.f, 40.f ) == 1u );
    }

    TEST_CASE( "Bodies wake when their neighbour stops or starts blocking, not when a non-blocking one comes or goes", "[physics][jolt][non_blocking]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        // The node's unit box stands on this at the origin
        world.addBox( JoltTestBodyKind::FIXED, { 0.f, -1.f, 0.f }, { 50.f, 0.5f, 50.f } );
        const BoxTestNode node{ world.context() };

        const auto create = [&world, &node]( const PhysicsGroup group )
        {
            node.body().physicsCollisionGroup( group );
            std::unique_ptr<PhysicsAsset> asset{ world.jolt().createRigidActor( &node.node(), node.body() ) };
            REQUIRE( asset != nullptr );
            return asset;
        };

        SECTION( "A box falls when the one below it stops blocking" )
        {
            const std::unique_ptr<PhysicsAsset> lower = create( PhysicsGroup::GROUP_DYNAMIC );
            const U32 upper = world.addBox( JoltTestBodyKind::MOVING, { 0.f, 1.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            REQUIRE_FALSE( world.bodies().isActive( upper ) );
            REQUIRE( world.position( upper ).y == Catch::Approx( 1.f ).margin( 0.05f ) );

            lower->physicsCollisionGroup( PhysicsGroup::GROUP_NON_BLOCKING );
            CHECK( world.bodies().isActive( upper ) );
            world.tick( SETTLED_TICKS );
            CHECK( world.position( upper ).y == Catch::Approx( 0.f ).margin( 0.03f ) );
        }

        SECTION( "A box sleeps on while a non-blocking one beside it appears and disappears" )
        {
            const U32 box = world.addBox( JoltTestBodyKind::MOVING, { 0.6f, 0.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            REQUIRE_FALSE( world.bodies().isActive( box ) );

            std::unique_ptr<PhysicsAsset> passable = create( PhysicsGroup::GROUP_NON_BLOCKING );
            CHECK_FALSE( world.bodies().isActive( box ) );
            world.tick( SETTLED_TICKS );
            passable.reset();
            CHECK_FALSE( world.bodies().isActive( box ) );
        }

        SECTION( "A body that starts blocking wakes and pushes out a sleeping box it overlaps" )
        {
            const std::unique_ptr<PhysicsAsset> passable = create( PhysicsGroup::GROUP_NON_BLOCKING );
            const U32 box = world.addBox( JoltTestBodyKind::MOVING, { 0.6f, 0.f, 0.f }, float3{ 0.5f } );
            world.tick( SETTLED_TICKS );
            REQUIRE_FALSE( world.bodies().isActive( box ) );

            const PhysicsGroup solidGroup = GENERATE( PhysicsGroup::GROUP_STATIC, PhysicsGroup::GROUP_DYNAMIC );
            CAPTURE( to_base( solidGroup ) );
            passable->physicsCollisionGroup( solidGroup );
            // Before any tick, so that only the switch itself can have woken it
            CHECK( world.bodies().isActive( box ) );
            world.tick( SETTLED_TICKS );
            // Two moving bodies share the way out
            CHECK( world.position( box ).x > ( solidGroup == PhysicsGroup::GROUP_STATIC ? 0.9f : 0.65f ) );
        }
    }

    TEST_CASE( "Manual colliders refuse to stop blocking", "[physics][jolt][non_blocking]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        JoltTestWorld world;
        const BoxTestNode box{ world.context() };
        box.body().manualColliders( { ManualCollider{ ._radius = 0.5f, ._halfCylinderHeight = 0.5f } } );

        box.body().physicsCollisionGroup( PhysicsGroup::GROUP_NON_BLOCKING );
        CHECK( box.body().physicsCollisionGroup() == PhysicsGroup::GROUP_STATIC );

        const std::unique_ptr<PhysicsAsset> asset{ world.jolt().createRigidActor( &box.node(), box.body() ) };
        REQUIRE( asset != nullptr );
        const U32 resting = world.addBox( JoltTestBodyKind::MOVING, { 0.f, 1.5f, 0.f }, float3{ 0.5f } );
        world.tick( SETTLED_TICKS );
        REQUIRE_FALSE( world.bodies().isActive( resting ) );

        asset->physicsCollisionGroup( PhysicsGroup::GROUP_NON_BLOCKING );
        CHECK_FALSE( world.bodies().isActive( resting ) );
        world.tick( SETTLED_TICKS );
        CHECK( world.position( resting ).y == Catch::Approx( 1.5f ).margin( 0.05f ) );
    }

    TEST_CASE( "Non-blocking nodes are not picked and raise no collision callbacks", "[physics][non_blocking]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };
        const BoxTestNode first{ context };
        const BoxTestNode second{ context };

        U32 callbacks = 0u;
        const auto count = [&callbacks]( const RigidBodyComponent& ) noexcept { ++callbacks; };
        first.body().onCollisionCbk( count );
        second.body().onCollisionCbk( count );

        first.body().onCollision( second.body() );
        CHECK( callbacks == 1u );
        CHECK( first.body().isPickedByBounds( false ) );

        first.body().physicsCollisionGroup( PhysicsGroup::GROUP_NON_BLOCKING );
        first.body().onCollision( second.body() );
        second.body().onCollision( first.body() );
        CHECK( callbacks == 1u );
        CHECK_FALSE( first.body().isPickedByBounds( false ) );
        CHECK_FALSE( first.body().isPickedByBounds( true ) );
        CHECK( second.body().isPickedByBounds( true ) );
    }
} // namespace Divide
