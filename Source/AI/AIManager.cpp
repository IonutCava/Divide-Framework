
#include "Headers/AIManager.h"

#include "AI/ActionInterface/Headers/AITeam.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMesh.h"
#include "Core/Headers/TaskPool.h"

#include <algorithm>
#include <cmath>

namespace Divide {

using namespace AI;

AIManager::AIManager(Scene& parentScene, TaskPool& pool)
    : SceneComponent(parentScene),
      _parentPool(pool),
      _deltaTimeUS(0ULL),
      _currentTimeUS(0ULL),
      _previousTimeUS(0ULL),
      _navMeshDebugDraw(false),
      _pauseUpdate(true),
      _updating(false)
{
    _shouldStop = false;
    _running = false;
}

AIManager::~AIManager()
{
    destroy();
}

/// Clear up any remaining AIEntities
void AIManager::destroy()
{
    // Stop rebuilds first: they use teams and navmeshes. No lock is held while waiting.
    cancelRegionRebuilds(nullptr);
    {
        LockGuard<Mutex> w_lock(_updateMutex);
        _aiTeams.clear();
    }
    {
        LockGuard<SharedMutex> w_lock(_navMeshMutex);
        _navMeshes.clear();
    }
}

void AIManager::update(const U64 deltaTimeUS) {
     constexpr U64 updateFreqUS = Time::SecondsToMicroseconds(1) / (Config::TARGET_FRAME_RATE / Config::TICK_DIVISOR);

    _currentTimeUS += deltaTimeUS;
    if (_currentTimeUS >= _previousTimeUS + updateFreqUS && !shouldStop()) {
        _running = true;
        /// use internal delta time calculations
        _deltaTimeUS = _currentTimeUS - _previousTimeUS;
        {
            /// Lock the entities during update() adding or deleting entities is
            /// suspended until this returns
            LockGuard<Mutex> r_lock(_updateMutex);
            if (!_aiTeams.empty() && !_pauseUpdate && !_rebuildGate) {
                _updating = true;
                if (_sceneCallback) {
                    _sceneCallback();
                }

                if (processInput(deltaTimeUS)) {  // sensors
                    if (processData(deltaTimeUS)) {  // think
                        updateEntities(deltaTimeUS);  // react
                    }
                }

                _updating = false;
            }
        }
        _previousTimeUS = _currentTimeUS;
        _running = false;
    }
}

bool AIManager::processInput(const U64 deltaTimeUS) {  // sensors
    for (AITeamMap::value_type& team : _aiTeams) {
        if (!team.second->processInput(_parentPool, deltaTimeUS)) {
            return false;
        }
    }
    return true;
}

bool AIManager::processData(const U64 deltaTimeUS) {  // think
    for (AITeamMap::value_type& team : _aiTeams) {
        if (!team.second->processData(_parentPool, deltaTimeUS)) {
            return false;
        }
    }
    return true;
}

bool AIManager::updateEntities(const U64 deltaTimeUS) {  // react
    for (AITeamMap::value_type& team : _aiTeams) {
        if (!team.second->update(_parentPool, deltaTimeUS)) {
            return false;
        }
    }
    return true;
}

bool AIManager::registerEntity(const U32 teamID, AIEntity* entity) {
    LockGuard<Mutex> w_lock(_updateMutex);
    const AITeamMap::const_iterator it = _aiTeams.find(teamID);
    DIVIDE_ASSERT(it != std::end(_aiTeams),
                  "AIManager error: attempt to register an AI Entity to a "
                  "non-existent team!");
    it->second->addTeamMember(entity);
    return true;
}

void AIManager::unregisterEntity(AIEntity* entity) {
    for (AITeamMap::value_type& team : _aiTeams) {
        unregisterEntity(team.second->teamID(), entity);
    }
}

void AIManager::unregisterEntity(const U32 teamID, AIEntity* entity) {
    LockGuard<Mutex> w_lock(_updateMutex);
    const AITeamMap::const_iterator it = _aiTeams.find(teamID);
    DIVIDE_ASSERT(it != std::end(_aiTeams),
                  "AIManager error: attempt to remove an AI Entity from a "
                  "non-existent team!");
    it->second->removeTeamMember(entity);
}

Navigation::NavigationMesh* AIManager::addNavMesh( PlatformContext& context, Navigation::DivideRecast& recastInterface, Scene& parentScene, const AIEntity::PresetAgentRadius radius )
{
    {
        LockGuard<Mutex> updateLock(_updateMutex);
        LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
        std::unique_ptr<Navigation::NavigationMesh>& navMesh = _navMeshes[radius];
        if (navMesh == nullptr)
        {
            navMesh = std::make_unique<Navigation::NavigationMesh>(context, recastInterface, parentScene);
            navMesh->debugDraw(_navMeshDebugDraw);
        }

        if (navMesh->isReady())
        {
            for (AITeamMap::value_type& team : _aiTeams)
            {
                team.second->addCrowd(radius, navMesh.get());
            }
        }

        return navMesh.get();
    }
}

void AIManager::navMeshReady(const AIEntity::PresetAgentRadius radius)
{
    LockGuard<Mutex> updateLock(_updateMutex);

    Navigation::NavigationMesh* navMesh = nullptr;
    {
        SharedLock<SharedMutex> navMeshLock(_navMeshMutex);
        const NavMeshMap::const_iterator it = _navMeshes.find(radius);
        if (it != std::end(_navMeshes))
        {
            navMesh = it->second.get();
        }
    }

    if (navMesh == nullptr || !navMesh->isReady())
    {
        return;
    }

    for (AITeamMap::value_type& team : _aiTeams)
    {
        team.second->addCrowd(radius, navMesh);
    }
}

bool AIManager::replaceNavMesh(const AIEntity::PresetAgentRadius radius, std::unique_ptr<Navigation::NavigationMesh>&& candidate)
{
    if (candidate == nullptr || !candidate->isReady())
    {
        return false;
    }

    {
        LockGuard<Mutex> rebuildLock(_rebuildMutex);
        if (std::find(_destroyingNavMeshes.begin(), _destroyingNavMeshes.end(), radius) != _destroyingNavMeshes.end())
        {
            return false;
        }
        _destroyingNavMeshes.push_back(radius);
    }

    cancelRegionRebuilds(&radius);

    std::unique_ptr<Navigation::NavigationMesh> previous;
    {
        LockGuard<Mutex> updateLock(_updateMutex);
        for (AITeamMap::value_type& team : _aiTeams)
        {
            team.second->removeCrowd(radius);
        }

        candidate->debugDraw(_navMeshDebugDraw);
        Navigation::NavigationMesh* navMesh = candidate.get();
        {
            LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
            std::unique_ptr<Navigation::NavigationMesh>& slot = _navMeshes[radius];
            previous = MOV(slot);
            slot = MOV(candidate);
        }

        for (AITeamMap::value_type& team : _aiTeams)
        {
            team.second->addCrowd(radius, navMesh);
        }
    }

    // 'previous' is destroyed here, after crowds stopped referencing it and all locks were released
    {
        LockGuard<Mutex> rebuildLock(_rebuildMutex);
        const auto it = std::find(_destroyingNavMeshes.begin(), _destroyingNavMeshes.end(), radius);
        if (it != _destroyingNavMeshes.end())
        {
            _destroyingNavMeshes.erase(it);
        }
    }
    return true;
}

bool AIManager::destroyNavMesh(const AIEntity::PresetAgentRadius radius)
{
    std::unique_ptr<Navigation::NavigationMesh> previous;
    {
        LockGuard<Mutex> w_lock(_rebuildMutex);
        if (std::find(_destroyingNavMeshes.begin(), _destroyingNavMeshes.end(), radius) == _destroyingNavMeshes.end())
        {
            _destroyingNavMeshes.push_back(radius);
        }
    }

    // Stop and wait for any rebuild touching this mesh before taking locks it needs.
    cancelRegionRebuilds(&radius);
    bool destroyed = false;
    {
        LockGuard<Mutex> updateLock(_updateMutex);
        for (AITeamMap::value_type& team : _aiTeams)
        {
            team.second->removeCrowd(radius);
        }

        LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
        const NavMeshMap::iterator it = _navMeshes.find(radius);
        if (it != std::end(_navMeshes))
        {
            previous = MOV(it->second);
            _navMeshes.erase(it);
            destroyed = true;
        }
    }
    previous.reset();
    {
        LockGuard<Mutex> w_lock(_rebuildMutex);
        const auto it = std::find(_destroyingNavMeshes.begin(), _destroyingNavMeshes.end(), radius);
        if (it != _destroyingNavMeshes.end())
        {
            _destroyingNavMeshes.erase(it);
        }
    }

    return destroyed;
}

bool AIManager::requestNavMeshRegionRebuild(const AIEntity::PresetAgentRadius radius,
                                            SceneGraphNode* root,
                                            const BoundingBox& changedBounds,
                                            RegionRebuildCallback callback)
{
    const bool validBounds = std::isfinite(changedBounds._min.x) &&
                             std::isfinite(changedBounds._min.y) &&
                             std::isfinite(changedBounds._min.z) &&
                             std::isfinite(changedBounds._max.x) &&
                             std::isfinite(changedBounds._max.y) &&
                             std::isfinite(changedBounds._max.z) &&
                             changedBounds._min.x <= changedBounds._max.x &&
                             changedBounds._min.y <= changedBounds._max.y &&
                             changedBounds._min.z <= changedBounds._max.z;
    if (root == nullptr || !validBounds)
    {
        return false;
    }

    {
        LockGuard<Mutex> updateLock(_updateMutex);
        Navigation::NavigationMesh* navMesh = getNavMesh(radius);
        if (navMesh == nullptr || !navMesh->isReady())
        {
            return false;
        }

        LockGuard<Mutex> w_lock(_rebuildMutex);
        if (std::find(_destroyingNavMeshes.begin(), _destroyingNavMeshes.end(), radius) != _destroyingNavMeshes.end())
        {
            return false;
        }

        bool merged = false;
        for (RegionRebuildRequest& pending : _pendingRebuilds)
        {
            if (pending._radius == radius && pending._root == root)
            {
                pending._bounds.add(changedBounds);
                if (callback)
                {
                    pending._callbacks.push_back(MOV(callback));
                }
                merged = true;
                break;
            }
        }

        if (!merged)
        {
            RegionRebuildRequest& request = _pendingRebuilds.emplace_back();
            request._radius = radius;
            request._root = root;
            request._bounds = changedBounds;
            if (callback)
            {
                request._callbacks.push_back(MOV(callback));
            }
        }
    }

    startNextRegionRebuild();
    return true;
}

void AIManager::startNextRegionRebuild()
{
    RegionRebuildRequest request;
    Task* task = nullptr;
    I64 jobGUID = -1;
    {
        LockGuard<Mutex> w_lock(_rebuildMutex);
        if (_rebuildActive || _pendingRebuilds.empty() || _rebuildCancel)
        {
            return;
        }

        request = MOV(_pendingRebuilds.front());
        _pendingRebuilds.erase(_pendingRebuilds.begin());

        _activeRebuild._radius = request._radius;
        _activeRebuild._root = request._root;
        _activeRebuild._bounds = request._bounds;
        _activeRebuild._callbacks = MOV(request._callbacks);

        const AIEntity::PresetAgentRadius radius = request._radius;
        SceneGraphNode* root = request._root;
        const BoundingBox bounds = request._bounds;
        task = CreateTask([this, radius, root, bounds](const Task& /*parentTask*/)
                          {
                              runRegionRebuild(radius, root, bounds);
                          });
        jobGUID = ++_rebuildSerial;
        _rebuildActive = true;
        _rebuildTask = task;
        _rebuildJobGUID = jobGUID;
        _rebuildSucceeded = false;
    }

    const std::weak_ptr<U8> lifetime = _lifetime;
    _parentPool.enqueue(
        *task,
        TaskPriority::HIGH,
        [this, lifetime, jobGUID]()
        {
            // Runs on the main thread. The manager may have been destroyed or the job cancelled in the meantime.
            if (lifetime.expired())
            {
                return;
            }

            vector<RegionRebuildCallback> callbacks;
            {
                LockGuard<Mutex> w_lock(_rebuildMutex);
                if (_rebuildJobGUID != jobGUID)
                {
                    return;
                }
                callbacks = MOV(_activeRebuild._callbacks);
                _activeRebuild = {};
                _rebuildTask = nullptr;
                _rebuildJobGUID = -1;
                _rebuildActive = false;
            }

            const bool success = _rebuildSucceeded;
            for (const RegionRebuildCallback& cb : callbacks)
            {
                cb(success);
            }

            startNextRegionRebuild();
        });
}

void AIManager::runRegionRebuild(const AIEntity::PresetAgentRadius radius, SceneGraphNode* root, const BoundingBox& bounds)
{
    if (_rebuildCancel)
    {
        return;
    }

    // Gate first, then use the update mutex as a barrier: any update already in flight finishes before we
    // touch the navmesh, and later updates see the gate and skip. _pauseUpdate (user/scene state) is untouched.
    _rebuildGate = true;
    { LockGuard<Mutex> barrier(_updateMutex); }

    bool success = false;
    Navigation::NavigationMesh* navMesh = getNavMesh(radius);
    if (navMesh != nullptr && !_rebuildCancel)
    {
        success = navMesh->rebuildRegion(root, bounds);
    }

    if (!_rebuildCancel)
    {
        // A failed tile commit can still leave the navmesh partially updated, so refresh crowds unless cancelled.
        LockGuard<Mutex> updateLock(_updateMutex);
        for (AITeamMap::value_type& team : _aiTeams)
        {
            team.second->removeCrowd(radius);
            if (navMesh != nullptr && navMesh->isReady())
            {
                team.second->addCrowd(radius, navMesh);
            }
        }
    }

    _rebuildSucceeded = success;
    _rebuildGate = false;
}

void AIManager::cancelRegionRebuilds(const AIEntity::PresetAgentRadius* radius)
{
    Task* taskToWait = nullptr;
    {
        LockGuard<Mutex> w_lock(_rebuildMutex);
        // Queued requests are dropped without callbacks: their owners are going away.
        for (size_t i = 0u; i < _pendingRebuilds.size();)
        {
            if (radius == nullptr || _pendingRebuilds[i]._radius == *radius)
            {
                _pendingRebuilds.erase(_pendingRebuilds.begin() + i);
            }
            else
            {
                ++i;
            }
        }

        if (_rebuildActive && (radius == nullptr || _activeRebuild._radius == *radius))
        {
            taskToWait = _rebuildTask;
            // Invalidates the completion callback and drops user callbacks.
            _rebuildJobGUID = -1;
            _rebuildTask = nullptr;
            _activeRebuild = {};
            _rebuildActive = false;
            _rebuildCancel = true;
        }
    }

    if (taskToWait == nullptr)
    {
        return;
    }

    {
        SharedLock<SharedMutex> r_lock(_navMeshMutex);
        for (NavMeshMap::value_type& it : _navMeshes)
        {
            if (radius == nullptr || it.first == *radius)
            {
                it.second->cancelBuild();
            }
        }
    }

    // No manager locks are held here: the worker needs _updateMutex and _navMeshMutex to finish.
    _parentPool.wait(*taskToWait);
    _rebuildCancel = false;
    _rebuildGate = false;

    if (radius != nullptr)
    {
        // Other radii may still be queued behind the cancelled job.
        startNextRegionRebuild();
    }
}

AITeam* AIManager::registerTeam( const U32 id )
{
    LockGuard<Mutex> w_lock(_updateMutex);
    auto& team = _aiTeams[id];
    //auto it = _aiTeams.find(id);
    if ( team == nullptr )
    {
        team.reset( new AITeam( id, *this ) );
    }

    return team.get();
}

bool AIManager::unregisterTeam(const U32 id )
{
    LockGuard<Mutex> w_lock(_updateMutex);

    const AITeamMap::iterator it = _aiTeams.find( id );
    if (it != std::end(_aiTeams))
    {
        _aiTeams.erase( it );
        return true;
    }

    return false;
}

void AIManager::toggleNavMeshDebugDraw(const bool state) {
    _navMeshDebugDraw = state;

    SharedLock<SharedMutex> r_lock(_navMeshMutex);
    for (NavMeshMap::value_type& it : _navMeshes) {
        it.second->debugDraw(state);
    }
}

void AIManager::debugDraw(GFX::CommandBuffer& bufferInOut,
                          GFX::MemoryBarrierCommand& memCmdInOut,
                          const bool forceAll)
{
    if (forceAll || _navMeshDebugDraw) {
        SharedLock<SharedMutex> r_lock(_navMeshMutex);
        for (NavMeshMap::value_type& it : _navMeshes) {
            if (forceAll || it.second->debugDraw()) {
                it.second->draw(forceAll, bufferInOut, memCmdInOut);
            }
        }
    }
}

bool AIManager::shouldStop() const noexcept {
    return _shouldStop;
}
};  // namespace Divide
