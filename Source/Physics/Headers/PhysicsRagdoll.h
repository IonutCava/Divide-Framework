// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PHYSICS_RAGDOLL_H_
#define DVD_PHYSICS_RAGDOLL_H_

#include "Core/Math/Headers/Quaternion.h"

#include <span>

namespace Divide
{

enum class PhysicsRagdollShape : U8
{
    /// Along the part's Y axis: _halfExtents.x is the radius and _halfExtents.y half the whole length, never less than
    /// the radius. Equal values make a sphere.
    CAPSULE = 0,
    BOX,
    COUNT
};

/// One rigid part and the joint that holds it to its parent. Lengths are in metres, in the part's own space unless noted.
struct PhysicsRagdollPart
{
    /// Orientation relative to the parent at which swing and twist are zero. Turning it by half of a joint's range
    /// makes a joint that bends one way only.
    quatf _restRotation{};
    float3 _halfExtents{ 0.1f };
    /// Centre of the shape
    float3 _shapeOffset{ 0.f };
    float3 _joint{ 0.f };
    /// The same joint in the parent's space
    float3 _jointInParent{ 0.f };
    /// Kilograms. A backend may shift mass between parts to keep the joints stable; their sum stays the same.
    F32 _mass = 1.f;
    /// Largest swing either way about the part's X and Z axes
    F32 _swingXDegrees = 0.f;
    F32 _swingZDegrees = 0.f;
    /// Twist range about the part's Y axis
    F32 _twistMinDegrees = 0.f;
    F32 _twistMaxDegrees = 0.f;
    /// Index of an earlier part, or -1 for the first part, which is the only root
    I32 _parent = -1;
    PhysicsRagdollShape _shape = PhysicsRagdollShape::CAPSULE;
};

struct PhysicsRagdollDescription
{
    /// Only read while the ragdoll is created
    std::span<const PhysicsRagdollPart> _parts;
    /// Torque each joint resists turning with (N*m)
    F32 _jointFriction = Config::Physics::DEFAULT_RAGDOLL_JOINT_FRICTION;
    F32 _linearDamping = Config::Physics::DEFAULT_RAGDOLL_LINEAR_DAMPING;
    F32 _angularDamping = Config::Physics::DEFAULT_RAGDOLL_ANGULAR_DAMPING;
};

/// World pose of one part's origin
struct PhysicsRagdollPose
{
    quatf _orientation{};
    float3 _position{ 0.f };
};

struct PhysicsRagdollStart
{
    /// One pose per part, in the order of the description
    std::span<const PhysicsRagdollPose> _pose;
    /// Added to _velocity, one per part (m/s), for pushes that differ along the body such as a blast. Empty for none.
    std::span<const float3> _partVelocities;
    /// Given to every part (m/s)
    float3 _velocity{ 0.f };
    /// Applied to _impulsePart at a world point (N*s)
    float3 _impulse{ 0.f };
    float3 _impulsePoint{ 0.f };
    U32 _impulsePart = 0u;
};

/// Null when a backend can build the description, otherwise what is wrong with it
[[nodiscard]] const char* FindRagdollError( const PhysicsRagdollDescription& description ) noexcept;
[[nodiscard]] bool IsValidRagdollStart( const PhysicsRagdollStart& start, size_t partCount ) noexcept;

/// A jointed set of bodies, created parked by PhysicsAPIWrapper::createRagdoll and owned by the caller, who can keep and
/// restart it any number of times. Nothing after creation allocates in engine code, though the physics library may.
/// Use it on the game thread, outside the physics step.
/// The parts are always debris, and no query ever reports one, not even with PhysicsQueryScope::WITH_DEBRIS, because they
/// belong to no scene node. A character that must stay hittable while limp keeps its hit volumes or its capsule.
/// The ragdoll belongs to no scene either: its owner parks it when the scene is left, or it falls once the floor is gone.
class PhysicsRagdoll
{
public:
    virtual ~PhysicsRagdoll() = default;

    [[nodiscard]] virtual size_t partCount() const noexcept = 0;
    /// Puts the parts into the world at a pose, dropping whatever they did before. False, changing nothing, when the
    /// start is invalid or the physics world is gone.
    [[nodiscard]] virtual bool start( const PhysicsRagdollStart& start ) = 0;
    /// Takes the parts out of the world, where they cost no simulation time. Does nothing while parked.
    virtual void park() = 0;
    [[nodiscard]] virtual bool isParked() const noexcept = 0;
    /// True once every part sleeps, until something wakes one. False while parked.
    [[nodiscard]] virtual bool isAtRest() const = 0;
    /// Writes one world pose per part. False, writing nothing, while parked or when the span has another size.
    [[nodiscard]] virtual bool readPose( std::span<PhysicsRagdollPose> poseOut ) const = 0;
};

FWD_DECLARE_MANAGED_CLASS( PhysicsRagdoll );

} // namespace Divide

#endif //DVD_PHYSICS_RAGDOLL_H_
