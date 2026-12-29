// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/PhysicsPlayTools.h"
#include "Headers/Scene.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Editor/Headers/Editor.h"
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
#include "Utility/Headers/Localization.h"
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

    void PhysicsPlayTools::PlayerState::enable(const bool state) noexcept
    {
        _enabled = state;
        if (!state)
        {
            releaseGrab();
            _pokeRequested = false;
            _pendingWheel = 0;
            _pendingSpawn = SpawnShape::COUNT;
            _spawnAwaitingReplacement = false;
        }
    }

    void PhysicsPlayTools::PlayerState::pressGrab(const int2 cursor) noexcept
    {
        if (_enabled)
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
        if (_enabled)
        {
            _cursor = cursor;
            _pokeRequested = true;
        }
    }

    void PhysicsPlayTools::PlayerState::wheel(const I32 ticks) noexcept
    {
        if (_enabled || grabbing())
        {
            _pendingWheel += ticks;
        }
    }

    void PhysicsPlayTools::PlayerState::toggleMode() noexcept
    {
        if (_enabled)
        {
            _mode = _mode == PhysicsDragMode::SPRING ? PhysicsDragMode::CARRY : PhysicsDragMode::SPRING;
        }
    }

    void PhysicsPlayTools::PlayerState::requestSpawn(const SpawnShape shape) noexcept
    {
        if (_enabled)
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

    const char* PhysicsPlayTools::ModeName(const PhysicsDragMode mode)
    {
        if ( Locale::IsInitialized() )
        {
            return mode == PhysicsDragMode::CARRY ? LOCALE_TEXT( "PHYSICS_TOOLS_DRAG_CARRY" ) : LOCALE_TEXT( "PHYSICS_TOOLS_DRAG_SPRING" );
        }
        return mode == PhysicsDragMode::CARRY ? "Carry" : "Spring";
    }

    PhysicsPlayTools::PhysicsPlayTools(Scene& parentScene) noexcept
        : _parentScene(parentScene)
    {
    }

    bool PhysicsPlayTools::cursorRay(const PlayerIndex idx, const int2 cursor, float3& originOut, float3& directionOut) const
    {
        const Camera* camera = _parentScene.displayCamera( idx );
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

        const Camera* camera = _parentScene.displayCamera( idx );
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
        return _parentScene.sceneGraph()->findNodeByGUID(nearest->sgnGUID);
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
        SceneGraphNode* node = _parentScene.sceneGraph()->findNodeByGUID(state._grabbedNode);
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
        // The tool follows simulated time, so Simulation speed and pausing apply to drags, pokes and fuses alike
        const U64 simulatedUS = _parentScene.context().pfx().simulatedTickUS(deltaTimeUS);
        const F32 deltaTimeSec = Time::MicrosecondsToSeconds<F32>(simulatedUS);
        const bool simulating = simulatedUS > 0u;

        for (U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i)
        {
            const PlayerIndex idx = i;
            PlayerState& state = _players[idx];
            state.consumeWheel();

            if (!simulating)
            {
                state._pokeRequested = false;
                continue;
            }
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
        tickGrenades(simulatedUS);
    }

    void PhysicsPlayTools::launchSpawned()
    {
        for (SpawnedNode& spawned : _spawned)
        {
            if (spawned._guid == -1)
            {
                continue;
            }

            const SceneGraphNode* node = _parentScene.sceneGraph()->findNodeByGUID(spawned._guid);
            if (node == nullptr)
            {
                spawned = {};
                --_spawnedCount;
                continue;
            }

            if (spawned._launched)
            {
                continue;
            }

            spawned._launched = _parentScene.context().pfx().setLinearVelocity(*node, spawned._launchVelocity) ||
                                ++spawned._launchAttempts >= Config::Physics::PLAY_TOOL_MAX_LAUNCH_ATTEMPTS;
        }
    }

    void PhysicsPlayTools::tickGrenades(const U64 deltaTimeUS)
    {
        for (SpawnedNode& spawned : _spawned)
        {
            if (!spawned._grenade || spawned._exploded || spawned._guid == -1)
            {
                continue;
            }

            if (spawned._fuseUS > deltaTimeUS)
            {
                spawned._fuseUS -= deltaTimeUS;
                continue;
            }

            spawned._fuseUS = 0u;
            spawned._exploded = true;
            const SceneGraphNode* node = _parentScene.sceneGraph()->findNodeByGUID(spawned._guid);
            if (node != nullptr)
            {
                const U32 pushed = _parentScene.context().pfx().applyRadialImpulse(FeetOf(*node),
                                                                                  Config::Physics::PLAY_TOOL_EXPLOSION_RADIUS,
                                                                                  Config::Physics::PLAY_TOOL_EXPLOSION_IMPULSE,
                                                                                  Config::Physics::PLAY_TOOL_EXPLOSION_MAX_SPEED_CHANGE);
                const RigidBodyComponent* rigidBody = node->get<RigidBodyComponent>();
                const bool pushedItself = rigidBody != nullptr && rigidBody->dynamicBodyHandle() != U32_MAX;
                _lastExplosionBodies = pushedItself && pushed > 0u ? pushed - 1u : pushed;
            }
        }
    }

    void PhysicsPlayTools::removeExploded()
    {
        for (SpawnedNode& spawned : _spawned)
        {
            if (spawned._exploded)
            {
                releaseSpawnSlot(spawned);
            }
        }
    }

    void PhysicsPlayTools::releaseSpawnSlot(SpawnedNode& slot)
    {
        if (slot._guid != -1)
        {
            const SceneGraphNode* node = _parentScene.sceneGraph()->findNodeByGUID(slot._guid);
            const RigidBodyComponent* rigidBody = node != nullptr ? node->get<RigidBodyComponent>() : nullptr;
            if (rigidBody != nullptr && rigidBody->hasActiveCollider())
            {
                ++_queuedRemovalBodies;
            }
            DIVIDE_UNUSED(_parentScene.sceneGraph()->removeNode(slot._guid, true));
            --_spawnedCount;
        }
        slot = {};
    }

    PhysicsPlayTools::SpawnedNode& PhysicsPlayTools::acquireSpawnSlot()
    {
        SpawnedNode* oldest = &_spawned.front();
        for (SpawnedNode& slot : _spawned)
        {
            if (slot._guid == -1)
            {
                return slot;
            }
            if (slot._serial < oldest->_serial)
            {
                oldest = &slot;
            }
        }

        releaseSpawnSlot(*oldest);
        return *oldest;
    }

    bool PhysicsPlayTools::releaseOldestSpawn()
    {
        SpawnedNode* oldest = nullptr;
        for (SpawnedNode& slot : _spawned)
        {
            if (slot._guid != -1 && (oldest == nullptr || slot._serial < oldest->_serial))
            {
                oldest = &slot;
            }
        }

        if (oldest == nullptr)
        {
            return false;
        }

        releaseSpawnSlot(*oldest);
        return true;
    }

    bool PhysicsPlayTools::simulationPaused() const
    {
        bool paused = _parentScene.context().pfx().simulationSpeed() <= 0.f;
        if constexpr (Config::Build::ENABLE_EDITOR)
        {
            const Editor& editor = _parentScene.context().editor();
            paused = paused || (editor.running() && editor.simulationPaused());
        }
        return paused;
    }

    U32 PhysicsPlayTools::countBodiesAwaited()
    {
        U32 count = 0u;
        for (SpawnedNode& slot : _spawned)
        {
            if (slot._guid == -1 || !slot._awaitingBody)
            {
                continue;
            }

            const SceneGraphNode* node = _parentScene.sceneGraph()->findNodeByGUID(slot._guid);
            const RigidBodyComponent* rigidBody = node != nullptr ? node->get<RigidBodyComponent>() : nullptr;
            if (rigidBody == nullptr || rigidBody->hasActiveCollider() || ++slot._bodyWaitFrames > Config::Physics::PLAY_TOOL_MAX_BODY_WAIT_FRAMES)
            {
                slot._awaitingBody = false;
                continue;
            }
            ++count;
        }
        return count;
    }

    bool PhysicsPlayTools::spawn(const PlayerIndex idx, const SpawnShape shape, U32& freeBodies)
    {
        bool& awaitingReplacementOut = _players[idx]._spawnAwaitingReplacement;
        const bool awaitingReplacement = std::exchange(awaitingReplacementOut, false);

        float3 origin, direction;
        if (!cursorRay(idx, _players[idx]._cursor, origin, direction))
        {
            return false;
        }

        const bool simulationPaused = this->simulationPaused();

        // Removed nodes keep their bodies until frame end, so a full world waits a frame for a queued removal,
        // removing the oldest spawned node if no queued removal is left unpromised
        if (freeBodies == 0u)
        {
            if (awaitingReplacement || _parentScene.context().pfx().bodyCounts()._bodyCap == 0u)
            {
                return false;
            }
            if (_queuedRemovalBodies == _reservedRemovals && !(releaseOldestSpawn() && _queuedRemovalBodies > _reservedRemovals))
            {
                return false;
            }
            ++_reservedRemovals;
            awaitingReplacementOut = true;
            return true;
        }

        SpawnedNode& slot = acquireSpawnSlot();
        const U32 serial = _spawnCounter++;
        const string nodeName = Util::StringFormat(shape == SpawnShape::GRENADE ? "PhysicsToolGrenade_{}" : "PhysicsToolSpawn_{}", serial);

        SceneNodeHandle handle{};
        Handle<Material> materialHandle = INVALID_HANDLE<Material>;
        F32 boundingRadius = 0.f;
        if (shape == SpawnShape::BOX)
        {
            constexpr F32 side = Config::Physics::PLAY_TOOL_SPAWN_BOX_SIZE;
            ResourceDescriptor<Box3D> descriptor((nodeName + "_n").c_str());
            descriptor.data({ Util::FLOAT_TO_UINT(side), Util::FLOAT_TO_UINT(side), Util::FLOAT_TO_UINT(side) });
            const Handle<Box3D> box = CreateResource(descriptor);
            materialHandle = Get(box)->getMaterialTemplate();
            handle = FromHandle(box);
            boundingRadius = side * 0.5f * std::sqrt(3.f);
        }
        else
        {
            const F32 radius = shape == SpawnShape::GRENADE ? Config::Physics::PLAY_TOOL_GRENADE_RADIUS : Config::Physics::PLAY_TOOL_SPAWN_BALL_RADIUS;
            ResourceDescriptor<Sphere3D> descriptor((nodeName + "_n").c_str());
            descriptor.enumValue(Util::FLOAT_TO_UINT(radius));
            const Handle<Sphere3D> sphere = CreateResource(descriptor);
            materialHandle = Get(sphere)->getMaterialTemplate();
            handle = FromHandle(sphere);
            boundingRadius = radius;
        }

        ResourcePtr<Material> material = Get(materialHandle);
        material->properties().shadingMode(ShadingMode::PBR_MR);
        material->properties().baseColour(shape == SpawnShape::GRENADE ? FColour4(0.85f, 0.1f, 0.05f, 1.f) : FColour4(0.55f, 0.55f, 0.55f, 1.f));
        material->properties().roughness(0.7f);
        material->properties().metallic(0.f);

        SceneGraphNodeDescriptor nodeDescriptor{};
        nodeDescriptor._name = nodeName.c_str();
        nodeDescriptor._serialize = false;
        nodeDescriptor._restoreOnReset = false;
        nodeDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
        nodeDescriptor._nodeHandle = handle;
        nodeDescriptor._componentMask = to_base(ComponentType::TRANSFORM) |
                                        to_base(ComponentType::BOUNDS) |
                                        to_base(ComponentType::RIGID_BODY) |
                                        to_base(ComponentType::RENDERING);

        // Paused, the spawn rests against what the cursor points at so it can be stacked; running, it is thrown
        float3 position = origin + direction * Config::Physics::PLAY_TOOL_SPAWN_DISTANCE;
        if (simulationPaused)
        {
            float3 hitPoint, hitDirection;
            position = pick(idx, _players[idx]._cursor, hitPoint, hitDirection) != nullptr
                     ? hitPoint - direction * (boundingRadius + 0.01f)
                     : origin + direction * Config::Physics::PLAY_TOOL_PLACE_DISTANCE;
        }

        SceneGraphNode* node = _parentScene.sceneGraph()->getRoot()->addChildNode(nodeDescriptor);
        if (node == nullptr)
        {
            return false;
        }

        node->get<TransformComponent>()->setPosition(position);
        node->get<RigidBodyComponent>()->physicsCollisionGroup(PhysicsGroup::GROUP_DYNAMIC);

        --freeBodies;
        ++_spawnedCount;
        slot._guid = node->getGUID();
        slot._awaitingBody = true;
        slot._serial = serial;
        slot._launchVelocity = simulationPaused ? VECTOR3_ZERO : direction * Config::Physics::PLAY_TOOL_SPAWN_SPEED;
        slot._launched = simulationPaused;
        slot._grenade = shape == SpawnShape::GRENADE;
        slot._fuseUS = slot._grenade ? Time::SecondsToMicroseconds<U64>(Config::Physics::PLAY_TOOL_GRENADE_FUSE_SECONDS) : 0u;
        return false;
    }

    void PhysicsPlayTools::frameStarted()
    {
        // Last frame's removals left the world at its end
        _queuedRemovalBodies = 0u;
        _reservedRemovals = 0u;
        removeExploded();

        const U32 bodiesAwaited = countBodiesAwaited();
        const PhysicsBodyCounts bodies = _parentScene.context().pfx().bodyCounts();
        const U32 bodiesUsed = bodies._bodies + bodiesAwaited;
        U32 freeBodies = bodies._bodyCap > bodiesUsed ? bodies._bodyCap - bodiesUsed : 0u;

        for (U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i)
        {
            PlayerState& state = _players[i];
            if (state._pendingSpawn != SpawnShape::COUNT && !spawn(i, state._pendingSpawn, freeBodies))
            {
                state._pendingSpawn = SpawnShape::COUNT;
            }
        }

        refreshHud();
    }

    void PhysicsPlayTools::refreshHud()
    {
        // Capture is fixed at startup, so the scene never registers this persistent label during capture.
        if (RenderSmokeTest::FrameCaptureRequested())
        {
            return;
        }

        const PlayerState& state = _players[0];

        const HudKey key
        {
            ._grabbedNode = state._grabbedNode,
            ._holdDecimetres = to_I32(std::round(state._holdDistance * 10.f)),
            ._impulse = to_I32(std::round(state._impulse)),
            ._spawned = _spawnedCount,
            ._lastExplosionBodies = _lastExplosionBodies,
            ._mode = state._mode,
            ._enabled = state._enabled
        };
        if (_hudCreated && key == _hudKey)
        {
            return;
        }
        _hudKey = key;

        string status;
        if (state.grabbing())
        {
            const SceneGraphNode* node = _parentScene.sceneGraph()->findNodeByGUID(state._grabbedNode);
            status = Util::StringFormat(LOCALE_TEXT("PHYSICS_TOOLS_STATUS_HOLDING"), node != nullptr ? node->name().c_str() : "?", state._holdDistance);
        }
        else if (_lastExplosionBodies != U32_MAX)
        {
            status = Util::StringFormat(LOCALE_TEXT("PHYSICS_TOOLS_STATUS_GRENADE"), _lastExplosionBodies);
        }

        const string text = Util::StringFormat(LOCALE_TEXT("PHYSICS_TOOLS_HUD"),
                                               state._enabled ? LOCALE_TEXT("PHYSICS_TOOLS_STATE_ON") : LOCALE_TEXT("PHYSICS_TOOLS_STATE_OFF"),
                                               ModeName(state._mode), state._impulse, _spawnedCount, status);

        SceneGUIElements* gui = _parentScene.GUI().get();
        if (gui == nullptr)
        {
            return;
        }

        if (!_hudCreated)
        {
            // Bottom-left: WarScene and DefaultScene put their diagnostics at the top left
            DIVIDE_UNUSED(gui->addText(g_hudTextName,
                                       RelativePosition2D{ ._x = RelativeValue{ ._offset = 20.f },
                                                           ._y = RelativeValue{ ._scale = 1.f, ._offset = -80.f } },
                                       Font::DIVIDE_DEFAULT,
                                       UColour4(255, 255, 255, 255),
                                       text,
                                       true,
                                       18u));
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
            _players[i].enable(false);
            endPlayer(i);
        }
    }

    void PhysicsPlayTools::onSimulationReset()
    {
        for ( U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
        {
            PlayerState& state              = _players[i];
            state._grabRequested            = false;
            state._pokeRequested            = false;
            state._pendingWheel             = 0;
            state._pendingSpawn             = SpawnShape::COUNT;
            state._spawnAwaitingReplacement = false;
            endPlayer( i );
        }

        for ( SpawnedNode& slot : _spawned )
        {
            // The node is deleted at frame end, after this frame's fixed ticks, so its collider goes now
            if ( SceneGraphNode* node =
                     slot._guid != -1 ? _parentScene.sceneGraph()->findNodeByGUID( slot._guid ) : nullptr )
            {
                node->RemoveComponents( to_U32( ComponentType::RIGID_BODY ) );
            }
            releaseSpawnSlot( slot );
        }
    }

} // namespace Divide
