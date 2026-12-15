/*
   Copyright (c) 2018-2026 DIVIDE-Studio
   Copyright (c) 2009-2026 Ionut Cava

   This file is part of DIVIDE Framework.

   Permission is hereby granted, free of charge, to any person obtaining a copy
   of this software
   and associated documentation files (the "Software"), to deal in the Software
   without restriction,
   including without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED,
   INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
   PARTICULAR PURPOSE AND NONINFRINGEMENT.
   IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
   DAMAGES OR OTHER LIABILITY,
   WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
   IN CONNECTION WITH THE SOFTWARE
   OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

 */

#pragma once
#ifndef DVD_PHYSICS_PLAY_TOOLS_H_
#define DVD_PHYSICS_PLAY_TOOLS_H_

#include "Graphs/Headers/SceneNodeFwd.h"
#include "Physics/Headers/PhysicsAPIWrapper.h"

namespace Divide
{
    class Scene;
    class SceneGraphNode;

    /// Play-mode debug tool: grab, drag, poke and throw physics bodies and characters while the simulation runs.
    /// Input only records intents; the tool acts in the fixed simulation step and spawns at frame start.
    class PhysicsPlayTools
    {
    public:
        enum class SpawnShape : U8
        {
            BOX = 0,
            BALL,
            GRENADE,
            COUNT
        };

        /// One local player's tool state. Plain data, so the input rules are testable without a scene.
        struct PlayerState
        {
            /// Offset of the grab point from a held character's feet
            float3 _characterGrabOffset{ 0.f, 0.f, 0.f };
            I64 _grabbedNode = -1;
            int2 _cursor{ 0, 0 };
            F32 _holdDistance = 0.f;
            F32 _impulse = Config::Physics::PLAY_TOOL_DEFAULT_IMPULSE;
            I32 _pendingWheel = 0;
            PhysicsDragMode _mode = PhysicsDragMode::SPRING;
            SpawnShape _pendingSpawn = SpawnShape::COUNT;
            bool _enabled = false;
            bool _grabRequested = false;
            bool _pokeRequested = false;
            bool _grabbingCharacter = false;
            /// The pending spawn removed the oldest node to make room in a full physics world and waits for its body to go
            bool _spawnAwaitingReplacement = false;

            [[nodiscard]] bool grabbing() const noexcept { return _grabbedNode != -1; }
            /// While true, mouse buttons and the wheel drive the tool instead of selection, camera look and zoom
            [[nodiscard]] bool ownsMouse() const noexcept { return _enabled || grabbing() || _grabRequested; }

            void enable(bool state) noexcept;
            void toggleEnabled() noexcept { enable(!_enabled); }
            /// Left button press: a grab is attempted at the next fixed step
            void pressGrab(int2 cursor) noexcept;
            /// Left button release: ends the grab, or cancels one not attempted yet
            void releaseGrab() noexcept;
            void poke(int2 cursor) noexcept;
            void moveCursor(const int2 cursor) noexcept { _cursor = cursor; }
            void wheel(I32 ticks) noexcept;
            void toggleMode() noexcept;
            void requestSpawn(SpawnShape shape) noexcept;
            /// Applies the wheel ticks since the last call: hold distance while grabbing, impulse strength otherwise
            void consumeWheel() noexcept;
            void clearGrab() noexcept;
        };

        [[nodiscard]] static F32 StepHoldDistance(F32 distance, I32 ticks) noexcept;
        [[nodiscard]] static F32 StepImpulse(F32 impulse, I32 ticks) noexcept;
        /// New velocity for a character held by a point that is `error` away from the target. gravityStep is the
        /// controller's gravity for this tick (gravity * gravity scale * tick), which the drag compensates.
        [[nodiscard]] static float3 CharacterDragVelocity(const float3& velocity, const float3& error, const float3& gravityStep,
                                                          PhysicsDragMode mode, F32 deltaTimeSec) noexcept;
        [[nodiscard]] static const char* ModeName(PhysicsDragMode mode) noexcept;

        explicit PhysicsPlayTools(Scene& parentScene) noexcept;

        [[nodiscard]] PlayerState& player(const PlayerIndex idx) noexcept { return _players[idx]; }
        [[nodiscard]] const PlayerState& player(const PlayerIndex idx) const noexcept { return _players[idx]; }

        /// Fixed simulation step, before the physics tick
        void fixedUpdate(U64 deltaTimeUS);
        /// Frame start: adds queued spawns and refreshes the on-screen text
        void frameStarted();
        void endPlayer(PlayerIndex idx);
        void endAll();
        /// Drops grabs, queued tool requests and every spawned node, live grenades included, so the next Play starts without them
        void onSimulationReset();

        /// Spawned nodes that still exist, including live grenades
        [[nodiscard]] U32 spawnedCount() const noexcept { return _spawnedCount; }
        /// True while the Simulation speed is 0 or the editor has paused the simulation
        [[nodiscard]] bool simulationPaused() const;

    private:
        struct SpawnedNode
        {
            float3 _launchVelocity{ 0.f, 0.f, 0.f };
            I64 _guid = -1;
            /// Simulated time left before a grenade explodes; 0 for boxes and balls
            U64 _fuseUS = 0u;
            /// Spawn order; the smallest is the oldest
            U32 _serial = 0u;
            U8 _launchAttempts = 0u;
            U8 _bodyWaitFrames = 0u;
            /// Created this frame or recently; its body may not exist yet but will take a slot of the world's capacity
            bool _awaitingBody = false;
            bool _launched = false;
            bool _grenade = false;
            bool _exploded = false;
        };

        [[nodiscard]] SceneGraphNode* pick(PlayerIndex idx, int2 cursor, float3& hitPointOut, float3& rayDirectionOut);
        [[nodiscard]] bool cursorRay(PlayerIndex idx, int2 cursor, float3& originOut, float3& directionOut) const;
        void beginGrab(PlayerIndex idx, PlayerState& state);
        void applyPoke(PlayerIndex idx, PlayerState& state);
        void updateGrab(PlayerIndex idx, PlayerState& state, F32 deltaTimeSec);
        /// Returns true when the spawn waits for a removed node's body to leave a full physics world.
        /// freeBodies is the world capacity not yet used or promised to a spawn this frame.
        [[nodiscard]] bool spawn(PlayerIndex idx, SpawnShape shape, U32& freeBodies);
        /// Spawned nodes whose bodies may not exist yet; they count against the world's capacity
        [[nodiscard]] U32 countBodiesAwaited();
        void launchSpawned();
        void tickGrenades(U64 deltaTimeUS);
        /// Removes exploded grenades; structural, so it runs at frame start
        void removeExploded();
        void releaseSpawnSlot(SpawnedNode& slot);
        [[nodiscard]] SpawnedNode& acquireSpawnSlot();
        /// Removes the oldest spawned node that still exists; false if there is none
        [[nodiscard]] bool releaseOldestSpawn();
        void refreshHud();

        Scene& _parentScene;
        vector<SGNRayResult> _hits;
        PhysicsRayQueryScratch _rayScratch;
        std::array<PlayerState, Config::MAX_LOCAL_PLAYER_COUNT> _players{};
        std::array<SpawnedNode, Config::Physics::PLAY_TOOL_MAX_SPAWNED_NODES> _spawned{};
        struct HudKey
        {
            I64 _grabbedNode = -1;
            I32 _holdDecimetres = 0;
            I32 _impulse = 0;
            U32 _spawned = 0u;
            U32 _lastExplosionBodies = U32_MAX;
            PhysicsDragMode _mode = PhysicsDragMode::COUNT;
            bool _enabled = false;

            [[nodiscard]] bool operator==(const HudKey&) const noexcept = default;
        };

        HudKey _hudKey{};
        U32 _spawnCounter = 0u;
        U32 _spawnedCount = 0u;
        /// Bodies of nodes removed this frame; they leave the world at frame end
        U32 _queuedRemovalBodies = 0u;
        /// Queued removals already promised to a spawn waiting for the next frame
        U32 _reservedRemovals = 0u;
        /// Bodies and characters the last grenade pushed; U32_MAX before the first explosion
        U32 _lastExplosionBodies = U32_MAX;
        bool _hudCreated = false;
    };

    static_assert(Config::Physics::PLAY_TOOL_MAX_DRAGS >= Config::MAX_LOCAL_PLAYER_COUNT, "Each local player needs a drag slot");

} // namespace Divide

#endif //DVD_PHYSICS_PLAY_TOOLS_H_
