

#include "Headers/PhysicsAsset.h"

#include "Core/Headers/PlatformContext.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide {
PhysicsAsset::PhysicsAsset(RigidBodyComponent& parent) noexcept
    : _parentComponent(parent)
    , _context(parent.parentSGN()->context().pfx())
{
}

void PhysicsAsset::physicsCollisionGroup([[maybe_unused]] const PhysicsGroup group) {
}

void PhysicsAsset::syncFromSceneNode()
{
}

bool PhysicsAsset::isSimulated() const noexcept
{
    return false;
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
