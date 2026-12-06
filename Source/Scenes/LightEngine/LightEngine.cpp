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

#include "Scripting/Headers/SceneScriptBindings.h"
#include "Scripting/Headers/Script.h"

#include "Utility/Headers/Colours.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"

namespace Divide
{

namespace
{
    // 10x10 grid, scaled 4x down from WarScene's metres and centred on the
    // origin so the grid and its orbits stay over the 400 m ground quad
    constexpr U8 g_lightRowCount = 10u;
    constexpr U8 g_lightColCount = 10u;
    constexpr F32 g_lightGridSpacing = 28.75f;
    constexpr F32 g_lightGridStart = -0.5f * g_lightGridSpacing * (g_lightRowCount - 1u);
    // Keeps the script's vertical bob above the ground
    constexpr F32 g_lightGridHeight = 8.0f;
    constexpr F32 g_lightRange = 15.0f;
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

    Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT)->lookAt(float3(0.0f, 110.0f, 230.0f),
                                                                     float3(0.0f, 0.0f, 0.0f),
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

    for (U8 row = 0; row < g_lightRowCount; ++row)
    {
        for (U8 col = 0; col < g_lightColCount; ++col)
        {
            Util::StringFormatTo( lightNodeDescriptor._name, "Light_point_{}_{}", row, col);
            lightNodeDescriptor._nodeHandle = FromHandle( CreateResource( transformDescriptor ) );

            SceneGraphNode* lightSGN = pointLightNode->addChildNode(lightNodeDescriptor);

            PointLightComponent* pointLight = lightSGN->get<PointLightComponent>();
            pointLight->castsShadows(false);
            pointLight->range(g_lightRange);
            pointLight->setDiffuseColour(FColour3(1.0f));

            lightSGN->get<TransformComponent>()->setPosition(float3(g_lightGridStart + g_lightGridSpacing * row,
                                                                    g_lightGridHeight,
                                                                    g_lightGridStart + g_lightGridSpacing * col));

            lightSGN->get<BoundsComponent>()->collisionsEnabled(false);
        }
    }

    return loadState;
}

void LightEngine::loadLightAnimationScript()
{
    // The callback calls into the script, and the script calls into the bindings
    _updateLightAnimation = {};
    _lightAnimationScript.reset();
    _scriptBindings.reset();

    const ResourcePath scriptPath = GetSceneFullPath(*this) / g_animationScriptFile;
    if (!fileExists(scriptPath))
    {
        Console::errorfn("LightEngine: light animation script missing [ {} ]", scriptPath.string());
        return;
    }

    _scriptBindings = std::make_unique<SceneScriptBindings>(_sceneGraph.get());
    _lightAnimationScript = std::make_unique<Script>(scriptPath.string());
    _scriptBindings->registerWith(*_lightAnimationScript);

    // The grid layout is owned here; the script resolves the lights by name
    _lightAnimationScript->addGlobal(to_I32(g_lightRowCount), "lightGridRows", true, false);
    _lightAnimationScript->addGlobal(to_I32(g_lightColCount), "lightGridCols", true, false);

    _lightAnimationScript->eval();

    _updateLightAnimation = _lightAnimationScript->evalCode<std::function<void(D64)>>("animateLights");
    if (!_updateLightAnimation)
    {
        Console::errorfn("LightEngine: light animation script [ {} ] did not provide animateLights", scriptPath.string());
        return;
    }

    Console::printfn("LightEngine: animating [ {} ] lights", _lightAnimationScript->evalCode<size_t>("lightCount"));
}

void LightEngine::postLoadMainThread()
{
    Scene::postLoadMainThread();

    // Every scene node exists by now, so the script can resolve any of them
    loadLightAnimationScript();

    if (_updateLightAnimation)
    {
        addTaskTimer( TimerClass::GAME_TIME,
                      Time::MillisecondsToMicroseconds( 33 ),
                      [this]( [[maybe_unused]] const U64 elapsedTimeUS )
                      {
                          if (!_updateLightAnimation)
                          {
                              return;
                          }

                          try
                          {
                              _updateLightAnimation(g_animationTickDelta);
                          }
                          catch (const chaiscript::exception::eval_error& e)
                          {
                              Console::errorfn("LightEngine: light animation script failed, animation stopped [ {} ]", e.pretty_print());
                              _updateLightAnimation = {};
                          }
                          catch (const std::exception& e)
                          {
                              Console::errorfn("LightEngine: light animation script failed, animation stopped [ {} ]", e.what());
                              _updateLightAnimation = {};
                          }
                      });
    }
}

} //namespace Divide
