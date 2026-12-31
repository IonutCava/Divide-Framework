
#include "Headers/AIManager.h"

#include "AI/ActionInterface/Headers/AITeam.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMesh.h"
#include "Core/Headers/TaskPool.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Graphs/Headers/SceneNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Scenes/Headers/Scene.h"

#include <algorithm>
#include <cmath>
#include <thread>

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

void AIManager::destroy()
{
    {
        LockGuard<Mutex> rebuildLock(_rebuildMutex);
        _destroyingAll = true;
    }

    // Stop rebuilds first: they use teams and navmeshes. No lock is held while waiting.
    cancelRegionRebuilds(nullptr);

    NavMeshMap pendingCandidates;
    vector<DeferredReplacement> deferredReplacements;
    {
        LockGuard<SharedMutex> w_lock(_navMeshMutex);
        pendingCandidates.swap(_pendingCandidates);
        deferredReplacements.swap(_deferredReplacements);
        _deferredReadyRadii.clear();
        _requestedNavMeshes = 0u;
        _settledNavMeshes   = 0u;
        _failedNavMeshes    = 0u;
        for (NavMeshMap::value_type& entry : pendingCandidates)
        {
            if (entry.second != nullptr)
            {
                entry.second->cancelBuild();
            }
        }
    }
    deferredReplacements.clear();
    pendingCandidates.clear();

    {
        LockGuard<Mutex> w_lock(_updateMutex);
        _aiTeams.clear();
        _incompleteNavMeshes = 0u;
    }

    NavMeshMap navMeshes;
    {
        LockGuard<SharedMutex> w_lock(_navMeshMutex);
        navMeshes.swap(_navMeshes);
        for (NavMeshMap::value_type& entry : navMeshes)
        {
            if (entry.second != nullptr)
            {
                entry.second->cancelBuild();
            }
        }
    }
    navMeshes.clear();

    {
        LockGuard<Mutex> rebuildLock(_rebuildMutex);
        _destroyingAll = false;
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
            if (!_aiTeams.empty() && !_pauseUpdate && !_rebuildGate && _incompleteNavMeshes == 0u) {
                _updating = true;
                _updatingThread.store(std::this_thread::get_id(), std::memory_order_release);
                if (_sceneCallback) {
                    _sceneCallback();
                }

                if (processInput(deltaTimeUS)) {  // sensors
                    if (processData(deltaTimeUS)) {  // think
                        updateEntities(deltaTimeUS);  // react
                    }
                }
                postUpdateEntities();

                _updatingThread.store(std::thread::id{}, std::memory_order_release);
                _updating = false;
            }
        }
        flushDeferredNavMeshWork();
        _previousTimeUS = _currentTimeUS;
        _running = false;
    }

    // Also without game time, so a paused scene gets its mesh
    if ( !shouldStop() )
    {
        startRequestedNavMeshes();
    }
}

void AIManager::flushDeferredNavMeshWork()
{
    vector<DeferredReplacement> replacements;
    vector<AIEntity::PresetAgentRadius> readyRadii;
    {
        LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
        replacements.swap(_deferredReplacements);
        readyRadii.swap(_deferredReadyRadii);
    }

    for (DeferredReplacement& item : replacements)
    {
        const bool replaced = item._success && replaceNavMesh(item._radius, MOV(item._candidate));
        if (item._callback)
        {
            item._callback(replaced);
        }
    }

    for (const AIEntity::PresetAgentRadius radius : readyRadii)
    {
        navMeshReady(radius);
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

void AIManager::postUpdateEntities()
{
    for (AITeamMap::value_type& team : _aiTeams)
    {
        team.second->postUpdate();
    }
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
    if (_updatingThread.load(std::memory_order_acquire) == std::this_thread::get_id())
    {
        LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
        if (std::find(_deferredReadyRadii.begin(), _deferredReadyRadii.end(), radius) == _deferredReadyRadii.end())
        {
            _deferredReadyRadii.push_back(radius);
        }
        return;
    }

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
    if (navMesh->isComplete())
    {
        clearIncompleteNavMesh(radius);
    }
}

bool AIManager::replaceNavMesh(const AIEntity::PresetAgentRadius radius, std::unique_ptr<Navigation::NavigationMesh>&& candidate)
{
    // Crowds only attach to a complete mesh, so an incomplete candidate would leave every team without one.
    if (candidate == nullptr || !candidate->isComplete())
    {
        return false;
    }

    {
        LockGuard<Mutex> rebuildLock(_rebuildMutex);
        if (_destroyingAll ||
            std::find(_destroyingNavMeshes.begin(), _destroyingNavMeshes.end(), radius) != _destroyingNavMeshes.end())
        {
            return false;
        }
        _destroyingNavMeshes.push_back(radius);
    }

    cancelRegionRebuilds(&radius);

    std::unique_ptr<Navigation::NavigationMesh> previous;
    std::unique_ptr<Navigation::NavigationMesh> pendingCandidate;
    vector<std::unique_ptr<Navigation::NavigationMesh>> deferredDisplaced;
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
            const NavMeshMap::iterator pendingIt = _pendingCandidates.find(radius);
            if (pendingIt != std::end(_pendingCandidates))
            {
                pendingCandidate = MOV(pendingIt->second);
                _pendingCandidates.erase(pendingIt);
                if (pendingCandidate != nullptr)
                {
                    pendingCandidate->cancelBuild();
                }
            }
            for (size_t i = 0u; i < _deferredReplacements.size();)
            {
                if (_deferredReplacements[i]._radius == radius)
                {
                    deferredDisplaced.push_back(MOV(_deferredReplacements[i]._candidate));
                    _deferredReplacements.erase(_deferredReplacements.begin() + i);
                }
                else
                {
                    ++i;
                }
            }
            _deferredReadyRadii.erase(
                std::remove(_deferredReadyRadii.begin(), _deferredReadyRadii.end(), radius),
                _deferredReadyRadii.end());

            clearNavMeshRequest( radius );

            std::unique_ptr<Navigation::NavigationMesh>& slot = _navMeshes[radius];
            previous = MOV(slot);
            slot = MOV(candidate);
        }

        for (AITeamMap::value_type& team : _aiTeams)
        {
            team.second->addCrowd(radius, navMesh);
        }
        clearIncompleteNavMesh(radius);
    }

    // Destroy displaced meshes after crowds stopped referencing them and all locks were released.
    deferredDisplaced.clear();
    pendingCandidate.reset();
    previous.reset();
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

bool AIManager::replaceNavMeshAsync(const AIEntity::PresetAgentRadius radius,
                                    std::unique_ptr<Navigation::NavigationMesh>&& candidate,
                                    SceneGraphNode* targetNode,
                                    DELEGATE<void, bool> callback)
{
    if (candidate == nullptr || targetNode == nullptr || candidate->isBuilding())
    {
        return false;
    }

    Navigation::NavigationMesh* candidatePtr = candidate.get();
    std::unique_ptr<Navigation::NavigationMesh> failed;
    bool started = false;
    {
        // Hold _rebuildMutex across registration and build() start so concurrent destroy()/replaceNavMesh()
        // cannot extract and destroy candidatePtr before build() returns.
        LockGuard<Mutex> rebuildLock(_rebuildMutex);
        if (_destroyingAll ||
            std::find(_destroyingNavMeshes.begin(), _destroyingNavMeshes.end(), radius) != _destroyingNavMeshes.end())
        {
            return false;
        }

        {
            LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
            const NavMeshMap::const_iterator activeIt = _navMeshes.find(radius);
            if (activeIt != std::end(_navMeshes) && activeIt->second != nullptr && activeIt->second->isBuilding())
            {
                return false;
            }
            if (_pendingCandidates.find(radius) != std::end(_pendingCandidates))
            {
                return false;
            }

            _pendingCandidates[radius] = MOV(candidate);
        }

        const std::weak_ptr<U8> lifetime = _lifetime;
        const std::thread::id callerThread = std::this_thread::get_id();
        const auto inBuildCall = std::make_shared<std::atomic_bool>(true);
        started = candidatePtr->build(
            targetNode,
            [this, lifetime, callerThread, inBuildCall, radius, candidatePtr, callback = MOV(callback)](Navigation::NavigationMesh*, const bool success)
            {
                // Ignore synchronous failure callbacks fired inside build() before it returns.
                if (inBuildCall->load(std::memory_order_acquire) && std::this_thread::get_id() == callerThread)
                {
                    return;
                }
                if (lifetime.expired())
                {
                    return;
                }

                std::unique_ptr<Navigation::NavigationMesh> finished;
                bool deferred = false;
                {
                    LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
                    const NavMeshMap::iterator it = _pendingCandidates.find(radius);
                    if (it == std::end(_pendingCandidates) || it->second.get() != candidatePtr)
                    {
                        return;
                    }
                    finished = MOV(it->second);
                    _pendingCandidates.erase(it);
                    if (_updatingThread.load(std::memory_order_acquire) == std::this_thread::get_id())
                    {
                        // AIManager::update() holds _updateMutex while pumping Parallel_For callbacks;
                        // defer replacement until update() releases _updateMutex on the same frame.
                        _deferredReplacements.push_back(DeferredReplacement{
                            ._radius = radius,
                            ._candidate = MOV(finished),
                            ._success = success,
                            ._callback = callback
                        });
                        deferred = true;
                    }
                }
                if (deferred)
                {
                    return;
                }

                const bool replaced = success && replaceNavMesh(radius, MOV(finished));
                if (callback)
                {
                    callback(replaced);
                }
            },
            true);
        inBuildCall->store(false, std::memory_order_release);

        if (!started)
        {
            LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
            const NavMeshMap::iterator it = _pendingCandidates.find(radius);
            if (it != std::end(_pendingCandidates) && it->second.get() == candidatePtr)
            {
                failed = MOV(it->second);
                _pendingCandidates.erase(it);
            }
        }
    }

    // Release any failed candidate outside all locks.
    failed.reset();
    return started;
}

bool AIManager::destroyNavMesh(const AIEntity::PresetAgentRadius radius)
{
    std::unique_ptr<Navigation::NavigationMesh> previous;
    std::unique_ptr<Navigation::NavigationMesh> pendingCandidate;
    vector<std::unique_ptr<Navigation::NavigationMesh>> deferredDisplaced;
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
        clearIncompleteNavMesh(radius);

        LockGuard<SharedMutex> navMeshLock(_navMeshMutex);
        clearNavMeshRequest( radius );
        const NavMeshMap::iterator pendingIt = _pendingCandidates.find(radius);
        if (pendingIt != std::end(_pendingCandidates))
        {
            pendingCandidate = MOV(pendingIt->second);
            _pendingCandidates.erase(pendingIt);
            if (pendingCandidate != nullptr)
            {
                pendingCandidate->cancelBuild();
            }
        }
        for (size_t i = 0u; i < _deferredReplacements.size();)
        {
            if (_deferredReplacements[i]._radius == radius)
            {
                deferredDisplaced.push_back(MOV(_deferredReplacements[i]._candidate));
                _deferredReplacements.erase(_deferredReplacements.begin() + i);
            }
            else
            {
                ++i;
            }
        }
        _deferredReadyRadii.erase(
            std::remove(_deferredReadyRadii.begin(), _deferredReadyRadii.end(), radius),
            _deferredReadyRadii.end());

        const NavMeshMap::iterator it = _navMeshes.find(radius);
        if (it != std::end(_navMeshes))
        {
            previous = MOV(it->second);
            _navMeshes.erase(it);
            if (previous != nullptr)
            {
                previous->cancelBuild();
            }
            destroyed = true;
        }
    }
    deferredDisplaced.clear();
    pendingCandidate.reset();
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

bool AIManager::requestNavMesh( const AIEntity::PresetAgentRadius radius )
{
    if ( isBuildingNavMesh( radius ) )
    {
        return false;
    }

    LockGuard<SharedMutex> navMeshLock( _navMeshMutex );
    if ( (_requestedNavMeshes & RadiusBit( radius )) == 0u )
    {
        clearNavMeshRequest( radius );
        _requestedNavMeshes |= RadiusBit( radius );
    }
    return true;
}

NavMeshStatus AIManager::navMeshStatus( const AIEntity::PresetAgentRadius radius ) const
{
    if ( isBuildingNavMesh( radius ) )
    {
        return NavMeshStatus::BUILDING;
    }

    SharedLock<SharedMutex> navMeshLock( _navMeshMutex );
    if ( (_requestedNavMeshes & RadiusBit( radius )) != 0u )
    {
        return NavMeshStatus::WAITING;
    }
    if ( (_failedNavMeshes & RadiusBit( radius )) != 0u )
    {
        return NavMeshStatus::FAILED;
    }

    const NavMeshMap::const_iterator it = _navMeshes.find( radius );
    const bool isReady = it != std::end( _navMeshes ) && it->second != nullptr && it->second->isComplete();
    return isReady ? NavMeshStatus::READY : NavMeshStatus::NONE;
}

bool AIManager::isSceneReady() const
{
    const auto hasLoaded = []( const SceneGraphNode* node )
    {
        return node->getNode().getState() == ResourceState::RES_LOADED;
    };
    return _parentScene.loadComplete() &&
           std::ranges::all_of( _parentScene.sceneGraph()->getNodesByType( SceneNodeType::TYPE_TERRAIN ), hasLoaded );
}

bool AIManager::isReplacingNavMesh( const AIEntity::PresetAgentRadius radius ) const
{
    const auto isForRadius = [radius]( const DeferredReplacement& item )
    {
        return item._radius == radius;
    };
    SharedLock<SharedMutex> navMeshLock( _navMeshMutex );
    return _pendingCandidates.find( radius ) != std::end( _pendingCandidates ) ||
           std::ranges::any_of( _deferredReplacements, isForRadius );
}

bool AIManager::isBuildingNavMesh( const AIEntity::PresetAgentRadius radius ) const
{
    const auto isForRadius = [radius]( const RegionRebuildRequest& request )
    {
        return request._radius == radius;
    };
    {
        LockGuard<Mutex> rebuildLock( _rebuildMutex );
        if ( (_rebuildActive && isForRadius( _activeRebuild )) ||
             std::ranges::any_of( _pendingRebuilds, isForRadius ) )
        {
            return true;
        }
    }
    if ( isReplacingNavMesh( radius ) )
    {
        return true;
    }

    SharedLock<SharedMutex> navMeshLock( _navMeshMutex );
    const NavMeshMap::const_iterator it = _navMeshes.find( radius );
    return it != std::end( _navMeshes ) && it->second != nullptr && it->second->isBuilding();
}

void AIManager::startRequestedNavMeshes()
{
    U8 requested = 0u;
    {
        LockGuard<SharedMutex> navMeshLock( _navMeshMutex );
        if ( _requestedNavMeshes == 0u )
        {
            return;
        }

        // The bounds of a terrain that has just loaded are resolved by the next scene update
        const U8 settled = isSceneReady() ? _requestedNavMeshes : U8{ 0u };
        requested = to_U8( std::exchange( _settledNavMeshes, settled ) & settled );
    }

    for ( U8 i = 0u; i < to_base( AIEntity::PresetAgentRadius::COUNT ); ++i )
    {
        const AIEntity::PresetAgentRadius radius = static_cast<AIEntity::PresetAgentRadius>( i );
        if ( (requested & RadiusBit( radius )) == 0u || isBuildingNavMesh( radius ) )
        {
            continue;
        }

        {
            LockGuard<SharedMutex> navMeshLock( _navMeshMutex );
            clearNavMeshRequest( radius );
        }

        const auto onFinished = [this, radius]( const bool replaced )
        {
            if ( !replaced )
            {
                LockGuard<SharedMutex> navMeshLock( _navMeshMutex );
                _failedNavMeshes |= RadiusBit( radius );
            }
        };

        Navigation::DivideRecast& recast = *_parentScene.parent().parent().recast();
        auto candidate = std::make_unique<Navigation::NavigationMesh>( _parentScene.context(), recast, _parentScene );
        candidate->setFileName( _parentScene.resourceName() );
        if ( !replaceNavMeshAsync( radius, MOV( candidate ), _parentScene.sceneGraph()->getRoot(), onFinished ) )
        {
            onFinished( false );
        }
    }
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

    const BoundsComponent* rootBounds = root->get<BoundsComponent>();
    if (rootBounds == nullptr)
    {
        return false;
    }

    if (const Navigation::NavigationMesh* existing = getNavMesh(radius);
        existing == nullptr || !existing->isReady() || existing->isFullBuildInProgress() ||
        isReplacingNavMesh( radius ))
    {
        return false;
    }

    // Capture a value-owned geometry snapshot on the calling (main) thread so the rebuild worker
    // never touches SceneGraphNode pointers or live transform/bounds components.
    auto sceneSnapshot = std::make_shared<Navigation::NavigationMeshLoader::NavSceneSnapshot>();
    if (!Navigation::NavigationMeshLoader::CaptureSceneSnapshot(rootBounds->getBoundingBox(), *sceneSnapshot, root))
    {
        return false;
    }

    {
        LockGuard<Mutex> updateLock(_updateMutex);
        Navigation::NavigationMesh* navMesh = getNavMesh(radius);
        if (navMesh == nullptr || !navMesh->isReady() || navMesh->isFullBuildInProgress())
        {
            return false;
        }

        LockGuard<Mutex> w_lock(_rebuildMutex);
        if (_destroyingAll ||
            isReplacingNavMesh( radius ) ||
            std::find(_destroyingNavMeshes.begin(), _destroyingNavMeshes.end(), radius) != _destroyingNavMeshes.end())
        {
            return false;
        }

        bool merged = false;
        for (RegionRebuildRequest& pending : _pendingRebuilds)
        {
            if (pending._radius == radius && pending._root == root)
            {
                pending._bounds.add(changedBounds);
                pending._snapshot = MOV(sceneSnapshot);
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
            request._snapshot = MOV(sceneSnapshot);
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
        _activeRebuild._snapshot = request._snapshot;
        _activeRebuild._callbacks = MOV(request._callbacks);

        const AIEntity::PresetAgentRadius radius = request._radius;
        const SceneGraphNode* root = request._root;
        const BoundingBox bounds = request._bounds;
        std::shared_ptr<Navigation::NavigationMeshLoader::NavSceneSnapshot> snapshot = MOV(request._snapshot);
        task = CreateTask([this, radius, root, bounds, snapshot = MOV(snapshot)](const Task& /*parentTask*/)
                          {
                              runRegionRebuild(radius, root, bounds, snapshot);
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
        TaskPriority::DONT_CARE_NO_IDLE,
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

void AIManager::runRegionRebuild(const AIEntity::PresetAgentRadius radius,
                                 const SceneGraphNode* root,
                                 const BoundingBox& bounds,
                                 const std::shared_ptr<Navigation::NavigationMeshLoader::NavSceneSnapshot>& snapshot)
{
    if (_rebuildCancel || snapshot == nullptr)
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
        success = navMesh->rebuildRegion(root, bounds, *snapshot);
    }

    {
        LockGuard<Mutex> updateLock(_updateMutex);
        // Read once: a cancel that lands after this read finds the crowds already refreshed.
        if (_rebuildCancel)
        {
            // The cancel may have arrived too late to stop the edit, so the mesh may have changed under crowds that
            // were not refreshed. AI stays suspended until the canceller removes or replaces those crowds.
            _incompleteNavMeshes |= RadiusBit(radius);
        }
        else
        {
            // A failed edit may have changed some tiles or published a new mesh, so refresh crowds.
            // Crowds stay detached from a mesh a failed tile commit left incomplete, until a later edit or build replaces it.
            for (AITeamMap::value_type& team : _aiTeams)
            {
                team.second->removeCrowd(radius);
                if (navMesh != nullptr && navMesh->isComplete())
                {
                    team.second->addCrowd(radius, navMesh);
                }
            }

            // Agents without a crowd cannot take destinations, so AI waits for a repair instead of acting on them
            if (navMesh != nullptr && navMesh->isReady() && !navMesh->isComplete())
            {
                _incompleteNavMeshes |= RadiusBit(radius);
            }
            else
            {
                clearIncompleteNavMesh(radius);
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
