// Copyright (c) 2026 DIVIDE-Studio
#include "Headers/TestNavigation.h"
#include "Headers/TestNavigationRoute.h"

#include "AI/Headers/AIManager.h"
#include "AI/PathFinding/Headers/DivideRecast.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMesh.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/BoundsComponent.h"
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

bool TestNavigation::load()
{
    return Scene::load() && _aiManager->requestNavMesh( g_agentRadius );
}

bool TestNavigation::unload()
{
    _path.clear();
    _pathDirty = false;
    _routePlanned = false;
    return Scene::unload();
}

void TestNavigation::updateSceneStateInternal(const U64 deltaTimeUS)
{
    Scene::updateSceneStateInternal(deltaTimeUS);

    if ( !_routePlanned && _aiManager->navMeshStatus( g_agentRadius ) == AI::NavMeshStatus::READY )
    {
        _routePlanned = true;
        _aiManager->toggleNavMeshDebugDraw(true);
        planRoute();
    }
}

void TestNavigation::planRoute()
{
    AI::Navigation::NavigationMesh* navMesh = _aiManager->getNavMesh(g_agentRadius);
    const vector<SceneGraphNode*>& terrains = sceneGraph()->getNodesByType(SceneNodeType::TYPE_TERRAIN);
    if (navMesh == nullptr || terrains.empty())
    {
        return;
    }

    const BoundingBox& bounds = terrains.front()->get<BoundsComponent>()->getBoundingBox();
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
