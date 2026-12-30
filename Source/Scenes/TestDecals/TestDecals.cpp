// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TestDecals.h"

#include "Core/Headers/Console.h"

#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"

#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Decals/Headers/DecalPool.h"

#include "ECS/Components/Headers/TransformComponent.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{

namespace
{
    const float3 g_cameraEye{ 38.0f, 9.0f, 14.0f };
    const float3 g_cameraTarget{ 38.0f, 1.5f, 36.0f };

    /// Carries a decal child node, so the decal follows its parent's transform
    constexpr const char* g_movingBoxNode = "Box_3";
    constexpr F32 g_movingBoxAmplitude = 4.0f;
    constexpr D64 g_movingBoxPeriodS = 6.0;
}

TestDecals::TestDecals(PlatformContext& context, Project& parent, const SceneEntry& entry)
    : Scene(context, parent, entry)
{
}

TestDecals::~TestDecals() = default;

bool TestDecals::load()
{
    const bool loadState = Scene::load();

    Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT)->lookAt(g_cameraEye, g_cameraTarget, WORLD_Y_AXIS);

    return loadState;
}

void TestDecals::postLoadMainThread()
{
    Scene::postLoadMainThread();

    if (!decalPool()->enabled())
    {
        Console::warnfn(LOCALE_STR( "WARN_SCENE_TESTDECALS_DECALS_DISABLED_CONFIGURATION_SCENE_SHOWS" ));
    }

    _movingBox = _sceneGraph->findNode(g_movingBoxNode);
    if (_movingBox == nullptr)
    {
        Console::errorfn(LOCALE_STR( "ERROR_SCENE_TESTDECALS_MOVING_BOX_NODE_MISSING" ), g_movingBoxNode);
    }
}

void TestDecals::updateSceneStateInternal(const U64 deltaTimeUS)
{
    if (_movingBox == nullptr)
    {
        return;
    }

    TransformComponent& transform = *_movingBox->get<TransformComponent>();
    // This runs before the step's transform update, so the local transform first holds the loaded node on the second step
    if (_fixedStepsBeforeHome > 0u)
    {
        if (--_fixedStepsBeforeHome == 0u)
        {
            _movingBoxHome = transform.getLocalPosition();
        }
        return;
    }

    _movingBoxTimeS += Time::MicrosecondsToSeconds<D64>(deltaTimeUS);
    const F32 offset = g_movingBoxAmplitude * to_F32(std::sin(_movingBoxTimeS * M_PI * 2.0 / g_movingBoxPeriodS));
    transform.setPosition(_movingBoxHome + WORLD_X_AXIS * offset);
}

} // namespace Divide
