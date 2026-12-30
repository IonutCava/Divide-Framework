// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/JoltRagdoll.h"
#include "Headers/JoltLayers.h"
#include "Utility/Headers/Localization.h"

JPH_SUPPRESS_WARNING_PUSH
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Constraints/SwingTwistConstraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
JPH_SUPPRESS_WARNING_POP

namespace Divide
{
    namespace
    {
        [[nodiscard]] JPH::Vec3 ToJolt( const float3& value ) noexcept
        {
            return { value.x, value.y, value.z };
        }

        [[nodiscard]] JPH::Quat ToJolt( const quatf& value ) noexcept
        {
            return JPH::Quat( value.X(), value.Y(), value.Z(), value.W() ).Normalized();
        }

        [[nodiscard]] JPH::ShapeRefC CreateShape( const PhysicsRagdollPart& part )
        {
            const float3& halfExtents = part._halfExtents;
            JPH::ShapeRefC shape;
            switch ( part._shape )
            {
                case PhysicsRagdollShape::BOX:
                {
                    const F32 smallest     = std::min( { halfExtents.x, halfExtents.y, halfExtents.z } );
                    const F32 convexRadius = std::min( JPH::cDefaultConvexRadius, 0.5f * smallest );
                    shape = new JPH::BoxShape( ToJolt( halfExtents ), convexRadius );
                } break;
                case PhysicsRagdollShape::CAPSULE:
                default:
                {
                    const F32 halfCylinder = halfExtents.y - halfExtents.x;
                    if ( halfCylinder > EPSILON_F32 )
                    {
                        shape = new JPH::CapsuleShape( halfCylinder, halfExtents.x );
                    }
                    else
                    {
                        shape = new JPH::SphereShape( halfExtents.x );
                    }
                } break;
            }
            return new JPH::RotatedTranslatedShape( ToJolt( part._shapeOffset ), JPH::Quat::sIdentity(), shape );
        }

        [[nodiscard]] JPH::Ref<JPH::TwoBodyConstraintSettings> CreateJoint( const PhysicsRagdollPart& part,
                                                                            const PhysicsRagdollPart& parent,
                                                                            const F32 friction )
        {
            const JPH::Quat restRotation = ToJolt( part._restRotation );

            JPH::Ref<JPH::SwingTwistConstraintSettings> joint = new JPH::SwingTwistConstraintSettings();
            // Relative to each body's centre of mass, which is the centre of its shape
            joint->mSpace                 = JPH::EConstraintSpace::LocalToBodyCOM;
            joint->mPosition1             = JPH::RVec3( ToJolt( part._jointInParent - parent._shapeOffset ) );
            joint->mTwistAxis1            = restRotation.RotateAxisY();
            joint->mPlaneAxis1            = restRotation.RotateAxisX();
            joint->mPosition2             = JPH::RVec3( ToJolt( part._joint - part._shapeOffset ) );
            joint->mTwistAxis2            = JPH::Vec3::sAxisY();
            joint->mPlaneAxis2            = JPH::Vec3::sAxisX();
            // Each angle is named after the axis the twist axis moves toward: turning about X moves Y along the normal
            joint->mNormalHalfConeAngle   = JPH::DegreesToRadians( part._swingXDegrees );
            joint->mPlaneHalfConeAngle    = JPH::DegreesToRadians( part._swingZDegrees );
            joint->mTwistMinAngle         = JPH::DegreesToRadians( part._twistMinDegrees );
            joint->mTwistMaxAngle         = JPH::DegreesToRadians( part._twistMaxDegrees );
            joint->mMaxFrictionTorque     = friction;
            // Once a part touches something, a scene that asks for more steps gets them
            joint->mNumPositionStepsOverride = Config::Physics::RAGDOLL_POSITION_STEPS;
            return joint.GetPtr();
        }

        [[nodiscard]] JPH::Ref<JPH::RagdollSettings> CreateSettings( const PhysicsRagdollDescription& description )
        {
            const std::span<const PhysicsRagdollPart> parts = description._parts;

            JPH::Ref<JPH::RagdollSettings> settings = new JPH::RagdollSettings();
            settings->mSkeleton = new JPH::Skeleton();
            settings->mParts.resize( parts.size() );

            for ( size_t i = 0u; i < parts.size(); ++i )
            {
                const PhysicsRagdollPart& part = parts[i];
                const auto jointIndex = settings->mSkeleton->AddJoint( JPH::string_view{}, part._parent );
                DIVIDE_UNUSED( jointIndex );

                JPH::RagdollSettings::Part& body = settings->mParts[i];
                body.SetShape( CreateShape( part ) );
                body.mObjectLayer                  = Layers::NON_BLOCKING;
                body.mMotionType                   = JPH::EMotionType::Dynamic;
                // Parts can be thin and start fast
                body.mMotionQuality                = JPH::EMotionQuality::LinearCast;
                body.mLinearDamping                = description._linearDamping;
                body.mAngularDamping               = description._angularDamping;
                body.mOverrideMassProperties       = JPH::EOverrideMassProperties::CalculateInertia;
                body.mMassPropertiesOverride.mMass = part._mass;

                if ( part._parent >= 0 )
                {
                    body.mToParent = CreateJoint( part, parts[to_size( part._parent )], description._jointFriction );
                }
            }

            const bool stabilized = settings->Stabilize();
            if ( !stabilized )
            {
                Console::warnfn( LOCALE_STR( "WARN_PHYSICS_PHYSICSJOLT_RAGDOLL_MASSES_NOT_BALANCED" ) );
            }
            return settings;
        }
    } // namespace

    std::unique_ptr<JoltRagdoll> JoltRagdoll::Create( const PhysicsRagdollDescription& description,
                                                      JPH::PhysicsSystem& system,
                                                      vector<JoltRagdoll*>& live )
    {
        const JPH::Ref<JPH::RagdollSettings> settings = CreateSettings( description );
        // Non-blocking bodies never touch each other, so the parts need no collision group.
        // No user data: queries and pose write-back skip bodies without a scene node.
        JPH::Ref<JPH::Ragdoll> ragdoll = settings->CreateRagdoll( JPH::CollisionGroup::cInvalidGroup, 0u, &system );
        return ragdoll != nullptr ? std::unique_ptr<JoltRagdoll>( new JoltRagdoll( MOV( ragdoll ), system, live ) ) : nullptr;
    }

    JoltRagdoll::JoltRagdoll( JPH::Ref<JPH::Ragdoll> ragdoll, JPH::PhysicsSystem& system, vector<JoltRagdoll*>& live )
        : _ragdoll( MOV( ragdoll ) )
        , _system( system )
        , _live( live )
        , _partCount( _ragdoll->GetBodyCount() )
    {
        _live.push_back( this );
    }

    JoltRagdoll::~JoltRagdoll()
    {
        detach();
    }

    void JoltRagdoll::detach()
    {
        if ( _ragdoll == nullptr )
        {
            return;
        }
        park();
        _ragdoll = nullptr;
        eastl::erase( _live, this );
    }

    bool JoltRagdoll::start( const PhysicsRagdollStart& start )
    {
        if ( _ragdoll == nullptr || !IsValidRagdollStart( start, _partCount ) )
        {
            return false;
        }

        park();

        JPH::BodyInterface& bodies = _system.GetBodyInterface();
        for ( size_t i = 0u; i < _partCount; ++i )
        {
            const PhysicsRagdollPose& pose = start._pose[i];
            const float3 velocity = start._partVelocities.empty() ? start._velocity : start._velocity + start._partVelocities[i];
            bodies.SetPositionRotationAndVelocity( _ragdoll->GetBodyID( to_I32( i ) ),
                                                   JPH::RVec3( ToJolt( pose._position ) ),
                                                   ToJolt( pose._orientation ),
                                                   ToJolt( velocity ),
                                                   JPH::Vec3::sZero() );
        }
        // Joints would otherwise start with the forces they last held
        _ragdoll->ResetWarmStart();
        _ragdoll->AddToPhysicsSystem( JPH::EActivation::Activate );
        _inWorld = true;

        const JPH::Vec3 impulse = ToJolt( start._impulse );
        if ( !impulse.IsNearZero() )
        {
            bodies.AddImpulse( _ragdoll->GetBodyID( to_I32( start._impulsePart ) ), impulse, JPH::RVec3( ToJolt( start._impulsePoint ) ) );
        }
        return true;
    }

    void JoltRagdoll::park()
    {
        if ( _inWorld )
        {
            _ragdoll->RemoveFromPhysicsSystem();
            _inWorld = false;
        }
    }

    bool JoltRagdoll::isAtRest() const
    {
        return _inWorld && !_ragdoll->IsActive();
    }

    bool JoltRagdoll::readPose( const std::span<PhysicsRagdollPose> poseOut ) const
    {
        if ( !_inWorld || poseOut.size() != _partCount )
        {
            return false;
        }

        // The step has completed, so nothing else touches the bodies
        const JPH::BodyInterface& bodies = _system.GetBodyInterfaceNoLock();
        for ( size_t i = 0u; i < _partCount; ++i )
        {
            JPH::RVec3 position;
            JPH::Quat orientation;
            bodies.GetPositionAndRotation( _ragdoll->GetBodyID( to_I32( i ) ), position, orientation );
            poseOut[i]._position.set( to_F32( position.GetX() ), to_F32( position.GetY() ), to_F32( position.GetZ() ) );
            poseOut[i]._orientation.set( orientation.GetX(), orientation.GetY(), orientation.GetZ(), orientation.GetW() );
        }
        return true;
    }
} // namespace Divide
