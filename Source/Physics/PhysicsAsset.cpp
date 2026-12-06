

#include "Headers/PhysicsAsset.h"

#include "Core/Headers/PlatformContext.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide {
PhysicsAsset::PhysicsAsset(RigidBodyComponent& parent) noexcept
    : PhysicsAsset(parent, parent.parentSGN()->context().pfx())
{
}

PhysicsAsset::PhysicsAsset(RigidBodyComponent& parent, PXDevice& pfx) noexcept
    : _parentComponent(parent)
    , _context(pfx)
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

TransformValues PhysicsAsset::PendingWorldTransform(const TransformComponent& transform)
{
    return Attorney::TransformComponentPhysics::pendingWorldValues(transform);
}

TransformValues PhysicsAsset::PendingLocalTransform(const TransformComponent& transform)
{
    return Attorney::TransformComponentPhysics::pendingLocalValues(transform);
}

} //namespace Divide
