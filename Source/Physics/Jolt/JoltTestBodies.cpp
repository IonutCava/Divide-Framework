// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/JoltTestBodies.h"

#if defined( ENABLE_UNIT_TESTING )
#include "Headers/Jolt.h"
#include "Headers/JoltFluidVolumes.h"
#include "Headers/JoltLayers.h"

JPH_SUPPRESS_WARNING_PUSH
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
JPH_SUPPRESS_WARNING_POP

namespace Divide
{
    namespace
    {
        constexpr U64 TEST_TICK_US = 16'666u;

        class TestContactCounter final : public JPH::ContactListener
        {
        public:
            void OnContactAdded( const JPH::Body&, const JPH::Body&, const JPH::ContactManifold&, JPH::ContactSettings& ) override
            {
                _contacts.fetch_add( 1u, std::memory_order_relaxed );
            }

            std::atomic_uint _contacts{ 0u };
        };
    } // namespace

    JoltTestBodies::JoltTestBodies( PhysicsJolt& backend ) noexcept
        : _backend( backend )
    {
    }

    void JoltTestBodies::clear()
    {
        JPH::BodyInterface& bodies = _backend._physicsSystem->GetBodyInterface();
        for ( const U32 body : _bodies )
        {
            bodies.RemoveBody( JPH::BodyID( body ) );
            bodies.DestroyBody( JPH::BodyID( body ) );
        }
        _bodies.clear();
    }

    U32 JoltTestBodies::addBox( const JoltTestBodyKind kind, const float3& centre, const float3& halfExtents )
    {
        JPH::BodyCreationSettings settings( new JPH::BoxShape( JPH::Vec3( halfExtents.x, halfExtents.y, halfExtents.z ) ),
                                            JPH::RVec3( centre.x, centre.y, centre.z ),
                                            JPH::Quat::sIdentity(),
                                            JPH::EMotionType::Dynamic,
                                            Layers::MOVING );
        switch ( kind )
        {
            case JoltTestBodyKind::FIXED:
            {
                settings.mMotionType  = JPH::EMotionType::Static;
                settings.mObjectLayer = Layers::NON_MOVING;
            } break;
            case JoltTestBodyKind::NON_BLOCKING:
            {
                settings.mObjectLayer = Layers::NON_BLOCKING;
            } break;
            case JoltTestBodyKind::SENSOR:
            {
                settings.mMotionType = JPH::EMotionType::Kinematic;
                settings.mIsSensor   = true;
            } break;
            case JoltTestBodyKind::MOVING:
            default: break;
        }

        const JPH::EActivation activation = kind == JoltTestBodyKind::FIXED ? JPH::EActivation::DontActivate : JPH::EActivation::Activate;
        const JPH::BodyID body = _backend._physicsSystem->GetBodyInterface().CreateAndAddBody( settings, activation );
        if ( body.IsInvalid() )
        {
            return INVALID_BODY;
        }
        return _bodies.emplace_back( body.GetIndexAndSequenceNumber() );
    }

    float3 JoltTestBodies::position( const U32 body ) const
    {
        const JPH::RVec3 value = _backend._physicsSystem->GetBodyInterface().GetPosition( JPH::BodyID( body ) );
        return { to_F32( value.GetX() ), to_F32( value.GetY() ), to_F32( value.GetZ() ) };
    }

    bool JoltTestBodies::isActive( const U32 body ) const
    {
        return _backend._physicsSystem->GetBodyInterface().IsActive( JPH::BodyID( body ) );
    }

    void JoltTestBodies::tick( const U32 count )
    {
        for ( U32 i = 0u; i < count; ++i )
        {
            _backend.frameStartedInternal( TEST_TICK_US );
            _backend.frameEndedInternal( TEST_TICK_US );
        }
    }

    U32 JoltTestBodies::tickCountingContacts( const U32 count )
    {
        TestContactCounter counter;
        _backend._physicsSystem->SetContactListener( &counter );
        tick( count );
        _backend._physicsSystem->SetContactListener( nullptr );
        return counter._contacts.load();
    }

    U32 JoltTestBodies::tickInFluid( JoltFluidVolumes& volumes, const U32 count )
    {
        JPH::PhysicsSystem& system = *_backend._physicsSystem;
        U32 pushes = 0u;
        for ( U32 i = 0u; i < count; ++i )
        {
            pushes += volumes.applyBuoyancy( system,
                                             system.GetDefaultBroadPhaseLayerFilter( Layers::NON_MOVING ),
                                             system.GetDefaultLayerFilter( Layers::NON_MOVING ),
                                             Time::MicrosecondsToSeconds<F32>( TEST_TICK_US ) );
            tick( 1u );
        }
        return pushes;
    }
} // namespace Divide
#endif // ENABLE_UNIT_TESTING
