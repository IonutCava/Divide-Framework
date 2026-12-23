// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_TEST_JOLT_TEST_WORLD_H_
#define DVD_TEST_JOLT_TEST_WORLD_H_

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "Physics/Jolt/Headers/Jolt.h"
#include "Physics/Jolt/Headers/JoltLayers.h"
#include "Physics/Jolt/Headers/JoltRayTest.h"

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>

namespace Divide
{
    /// A headless Jolt backend with bodies that belong to no scene node
    class JoltTestWorld
    {
    public:
        static constexpr U64 TICK_US = 16'666u;

        JoltTestWorld()
        {
            REQUIRE( _jolt.initPhysicsAPI( 1.f ) == ErrorCode::NO_ERR );
        }

        ~JoltTestWorld()
        {
            for ( const JPH::BodyID id : _bodies )
            {
                bodies().RemoveBody( id );
                bodies().DestroyBody( id );
            }
            CHECK( _jolt.closePhysicsAPI() );
        }

        [[nodiscard]] PlatformContext& context() noexcept { return _context; }
        [[nodiscard]] PhysicsJolt& jolt() noexcept { return _jolt; }
        [[nodiscard]] JPH::PhysicsSystem& system() { return PhysicsJoltRayTestAccess::world( _jolt ); }
        [[nodiscard]] JPH::BodyInterface& bodies() { return system().GetBodyInterface(); }

        JPH::BodyID addBox( const JPH::ObjectLayer layer, const float3& centre, const float3& halfExtents, const bool isSensor = false )
        {
            const bool isStatic = layer == Layers::NON_MOVING;
            const JPH::ShapeRefC shape = new JPH::BoxShape( JPH::Vec3( halfExtents.x, halfExtents.y, halfExtents.z ) );
            JPH::BodyCreationSettings settings( shape.GetPtr(),
                                                JPH::RVec3( centre.x, centre.y, centre.z ),
                                                JPH::Quat::sIdentity(),
                                                isStatic ? JPH::EMotionType::Static : isSensor ? JPH::EMotionType::Kinematic : JPH::EMotionType::Dynamic,
                                                layer );
            settings.mIsSensor = isSensor;
            const JPH::BodyID id = bodies().CreateAndAddBody( settings, isStatic ? JPH::EActivation::DontActivate : JPH::EActivation::Activate );
            REQUIRE_FALSE( id.IsInvalid() );
            _bodies.push_back( id );
            return id;
        }

        JPH::BodyID addStatic( const JPH::Shape* shape, const float3& position )
        {
            const JPH::BodyCreationSettings settings( shape,
                                                      JPH::RVec3( position.x, position.y, position.z ),
                                                      JPH::Quat::sIdentity(),
                                                      JPH::EMotionType::Static,
                                                      Layers::NON_MOVING );
            const JPH::BodyID id = bodies().CreateAndAddBody( settings, JPH::EActivation::DontActivate );
            REQUIRE_FALSE( id.IsInvalid() );
            _bodies.push_back( id );
            return id;
        }

        JPH::BodyID addGround()
        {
            return addBox( Layers::NON_MOVING, { 0.f, -0.5f, 0.f }, { 50.f, 0.5f, 50.f } );
        }

        void tick( const U32 count )
        {
            for ( U32 i = 0u; i < count; ++i )
            {
                _jolt.frameStartedInternal( TICK_US );
                _jolt.frameEndedInternal( TICK_US );
            }
        }

        [[nodiscard]] float3 position( const JPH::BodyID id )
        {
            const JPH::RVec3 value = bodies().GetPosition( id );
            return { to_F32( value.GetX() ), to_F32( value.GetY() ), to_F32( value.GetZ() ) };
        }

    private:
        Application _app;
        PlatformContext _context{ _app };
        PhysicsJolt _jolt{ _context };
        vector<JPH::BodyID> _bodies;
    };
} // namespace Divide

#endif //DVD_TEST_JOLT_TEST_WORLD_H_
