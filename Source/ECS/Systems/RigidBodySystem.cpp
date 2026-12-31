
#include "Headers/RigidBodySystem.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Physics/Headers/PXDevice.h"
#include "Graphs/Headers/SceneGraphNode.h"

#include <chrono>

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
        if (!_sceneActive)
        {
            return;
        }

        _showsCollider = false;
        PXDevice& pfx = context().pfx();
        for (RigidBodyComponent* comp : _componentCache)
        {
            _showsCollider = _showsCollider || comp->showCollider();

            // A character controller owns its node's collision through its inner body
            if (comp->parentSGN()->HasComponents(ComponentType::CHARACTER_CONTROLLER))
            {
                comp->_rigidBody.reset();
                continue;
            }

            if ( std::exchange( comp->_rebuildBody, false ) )
            {
                comp->_rigidBody.reset();
            }

            if (comp->_rigidBody != nullptr && comp->parentSGN()->handle()._type == SceneNodeType::TYPE_SUBMESH &&
                (!pfx.supportsRigidActor(comp->parentSGN()) ||
                 comp->_appliedSubmeshCollider != comp->staticSubmeshCollider()))
            {
                comp->_rigidBody.reset();
            }

            if (comp->_rigidBody != nullptr)
            {
                if (comp->_appliedCollisionGroup != comp->physicsCollisionGroup())
                {
                    // Pose first, so a body switching to dynamic starts where its node is
                    comp->_rigidBody->syncFromSceneNode();
                    comp->_appliedCollisionGroup = comp->physicsCollisionGroup();
                    comp->_rigidBody->physicsCollisionGroup(comp->_appliedCollisionGroup);
                }
                else
                {
                    comp->_rigidBody->syncShapeFromSceneNode();
                }
            }
            else if (pfx.supportsRigidActor(comp->parentSGN()))
            {
                comp->_rigidBody.reset(pfx.createRigidActor(comp->parentSGN(), *comp));
                comp->_appliedCollisionGroup = comp->physicsCollisionGroup();
                if (comp->_rigidBody != nullptr && comp->parentSGN()->handle()._type == SceneNodeType::TYPE_SUBMESH)
                {
                    comp->_appliedSubmeshCollider = comp->staticSubmeshCollider();
                }
            }
        }
    }

    void RigidBodySystem::syncExistingBodies(const U64 simulatedStepUS)
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );

        if (!_sceneActive)
        {
            return;
        }

        const bool measure = RenderSmokeTest::PerfModeRequested();
        const auto syncStart = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};

        for (RigidBodyComponent* comp : _componentCache)
        {
            if (comp->_rigidBody != nullptr)
            {
                comp->_rigidBody->syncPoseFromSceneNode(simulatedStepUS);
            }
        }

        if (measure) [[unlikely]]
        {
            const U64 syncUS = to_U64(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - syncStart).count());
            context().pfx().getImpl().noteSyncUS(syncUS);
        }
    }

    void RigidBodySystem::sceneActive(const bool state)
    {
        if (_sceneActive == state)
        {
            return;
        }

        _sceneActive = state;
        for (RigidBodyComponent* comp : _componentCache)
        {
            if (comp->_rigidBody != nullptr)
            {
                comp->_rigidBody->sceneActive(state);
            }
        }
    }

    void RigidBodySystem::onSimulationReset()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Physics );

        refreshComponentCache();
        for ( RigidBodyComponent* comp : _componentCache )
        {
            if ( comp->_rigidBody != nullptr )
            {
                comp->_rigidBody->resetSimulationState();
            }
        }
    }

} //namespace Divide
