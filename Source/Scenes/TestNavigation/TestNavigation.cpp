// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/TestNavigation.h"
#include "Headers/TestNavigationRoute.h"

#include "AI/Headers/AIManager.h"
#include "AI/PathFinding/Headers/DivideRecast.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMesh.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{

namespace
{
    constexpr AI::AIEntity::PresetAgentRadius g_agentRadius = AI::AIEntity::PresetAgentRadius::AGENT_RADIUS_SMALL;
    constexpr U32 g_pathSlot = 0u;
    constexpr I32 g_pathTarget = 0;
    /// Endpoints sit this far in from the terrain corners (fraction of the extent)
    constexpr F32 g_endpointInset = 0.12f;
    /// How often the scene polls for terrain readiness / bake completion
    constexpr U64 g_pollIntervalUS = 250'000u;
    constexpr F32 g_pathLift = 0.35f;
    constexpr F32 g_pathWidth = 3.f;
    // Snap tolerances for putting the endpoints onto the navmesh (XZ distance, vertical search extent)
    constexpr F32 g_snapDistance = 24.f;
    const float3 g_snapExtents{ 6.f, 1000.f, 6.f };
}

TestNavigation::TestNavigation(PlatformContext& context, Project& parent, const SceneEntry& entry)
    : Scene(context, parent, entry)
{
}

TestNavigation::~TestNavigation()
{
    if (_pathLines != nullptr && !_context.gfx().destroyIMP(_pathLines))
    {
        DebugBreak();
    }
}

bool TestNavigation::unload()
{
    // Destroying the mesh stops an in-flight bake; its callback only touches the shared state
    DIVIDE_UNUSED( _aiManager->destroyNavMesh(g_agentRadius) );
    _terrainNode = nullptr;
    _sceneGraphReadyForBake = false;
    _path.clear();
    _pathDirty = false;
    _bakeStarted = false;
    _routePlanned = false;
    _bakeState->_status.store(BakeStatus::IDLE);
    return Scene::unload();
}

bool TestNavigation::terrainReady() const
{
    if (_terrainNode == nullptr)
    {
        return false;
    }

    Terrain& terrain = _terrainNode->getNode<Terrain>();
    return terrain.getState() == ResourceState::RES_LOADED &&
           !terrain.getVerts().empty() &&
           _terrainNode->get<BoundsComponent>() != nullptr;
}

void TestNavigation::updateSceneStateInternal(const U64 deltaTimeUS)
{
    Scene::updateSceneStateInternal(deltaTimeUS);

    if (getState() != ResourceState::RES_LOADED || !loadComplete())
    {
        return;
    }

    const U64 now = sceneRuntimeUS();
    if (!_bakeStarted)
    {
        // The terrain is looked up (and re-checked) at a low rate until its heightfield is available
        if (now < _nextPollUS)
        {
            return;
        }
        _nextPollUS = now + g_pollIntervalUS;

        if (_terrainNode == nullptr)
        {
            const vector<SceneGraphNode*> terrains = sceneGraph()->getNodesByType(SceneNodeType::TYPE_TERRAIN);
            if (!terrains.empty())
            {
                _terrainNode = terrains.front();
            }
        }

        if (terrainReady())
        {
            if (!_sceneGraphReadyForBake)
            {
                _sceneGraphReadyForBake = true;
                return;
            }
            startBake();
        }
        else
        {
            _sceneGraphReadyForBake = false;
        }
        return;
    }

    if (_routePlanned)
    {
        return;
    }

    switch (_bakeState->_status.load())
    {
        case BakeStatus::SUCCEEDED:
        {
            onBakeSucceeded();
        } break;
        case BakeStatus::FAILED:
        {
            Console::errorfn(LOCALE_STR( "ERROR_SCENE_TESTNAVIGATION_NAVMESH_BAKE_FAILED" ));
            _routePlanned = true; // do not retry every frame
        } break;
        default: break;
    }
}

void TestNavigation::startBake()
{
    AI::Navigation::NavigationMesh* navMesh = _aiManager->getNavMesh(g_agentRadius);
    if (navMesh != nullptr)
    {
        DIVIDE_UNUSED(_aiManager->destroyNavMesh(g_agentRadius));
    }

    navMesh = _aiManager->addNavMesh(_context, *_parent.parent().recast(), *this, g_agentRadius);
    navMesh->setFileName(resourceName());

    _bakeStarted = true;
    _bakeState->_status.store(BakeStatus::RUNNING);

    const std::shared_ptr<BakeState> bakeState = _bakeState;
    const bool started = navMesh->build(_sceneGraph->getRoot(),
                                        [bakeState](AI::Navigation::NavigationMesh*, const bool success)
                                        {
                                            bakeState->_status.store(success ? BakeStatus::SUCCEEDED : BakeStatus::FAILED);
                                        });
    if (!started)
    {
        // A failed start already invoked the callback; make sure the status is terminal either way
        BakeStatus expected = BakeStatus::RUNNING;
        DIVIDE_UNUSED(_bakeState->_status.compare_exchange_strong(expected, BakeStatus::FAILED));
    }
}

void TestNavigation::onBakeSucceeded()
{
    _routePlanned = true;
    _aiManager->navMeshReady(g_agentRadius);
    _aiManager->toggleNavMeshDebugDraw(true);
    planRoute();
}

void TestNavigation::planRoute()
{
    AI::Navigation::NavigationMesh* navMesh = _aiManager->getNavMesh(g_agentRadius);
    if (navMesh == nullptr || !navMesh->isReady() || !terrainReady())
    {
        return;
    }

    const BoundingBox& bounds = _terrainNode->get<BoundsComponent>()->getBoundingBox();
    const TestNavigationRoute::Endpoints endpoints = TestNavigationRoute::ComputeEndpoints(bounds, g_endpointInset);

    float3 start = endpoints._start;
    float3 end = endpoints._end;
    if (!navMesh->getClosestPosition(endpoints._start, g_snapExtents, g_snapDistance, start) ||
        !navMesh->getClosestPosition(endpoints._end, g_snapExtents, g_snapDistance, end))
    {
        Console::errorfn(LOCALE_STR( "ERROR_SCENE_TESTNAVIGATION_ROUTE_ENDPOINTS_NOT_NAVMESH" ));
        return;
    }

    AI::Navigation::DivideRecast& recast = *_parent.parent().recast();
    if (recast.FindPath(*navMesh, start, end, g_pathSlot, g_pathTarget) != AI::Navigation::PathErrorCode::PATH_ERROR_NONE)
    {
        Console::errorfn(LOCALE_STR( "ERROR_SCENE_TESTNAVIGATION_NO_PATH_FOUND_BETWEEN_ROUTE" ));
        return;
    }

    _path = recast.getPath(g_pathSlot);
    _pathDirty = !_path.empty();

    Console::printfn(LOCALE_STR( "LOG_SCENE_TESTNAVIGATION_PLANNED_POINT_ROUTE_MAX_LATERAL" ),
                     _path.size(),
                     TestNavigationRoute::MaxLateralDeviation(_path, start, end));
}

void TestNavigation::debugDraw(GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut)
{
    if (!_path.empty())
    {
        if (_pathLines == nullptr)
        {
            _pathLines = _context.gfx().newIMP("TestNavigation Path");
            PipelineDescriptor pipelineDescriptor = {};
            pipelineDescriptor._shaderProgramHandle = _context.gfx().imShaders()->imOverlayShaderNoTexture();
            pipelineDescriptor._stateBlock = _context.gfx().getNoDepthTestBlock();
            _pathLines->setPipelineDescriptor(pipelineDescriptor);
            _pathDirty = true;
        }

        if (_pathDirty)
        {
            const vector<Line> lines = TestNavigationRoute::BuildPathLines(_path, g_pathLift, UColour4(255u, 220u, 0u, 255u), g_pathWidth);
            _pathLines->fromLines(lines.data(), lines.size());
            _pathDirty = false;
        }

        _pathLines->getCommandBuffer(bufferInOut, memCmdInOut);
    }

    Scene::debugDraw(bufferInOut, memCmdInOut);
}

} //namespace Divide
