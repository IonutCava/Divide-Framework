// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/JoltTestBodies.h"

#if defined( ENABLE_UNIT_TESTING )
#include "Headers/Jolt.h"
#include "Headers/JoltFluidVolumes.h"
#include "Headers/JoltLayers.h"

JPH_SUPPRESS_WARNING_PUSH
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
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

    U32 JoltTestBodies::addMesh( const std::span<const float3> triangles )
    {
        const auto corner = [&triangles]( const size_t index )
        {
            return JPH::Float3( triangles[index].x, triangles[index].y, triangles[index].z );
        };
        JPH::TriangleList list;
        for ( size_t i = 0u; i + 2u < triangles.size(); i += 3u )
        {
            list.emplace_back( corner( i ), corner( i + 1u ), corner( i + 2u ) );
        }
        const JPH::ShapeSettings::ShapeResult shape = JPH::MeshShapeSettings( list ).Create();
        if ( !shape.IsValid() )
        {
            return INVALID_BODY;
        }

        const JPH::BodyCreationSettings settings( shape.Get(),
                                                  JPH::RVec3::sZero(),
                                                  JPH::Quat::sIdentity(),
                                                  JPH::EMotionType::Static,
                                                  Layers::NON_MOVING );
        const JPH::BodyID body = _backend._physicsSystem->GetBodyInterface().CreateAndAddBody( settings, JPH::EActivation::DontActivate );
        return body.IsInvalid() ? INVALID_BODY : _bodies.emplace_back( body.GetIndexAndSequenceNumber() );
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

    F32 JoltTestBodies::speed( const U32 body ) const
    {
        return _backend._physicsSystem->GetBodyInterface().GetLinearVelocity( JPH::BodyID( body ) ).Length();
    }

    JoltTestBodies::NonBlockingTotals JoltTestBodies::nonBlockingTotals() const
    {
        JPH::BodyIDVector bodies;
        _backend._physicsSystem->GetBodies( bodies );
        NonBlockingTotals totals{};
        for ( const JPH::BodyID body : bodies )
        {
            const JPH::BodyLockRead lock( _backend._physicsSystem->GetBodyLockInterface(), body );
            if ( lock.Succeeded() && lock.GetBody().GetObjectLayer() == Layers::NON_BLOCKING )
            {
                totals._mass += 1.f / lock.GetBody().GetMotionProperties()->GetInverseMass();
                ++totals._count;
            }
        }
        return totals;
    }

    bool JoltTestBodies::crossesNonBlocking( const float3& from, const float3& to ) const
    {
        const float3 reach = to - from;
        const JPH::RRayCast ray{ JPH::RVec3( from.x, from.y, from.z ), JPH::Vec3( reach.x, reach.y, reach.z ) };
        JPH::RayCastResult hit;
        return _backend._physicsSystem->GetNarrowPhaseQuery().CastRay( ray, hit, {}, JPH::SpecifiedObjectLayerFilter( Layers::NON_BLOCKING ) );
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
