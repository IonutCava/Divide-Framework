// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsPlayTools.h"
#include "Headers/Scene.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/CharacterControllerComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Predefined/Headers/Box3D.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "GUI/Headers/SceneGUIElements.h"
#include "Physics/Headers/PXDevice.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Utility/Headers/TextLabel.h"

namespace Divide
{
    namespace
    {
        constexpr const char* g_hudTextName = "PhysicsPlayTools";

        [[nodiscard]] F32 StepGeometric(const F32 value, const I32 ticks, const F32 step, const F32 minValue, const F32 maxValue) noexcept
        {
            return std::clamp(value * std::pow(step, to_F32(ticks)), minValue, maxValue);
        }

        [[nodiscard]] float3 ClampLength(const float3& value, const F32 maxLength) noexcept
        {
            const F32 lengthSq = value.lengthSquared();
            return lengthSq > maxLength * maxLength ? value * (maxLength / std::sqrt(lengthSq)) : value;
        }

        [[nodiscard]] float3 FeetOf(const SceneGraphNode& node)
        {
            const TransformComponent* transform = node.get<TransformComponent>();
            return transform != nullptr ? transform->getWorldPosition() : VECTOR3_ZERO;
        }
    }

    void PhysicsPlayTools::PlayerState::hold(const bool state) noexcept
    {
        _held = state;
        if (!state)
        {
            releaseGrab();
            _pokeRequested = false;
            _pendingWheel = 0;
            _pendingSpawn = SpawnShape::COUNT;
        }
    }

    void PhysicsPlayTools::PlayerState::pressGrab(const int2 cursor) noexcept
    {
        if (_held)
        {
            _cursor = cursor;
            _grabRequested = true;
        }
    }

    void PhysicsPlayTools::PlayerState::releaseGrab() noexcept
    {
        _grabRequested = false;
        clearGrab();
    }

    void PhysicsPlayTools::PlayerState::poke(const int2 cursor) noexcept
    {
        if (_held)
        {
            _cursor = cursor;
            _pokeRequested = true;
        }
    }

    void PhysicsPlayTools::PlayerState::wheel(const I32 ticks) noexcept
    {
        if (_held || grabbing())
        {
            _pendingWheel += ticks;
        }
    }

    void PhysicsPlayTools::PlayerState::toggleMode() noexcept
    {
        if (_held)
        {
            _mode = _mode == PhysicsDragMode::SPRING ? PhysicsDragMode::CARRY : PhysicsDragMode::SPRING;
        }
    }

    void PhysicsPlayTools::PlayerState::requestSpawn(const SpawnShape shape) noexcept
    {
        if (_held)
        {
            _pendingSpawn = shape;
        }
    }

    void PhysicsPlayTools::PlayerState::consumeWheel() noexcept
    {
        if (_pendingWheel == 0)
        {
            return;
        }

        if (grabbing())
        {
            _holdDistance = StepHoldDistance(_holdDistance, _pendingWheel);
        }
        else
        {
            _impulse = StepImpulse(_impulse, _pendingWheel);
        }
        _pendingWheel = 0;
    }

    void PhysicsPlayTools::PlayerState::clearGrab() noexcept
    {
        _grabbedNode = -1;
        _grabbingCharacter = false;
        _characterGrabOffset = VECTOR3_ZERO;
    }

    F32 PhysicsPlayTools::StepHoldDistance(const F32 distance, const I32 ticks) noexcept
    {
        return StepGeometric(distance, ticks, Config::Physics::PLAY_TOOL_HOLD_DISTANCE_STEP,
                             Config::Physics::PLAY_TOOL_MIN_HOLD_DISTANCE, Config::Physics::PLAY_TOOL_MAX_HOLD_DISTANCE);
    }

    F32 PhysicsPlayTools::StepImpulse(const F32 impulse, const I32 ticks) noexcept
    {
        return StepGeometric(impulse, ticks, Config::Physics::PLAY_TOOL_IMPULSE_STEP,
                             Config::Physics::PLAY_TOOL_MIN_IMPULSE, Config::Physics::PLAY_TOOL_MAX_IMPULSE);
    }

    float3 PhysicsPlayTools::CharacterDragVelocity(const float3& velocity, const float3& error, const float3& gravityStep,
                                                   const PhysicsDragMode mode, const F32 deltaTimeSec) noexcept
    {
        if (deltaTimeSec <= 0.f)
        {
            return velocity;
        }

        if (mode == PhysicsDragMode::CARRY)
        {
            return ClampLength(error / deltaTimeSec - gravityStep, Config::Physics::PLAY_TOOL_MAX_CARRY_SPEED);
        }

        const F32 omega = 2.f * M_PI_f * Config::Physics::PLAY_TOOL_SPRING_FREQUENCY_HZ;
        const float3 change = ClampLength((error * (omega * omega) - velocity * (2.f * omega)) * deltaTimeSec,
                                          Config::Physics::PLAY_TOOL_MAX_ACCELERATION * deltaTimeSec);
        return velocity + change - gravityStep;
    }

    const char* PhysicsPlayTools::ModeName(const PhysicsDragMode mode) noexcept
    {
        return mode == PhysicsDragMode::CARRY ? "Carry" : "Spring";
    }

    PhysicsPlayTools::PhysicsPlayTools(Scene& parentScene) noexcept
        : _parentScene(parentScene)
    {
    }

    bool PhysicsPlayTools::cursorRay(const PlayerIndex idx, const int2 cursor, float3& originOut, float3& directionOut) const
    {
        const Camera* camera = _parentScene.playerCamera(idx);
        if (camera == nullptr)
        {
            return false;
        }

        const vec2<U16> resolution = _parentScene.context().gfx().renderingResolution();
        directionOut = camera->unProject(to_F32(cursor.x),
                                         to_F32(resolution.height) - to_F32(cursor.y),
                                         { 0, 0, resolution.width, resolution.height });
        originOut = camera->snapshot()._eye;
        return true;
    }

    SceneGraphNode* PhysicsPlayTools::pick(const PlayerIndex idx, const int2 cursor, float3& hitPointOut, float3& rayDirectionOut)
    {
        float3 origin;
        if (!cursorRay(idx, cursor, origin, rayDirectionOut))
        {
            return nullptr;
        }

        const Camera* camera = _parentScene.playerCamera(idx);
        if (_parentScene.context().pfx().intersect(Ray{ origin, rayDirectionOut }, camera->snapshot()._zPlanes, _hits, _rayScratch) != PhysicsQueryStatus::EXECUTED)
        {
            return nullptr;
        }

        const SGNRayResult* nearest = nullptr;
        for (const SGNRayResult& hit : _hits)
        {
            if (!hit.inside && hit.dist >= 0.f && (nearest == nullptr || hit.dist < nearest->dist))
            {
                nearest = &hit;
            }
        }

        if (nearest == nullptr)
        {
            return nullptr;
        }

        hitPointOut = origin + rayDirectionOut * nearest->dist;
        return _parentScene.sceneGraph()->findNode(nearest->sgnGUID);
    }

    void PhysicsPlayTools::beginGrab(const PlayerIndex idx, PlayerState& state)
    {
        state._grabRequested = false;

        float3 hitPoint, direction;
        SceneGraphNode* node = pick(idx, state._cursor, hitPoint, direction);
        if (node == nullptr)
        {
            return;
        }

        float3 origin;
        if (!cursorRay(idx, state._cursor, origin, direction))
        {
            return;
        }

        if (node->get<CharacterControllerComponent>() != nullptr)
        {
            state._grabbingCharacter = true;
            state._characterGrabOffset = hitPoint - FeetOf(*node);
        }
        else if (!_parentScene.context().pfx().beginDrag(idx, *node, hitPoint))
        {
            return;
        }

        state._grabbedNode = node->getGUID();
        state._holdDistance = std::clamp(origin.distance(hitPoint), Config::Physics::PLAY_TOOL_MIN_HOLD_DISTANCE, Config::Physics::PLAY_TOOL_MAX_HOLD_DISTANCE);
    }

    void PhysicsPlayTools::applyPoke(const PlayerIndex idx, PlayerState& state)
    {
        state._pokeRequested = false;

        float3 hitPoint, direction;
        SceneGraphNode* node = pick(idx, state._cursor, hitPoint, direction);
        if (node == nullptr)
        {
            return;
        }

        const float3 impulse = direction * state._impulse;
        if (CharacterControllerComponent* character = node->get<CharacterControllerComponent>())
        {
            character->velocity(character->velocity() + impulse / std::max(character->settings()._mass, Config::Physics::MIN_CHARACTER_MASS));
            return;
        }

        DIVIDE_UNUSED(_parentScene.context().pfx().applyImpulse(*node, impulse, hitPoint));
    }

    void PhysicsPlayTools::updateGrab(const PlayerIndex idx, PlayerState& state, const F32 deltaTimeSec)
    {
        SceneGraphNode* node = _parentScene.sceneGraph()->findNode(state._grabbedNode);
        float3 origin, direction;
        if (node == nullptr || !cursorRay(idx, state._cursor, origin, direction))
        {
            endPlayer(idx);
            return;
        }

        const float3 target = origin + direction * state._holdDistance;
        if (!state._grabbingCharacter)
        {
            float3 grabPoint;
            if (!_parentScene.context().pfx().dragGrabPoint(idx, grabPoint))
            {
                endPlayer(idx);
                return;
            }
            _parentScene.context().pfx().dragTarget(idx, target, state._mode);
            return;
        }

        CharacterControllerComponent* character = node->get<CharacterControllerComponent>();
        if (character == nullptr)
        {
            endPlayer(idx);
            return;
        }

        const float3 gravityStep = _parentScene.state()->physicsSettings()._gravity * character->settings()._gravityScale * deltaTimeSec;
        const float3 error = target - (FeetOf(*node) + state._characterGrabOffset);
        character->velocity(CharacterDragVelocity(character->velocity(), error, gravityStep, state._mode, deltaTimeSec));
    }

    void PhysicsPlayTools::fixedUpdate(const U64 deltaTimeUS)
    {
        const F32 deltaTimeSec = Time::MicrosecondsToSeconds<F32>(deltaTimeUS);

        for (U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i)
        {
            const PlayerIndex idx = i;
            PlayerState& state = _players[idx];
            state.consumeWheel();

            if (state._grabRequested)
            {
                endPlayer(idx);
                beginGrab(idx, state);
            }
            if (state._pokeRequested)
            {
                applyPoke(idx, state);
            }
            if (state.grabbing())
            {
                updateGrab(idx, state, deltaTimeSec);
            }
            else
            {
                _parentScene.context().pfx().endDrag(idx);
            }
        }

        launchSpawned();
    }

    void PhysicsPlayTools::launchSpawned()
    {
        for (SpawnedNode& spawned : _spawned)
        {
            if (spawned._guid == -1 || spawned._launched)
            {
                continue;
            }

            const SceneGraphNode* node = _parentScene.sceneGraph()->findNode(spawned._guid);
            if (node == nullptr)
            {
                spawned = {};
                continue;
            }

            spawned._launched = _parentScene.context().pfx().setLinearVelocity(*node, spawned._launchVelocity);
        }
    }

    void PhysicsPlayTools::spawn(const PlayerIndex idx, const SpawnShape shape)
    {
        float3 origin, direction;
        if (!cursorRay(idx, _players[idx]._cursor, origin, direction))
        {
            return;
        }

        SpawnedNode& slot = _spawned[_nextSpawnSlot];
        _nextSpawnSlot = (_nextSpawnSlot + 1u) % Config::Physics::PLAY_TOOL_MAX_SPAWNED_NODES;
        if (slot._guid != -1)
        {
            DIVIDE_UNUSED(_parentScene.sceneGraph()->removeNode(slot._guid));
            slot = {};
        }

        const string nodeName = Util::StringFormat("PhysicsToolSpawn_{}", _spawnCounter++);

        SceneNodeHandle handle{};
        Handle<Material> materialHandle = INVALID_HANDLE<Material>;
        if (shape == SpawnShape::BALL)
        {
            ResourceDescriptor<Sphere3D> descriptor((nodeName + "_n").c_str());
            descriptor.enumValue(Util::FLOAT_TO_UINT(Config::Physics::PLAY_TOOL_SPAWN_BALL_RADIUS));
            const Handle<Sphere3D> sphere = CreateResource(descriptor);
            materialHandle = Get(sphere)->getMaterialTemplate();
            handle = FromHandle(sphere);
        }
        else
        {
            constexpr F32 side = Config::Physics::PLAY_TOOL_SPAWN_BOX_SIZE;
            ResourceDescriptor<Box3D> descriptor((nodeName + "_n").c_str());
            descriptor.data({ Util::FLOAT_TO_UINT(side), Util::FLOAT_TO_UINT(side), Util::FLOAT_TO_UINT(side) });
            const Handle<Box3D> box = CreateResource(descriptor);
            materialHandle = Get(box)->getMaterialTemplate();
            handle = FromHandle(box);
        }

        ResourcePtr<Material> material = Get(materialHandle);
        material->properties().shadingMode(ShadingMode::PBR_MR);
        material->properties().baseColour(FColour4(0.55f, 0.55f, 0.55f, 1.f));
        material->properties().roughness(0.7f);
        material->properties().metallic(0.f);

        SceneGraphNodeDescriptor nodeDescriptor{};
        nodeDescriptor._name = nodeName.c_str();
        nodeDescriptor._serialize = false;
        nodeDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
        nodeDescriptor._nodeHandle = handle;
        nodeDescriptor._componentMask = to_base(ComponentType::TRANSFORM) |
                                        to_base(ComponentType::BOUNDS) |
                                        to_base(ComponentType::RIGID_BODY) |
                                        to_base(ComponentType::RENDERING);

        SceneGraphNode* node = _parentScene.sceneGraph()->getRoot()->addChildNode(nodeDescriptor);
        if (node == nullptr)
        {
            return;
        }

        node->get<TransformComponent>()->setPosition(origin + direction * Config::Physics::PLAY_TOOL_SPAWN_DISTANCE);
        node->get<RigidBodyComponent>()->physicsCollisionGroup(PhysicsGroup::GROUP_DYNAMIC);

        slot._guid = node->getGUID();
        slot._launchVelocity = direction * Config::Physics::PLAY_TOOL_SPAWN_SPEED;
        slot._launched = false;
    }

    void PhysicsPlayTools::frameStarted()
    {
        for (U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i)
        {
            PlayerState& state = _players[i];
            if (state._pendingSpawn != SpawnShape::COUNT)
            {
                spawn(i, state._pendingSpawn);
                state._pendingSpawn = SpawnShape::COUNT;
            }
        }

        refreshHud();
    }

    void PhysicsPlayTools::refreshHud()
    {
        const PlayerState& state = _players[0];

        const HudKey key
        {
            ._grabbedNode = state._grabbedNode,
            ._holdDecimetres = to_I32(std::round(state._holdDistance * 10.f)),
            ._impulse = to_I32(std::round(state._impulse)),
            ._mode = state._mode,
            ._visible = state._held || state.grabbing()
        };
        if (_hudCreated && key == _hudKey)
        {
            return;
        }
        _hudKey = key;

        constexpr const char* bindings = "G + left mouse: grab and throw | G + right mouse: push | G + wheel: strength or distance | G + T: drag mode | G + B: box | G + N: ball";
        string text;
        if (state.grabbing())
        {
            const SceneGraphNode* node = _parentScene.sceneGraph()->findNode(state._grabbedNode);
            text = Util::StringFormat("Physics tools (hold G) | Drag: {} | Impulse: {:.0f} N*s\n{}\nHolding [ {} ] at {:.1f} m",
                                      ModeName(state._mode), state._impulse, bindings,
                                      node != nullptr ? node->name().c_str() : "?", state._holdDistance);
        }
        else
        {
            text = Util::StringFormat("Physics tools (hold G) | Drag: {} | Impulse: {:.0f} N*s\n{}\n{}",
                                      ModeName(state._mode), state._impulse, bindings, key._visible ? "Tool active" : "");
        }

        SceneGUIElements* gui = _parentScene.GUI().get();
        if (gui == nullptr)
        {
            return;
        }

        if (!_hudCreated)
        {
            DIVIDE_UNUSED(gui->addText(g_hudTextName, pixelPosition(20, 60), Font::DIVIDE_DEFAULT, UColour4(255, 255, 255, 255), text, true, 18u));
            _hudCreated = true;
            return;
        }

        DIVIDE_UNUSED(gui->modifyText(g_hudTextName, text, true));
    }

    void PhysicsPlayTools::endPlayer(const PlayerIndex idx)
    {
        _players[idx].clearGrab();
        _parentScene.context().pfx().endDrag(idx);
    }

    void PhysicsPlayTools::endAll()
    {
        for (U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i)
        {
            _players[i].hold(false);
            endPlayer(i);
        }
    }

} // namespace Divide
