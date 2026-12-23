#include "Headers/None.h"
#include "Graphs/Headers/SceneNodeFwd.h"

namespace Divide
{
    PhysicsNone::PhysicsNone(PlatformContext& context)
        : PhysicsAPIWrapper(context)
    {
    }

    ErrorCode PhysicsNone::initPhysicsAPI([[maybe_unused]] const F32 simSpeed)
    {
        return ErrorCode::NO_ERR;
    }

    bool PhysicsNone::closePhysicsAPI()
    {
        return true;
    }

    void PhysicsNone::frameStartedInternal([[maybe_unused]] const U64 deltaTimeGameUS)
    {
    }

    void PhysicsNone::frameEndedInternal([[maybe_unused]] const U64 deltaTimeGameUS)
    {
    }

    void PhysicsNone::idle()
    {
    }

    bool PhysicsNone::initPhysicsScene([[maybe_unused]] Scene& scene)
    {
        return true;
    }

    bool PhysicsNone::destroyPhysicsScene([[maybe_unused]] const Scene& scene)
    {
        return true;
    }

    void PhysicsNone::applySceneSettings([[maybe_unused]] const PhysicsSceneSettings& settings)
    {
    }

    PhysicsAsset* PhysicsNone::createRigidActor([[maybe_unused]] SceneGraphNode* node, [[maybe_unused]] RigidBodyComponent& parentComp)
    {
        return nullptr;
    }

    bool PhysicsNone::supportsRigidActor([[maybe_unused]] const SceneGraphNode* node) const
    {
        return false;
    }

    PhysicsBodyCounts PhysicsNone::bodyCounts() const
    {
        return {};
    }

    PhysicsQueryStatus PhysicsNone::intersect( [[maybe_unused]] const Ray& intersectionRay,
                                               [[maybe_unused]] const float2 range,
                                               vector<SGNRayResult>& intersectionsOut,
                                               [[maybe_unused]] PhysicsRayQueryScratch& scratch,
                                               [[maybe_unused]] const PhysicsQueryScope scope ) const
    {
        intersectionsOut.clear();
        return PhysicsQueryStatus::UNAVAILABLE;
    }

};
