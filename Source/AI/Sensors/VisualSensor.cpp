

#include "Headers/VisualSensor.h"

#include "AI/Headers/AIEntity.h"
#include "Utility/Headers/Localization.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Dynamics/Entities/Units/Headers/NPC.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide {
using namespace AI;

VisualSensor::VisualSensor(AIEntity* const parentEntity)
    : Sensor(parentEntity, SensorType::VISUAL_SENSOR)
{
}

VisualSensor::~VisualSensor() = default;

void VisualSensor::followSceneGraphNode(const U32 containerID, SceneGraphNode* node)
{
    DIVIDE_ASSERT(node != nullptr);

    NodeContainer& container = _nodeContainerMap[containerID];
    const TrackedNode trackedNode
    {
        ._lastPosition = node->get<TransformComponent>()->getWorldPosition(),
        ._node = node
    };

    if (!container.emplace(node->getGUID(), trackedNode).second)
    {
        Console::errorfn(LOCALE_STR("AI_DUPLICATE_SENSOR_INPUT_ERROR"));
    }
}

void VisualSensor::unfollowSceneGraphNode(const U32 containerID, const I64 nodeGUID)
{
    DIVIDE_ASSERT(nodeGUID != 0, "VisualSensor error: Invalid node GUID specified for unfollow function");

    const NodeContainerMap::iterator container = _nodeContainerMap.find(containerID);
    if (container != std::end(_nodeContainerMap))
    {
        container->second.erase(nodeGUID);
    }
}

void VisualSensor::update( [[maybe_unused]] const U64 deltaTimeUS)
{
    for (NodeContainerMap::value_type& container : _nodeContainerMap)
    {
        for (NodeContainer::value_type& entry : container.second)
        {
            TrackedNode& trackedNode = entry.second;
            if (trackedNode._node != nullptr)
            {
                trackedNode._lastPosition = trackedNode._node->get<TransformComponent>()->getWorldPosition();
            }
        }
    }
}

SceneGraphNode* VisualSensor::findClosestNode(const U32 containerID)
{
    const NodeContainerMap::const_iterator container = _nodeContainerMap.find(containerID);
    if (container == std::cend(_nodeContainerMap))
    {
        return nullptr;
    }

    const NPC* const unit = _parentEntity->getUnitRef();
    if (unit == nullptr)
    {
        return nullptr;
    }

    const float3& currentPosition = unit->getCurrentPosition();
    SceneGraphNode* nearestNode = nullptr;
    F32 nearestDistanceSq = F32_MAX;
    for (const NodeContainer::value_type& entry : container->second)
    {
        const F32 distanceSq = currentPosition.distanceSquared(entry.second._lastPosition);
        if (distanceSq < nearestDistanceSq)
        {
            nearestDistanceSq = distanceSq;
            nearestNode = entry.second._node;
        }
    }

    return nearestNode;
}

bool VisualSensor::getDistanceToNodeSq(const U32 containerID, const I64 nodeGUID, F32& distanceOut)
{
    DIVIDE_ASSERT( nodeGUID != 0, "VisualSensor error: Invalid node GUID specified for distance request");
    distanceOut = F32_MAX;

    NPC* const unit = _parentEntity->getUnitRef();
    if (unit != nullptr)
    {
        distanceOut = unit->getCurrentPosition().distanceSquared( getNodePosition(containerID, nodeGUID) );
        return true;
    }

    return false;
}

float3 VisualSensor::getNodePosition(const U32 containerID, const I64 nodeGUID)
{
    DIVIDE_ASSERT( nodeGUID != 0, "VisualSensor error: Invalid node GUID specified for position request");

    const NodeContainerMap::const_iterator container = _nodeContainerMap.find(containerID);
    if (container != std::cend(_nodeContainerMap))
    {
        const NodeContainer::const_iterator it = container->second.find(nodeGUID);
        if (it != std::cend(container->second))
        {
            return it->second._lastPosition;
        }
    }

    return float3( F32_MAX );
}

}  // namespace Divide
