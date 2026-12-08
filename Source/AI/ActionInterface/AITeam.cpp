

#include "Headers/AITeam.h"

#include "AI/Headers/AIEntity.h"
#include "AI/Headers/AIManager.h"
#include "AI/PathFinding/Headers/DivideCrowd.h"

namespace Divide::AI {

namespace {
    constexpr U16 g_entityThreadedThreashold = 16u;
}

AITeam::AITeam(const U32 id, AIManager& parentManager)
     : GUIDWrapper(),
       _teamID(id),
       _parentManager(parentManager)
{
    _team.clear();
}

AITeam::~AITeam()
{
    TeamMap members;
    {
        LockGuard<SharedMutex> w_lock(_updateMutex);
        members.swap(_team);
    }

    for (TeamMap::value_type& entity : members) {
        Attorney::AIEntityAITeam::setTeamPtr(*entity.second, nullptr);
    }

    {
        LockGuard<SharedMutex> w_lock(_crowdMutex);
        _aiTeamCrowd.clear();
    }
}

void AITeam::addCrowd(const AIEntity::PresetAgentRadius radius, Navigation::NavigationMesh* navMesh) {
    if (navMesh == nullptr || !navMesh->isReady()) {
        return;
    }

    {
        LockGuard<SharedMutex> w_lock(_crowdMutex);
        if (_aiTeamCrowd.find(radius) != std::end(_aiTeamCrowd)) {
            return;
        }
        _aiTeamCrowd[radius] = std::make_unique<Navigation::DivideDtCrowd>(navMesh);
    }

    for (AIEntity* entity : getEntityList()) {
        if (entity->getAgentRadiusCategory() == radius) {
            entity->resetCrowd();
        }
    }
}

void AITeam::removeCrowd(const AIEntity::PresetAgentRadius radius) {
    CrowdPtr removedCrowd;
    {
        LockGuard<SharedMutex> w_lock(_crowdMutex);
        const AITeamCrowd::iterator it = _aiTeamCrowd.find(radius);
        if (it == std::end(_aiTeamCrowd)) {
            return;
        }
        removedCrowd = MOV(it->second);
        _aiTeamCrowd.erase(it);
    }

    for (AIEntity* entity : getEntityList()) {
        if (entity->getAgentRadiusCategory() == radius) {
            entity->resetCrowd();
        }
    }
    removedCrowd.reset();
}

vector<AIEntity*> AITeam::getEntityList() const {
    //ToDo: Cache this? -Ionut
    SharedLock<SharedMutex> r2_lock(_updateMutex);

    U32 i = 0;
    vector<AIEntity*> entities(_team.size(), nullptr);
    for (const TeamMap::value_type& entity : _team) {
        entities[i++] = entity.second;
    }

    return entities;
}

frame_vector<AIEntity*> AITeam::getFrameEntityList() const {
    SharedLock<SharedMutex> r2_lock(_updateMutex);

    frame_vector<AIEntity*> entities;
    entities.reserve(_team.size());
    for (const TeamMap::value_type& entity : _team) {
        entities.push_back(entity.second);
    }

    return entities;
}

bool AITeam::update(TaskPool& parentPool, const U64 deltaTimeUS) {
    // Crowds
    {
        SharedLock<SharedMutex> r1_lock(_crowdMutex);
        for (AITeamCrowd::value_type& it : _aiTeamCrowd) {
            it.second->update(deltaTimeUS);
        }
    }

    const frame_vector<AIEntity*> entities = getFrameEntityList();
    for (AIEntity* entity : entities) {
        if (!Attorney::AIEntityAITeam::update(*entity, deltaTimeUS)) {
            return false;
        }
    }
    const U16 entityCount = to_U16(entities.size());
    ParallelForDescriptor descriptor = {};
    descriptor._iterCount = entityCount;
    descriptor._partitionSize = g_entityThreadedThreashold;
    Parallel_For( parentPool, descriptor, [deltaTimeUS, &entities](const U32 start, const U32 end)
    {
        for (U32 i = start; i < end; ++i)
        {
            if (!Attorney::AIEntityAITeam::update(*entities[i], deltaTimeUS))
            {
                //print error;
                NOP();
            }
        }
    });

    return true;
}

bool AITeam::processInput(TaskPool& parentPool, const U64 deltaTimeUS) {
    const frame_vector<AIEntity*> entities = getFrameEntityList();

    const U16 entityCount = to_U16(entities.size());

    ParallelForDescriptor descriptor = {};
    descriptor._iterCount = entityCount;
    descriptor._partitionSize = g_entityThreadedThreashold;
    Parallel_For( parentPool, descriptor, [deltaTimeUS, &entities](const U32 start, const U32 end)
    {
        for (U32 i = start; i < end; ++i)
        {
            if (!Attorney::AIEntityAITeam::processInput(*entities[i], deltaTimeUS))
            {
                //print error;
                NOP();
            }
        }
    });

    return true;
}

bool AITeam::processData(TaskPool& parentPool, const U64 deltaTimeUS) {
    const frame_vector<AIEntity*> entities = getFrameEntityList();

    const U16 entityCount = to_U16(entities.size());
    ParallelForDescriptor descriptor = {};
    descriptor._iterCount = entityCount;
    descriptor._partitionSize = g_entityThreadedThreashold;
    Parallel_For( parentPool, descriptor, [deltaTimeUS, &entities](const U32 start, const U32 end)
    {
        for (U32 i = start; i < end; ++i)
        {
            if (!Attorney::AIEntityAITeam::processData(*entities[i], deltaTimeUS))
            {
                //print error;
                NOP();
            }
        }
    });

    return true;
}

void AITeam::resetCrowd() {
    vector<AIEntity*> entities = getEntityList();
    for (AIEntity* entity : entities) {
        entity->resetCrowd();
    }
}

bool AITeam::addTeamMember(AIEntity* entity) {
    if (!entity) {
        return false;
    }
    /// If entity already belongs to this team, no need to do anything
    LockGuard<SharedMutex> w_lock(_updateMutex);
    if (_team.find(entity->getGUID()) != std::end(_team)) {
        return true;
    }
    insert(_team, entity->getGUID(), entity);
    Attorney::AIEntityAITeam::setTeamPtr(*entity, this);

    return true;
}

// Removes an entity from this list
bool AITeam::removeTeamMember(AIEntity* entity) {
    if (!entity) {
        return false;
    }

    bool removed = false;
    {
        LockGuard<SharedMutex> w_lock(_updateMutex);
        removed = _team.erase(entity->getGUID()) > 0u;
    }

    if (removed && entity->getTeam() == this)
    {
        Attorney::AIEntityAITeam::setTeamPtr(*entity, nullptr);
    }
    return true;
}

AIEntity* AITeam::findTeamMember(const I64 entityGUID) const
{
    SharedLock<SharedMutex> r_lock(_updateMutex);
    const TeamMap::const_iterator it = _team.find(entityGUID);
    return it != std::cend(_team) ? it->second : nullptr;
}

bool AITeam::addEnemyTeam(const U32 enemyTeamID) {
    if (findEnemyTeamEntry(enemyTeamID) == std::end(_enemyTeams)) {
        LockGuard<SharedMutex> w_lock(_updateMutex);
        _enemyTeams.push_back(enemyTeamID);
        return true;
    }
    return false;
}

bool AITeam::removeEnemyTeam(const U32 enemyTeamID) {
    const vector<U32>::iterator it = findEnemyTeamEntry(enemyTeamID);
    if (it != end(_enemyTeams)) {
        LockGuard<SharedMutex> w_lock(_updateMutex);
        _enemyTeams.erase(it);
        return true;
    }
    return false;
}

} // namespace Divide::AI
