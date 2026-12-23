// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_PHYSICS_JOLT_RAGDOLL_H_
#define DVD_PHYSICS_JOLT_RAGDOLL_H_

#include "Physics/Headers/PhysicsRagdoll.h"

#include <Jolt/Jolt.h>
#include <Jolt/Physics/Ragdoll/Ragdoll.h>

namespace JPH
{
class PhysicsSystem;
}

namespace Divide
{

class JoltRagdoll final : public PhysicsRagdoll
{
public:
    /// Null when the world has no room for the parts. The description must have no error. The ragdoll stays listed in live
    /// until it is destroyed or detached.
    [[nodiscard]] static std::unique_ptr<JoltRagdoll> Create( const PhysicsRagdollDescription& description,
                                                              JPH::PhysicsSystem& system,
                                                              vector<JoltRagdoll*>& live );

    ~JoltRagdoll() override;

    JoltRagdoll( const JoltRagdoll& ) = delete;
    JoltRagdoll& operator=( const JoltRagdoll& ) = delete;

    /// Gives the bodies back before the physics world goes away; the handle stays valid and does nothing from then on
    void detach();

    [[nodiscard]] size_t partCount() const noexcept override { return _partCount; }
    [[nodiscard]] bool start( const PhysicsRagdollStart& start ) override;
    void park() override;
    [[nodiscard]] bool isParked() const noexcept override { return !_inWorld; }
    [[nodiscard]] bool isAtRest() const override;
    [[nodiscard]] bool readPose( std::span<PhysicsRagdollPose> poseOut ) const override;

private:
    JoltRagdoll( JPH::Ref<JPH::Ragdoll> ragdoll, JPH::PhysicsSystem& system, vector<JoltRagdoll*>& live );

    JPH::Ref<JPH::Ragdoll> _ragdoll;
    JPH::PhysicsSystem& _system;
    vector<JoltRagdoll*>& _live;
    size_t _partCount = 0u;
    bool _inWorld = false;
};

} // namespace Divide

#endif //DVD_PHYSICS_JOLT_RAGDOLL_H_
