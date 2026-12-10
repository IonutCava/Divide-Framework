

#include "Headers/WarSceneAIProcessor.h"

#include "Headers/WarScene.h"

#include "AI/Headers/AIManager.h"
#include "AI/Sensors/Headers/AudioSensor.h"
#include "AI/Sensors/Headers/VisualSensor.h"
#include "AI/ActionInterface/Headers/AITeam.h"

#include "Managers/Headers/ProjectManager.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Dynamics/Entities/Units/Headers/NPC.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide::AI {

namespace {
 const D64 g_ATTACK_RADIUS = 5;
 const D64 g_ATTACK_RADIUS_SQ = g_ATTACK_RADIUS * g_ATTACK_RADIUS;
 const U32 g_myTeamContainer = 0;
 const U32 g_enemyTeamContainer = 1;
 const U32 g_flagContainer = 2;
 }

float3 WarSceneAIProcessor::_initialFlagPositions[2];
GlobalWorkingMemory WarSceneAIProcessor::_globalWorkingMemory;
NO_DESTROY DELEGATE<void, U8, const string&> WarSceneAIProcessor::_scoreCallback;
NO_DESTROY DELEGATE<void, U8, const string&> WarSceneAIProcessor::_messageCallback;
NO_DESTROY vector<WarSceneAIProcessor*> WarSceneAIProcessor::s_processors;
std::array<bool, 2> WarSceneAIProcessor::s_flagMovedThisTick{ false, false };

WarSceneAIProcessor::WarSceneAIProcessor(const AIType type, AIManager& parentManager)
    : AIProcessor(parentManager),
      _type(type)
{
    _actionState.fill(false);
    s_processors.push_back(this);
}

WarSceneAIProcessor::~WarSceneAIProcessor()
{
    s_processors.erase(eastl::remove(s_processors.begin(), s_processors.end(), this), s_processors.end());

    if (_visualSensor) {
        SceneGraphNode* flag0(_globalWorkingMemory._flags[0].value());
        SceneGraphNode* flag1(_globalWorkingMemory._flags[1].value());
        if (flag0) {
            _visualSensor->unfollowSceneGraphNode(
                g_flagContainer,
                flag0->getGUID());
        }
        if (flag1) {
            _visualSensor->unfollowSceneGraphNode(
                g_flagContainer,
                flag1->getGUID());
        }
    }

#if defined(PRINT_AI_TO_FILE)
    _WarAIOutputStream.close();
#endif
}

void WarSceneAIProcessor::invalidateCurrentPlan() {
    AITeam* const currentTeam = _entity->getTeam();
    const U32 ownTeamID = currentTeam->teamID();
    const U32 enemyTeamID = 1 - ownTeamID;

    worldState().setVariable(GOAPFact(Fact::AT_HOME_BASE), GOAPValue(atHomeBase()));
    worldState().setVariable(GOAPFact(Fact::NEAR_ENEMY_FLAG), GOAPValue(nearEnemyFlag()));
    worldState().setVariable(GOAPFact(Fact::ENEMY_DEAD), GOAPValue(false));
    worldState().setVariable(GOAPFact(Fact::ENEMY_HAS_FLAG), GOAPValue(_globalWorkingMemory._flagCarriers[enemyTeamID].value() != nullptr));
    worldState().setVariable(GOAPFact(Fact::HAS_ENEMY_FLAG), GOAPValue(_globalWorkingMemory._flagCarriers[ownTeamID].value() != nullptr));
    worldState().setVariable(GOAPFact(Fact::IDLING), GOAPValue(false));
    _localWorkingMemory._currentTarget.value(nullptr);
    AIProcessor::invalidateCurrentPlan();
}

void WarSceneAIProcessor::reset()
{
    _globalWorkingMemory._flags[0].value(nullptr);
    _globalWorkingMemory._flags[1].value(nullptr);
    _globalWorkingMemory._flagCarriers[0].value(nullptr);
    _globalWorkingMemory._flagCarriers[1].value(nullptr);
    _globalWorkingMemory._flagsAtBase[0].value(true);
    _globalWorkingMemory._flagsAtBase[1].value(true);
}

void WarSceneAIProcessor::registerFlags(SceneGraphNode* flag1, SceneGraphNode* flag2)
{
    _globalWorkingMemory._flags[0].value(flag1);
    _globalWorkingMemory._flags[1].value(flag2);

    for (U8 i = 0u; i < 2u; ++i)
    {
        const SceneGraphNode* flag = _globalWorkingMemory._flags[i].value();
        if (flag != nullptr)
        {
            // World values only refresh in the scene update; under the root they equal the local values set just now
            _initialFlagPositions[i].set(flag->get<TransformComponent>()->getLocalPosition());
            _globalWorkingMemory._teamFlagPosition[i].value(_initialFlagPositions[i]);
        }
    }
}

void WarSceneAIProcessor::BeginTick(const AITeam& team0, const AITeam& team1)
{
    const std::array<const AITeam*, 2> teams{ &team0, &team1 };
    s_flagMovedThisTick.fill(false);
    for (U8 i = 0u; i < 2u; ++i)
    {
        _globalWorkingMemory._teamAliveCount[i].value(to_U8(teams[i]->getTeamMembers().size()));

        const SceneGraphNode* flag = _globalWorkingMemory._flags[i].value();
        if (flag != nullptr)
        {
            const float3& flagPosition = flag->get<TransformComponent>()->getWorldPosition();
            _globalWorkingMemory._teamFlagPosition[i].value(flagPosition);
            _globalWorkingMemory._flagsAtBase[i].value(flagPosition.distanceSquared(_initialFlagPositions[i]) <= g_ATTACK_RADIUS_SQ);
        }
    }

    for (U8 i = 0u; i < 2u; ++i)
    {
        if (_globalWorkingMemory._teamAliveCount[i].value() == 0u &&
            _globalWorkingMemory._teamAliveCount[1u - i].value() > 0u)
        {
            if (_scoreCallback)
            {
                _scoreCallback(i, "NONE - Entire enemy team dead");
            }
            break;
        }
    }
}

void WarSceneAIProcessor::OnUnitDestroyed(AIEntity& unit)
{
    const NPC* npc = unit.getUnitRef();
    if (npc == nullptr || npc->getBoundNode() == nullptr)
    {
        return;
    }

    const I64 nodeGUID = npc->getBoundNode()->getGUID();
    const U32 unitTeamID = unit.getTeamID();

    bool hadFlag = false;
    for (WarSceneAIProcessor* processor : s_processors)
    {
        if (processor->_entity != &unit || unit.getTeam() == nullptr)
        {
            continue;
        }

        hadFlag = processor->_localWorkingMemory._hasEnemyFlag.value();
        if (hadFlag)
        {
            processor->dropEnemyFlag();
        }
        if (processor->_localWorkingMemory._isFlagRetriever.value())
        {
            processor->_localWorkingMemory._isFlagRetriever.value(false);
            SmallCounterFact& retrievers = _globalWorkingMemory._flagRetrieverCount[unitTeamID];
            retrievers.value(to_U8(std::max(retrievers.value() - 1, 0)));
        }
        break;
    }

    for (AINodeFact& carrier : _globalWorkingMemory._flagCarriers)
    {
        if (carrier.value() == &unit)
        {
            carrier.value(nullptr);
        }
    }

    for (WarSceneAIProcessor* processor : s_processors)
    {
        if (processor->_entity != nullptr && processor->_entity != &unit && processor->_entity->getTeam() != nullptr)
        {
            processor->forgetUnit(nodeGUID, unitTeamID, hadFlag);
        }
    }
}

void WarSceneAIProcessor::initInternal() {
#if defined(PRINT_AI_TO_FILE)
    _WarAIOutputStream.open(Util::StringFormat((Paths::g_logPath + "AILogs/{}_.txt").c_str(), _entity->name().c_str()).c_str(), std::ofstream::out | std::ofstream::trunc);
#endif

    _visualSensor =
        dynamic_cast<VisualSensor*>(
            _entity->getSensor(SensorType::VISUAL_SENSOR));
    DIVIDE_ASSERT(_visualSensor != nullptr,
                  "WarSceneAIProcessor error: No visual sensor found for "
                  "current AI entity!");

    AITeam* currentTeam = _entity->getTeam();
    AITeam* enemyTeam = _parentManager.getTeamByID(currentTeam->getEnemyTeamID(0));
    const AITeam::TeamMap& teamAgents = currentTeam->getTeamMembers();
    const AITeam::TeamMap& enemyMembers = enemyTeam->getTeamMembers();

    for (const AITeam::TeamMap::value_type& member : teamAgents) {
        SceneGraphNode* node = member.second->getUnitRef()->getBoundNode();
        insert(_nodeToUnitMap[g_myTeamContainer], node->getGUID(), member.second);
        _visualSensor->followSceneGraphNode(g_myTeamContainer, node);
    }

    for (const AITeam::TeamMap::value_type& enemy : enemyMembers) {
        SceneGraphNode* node = enemy.second->getUnitRef()->getBoundNode();
        insert(_nodeToUnitMap[g_enemyTeamContainer], node->getGUID(), enemy.second);
        _visualSensor->followSceneGraphNode(g_enemyTeamContainer, node);
    }

    _visualSensor->followSceneGraphNode(
        g_flagContainer, _globalWorkingMemory._flags[0].value());
    _visualSensor->followSceneGraphNode(
        g_flagContainer, _globalWorkingMemory._flags[1].value());
}

bool WarSceneAIProcessor::DIE() {
    if (_pendingDeath || _entity->getUnitRef()->getAttribute(to_base(UnitAttributes::ALIVE_FLAG)) == 0) {
        return false;
    }

    _pendingDeath = true;
    return true;
}

void WarSceneAIProcessor::dropEnemyFlag()
{
    const U32 ownTeamID = _entity->getTeamID();
    const U32 enemyTeamID = 1 - ownTeamID;

    SceneGraphNode* flag = _globalWorkingMemory._flags[enemyTeamID].value();
    flag->setParent(_parentManager.parentScene().sceneGraph()->getRoot());
    TransformComponent* tComp = flag->get<TransformComponent>();
    tComp->popTransforms();
    tComp->pushTransforms();
    tComp->setPosition(_entity->getPosition());
    _globalWorkingMemory._flagCarriers[ownTeamID].value(nullptr);
    _localWorkingMemory._hasEnemyFlag.value(false);
    s_flagMovedThisTick[enemyTeamID] = true;
}

void WarSceneAIProcessor::applyDeath()
{
    AITeam* const currentTeam = _entity->getTeam();
    const U32 ownTeamID = currentTeam->teamID();

    _entity->getUnitRef()->setAttribute(to_base(UnitAttributes::ALIVE_FLAG), 0);
    SmallCounterFact& aliveCount = _globalWorkingMemory._teamAliveCount[ownTeamID];
    aliveCount.value(to_U8(std::max(aliveCount.value() - 1, 0)));

    const bool hadFlag = _localWorkingMemory._hasEnemyFlag.value();
    if (hadFlag) {
        dropEnemyFlag();
    }

    if (_localWorkingMemory._isFlagRetriever.value()) {
        _localWorkingMemory._isFlagRetriever.value(false);
        SmallCounterFact& retrievers = _globalWorkingMemory._flagRetrieverCount[ownTeamID];
        retrievers.value(to_U8(std::max(retrievers.value() - 1, 0)));
    }

    _visualSensor->unfollowSceneGraphNode(
        g_flagContainer,
        _globalWorkingMemory._flags[0].value()->getGUID());
    _visualSensor->unfollowSceneGraphNode(
        g_flagContainer,
        _globalWorkingMemory._flags[1].value()->getGUID());

    AITeam* enemyTeam = _parentManager.getTeamByID(currentTeam->getEnemyTeamID(0));
    const AITeam::TeamMap& teamAgents = currentTeam->getTeamMembers();
    const AITeam::TeamMap& enemyMembers = enemyTeam->getTeamMembers();

    for (const AITeam::TeamMap::value_type& member : teamAgents) {
        _entity->sendMessage(*member.second, AIMsg::HAVE_DIED, hadFlag);
    }

    for (const AITeam::TeamMap::value_type& enemy : enemyMembers) {
        _entity->sendMessage(*enemy.second, AIMsg::HAVE_DIED, hadFlag);
    }

    currentTeam->removeTeamMember(_entity);

    _entity->getUnitRef()->getBoundNode()->clearFlag(SceneGraphNode::Flags::ACTIVE);
}

AIEntity* WarSceneAIProcessor::getUnitForNode(U32 /*teamID*/, SceneGraphNode* node) const {
    SceneGraphNode* sgnNode(node);
    if (sgnNode) {
        const NodeToUnitMap::const_iterator it =
            _nodeToUnitMap[g_enemyTeamContainer].find(sgnNode->getGUID());
        if (it != std::end(_nodeToUnitMap[g_enemyTeamContainer])) {
            return it->second;
        }
    }

    return nullptr;
}

void WarSceneAIProcessor::beginPlan(const GOAPGoal& currentGoal) {
    if (_localWorkingMemory._isFlagRetriever.value() == true)
    {
        --_pendingRetrieverDelta;
        _localWorkingMemory._isFlagRetriever.value(false);
    }
    
    if (static_cast<WarSceneOrder::WarOrder>(currentGoal.id()) == WarSceneOrder::WarOrder::RECOVER_FLAG)
    {
        _localWorkingMemory._isFlagRetriever.value(true);
        ++_pendingRetrieverDelta;
    }
    
    Console::d_printfn(printPlan().c_str());
}

namespace
{
    enum class PriorityLevel : U8
    {
        MAX_PRIORITY = 5,
        VERY_HIGH_PRIORITY = 4,
        HIGH_PRIORITY = 3,
        MEDIUM_PRIORITY = 2,
        LOW_PRIORITY = 1,
        IGNORE_PRIORITY = 0
    };
}

void WarSceneAIProcessor::requestOrders() {
    const AITeam::OrderList& orders = _entity->getTeam()->requestOrders();
    std::array<U8, to_base(WarSceneOrder::WarOrder::COUNT)> priority = { 0 };

    resetActiveGoals();
    printWorkingMemory();

    const AITeam* const currentTeam = _entity->getTeam();
    const U32 ownTeamID = currentTeam->teamID();
    const U32 enemyTeamID = 1 - ownTeamID;

    const bool atHome = atHomeBase();
    const bool nearEnemyF = nearEnemyFlag();

    for (const AITeam::OrderPtr& order : orders) {
        const WarSceneOrder::WarOrder orderID = static_cast<WarSceneOrder::WarOrder>(order->getID());

        PriorityLevel priorityLevel = PriorityLevel::IGNORE_PRIORITY;
        switch (orderID)
        {
            case WarSceneOrder::WarOrder::CAPTURE_ENEMY_FLAG: {
                if (_globalWorkingMemory._flagCarriers[ownTeamID].value() == nullptr) {
                    priorityLevel = PriorityLevel::MAX_PRIORITY;
                }
            } break;

            case WarSceneOrder::WarOrder::SCORE_ENEMY_FLAG: {
                if (_localWorkingMemory._hasEnemyFlag.value() == true &&
                    _globalWorkingMemory._flagsAtBase[ownTeamID].value() == true) {
                    DIVIDE_ASSERT(_globalWorkingMemory._flagCarriers[ownTeamID].value()->getGUID() == _entity->getGUID());
                    priorityLevel = PriorityLevel::MAX_PRIORITY;
                }
            } break;

            case WarSceneOrder::WarOrder::IDLE: {
                priorityLevel = PriorityLevel::LOW_PRIORITY;
                // If we have the enemy flag and the enemy has our flag,
                // we MUST wait for someone else to retrieve it
                if (atHome &&
                    _localWorkingMemory._hasEnemyFlag.value() == true && 
                    _globalWorkingMemory._flagsAtBase[ownTeamID].value() == false &&
                    _globalWorkingMemory._teamAliveCount[ownTeamID].value() > 1){
                     priorityLevel = PriorityLevel::MAX_PRIORITY;
                }
            } break;

            case WarSceneOrder::WarOrder::KILL_ENEMY: {
                if (_localWorkingMemory._currentTarget.value() != nullptr) {
                    priorityLevel = PriorityLevel::VERY_HIGH_PRIORITY;
                }
                if (_globalWorkingMemory._teamAliveCount[enemyTeamID].value() > 0) {
                    priorityLevel = PriorityLevel::MEDIUM_PRIORITY;
                }
            } break;

            case WarSceneOrder::WarOrder::PROTECT_FLAG_CARRIER: {
                if (_globalWorkingMemory._flagCarriers[ownTeamID].value() != nullptr &&
                    _localWorkingMemory._hasEnemyFlag.value() == false &&
                    !nearEnemyF) {
                    priorityLevel = PriorityLevel::HIGH_PRIORITY;
                }
            } break;

            case WarSceneOrder::WarOrder::RECOVER_FLAG: {
                if (_globalWorkingMemory._flagCarriers[enemyTeamID].value() != nullptr &&
                    _globalWorkingMemory._flagRetrieverCount[ownTeamID].value() < 2) {
                    if (_localWorkingMemory._hasEnemyFlag.value() == false) {
                        priorityLevel = PriorityLevel::LOW_PRIORITY;
                    } else {
                        priorityLevel = PriorityLevel::MAX_PRIORITY;
                    }
                }
            } break;
            case WarSceneOrder::WarOrder::COUNT:
                break;
            default:
                DIVIDE_UNEXPECTED_CALL();
        }
        priority[order->getID()] = to_U8(priorityLevel);
    }

    for (GOAPGoal& goal : goalList()) {
        goal.relevancy(priority[goal.id()]);
    }
    GOAPGoal* goal = findRelevantGoal();
    
    if (goal != nullptr) {
         Util::StringFormatTo( _planStatus, "Current goal: [ {} ]\n", goal->name().c_str());

        // Hack to loop in idle
        worldState().setVariable(GOAPFact(Fact::IDLING), GOAPValue(false));
        worldState().setVariable(GOAPFact(Fact::NEAR_ENEMY_FLAG) , GOAPValue(nearEnemyF));

        if (replanGoal()) {
            _planStatus += Util::StringFormat(
                "The plan for goal [ {} ] involves [ {} ] actions.\n",
                goal->name().c_str(),
                goal->getCurrentPlan().size());
            _planStatus += printPlan();
            beginPlan(*goal);
        } else {
            _planStatus += Util::StringFormat("{}\n", getPlanLog().c_str());
            _planStatus += Util::StringFormat("Can't generate plan for goal [ {} ]\n",
                  goal->name().c_str());
            invalidateCurrentPlan();
        }

        PRINT(_planStatus.c_str());
    }
}

bool WarSceneAIProcessor::preAction(const ActionType type, const WarSceneAction* /*warAction*/) {
    const AITeam* const currentTeam = _entity->getTeam();
    DIVIDE_ASSERT(currentTeam != nullptr,
                  "WarScene error: INVALID TEAM FOR INPUT UPDATE");

    const U32 ownTeamID = currentTeam->teamID();
    const U32 enemyTeamID = 1 - ownTeamID;
    _actionState[to_U32(type)] = true;

    switch (type) {
        case ActionType::IDLE: {
            PRINT("Starting idle action");
            DIVIDE_ASSERT(atHomeBase());
            _entity->stop();
        } break;
        case ActionType::APPROACH_ENEMY_FLAG: {
            PRINT("Starting approach flag action");
            DIVIDE_EXPECTED_CALL( _entity->updateDestination(_globalWorkingMemory._teamFlagPosition[enemyTeamID].value()));
        } break;
        case ActionType::CAPTURE_ENEMY_FLAG: {
            PRINT("Starting capture flag action");
            DIVIDE_ASSERT(nearEnemyFlag());
        } break;
        case ActionType::SCORE_FLAG: {
            PRINT("Starting score action");
            if (_globalWorkingMemory._flagsAtBase[ownTeamID].value() == false) {
                invalidateCurrentPlan();
                return false;
            }
            DIVIDE_ASSERT(/*atHome && */_globalWorkingMemory._flagsAtBase[ownTeamID].value() == true);
        } break;
        case ActionType::RETURN_TO_BASE: {
            PRINT("Starting return to base action");
            DIVIDE_EXPECTED_CALL( _entity->updateDestination(_initialFlagPositions[ownTeamID])) ;
        } break;
        case ActionType::ATTACK_ENEMY: {
            PRINT("Starting attack enemy action");
            if (_localWorkingMemory._currentTarget.value() == nullptr &&
                _globalWorkingMemory._teamAliveCount[enemyTeamID].value() > 0) {

                if (_localWorkingMemory._isFlagRetriever.value() == false) {
                    SceneGraphNode* enemy = _visualSensor->findClosestNode(g_enemyTeamContainer);
                    if (enemy == nullptr) {
                        invalidateCurrentPlan();
                        return false;
                    }
                    DIVIDE_EXPECTED_CALL( _entity->updateDestination(enemy->get<TransformComponent>()->getWorldPosition(), true));
                    _localWorkingMemory._currentTarget.value(enemy);
                } else {
                    if (_globalWorkingMemory._flagCarriers[enemyTeamID].value() == nullptr) {
                        invalidateCurrentPlan();
                        return false;
                    }
                    SceneGraphNode* enemy =
                        _globalWorkingMemory._flagCarriers[enemyTeamID]
                            .value()
                            ->getUnitRef()
                            ->getBoundNode();
                    DIVIDE_EXPECTED_CALL(_entity->updateDestination(enemy->get<TransformComponent>()->getWorldPosition(), true));
                    _localWorkingMemory._currentTarget.value(enemy);
                }
            } else {
                DIVIDE_EXPECTED_CALL( _entity->updateDestination(_localWorkingMemory._currentTarget.value()->get<TransformComponent>()->getWorldPosition()));
            }
        } break;
        case ActionType::RECOVER_FLAG: {
            PRINT("Starting recover flag action");
            DIVIDE_EXPECTED_CALL(_entity->updateDestination(_globalWorkingMemory._teamFlagPosition[enemyTeamID].value()));
        } break;
        case ActionType::COUNT:
        default: 
            DIVIDE_UNEXPECTED_CALL();
    }

    return true;
}

bool WarSceneAIProcessor::postAction(ActionType type,
                                     const WarSceneAction* warAction) {
    const AITeam* const currentTeam = _entity->getTeam();
    
    DIVIDE_ASSERT(currentTeam != nullptr,
                  "WarScene error: INVALID TEAM FOR INPUT UPDATE");

    switch (type) {
        case ActionType::IDLE: {
            PRINT("Idle action over");
        } break;
        case ActionType::APPROACH_ENEMY_FLAG: {
            PRINT("Approach flag action over");
            _entity->stop();
        } break;
        case ActionType::SCORE_FLAG: {
            PRINT("Score flag action over");
            DIVIDE_ASSERT(_localWorkingMemory._hasEnemyFlag.value());
            _localWorkingMemory._hasEnemyFlag.value(false);
            _pendingFlagEvents |= to_base(FlagEvent::SCORE_ENEMY_FLAG);
        } break;
        case ActionType::CAPTURE_ENEMY_FLAG: {
            PRINT("Capture flag action over");
            DIVIDE_ASSERT(!_localWorkingMemory._hasEnemyFlag.value());
            _pendingFlagEvents |= to_base(FlagEvent::CAPTURE_ENEMY_FLAG);
        } break;
        case ActionType::RETURN_TO_BASE: {
            PRINT("Return to base action over");
            _entity->stop();
            DIVIDE_ASSERT(atHomeBase());
        } break;
        case ActionType::ATTACK_ENEMY: {
            PRINT("Attack enemy action over");
            _localWorkingMemory._currentTarget.value(nullptr);
        } break;
        case ActionType::RECOVER_FLAG: {
            PRINT("Recover flag action over");
            for (const AITeam::TeamMap::value_type& member : currentTeam->getTeamMembers()) {
                _entity->sendMessage(*member.second, AIMsg::RETURNED_FLAG, _entity);
            }
            _messageCallback(1, _entity->name());
        } break;
        case ActionType::COUNT:
        default: 
            DIVIDE_UNEXPECTED_CALL();
    }

    GOAPAction::operationsIterator o;
    for (o = std::begin(warAction->effects()); o != std::end(warAction->effects()); ++o) {
        performActionStep(o);
    }

    PRINT("\n");
    _actionState[to_U32(type)] = false;
    return advanceGoal();
}

bool WarSceneAIProcessor::checkCurrentActionComplete(const GOAPAction& planStep) {
    const WarSceneAction& warAction = static_cast<const WarSceneAction&>(planStep);
    const ActionType type = warAction.actionType();
    if (!_actionState[to_U32(type)]) {
        return false;
    }

    const AITeam* const currentTeam = _entity->getTeam();

    const U32 ownTeamID = currentTeam->teamID();
    const U32 enemyTeamID = 1 - ownTeamID;

    //SceneGraphNode* currentNode(_entity->getUnitRef()->getBoundNode());
    //SceneGraphNode* enemyFlag(_globalWorkingMemory._flags[enemyTeamID].value());

    bool state = false;
    switch (type) {
        case ActionType::APPROACH_ENEMY_FLAG:
        case ActionType::CAPTURE_ENEMY_FLAG: {
            state = nearEnemyFlag();
            if (!state) {
                DIVIDE_EXPECTED_CALL(_entity->updateDestination(_globalWorkingMemory._teamFlagPosition[enemyTeamID].value(), true));
            }
        } break;

        case ActionType::SCORE_FLAG: {
            if (_localWorkingMemory._enemyHasFlag.value()) {
                invalidateCurrentPlan();
                return false;
            }

            state = atHomeBase() &&
                _globalWorkingMemory._flagsAtBase[ownTeamID].value() == true &&
                _entity->destinationReached();

            if (!state){
                DIVIDE_EXPECTED_CALL(_entity->updateDestination(_initialFlagPositions[ownTeamID]));
            }
          
        } break;

        case ActionType::IDLE:
        case ActionType::RETURN_TO_BASE: {
            state = atHomeBase();
            if (!state && _entity->destinationReached()) {
                DIVIDE_EXPECTED_CALL( _entity->updateDestination(_initialFlagPositions[ownTeamID]));
            }
        } break;
        case ActionType::ATTACK_ENEMY: {
            SceneGraphNode* enemy(_localWorkingMemory._currentTarget.value());
            if (!enemy) {
                state = true;
            } else {
                NPC* targetNPC = getUnitForNode(g_enemyTeamContainer, enemy)->getUnitRef();
                state = targetNPC->getAttribute(to_base(UnitAttributes::ALIVE_FLAG)) == 0 ||
                        targetNPC->getAttribute(to_base(UnitAttributes::HEALTH_POINTS)) == 0;
                if (!state) {
                    if (_entity->getPosition().distanceSquared(targetNPC->getPosition()) >= g_ATTACK_RADIUS_SQ) {
                        DIVIDE_EXPECTED_CALL( _entity->updateDestination(targetNPC->getPosition(), true));
                    }
                }
            }
        } break;
        case ActionType::RECOVER_FLAG: {
            state = _globalWorkingMemory._flagsAtBase[ownTeamID].value();
            if (!state) {
                DIVIDE_EXPECTED_CALL( _entity->updateDestination(_globalWorkingMemory._teamFlagPosition[ownTeamID].value()));
            }
        } break;
        case ActionType::COUNT:
        default:
            DIVIDE_UNEXPECTED_CALL();
    }

    if (state) {
        return warAction.postAction(*this);
    }
    return state;
}

void WarSceneAIProcessor::processMessage(AIEntity& sender,
                                         const AIMsg msg,
                                         const std::any& msg_content) {
    SceneGraphNode* senderNode(sender.getUnitRef()->getBoundNode());
    switch (msg) {
        case AIMsg::RETURNED_FLAG:
        case AIMsg::HAVE_FLAG: {
            invalidateCurrentPlan();
        } break;
        case AIMsg::ENEMY_HAS_FLAG: {
            _localWorkingMemory._enemyHasFlag.value(true);
            worldState().setVariable(GOAPFact(Fact::ENEMY_HAS_FLAG), GOAPValue(true));
        } break;
        case AIMsg::ATTACK: {
            SceneGraphNode* target(_localWorkingMemory._currentTarget.value());
            if (!target || 
                target->getGUID() != senderNode->getGUID())
            {
                invalidateCurrentPlan();
                _localWorkingMemory._currentTarget.value(senderNode);
            }
        } break;

        case AIMsg::HAVE_DIED: {
            forgetUnit(senderNode->getGUID(), sender.getTeamID(), std::any_cast<bool>(msg_content));
        } break;
        case AIMsg::HAVE_SCORED: break;
        case AIMsg::COUNT: break;
        default: break;
    }
}

void WarSceneAIProcessor::forgetUnit(const I64 nodeGUID, const U32 unitTeamID, const bool hadFlag)
{
    if (hadFlag) {
        if (_entity->getTeamID() == unitTeamID) {
            worldState().setVariable(GOAPFact(Fact::HAS_ENEMY_FLAG), GOAPValue(false));
        } else {
            _localWorkingMemory._enemyHasFlag.value(false);
            worldState().setVariable(GOAPFact(Fact::ENEMY_HAS_FLAG), GOAPValue(false));
        }
        invalidateCurrentPlan();
    }

    if (_visualSensor != nullptr) {
        _visualSensor->unfollowSceneGraphNode(g_myTeamContainer, nodeGUID);
        _visualSensor->unfollowSceneGraphNode(g_enemyTeamContainer, nodeGUID);
    }
    _nodeToUnitMap[g_myTeamContainer].erase(nodeGUID);
    _nodeToUnitMap[g_enemyTeamContainer].erase(nodeGUID);

    const SceneGraphNode* target(_localWorkingMemory._currentTarget.value());
    if (target && target->getGUID() == nodeGUID) {
        _localWorkingMemory._currentTarget.value(nullptr);
        invalidateCurrentPlan();
    }
}

void WarSceneAIProcessor::postUpdate()
{
    if (_entity == nullptr || _entity->getTeam() == nullptr)
    {
        return;
    }

    if (_pendingRetrieverDelta != 0)
    {
        SmallCounterFact& retrievers = _globalWorkingMemory._flagRetrieverCount[_entity->getTeamID()];
        retrievers.value(to_U8(std::max(retrievers.value() + _pendingRetrieverDelta, 0)));
        _pendingRetrieverDelta = 0;
    }

    if (_pendingDamageTarget != nullptr)
    {
        NPC* targetNPC = _pendingDamageTarget->getUnitRef();
        const I32 HP = targetNPC->getAttribute(to_base(UnitAttributes::HEALTH_POINTS));
        targetNPC->setAttribute(to_base(UnitAttributes::HEALTH_POINTS), std::max(HP - _pendingDamage, 0));
        _entity->sendMessage(*_pendingDamageTarget, AIMsg::ATTACK, 0);
        _pendingDamageTarget = nullptr;
        _pendingDamage = 0;
    }

    applyFlagEvents();

    if (_pendingDeath)
    {
        _pendingDeath = false;
        applyDeath();
    }
}

void WarSceneAIProcessor::applyFlagEvents()
{
    const U8 events = _pendingFlagEvents;
    _pendingFlagEvents = 0u;

    if (events & to_base(FlagEvent::RETURN_OWN_FLAG))
    {
        returnOwnFlag();
    }
    if (events & to_base(FlagEvent::CAPTURE_ENEMY_FLAG))
    {
        captureEnemyFlag();
    }
    if (events & to_base(FlagEvent::SCORE_ENEMY_FLAG))
    {
        scoreEnemyFlag();
    }
}

void WarSceneAIProcessor::captureEnemyFlag()
{
    const AITeam* const currentTeam = _entity->getTeam();
    const U32 ownTeamID = currentTeam->teamID();
    const U32 enemyTeamID = 1 - ownTeamID;

    if (s_flagMovedThisTick[enemyTeamID] || _globalWorkingMemory._flagCarriers[ownTeamID].value() != nullptr)
    {
        // Another unit took or returned the flag earlier in this pass
        invalidateCurrentPlan();
        return;
    }
    s_flagMovedThisTick[enemyTeamID] = true;

    {
        SceneGraphNode* targetNode = _entity->getUnitRef()->getBoundNode();
        SceneGraphNode* flag = _globalWorkingMemory._flags[enemyTeamID].value();
        TransformComponent* tComp = flag->get<TransformComponent>();
        TransformComponent* parentComp = targetNode->get<TransformComponent>();
        flag->setParent(targetNode);
        float3 prevScale(tComp->getLocalScale());
        float3 parentScale(parentComp->getLocalScale());

        tComp->pushTransforms();
        tComp->setPosition(float3(-2.5f, 2.75f, 1.0f));
        tComp->setScale(prevScale / parentScale);
        tComp->rotate(0, -90, 0);
    }

    _localWorkingMemory._hasEnemyFlag.value(true);
    _globalWorkingMemory._flagCarriers[ownTeamID].value(_entity);

    for (const AITeam::TeamMap::value_type& member : currentTeam->getTeamMembers()) {
        _entity->sendMessage(*member.second, AIMsg::HAVE_FLAG, _entity);
    }

    const AITeam* const enemyTeam = _parentManager.getTeamByID(currentTeam->getEnemyTeamID(0));
    for (const AITeam::TeamMap::value_type& enemy : enemyTeam->getTeamMembers()) {
        _entity->sendMessage(*enemy.second, AIMsg::ENEMY_HAS_FLAG, _entity);
    }
    _messageCallback(0, _entity->name());
}

void WarSceneAIProcessor::scoreEnemyFlag()
{
    const AITeam* const currentTeam = _entity->getTeam();
    const U32 ownTeamID = currentTeam->teamID();
    const U32 enemyTeamID = 1 - ownTeamID;

    SceneGraphNode* flag = _globalWorkingMemory._flags[enemyTeamID].value();
    flag->setParent(_parentManager.parentScene().sceneGraph()->getRoot());
    flag->get<TransformComponent>()->popTransforms();
    s_flagMovedThisTick[enemyTeamID] = true;

    for (const AITeam::TeamMap::value_type& member : currentTeam->getTeamMembers()) {
        _entity->sendMessage(*member.second, AIMsg::HAVE_SCORED, _entity);
    }

    _scoreCallback(to_U8(ownTeamID), _entity->name());
}

void WarSceneAIProcessor::returnOwnFlag()
{
    const AITeam* const currentTeam = _entity->getTeam();
    const U32 teamID = currentTeam->teamID();

    if (s_flagMovedThisTick[teamID] ||
        _globalWorkingMemory._flagsAtBase[teamID].value() ||
        _globalWorkingMemory._flagCarriers[1 - teamID].value() != nullptr)
    {
        // Already back at base, or another unit took or returned it earlier in this pass
        return;
    }

    SceneGraphNode* flag = _globalWorkingMemory._flags[teamID].value();
    flag->setParent(_parentManager.parentScene().sceneGraph()->getRoot());
    flag->get<TransformComponent>()->popTransforms();
    _globalWorkingMemory._flagsAtBase[teamID].value(true);
    s_flagMovedThisTick[teamID] = true;

    const AITeam* const enemyTeam = _parentManager.getTeamByID(currentTeam->getEnemyTeamID(0));
    for (const AITeam::TeamMap::value_type& member : currentTeam->getTeamMembers())
    {
        _entity->sendMessage(*member.second, AIMsg::RETURNED_FLAG, teamID);
    }

    for (const AITeam::TeamMap::value_type& enemy : enemyTeam->getTeamMembers())
    {
        _entity->sendMessage(*enemy.second, AIMsg::RETURNED_FLAG, teamID);
    }

    _messageCallback(1, _entity->name());
}

bool WarSceneAIProcessor::atHomeBase() const
{
    return _entity->getPosition().distanceSquared(_initialFlagPositions[_entity->getTeam()->teamID()]) <= g_ATTACK_RADIUS_SQ;
}

bool WarSceneAIProcessor::nearOwnFlag() const
{
    return _entity->getPosition().distanceSquared(_globalWorkingMemory._teamFlagPosition[_entity->getTeam()->teamID()].value()) <= g_ATTACK_RADIUS_SQ;
}

bool WarSceneAIProcessor::nearEnemyFlag() const
{
    return _entity->getPosition().distanceSquared(_globalWorkingMemory._teamFlagPosition[1 - _entity->getTeam()->teamID()].value()) <= g_ATTACK_RADIUS_SQ;
}

void WarSceneAIProcessor::updatePositions()
{
    AITeam* currentTeam = _entity->getTeam();
    AITeam* enemyTeam = _parentManager.getTeamByID(currentTeam->getEnemyTeamID(0));

    const bool atHome = atHomeBase();
    U32 teamID = currentTeam->teamID();

    // If the enemy dropped the flag and we are near it, return it to base
    if (!_localWorkingMemory._enemyHasFlag.value())
    {
        if (!_globalWorkingMemory._flagsAtBase[teamID].value())
        {
            if (nearOwnFlag() && !atHome)
            {
                _pendingFlagEvents |= to_base(FlagEvent::RETURN_OWN_FLAG);
            }
        }
    }

    if (_type != AIType::HEAVY)
    {
        const BoundingSphere boundingSphere(_entity->getUnitRef()->getBoundNode()->get<BoundsComponent>()->getBoundingSphere());
        const AITeam::TeamMap& enemyMembers = enemyTeam->getTeamMembers();
        for (const AITeam::TeamMap::value_type& enemy : enemyMembers) {
            if (boundingSphere.collision(enemy.second->getUnitRef()->getBoundNode()->get<BoundsComponent>()->getBoundingSphere())) {
                SceneGraphNode* currentTarget(_localWorkingMemory._currentTarget.value());
                if (!currentTarget ||
                    currentTarget->getGUID() != enemy.second->getGUID()) {
                    invalidateCurrentPlan();
                    _localWorkingMemory._currentTarget.value(enemy.second->getUnitRef()->getBoundNode());
                }
            }
        }
    }
}

bool WarSceneAIProcessor::processInput(const U64 deltaTimeUS) {
    if (!_entity) {
        return true;
    }

    _deltaTime += deltaTimeUS;
    // wait 1 and a half seconds at the destination
    if (_deltaTime > Time::SecondsToMicroseconds(1.5)) {
        _deltaTime = 0;
    }

    #if defined(PRINT_AI_TO_FILE)
        _WarAIOutputStream.flush();
    #endif

    return true;
}

bool WarSceneAIProcessor::processData(const U64 deltaTimeUS) {
    if (!_entity) {
        return true;
    }

    if (!_parentManager.getNavMesh(_entity->getAgentRadiusCategory())) {
        return false;
    }

    for (U8 i = 0; i < 2; ++i) {
        if (_globalWorkingMemory._teamAliveCount[i].value() == 0) {
            return false;
        }
    }

    if (_entity->getUnitRef()->getAttribute(to_base(UnitAttributes::HEALTH_POINTS)) == 0) {
        DIE();
        return true;
    }

    updatePositions();

    _attackTimer += deltaTimeUS;

    SceneGraphNode* enemy(_localWorkingMemory._currentTarget.value());
    if (enemy != nullptr) {
        AIEntity* targetUnit = getUnitForNode(g_enemyTeamContainer, enemy);
        if (targetUnit != nullptr) {
            NPC* targetNPC = targetUnit->getUnitRef();
            const bool alive = targetNPC->getAttribute(to_base(UnitAttributes::ALIVE_FLAG)) > 0;
            if (alive && _entity->getPosition().distanceSquared(targetNPC->getPosition()) < g_ATTACK_RADIUS_SQ) {
                _entity->stop();
                _entity->getUnitRef()->lookAt(targetNPC->getPosition());
                if (_attackTimer >= Time::SecondsToMicroseconds(0.5)) {
                    _pendingDamageTarget = targetUnit;
                    _pendingDamage = _entity->getUnitRef()->getAttribute(to_base(UnitAttributes::DAMAGE));
                    _attackTimer = 0ULL;
                }
            } else {
                _attackTimer = 0ULL;
            }
        }
    }else {
        _attackTimer = 0ULL;
    }

    DIVIDE_ASSERT(!goalList().empty());
    if (!getActiveGoal()) {
        requestOrders();
    } else {
        checkCurrentActionComplete(*getActiveAction());
    }

    return true;
}

bool WarSceneAIProcessor::update(const U64 deltaTimeUS, [[maybe_unused]] NPC* unitRef) {
	constexpr U8 visualSensorUpdateFreq = 10;
    _visualSensorUpdateCounter =
        (_visualSensorUpdateCounter + 1) % (visualSensorUpdateFreq + 1);
    // Update sensor information
    if (_visualSensor && _visualSensorUpdateCounter == visualSensorUpdateFreq) {
        _visualSensor->update(deltaTimeUS);
    }
    if (_audioSensor) {
        _audioSensor->update(deltaTimeUS);
    }

    return true;
}

bool WarSceneAIProcessor::performAction(const GOAPAction& planStep) {
    return static_cast<const WarSceneAction&>(planStep).preAction(*this);
}

bool WarSceneAIProcessor::performActionStep(const GOAPAction::operationsIterator step) {
    const GOAPFact crtFact = step->first;
    const GOAPValue newVal = step->second;
    const GOAPValue oldVal = worldState().getVariable(crtFact);
    if (oldVal != newVal) {
        PRINT("\t\t Changing \"{}\" from \"{}\" to \"{}\"",
                         WarSceneFactName(crtFact).c_str(),
                         GOAPValueName(oldVal),
                         GOAPValueName(newVal));
    }
    worldState().setVariable(crtFact, newVal);
    return true;
}

const char* WarSceneAIProcessor::printActionStats(const GOAPAction& planStep) const {
    PRINT("Action [ {} ]", planStep.name().c_str());
    return planStep.name().c_str();
}

void WarSceneAIProcessor::printWorkingMemory() const {
    PRINT(toString(true).c_str());
}

string WarSceneAIProcessor::toString( [[maybe_unused]] bool state) const
{
    const AITeam* const currentTeam = _entity->getTeam();
    const U32 ownTeamID = currentTeam->teamID();
    const U32 enemyTeamID = 1 - ownTeamID;

    string ret(Util::StringFormat("Unit: [ {} ]\n", _entity->name().c_str()));
    ret.append("--------------- Working memory state BEGIN ----------------------------\n");
    ret.append(Util::StringFormat("        Current position: - [ {:4.1f} , {:4.1f}, {:4.1f}]\n",
        _entity->getPosition().x, _entity->getPosition().y,
        _entity->getPosition().z));
    ret.append(Util::StringFormat("        Current destination: - [ {:4.1f} , {:4.1f}, {:4.1f}]\n",
        _entity->getDestination().x, _entity->getDestination().y,
        _entity->getDestination().z));
    ret.append(Util::StringFormat("        Flag Positions - OwnTeam : [ {:4.1f} , {:4.1f}, {:4.1f}] | Enemy Team : [ {:4.1f} , {:4.1f}, {:4.1f}]\n",
        _globalWorkingMemory._teamFlagPosition[ownTeamID].value().x,
        _globalWorkingMemory._teamFlagPosition[ownTeamID].value().y,
        _globalWorkingMemory._teamFlagPosition[ownTeamID].value().z,
        _globalWorkingMemory._teamFlagPosition[enemyTeamID].value().x,
        _globalWorkingMemory._teamFlagPosition[enemyTeamID].value().y,
        _globalWorkingMemory._teamFlagPosition[enemyTeamID].value().z));
    ret.append(Util::StringFormat("        Flags at base - OwnTeam : [ {} ] | Enemy Team : [ {} ]\n",
        _globalWorkingMemory._flagsAtBase[ownTeamID].value() ? "true" : "false",
        _globalWorkingMemory._flagsAtBase[enemyTeamID].value() ? "true" : "false"));
    ret.append(Util::StringFormat("        Flags carriers - OwnTeam : [ {} ] | Enemy Team : [ {} ]\n",
        _globalWorkingMemory._flagCarriers[ownTeamID].value() ? _globalWorkingMemory._flagCarriers[ownTeamID].value()->name().c_str() : "none",
        _globalWorkingMemory._flagCarriers[enemyTeamID].value() ? _globalWorkingMemory._flagCarriers[enemyTeamID].value()->name().c_str() : "none"));
    ret.append(Util::StringFormat("        Score - OwnTeam : [ {} ] | Enemy Team : [ {} ]\n",
        _globalWorkingMemory._score[ownTeamID].value(),
        _globalWorkingMemory._score[enemyTeamID].value()));
    ret.append(Util::StringFormat("        Has enemy flag: [ {} ]\n",
        _localWorkingMemory._hasEnemyFlag.value() ? "true" : "false"));
    ret.append(Util::StringFormat(
        "        Enemy has flag: [ {} ]\n",
        _localWorkingMemory._enemyHasFlag.value() ? "true" : "false"));
    ret.append(Util::StringFormat(
        "        Is flag retriever: [ {} ]\n",
        _localWorkingMemory._isFlagRetriever.value() ? "true" : "false"));
    ret.append(Util::StringFormat(
        "        Flag retriever count - Own Team: [ {} ] Enemy Team: [ {} ]\n",
        _globalWorkingMemory._flagRetrieverCount[ownTeamID].value(),
        _globalWorkingMemory._flagRetrieverCount[enemyTeamID].value()));
    ret.append(Util::StringFormat(
        "       Team count - Own Team: [ {} ] Enemy Team: [ {} ]\n",
        _globalWorkingMemory._teamAliveCount[ownTeamID].value(),
        _globalWorkingMemory._teamAliveCount[enemyTeamID].value()));
    for (const auto&[fact, value] : worldState().vars_) {
        ret.append(Util::StringFormat("        World state fact [ {} ] : [ {} ]\n",
                                  WarSceneFactName(fact).c_str(),
                                  value ? "true" : "false"));
    }
    ret.append("--------------- Working memory state END ----------------------------\n");

    if (getActiveGoal()) {
        const GOAPAction* activeAction = getActiveAction();
        if (activeAction) {
            ret.append("Active action: ");
            ret.append(activeAction->name());
            ret.append("\n");
        }
    }

    SceneGraphNode* enemy(_localWorkingMemory._currentTarget.value());
    if (enemy) {
        ret.append("Active target: ");
        ret.append(enemy->name().c_str());
        ret.append("\n");
    }

    ret.append(_planStatus);
    ret.append("\n");
    return ret;
}

void WarSceneAIProcessor::registerGOAPPackage(const GOAPPackage& package) {
    worldState() = package._worldState;
    registerGoalList(package._goalList);
    for (const WarSceneAction& action : package._actionSet) {
        _actionList.push_back(action);
    }
    for (const WarSceneAction& action : _actionList) {
        registerAction(action);
    }
}

}  // namespace Divide::AI
