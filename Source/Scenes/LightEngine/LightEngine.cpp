// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/LightEngine.h"

#include "Core/Headers/Console.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/StringHelper.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Time/Headers/ApplicationTimer.h"

#include "Rendering/Camera/Headers/Camera.h"

#include "Graphs/Headers/SceneGraph.h"

#include "Platform/File/Headers/FileManagement.h"

#include "Scripting/Headers/Script.h"

#include "Utility/Headers/Colours.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide
{

namespace
{
    // 10x10 grid, scaled 4x down from WarScene's metres so the whole field
    // stays inside the default camera far plane and the light ranges overlap
    constexpr U8 g_lightRowCount = 10u;
    constexpr U8 g_lightColCount = 10u;
    constexpr F32 g_lightGridStart = -5.25f;
    constexpr F32 g_lightGridSpacing = 28.75f;
    constexpr F32 g_lightGridHeight = 5.0f;
    constexpr F32 g_lightRange = 12.5f;
    constexpr const char* g_animationScriptFile = "scripts/lightEngineAnimation.chai";
    /// Matches the 33 ms game-time tick the animation is driven with
    constexpr D64 g_animationTickDelta = 0.033;
}

LightEngine::LightEngine(PlatformContext& context, Project& parent, const SceneEntry& entry)
    : Scene(context, parent, entry)
{
}

LightEngine::~LightEngine() = default;

bool LightEngine::load()
{
    const bool loadState = Scene::load();

    Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT)->lookAt(float3(-80.0f, 120.0f, -80.0f),
                                                                     float3(130.0f, 0.0f, 130.0f),
                                                                     WORLD_Y_AXIS);
    Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT)->setHorizontalFoV(110);

    ResourceDescriptor<TransformNode> transformDescriptor("LightTransform");

    SceneGraphNodeDescriptor lightParentNodeDescriptor;
    lightParentNodeDescriptor._nodeHandle = FromHandle( CreateResource( transformDescriptor ) );
    lightParentNodeDescriptor._serialize = false;
    lightParentNodeDescriptor._name = "Point Lights";
    lightParentNodeDescriptor._usageContext = NodeUsageContext::NODE_STATIC;
    lightParentNodeDescriptor._componentMask = to_base(ComponentType::TRANSFORM) |
                                               to_base(ComponentType::BOUNDS) |
                                               to_base(ComponentType::NETWORKING);
    SceneGraphNode* pointLightNode = _sceneGraph->getRoot()->addChildNode(lightParentNodeDescriptor);
    pointLightNode->get<BoundsComponent>()->collisionsEnabled(false);

    SceneGraphNodeDescriptor lightNodeDescriptor;
    lightNodeDescriptor._serialize = false;
    lightNodeDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
    lightNodeDescriptor._componentMask = to_base(ComponentType::TRANSFORM) |
                                         to_base(ComponentType::BOUNDS) |
                                         to_base(ComponentType::NETWORKING) |
                                         to_base(ComponentType::POINT_LIGHT);

    const U8 rowCount = g_lightRowCount;
    const U8 colCount = g_lightColCount;
    _lightNodeTransforms.reserve(rowCount * colCount);
    _lightNodeComponents.reserve(rowCount * colCount);
    for (U8 row = 0; row < rowCount; ++row)
    {
        for (U8 col = 0; col < colCount; ++col)
        {
            Util::StringFormatTo( lightNodeDescriptor._name, "Light_point_{}_{}", row, col);
            lightNodeDescriptor._nodeHandle = FromHandle( CreateResource( transformDescriptor ) );

            SceneGraphNode* lightSGN = pointLightNode->addChildNode(lightNodeDescriptor);

            PointLightComponent* pointLight = lightSGN->get<PointLightComponent>();
            pointLight->castsShadows(false);
            pointLight->range(g_lightRange);
            pointLight->setDiffuseColour(FColour3(1.0f));

            TransformComponent* tComp = lightSGN->get<TransformComponent>();
            tComp->setPosition(float3(g_lightGridStart + g_lightGridSpacing * row,
                                      g_lightGridHeight,
                                      g_lightGridStart + g_lightGridSpacing * col));

            lightSGN->get<BoundsComponent>()->collisionsEnabled(false);

            _lightNodeTransforms.push_back(tComp);
            _lightNodeComponents.push_back(pointLight);
        }
    }

    _lightHomePositions.resize(_lightNodeTransforms.size());
    for (size_t i = 0u; i < _lightNodeTransforms.size(); ++i)
    {
        _lightHomePositions[i].set(_lightNodeTransforms[i]->getLocalPosition());
    }

    loadLightAnimationScript();

    return loadState;
}

void LightEngine::loadLightAnimationScript()
{
    const ResourcePath scriptPath = GetSceneFullPath(*this) / g_animationScriptFile;
    if (!fileExists(scriptPath))
    {
        Console::errorfn("LightEngine: light animation script missing [ {} ]", scriptPath.string());
        return;
    }

    // Home positions are handed to the script once, as plain double arrays,
    // so the per-tick cost stays at two bridge calls per light. The script
    // must not mutate them, so they are added as constants.
    std::vector<D64> homePositionsX(_lightHomePositions.size());
    std::vector<D64> homePositionsY(_lightHomePositions.size());
    std::vector<D64> homePositionsZ(_lightHomePositions.size());
    for (size_t i = 0u; i < _lightHomePositions.size(); ++i)
    {
        homePositionsX[i] = to_D64(_lightHomePositions[i].x);
        homePositionsY[i] = to_D64(_lightHomePositions[i].y);
        homePositionsZ[i] = to_D64(_lightHomePositions[i].z);
    }

    _lightAnimationScript = std::make_unique<Script>(scriptPath.string());

    _lightAnimationScript->addGlobal(homePositionsX, "lightHomeX", true, false);
    _lightAnimationScript->addGlobal(homePositionsY, "lightHomeY", true, false);
    _lightAnimationScript->addGlobal(homePositionsZ, "lightHomeZ", true, false);

    _lightAnimationScript->registerFunction([this](const I32 index, const D64 x, const D64 y, const D64 z)
    {
        if (index < 0 || to_U32(index) >= _lightNodeTransforms.size())
        {
            return;
        }
        _lightNodeTransforms[index]->setPosition(to_F32(x), to_F32(y), to_F32(z));
    }, "setLightPosition");

    _lightAnimationScript->registerFunction([this](const I32 index, const D64 r, const D64 g, const D64 b)
    {
        if (index < 0 || to_U32(index) >= _lightNodeComponents.size())
        {
            return;
        }
        _lightNodeComponents[index]->setDiffuseColour(FColour3(to_F32(r), to_F32(g), to_F32(b)));
    }, "setLightColour");

    _lightAnimationScript->eval();

    _updateLightAnimation = _lightAnimationScript->evalCode<std::function<void(D64)>>("animateLights");
    if (!_updateLightAnimation)
    {
        Console::errorfn("LightEngine: light animation script [ {} ] did not provide animateLights", scriptPath.string());
    }
}

void LightEngine::postLoadMainThread()
{
    Scene::postLoadMainThread();

    if (_updateLightAnimation)
    {
        addTaskTimer( TimerClass::GAME_TIME,
                      Time::MillisecondsToMicroseconds( 33 ),
                      [this]( [[maybe_unused]] const U64 elapsedTimeUS )
                      {
                          _updateLightAnimation(g_animationTickDelta);
                      });
    }
}

} //namespace Divide
