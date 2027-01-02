// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsRagdoll.h"

#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        /// False for NaN too
        [[nodiscard]] bool IsWithin( const float3& value, const F32 limit ) noexcept
        {
            return std::abs( value.x ) <= limit && std::abs( value.y ) <= limit && std::abs( value.z ) <= limit;
        }

        [[nodiscard]] bool IsRotation( const quatf& value ) noexcept
        {
            const F32 lengthSq = value.magnituteSQ();
            return std::isfinite( lengthSq ) && lengthSq > EPSILON_F32;
        }

        [[nodiscard]] bool IsInRange( const F32 value, const F32 min, const F32 max ) noexcept
        {
            return value >= min && value <= max;
        }

        [[nodiscard]] const char* FindPartError( const PhysicsRagdollPart& part, const size_t index )
        {
            const bool validParent = index == 0u ? part._parent == -1 : part._parent >= 0 && to_size( part._parent ) < index;
            if ( !validParent )
            {
                return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_PARENT" );
            }
            if ( part._shape >= PhysicsRagdollShape::COUNT )
            {
                return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_SHAPE" );
            }
            const float3& halfExtents = part._halfExtents;
            const bool usesDepth = part._shape == PhysicsRagdollShape::BOX;
            if ( !IsWithin( halfExtents, Config::Physics::MAX_RAGDOLL_LENGTH ) ||
                 std::min( halfExtents.x, halfExtents.y ) < Config::Physics::MIN_RAGDOLL_HALF_EXTENT ||
                 ( usesDepth && halfExtents.z < Config::Physics::MIN_RAGDOLL_HALF_EXTENT ) )
            {
                return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_SIZE" );
            }
            if ( part._shape == PhysicsRagdollShape::CAPSULE && halfExtents.y < halfExtents.x )
            {
                return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_CAPSULE" );
            }
            if ( !IsInRange( part._mass, Config::Physics::MIN_RAGDOLL_PART_MASS, Config::Physics::MAX_RAGDOLL_PART_MASS ) )
            {
                return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_MASS" );
            }
            if ( !IsWithin( part._shapeOffset, Config::Physics::MAX_RAGDOLL_LENGTH ) ||
                 !IsWithin( part._joint, Config::Physics::MAX_RAGDOLL_LENGTH ) ||
                 !IsWithin( part._jointInParent, Config::Physics::MAX_RAGDOLL_LENGTH ) ||
                 !IsRotation( part._restRotation ) )
            {
                return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_OFFSET" );
            }
            if ( !IsInRange( part._swingXDegrees, 0.f, 180.f ) ||
                 !IsInRange( part._swingZDegrees, 0.f, 180.f ) ||
                 !IsInRange( part._twistMinDegrees, -180.f, 0.f ) ||
                 !IsInRange( part._twistMaxDegrees, 0.f, 180.f ) )
            {
                return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_JOINT_LIMIT" );
            }
            return nullptr;
        }
    } // namespace

    const char* FindRagdollError( const PhysicsRagdollDescription& description )
    {
        if ( description._parts.empty() || description._parts.size() > Config::Physics::MAX_RAGDOLL_PARTS )
        {
            return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_PART_COUNT" );
        }
        if ( !IsInRange( description._jointFriction, 0.f, Config::Physics::MAX_RAGDOLL_JOINT_FRICTION ) ||
             !IsInRange( description._linearDamping, 0.f, Config::Physics::MAX_RAGDOLL_DAMPING ) ||
             !IsInRange( description._angularDamping, 0.f, Config::Physics::MAX_RAGDOLL_DAMPING ) )
        {
            return LOCALE_TEXT( "PHYSICS_RAGDOLL_ERROR_FRICTION" );
        }
        for ( size_t i = 0u; i < description._parts.size(); ++i )
        {
            if ( const char* error = FindPartError( description._parts[i], i ); error != nullptr )
            {
                return error;
            }
        }
        return nullptr;
    }

    bool IsValidRagdollStart( const PhysicsRagdollStart& start, const size_t partCount ) noexcept
    {
        constexpr F32 limit = Config::Physics::MAX_RAGDOLL_START_VALUE;
        return start._pose.size() == partCount &&
               ( start._partVelocities.empty() || start._partVelocities.size() == partCount ) &&
               start._impulsePart < partCount &&
               IsWithin( start._velocity, limit ) &&
               IsWithin( start._impulse, limit ) &&
               IsWithin( start._impulsePoint, limit ) &&
               std::ranges::all_of( start._partVelocities, []( const float3& velocity ) noexcept
               {
                   return IsWithin( velocity, limit );
               } ) &&
               std::ranges::all_of( start._pose, []( const PhysicsRagdollPose& pose ) noexcept
               {
                   return IsWithin( pose._position, limit ) && IsRotation( pose._orientation );
               } );
    }
} // namespace Divide
