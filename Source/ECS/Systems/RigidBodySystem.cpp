

#include "Headers/RigidBodySystem.h"

#include "Core/Headers/PlatformContext.h"
#include "Physics/Headers/PXDevice.h"
#include "Graphs/Headers/SceneGraphNode.h"

namespace Divide {
    RigidBodySystem::RigidBodySystem(ECS::ECSEngine& parentEngine, PlatformContext& context)
        : PlatformContextComponent(context),
          ECSSystem(parentEngine)
    {
    }

    void RigidBodySystem::OnFrameStart()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Parent::OnFrameStart();
        PXDevice& pfx = context().pfx();
        for (RigidBodyComponent* comp : _componentCache)
        {
            if (comp->_rigidBody != nullptr)
            {
                // Pose first, so a body switching to dynamic starts where its node is
                comp->_rigidBody->syncFromSceneNode();

                if (comp->_appliedCollisionGroup != comp->physicsCollisionGroup())
                {
                    comp->_appliedCollisionGroup = comp->physicsCollisionGroup();
                    comp->_rigidBody->physicsCollisionGroup(comp->_appliedCollisionGroup);
                }
            }
            else if (pfx.supportsRigidActor(comp->parentSGN()))
            {
                // createRigidActor applies the component's current group
                comp->_rigidBody.reset(pfx.createRigidActor(comp->parentSGN(), *comp));
                comp->_appliedCollisionGroup = comp->physicsCollisionGroup();
            }
        }
    }

} //namespace Divide
