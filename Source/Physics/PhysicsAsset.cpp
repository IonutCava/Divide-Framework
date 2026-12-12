

#include "Headers/PhysicsAsset.h"

#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide {
PhysicsAsset::PhysicsAsset(RigidBodyComponent& parent) noexcept
    : _parentComponent(parent)
{
}

void PhysicsAsset::physicsCollisionGroup([[maybe_unused]] const PhysicsGroup group) {
}

void PhysicsAsset::syncShapeFromSceneNode()
{
}

void PhysicsAsset::syncPoseFromSceneNode([[maybe_unused]] const U64 simulatedStepUS)
{
}

void PhysicsAsset::syncFromSceneNode()
{
    syncShapeFromSceneNode();
    syncPoseFromSceneNode(0u);
}

U64 PhysicsAsset::simulationMoveGeneration() const noexcept
{
    return 0u;
}

void PhysicsAsset::sceneActive([[maybe_unused]] const bool state)
{
}

void PhysicsAsset::resetSimulationState()
{
}

TransformValues PhysicsAsset::PendingWorldTransform(const TransformComponent& transform)
{
    return Attorney::TransformComponentPhysics::pendingWorldValues(transform);
}

TransformValues PhysicsAsset::PendingLocalTransform(const TransformComponent& transform)
{
    return Attorney::TransformComponentPhysics::pendingLocalValues(transform);
}

} //namespace Divide
