// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsRagdoll.h"

namespace Divide
{
    namespace
    {
        [[nodiscard]] bool IsFinite( const float3& value ) noexcept
        {
            return std::isfinite( value.x ) && std::isfinite( value.y ) && std::isfinite( value.z );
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

        [[nodiscard]] bool IsNotNegative( const F32 value ) noexcept
        {
            return std::isfinite( value ) && value >= 0.f;
        }

        [[nodiscard]] const char* FindPartError( const PhysicsRagdollPart& part, const size_t index ) noexcept
        {
            const bool validParent = index == 0u ? part._parent == -1 : part._parent >= 0 && to_size( part._parent ) < index;
            if ( !validParent )
            {
                return "the first part must be the only root, and every other part needs an earlier part as its parent";
            }
            if ( part._shape >= PhysicsRagdollShape::COUNT )
            {
                return "a part has an unknown shape";
            }
            const float3& halfExtents = part._halfExtents;
            const bool usesDepth = part._shape == PhysicsRagdollShape::BOX;
            if ( !IsFinite( halfExtents ) ||
                 std::min( halfExtents.x, halfExtents.y ) < Config::Physics::MIN_RAGDOLL_HALF_EXTENT ||
                 ( usesDepth && halfExtents.z < Config::Physics::MIN_RAGDOLL_HALF_EXTENT ) )
            {
                return "a part is too small or its size is not finite";
            }
            if ( part._shape == PhysicsRagdollShape::CAPSULE && halfExtents.y < halfExtents.x )
            {
                return "a capsule is shorter than it is wide";
            }
            if ( !std::isfinite( part._mass ) || part._mass <= 0.f )
            {
                return "a part needs a mass above zero";
            }
            if ( !IsFinite( part._shapeOffset ) ||
                 !IsFinite( part._joint ) ||
                 !IsFinite( part._jointInParent ) ||
                 !IsRotation( part._restRotation ) )
            {
                return "a part has an offset or a rest rotation that is not valid";
            }
            if ( !IsInRange( part._swingXDegrees, 0.f, 180.f ) ||
                 !IsInRange( part._swingZDegrees, 0.f, 180.f ) ||
                 !IsInRange( part._twistMinDegrees, -180.f, 0.f ) ||
                 !IsInRange( part._twistMaxDegrees, 0.f, 180.f ) )
            {
                return "a joint limit is out of range";
            }
            return nullptr;
        }
    } // namespace

    const char* FindRagdollError( const PhysicsRagdollDescription& description ) noexcept
    {
        if ( description._parts.empty() || description._parts.size() > Config::Physics::MAX_RAGDOLL_PARTS )
        {
            return "it has no parts or too many";
        }
        if ( !IsNotNegative( description._jointFriction ) ||
             !IsNotNegative( description._linearDamping ) ||
             !IsNotNegative( description._angularDamping ) )
        {
            return "its friction or damping is not valid";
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
        return start._pose.size() == partCount &&
               ( start._partVelocities.empty() || start._partVelocities.size() == partCount ) &&
               start._impulsePart < partCount &&
               IsFinite( start._velocity ) &&
               IsFinite( start._impulse ) &&
               IsFinite( start._impulsePoint ) &&
               std::ranges::all_of( start._partVelocities, IsFinite ) &&
               std::ranges::all_of( start._pose, []( const PhysicsRagdollPose& pose ) noexcept
               {
                   return IsFinite( pose._position ) && IsRotation( pose._orientation );
               } );
    }
} // namespace Divide
