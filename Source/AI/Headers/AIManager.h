/*
   Copyright (c) 2018 DIVIDE-Studio
   Copyright (c) 2009 Ionut Cava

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
#ifndef DVD_AI_MANAGER_H_
#define DVD_AI_MANAGER_H_

#include "AI/Headers/AIEntity.h"
#include "Core/Math/BoundingVolumes/Headers/BoundingBox.h"
#include "Scenes/Headers/SceneComponent.h"

#include <thread>

namespace Divide {

class Scene;
class SceneGraphNode;
struct Task;
class TaskPool;

namespace GFX {
    class CommandBuffer;

    struct MemoryBarrierCommand;
} //namespace GFX

namespace AI {

namespace Navigation {
    class NavigationMesh;
    namespace NavigationMeshLoader {
        struct NavSceneSnapshot;
    }
} //namespace Navigation

enum class NavMeshStatus : U8
{
    NONE     = 0u, ///< Never requested, cancelled or destroyed
    WAITING  = 1u, ///< For the scene to load and its terrain and bounds to settle
    BUILDING = 2u, ///< Or it has a queued or running edit
    READY    = 3u,
    FAILED   = 4u  ///< The last request failed. An older mesh may still be in use
};

class AIManager final : public SceneComponent
{
  public:
    using AITeamMap = hashMap<U32, std::unique_ptr<AITeam>>;
    using NavMeshMap = hashMap<AIEntity::PresetAgentRadius, std::unique_ptr<Navigation::NavigationMesh>>;

    explicit AIManager(Scene& parentScene, TaskPool& pool);
    ~AIManager();

    /// Clear all AI related data (teams, entities, NavMeshes, etc);
    void destroy();
    /// Called at a fixed interval (preferably in a separate thread);
    void update(U64 deltaTimeUS);
    /// Add an AI Entity to a specific team.
    /// Entities can be added to multiple teams. Caller is responsible for the
    /// lifetime of entity
    bool registerEntity(U32 teamID, AIEntity* entity);
    /// Remove an AI Entity from a specific teams. Entities can be added to multiple teams.
    /// Caller is responsible for the lifetime of entity
    void unregisterEntity(U32 teamID, AIEntity* entity);
    /// Remove an AI Entity from all teams. Entities can be added to multiple teams.
    /// Caller is responsible for the lifetime of entity
    void unregisterEntity(AIEntity* entity);
    inline AITeam* getTeamByID(const U32 AITeamID)
    {
        if (AITeamID != U32_MAX)
        {
            const AITeamMap::const_iterator it = _aiTeams.find(AITeamID);
            if (it != std::end(_aiTeams))
            {
                return it->second.get();
            }
        }
        return nullptr;
    }
    Navigation::NavigationMesh* addNavMesh( PlatformContext& context, Navigation::DivideRecast& recastInterface, Scene& parentScene, AIEntity::PresetAgentRadius radius );
    void navMeshReady(AIEntity::PresetAgentRadius radius);
    /// Swaps in an already built and ready candidate and rebinds the crowds to it.
    /// A candidate that is not ready, or that a failed edit left incomplete, is rejected and the current mesh and crowds stay untouched.
    bool replaceNavMesh( AIEntity::PresetAgentRadius radius, std::unique_ptr<Navigation::NavigationMesh>&& candidate );
    /// Builds candidate asynchronously against targetNode and swaps it in on completion.
    /// Returns false if the request could not be started; the callback is only invoked when true is returned.
    bool replaceNavMeshAsync( AIEntity::PresetAgentRadius radius,
                              std::unique_ptr<Navigation::NavigationMesh>&& candidate,
                              SceneGraphNode* targetNode,
                              DELEGATE<void, bool> callback = {} );
    bool destroyNavMesh( AIEntity::PresetAgentRadius radius );
    /// Builds a mesh of the whole scene in the background as soon as the scene, its terrain and its bounds are ready.
    /// An existing mesh stays in use until the new one replaces it. A failed build is logged and not repeated.
    /// destroyNavMesh, replaceNavMesh and destroy cancel the request. Repeating a waiting request changes nothing.
    /// Returns false, and changes nothing, while a mesh for this radius is being built or has a queued or running edit.
    /// radius only selects which mesh to build: the agent size comes from the navigation configuration file.
    bool requestNavMesh( AIEntity::PresetAgentRadius radius );
    [[nodiscard]] NavMeshStatus navMeshStatus( AIEntity::PresetAgentRadius radius ) const;

    inline Navigation::NavigationMesh* getNavMesh(const AIEntity::PresetAgentRadius radius) const
    {
        SharedLock<SharedMutex> r_lock(_navMeshMutex);
        const NavMeshMap::const_iterator it = _navMeshes.find(radius);
        if (it != std::end(_navMeshes))
        {
            return it->second.get();
        }
        return nullptr;
    }

    inline void setSceneCallback(const DELEGATE<void>& callback)
    {
        LockGuard<Mutex> w_lock(_updateMutex);
        _sceneCallback = callback;
    }
    void pauseUpdate(const bool state) noexcept { _pauseUpdate = state; }
    bool updatePaused() const noexcept { return _pauseUpdate; }
    bool updating() const noexcept { return _updating; }

    using RegionRebuildCallback = DELEGATE<void, bool>;
    /// Queues a localized navmesh rebuild for the given agent radius. changedBounds is the world-space AABB of the
    /// geometry edit; only tiles overlapping it (plus the tile border) are rebuilt. The heavy work runs on the
    /// high-priority task pool, never in the per-frame scene update. AI updates are suspended with an internal gate
    /// (the user-controlled pauseUpdate state is untouched) and team crowds are refreshed before they resume.
    /// Requests for the same radius and root that are still queued are merged. The callback runs on the main thread
    /// with the success flag, and is dropped if the manager or mesh is destroyed first.
    /// Returns false when nothing was queued: an invalid request (null root, invalid bounds), no ready mesh for the
    /// radius, a full build or replacement in progress, a mesh being destroyed or a failed geometry capture. The mesh
    /// is then untouched and the edit is not applied: the caller retries it or requests a full rebuild.
    /// After an earlier edit failed, the next request rebuilds the whole captured root instead of changedBounds, so it
    /// also repairs the earlier region. Success always means the requested edit is in the published mesh.
    /// If a failed tile commit leaves the mesh incomplete and the immediate full rebuild also fails, crowds stay
    /// detached and all AI updates stay suspended, as during the rebuild, until a later request or replacement repairs
    /// the mesh or it is destroyed.
    bool requestNavMeshRegionRebuild(AIEntity::PresetAgentRadius radius,
                                     SceneGraphNode* root,
                                     const BoundingBox& changedBounds,
                                     RegionRebuildCallback callback = {});
    bool navMeshRegionRebuildActive() const noexcept { return _rebuildGate; }
    /// Handle any debug information rendering (nav meshes, AI paths, etc).
    /// Called by Scene::postRender after depth map preview call
    void debugDraw(GFX::CommandBuffer& bufferInOut,
                   GFX::MemoryBarrierCommand& memCmdInOut,
                   bool forceAll = true);
    bool isDebugDraw() const noexcept { return _navMeshDebugDraw; }
    void toggleNavMeshDebugDraw(bool state);
    bool navMeshDebugDraw() const noexcept { return _navMeshDebugDraw; }

    void stop() noexcept { _shouldStop = true; }

    bool running() const noexcept { return _running; }

    AITeam* registerTeam( U32 id );
    bool unregisterTeam( U32 id);

  protected:
    friend class AITeam;

    bool shouldStop() const noexcept;

  private:
    struct RegionRebuildRequest
    {
        AIEntity::PresetAgentRadius _radius{};
        SceneGraphNode* _root = nullptr;
        BoundingBox _bounds;
        std::shared_ptr<Navigation::NavigationMeshLoader::NavSceneSnapshot> _snapshot;
        vector<RegionRebuildCallback> _callbacks;
    };

    struct DeferredReplacement
    {
        AIEntity::PresetAgentRadius _radius{};
        std::unique_ptr<Navigation::NavigationMesh> _candidate;
        bool _success = false;
        DELEGATE<void, bool> _callback;
    };

    void flushDeferredNavMeshWork();
    [[nodiscard]] bool isSceneReady() const;
    [[nodiscard]] bool isReplacingNavMesh( AIEntity::PresetAgentRadius radius ) const;
    [[nodiscard]] bool isBuildingNavMesh( AIEntity::PresetAgentRadius radius ) const;
    void startRequestedNavMeshes();
    void startNextRegionRebuild();
    void runRegionRebuild(AIEntity::PresetAgentRadius radius,
                          const SceneGraphNode* root,
                          const BoundingBox& bounds,
                          const std::shared_ptr<Navigation::NavigationMeshLoader::NavSceneSnapshot>& snapshot);
    /// Drops queued requests and stops/waits for the in-flight one. radius == nullptr means all radii.
    /// Must not be called with _updateMutex, _navMeshMutex or _rebuildMutex held.
    void cancelRegionRebuilds(const AIEntity::PresetAgentRadius* radius);

    bool processInput(U64 deltaTimeUS);    ///< sensors
    bool processData(U64 deltaTimeUS);     ///< think
    bool updateEntities(U64 deltaTimeUS);  ///< react
    void postUpdateEntities();             ///< apply

  private:
    TaskPool& _parentPool;
    U64 _deltaTimeUS, _currentTimeUS, _previousTimeUS;
    std::atomic_bool _navMeshDebugDraw;
    std::atomic_bool _pauseUpdate;
    std::atomic_bool _updating;
    std::atomic<std::thread::id> _updatingThread{};
    std::atomic_bool _shouldStop;
    std::atomic_bool _running;
    /// Set while a region rebuild owns the navmesh/crowds; update() skips its work without touching _pauseUpdate
    std::atomic_bool _rebuildGate = false;
    [[nodiscard]] static constexpr U8 RadiusBit(const AIEntity::PresetAgentRadius radius) noexcept { return to_U8(1u << to_base(radius)); }
    /// Call with _updateMutex held
    void clearIncompleteNavMesh(const AIEntity::PresetAgentRadius radius) noexcept { _incompleteNavMeshes = to_U8(_incompleteNavMeshes & ~to_U32(RadiusBit(radius))); }
    /// One bit per agent radius whose navmesh a failed edit left incomplete, with its crowds detached. update() skips
    /// all AI work, as it does during any region rebuild, until a rebuild or replacement repairs the mesh or the mesh
    /// is destroyed. A cancelled region rebuild also sets its bit, because a late cancel cannot stop the edit and the
    /// crowds are not refreshed; every canceller (replace, destroy) then removes those crowds and clears it.
    /// Guarded by _updateMutex.
    U8 _incompleteNavMeshes = 0u;
    /// Call with _navMeshMutex held
    void clearNavMeshRequest( const AIEntity::PresetAgentRadius radius ) noexcept
    {
        _requestedNavMeshes = to_U8( _requestedNavMeshes & ~to_U32( RadiusBit( radius ) ) );
        _settledNavMeshes   = to_U8( _settledNavMeshes & ~to_U32( RadiusBit( radius ) ) );
        _failedNavMeshes    = to_U8( _failedNavMeshes & ~to_U32( RadiusBit( radius ) ) );
    }
    U8 _requestedNavMeshes = 0u; ///< One bit per agent radius. Guarded by _navMeshMutex
    U8 _settledNavMeshes   = 0u; ///< Requests that found the scene ready at the last check. Guarded by _navMeshMutex
    U8 _failedNavMeshes    = 0u; ///< One bit per agent radius. Guarded by _navMeshMutex
    std::atomic_bool _rebuildCancel = false;
    std::atomic_bool _rebuildSucceeded = false;
    NavMeshMap _navMeshes;
    NavMeshMap _pendingCandidates;
    vector<DeferredReplacement> _deferredReplacements;
    vector<AIEntity::PresetAgentRadius> _deferredReadyRadii;
    AITeamMap _aiTeams;
    mutable Mutex _updateMutex;
    mutable SharedMutex _navMeshMutex;
    DELEGATE<void> _sceneCallback;

    /// Protects the region rebuild queue/active job book-keeping. Never held across a task wait.
    mutable Mutex _rebuildMutex;
    vector<RegionRebuildRequest> _pendingRebuilds;
    vector<AIEntity::PresetAgentRadius> _destroyingNavMeshes;
    bool _destroyingAll = false;
    RegionRebuildRequest _activeRebuild;
    Task* _rebuildTask = nullptr;
    I64 _rebuildJobGUID = -1;
    I64 _rebuildSerial = 0;
    bool _rebuildActive = false;
    std::shared_ptr<U8> _lifetime = std::make_shared<U8>(0u);
};

FWD_DECLARE_MANAGED_CLASS(AIManager);

}  // namespace AI
}  // namespace Divide

#endif //DVD_AI_MANAGER_H_
