

#include "Headers/Unit.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Core/Headers/Application.h"
#include "Managers/Headers/FrameListenerManager.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide {
namespace TypeUtil {
    const char* UnitTypeToString(const UnitType unitType) noexcept {
        return Names::unitType[to_base(unitType)];
    }

    UnitType StringToUnitType(const string& name) {
        for (U8 i = 0; i < to_U8(UnitType::COUNT); ++i) {
            if (strcmp(name.c_str(), Names::unitType[i]) == 0) {
                return static_cast<UnitType>(i);
            }
        }

        return UnitType::COUNT;
    }
}

Unit::Unit(const UnitType type)
    : _type(type),
      _moveSpeed(Metric::Base(1.0f)),
      _acceleration(Metric::Base(1.0f)),
      _moveTolerance(0.1f),
      _node(nullptr)
{
}

void Unit::setParentNode(SceneGraphNode* node) {
    _node = node;
    _currentPosition = _node->get<TransformComponent>()->getWorldPosition();
}

/// Pathfinding, collision detection, animation playback should all be
/// controlled from here
bool Unit::moveTo(const float3& targetPosition, const U64 deltaTimeUS)
{
    // We should always have a node
    if (!_node)
    {
        return false;
    }

    LockGuard<SharedMutex> w_lock(_unitUpdateMutex);
    TransformComponent* nodeTransformComponent = _node->get<TransformComponent>();
    // We receive move request every frame for now (or every task tick)
    // Start plotting a course from our current position
    _currentPosition = nodeTransformComponent->getWorldPosition();
    _currentTargetPosition = targetPosition;

    const float3 toTarget = _currentTargetPosition - _currentPosition;
    const F32 distance = toTarget.length();
    if (distance <= _moveTolerance)
    {
        return true;
    }

    const F32 maxStep = to_F32(_moveSpeed * Time::MicrosecondsToSeconds<D64>(deltaTimeUS));
    const F32 step = std::clamp(maxStep, 0.f, distance);
    if (step > 0.f)
    {
        nodeTransformComponent->translate(toTarget * (step / distance));
    }

    return distance - step <= _moveTolerance;
}

/// Move along the X axis
bool Unit::moveToX(const F32 targetPosition, const U64 deltaTimeUS )
{
    if (!_node) {
        return false;
    }
    {
        /// Update current position
        LockGuard<SharedMutex> w_lock(_unitUpdateMutex);
        _currentPosition = _node->get<TransformComponent>()->getWorldPosition();
    }
    return moveTo(float3(targetPosition,
                            _currentPosition.y,
                            _currentPosition.z),
                            deltaTimeUS);
}

/// Move along the Y axis
bool Unit::moveToY(const F32 targetPosition, const U64 deltaTimeUS )
{
    if (!_node) {
        return false;
    }
    {
        /// Update current position
        LockGuard<SharedMutex> w_lock(_unitUpdateMutex);
        _currentPosition = _node->get<TransformComponent>()->getWorldPosition();
    }
    return moveTo(float3(_currentPosition.x,
                            targetPosition,
                            _currentPosition.z),
                            deltaTimeUS);
}

/// Move along the Z axis
bool Unit::moveToZ(const F32 targetPosition, const U64 deltaTimeUS )
{
    if (!_node) {
        return false;
    }
    {
        /// Update current position
        LockGuard<SharedMutex> w_lock(_unitUpdateMutex);
        _currentPosition = _node->get<TransformComponent>()->getWorldPosition();
    }
    return moveTo(float3(_currentPosition.x,
                            _currentPosition.y,
                            targetPosition),
                            deltaTimeUS);
}

/// Further improvements may imply a cooldown and collision detection at
/// destination (thus the if-check at the end)
bool Unit::teleportTo(const float3& targetPosition) {
    if (!_node) {
        return false;
    }
    LockGuard<SharedMutex> w_lock(_unitUpdateMutex);
    /// We receive move request every frame for now (or every task tick)
    /// Check if the current request is already processed
    if (!_currentTargetPosition.compare(targetPosition, 0.00001f)) {
        /// Update target
        _currentTargetPosition = targetPosition;
    }
    TransformComponent* nodeTransformComponent =
        _node->get<TransformComponent>();
    /// Start plotting a course from our current position
    _currentPosition = nodeTransformComponent->getWorldPosition();
    /// teleport to desired position
    nodeTransformComponent->setPosition(_currentTargetPosition);
    /// Update current position
    _currentPosition = nodeTransformComponent->getWorldPosition();
    /// And check if we arrived
    if (_currentTargetPosition.compare(_currentPosition, 0.0001f)) {
        return true;  ///< yes
    }

    return false;  ///< no
}

void Unit::setAttribute(const U32 attributeID, const I32 initialValue) {
    _attributes[attributeID] = initialValue;
}

I32 Unit::getAttribute(const U32 attributeID) const {
    const AttributeMap::const_iterator it = _attributes.find(attributeID);
    if (it != std::end(_attributes)) {
        return it->second;
    }

    return -1;
}

} //namespace Divide
