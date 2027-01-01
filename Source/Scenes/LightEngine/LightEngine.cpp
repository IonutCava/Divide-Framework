// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/LightEngine.h"

#include "Core/Headers/Console.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Headers/StringHelper.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Time/Headers/ApplicationTimer.h"

#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Predefined/Headers/Box3D.h"
#include "Rendering/Camera/Headers/Camera.h"

#include "Graphs/Headers/SceneGraph.h"

#include "Platform/File/Headers/FileManagement.h"

#include "Scripting/Headers/SceneScriptBindings.h"
#include "Scripting/Headers/Script.h"

#include "Utility/Headers/Colours.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/PointLightComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{

namespace
{
    // 10x10 grid, scaled 4x down from WarScene's metres and centred on the
    // origin so the grid and its orbits stay over the ground quad
    constexpr U8 g_lightRowCount = 10u;
    constexpr U8 g_lightColCount = 10u;
    constexpr F32 g_lightGridSpacing = 28.75f;
    constexpr F32 g_lightGridStart = -0.5f * g_lightGridSpacing * (g_lightRowCount - 1u);
    // Keeps the script's vertical bob above the ground
    constexpr F32 g_lightGridHeight = 8.0f;
    constexpr F32 g_lightRange = 15.0f;
    constexpr const char* g_animationScriptFile = "scripts/lightEngineAnimation.luau";

    // Smoke runs only: light-less nodes that scripts/bindingSelfCheck.luau checks the scene-node calls against
    constexpr const char* g_bindingCheckScriptFile = "scripts/bindingSelfCheck.luau";
    constexpr const char* g_bindingCheckYawNode = "BindingCheck_Yaw";
    constexpr const char* g_bindingCheckPitchNode = "BindingCheck_Pitch";
    constexpr const char* g_bindingCheckRollNode = "BindingCheck_Roll";
    constexpr const char* g_bindingCheckDestroyedNode = "BindingCheck_Destroyed";
    const float3 g_bindingCheckEmission(0.25f, 0.5f, 2.f);
    constexpr F32 g_bindingCheckParallax = 0.375f;
    // A queued deletion is marked at the next frame end and leaves the graph in the following fixed
    // step's scene update; a frame runs at most a few fixed steps (MAX_TICKS_PER_FRAME), so
    // waiting longer than this means removal is broken
    constexpr U16 g_bindingCheckMaxWaitSteps = 16u;

    // Paused-editor smoke runs take no fixed steps, so the check could never finish there
    [[nodiscard]] bool BindingCheckEnabled() noexcept
    {
        return RenderSmokeTest::Enabled() && !RenderSmokeTest::PausedEditorRequested();
    }

    // Right-hand rule: a positive 90 degree turn about the axis keeps the axis and carries
    // 'from' onto 'to'
    [[nodiscard]] bool TurnsQuarterAbout(const quatf& orientation, const float3& axis, const float3& from, const float3& to)
    {
        constexpr F32 tolerance = 1e-3f;
        return Dot(orientation * axis, axis) > 1.0f - tolerance &&
               Dot(orientation * from, to) > 1.0f - tolerance;
    }
}

LightEngine::LightEngine(PlatformContext& context, Project& parent, const SceneEntry& entry)
    : Scene(context, parent, entry)
{
}

LightEngine::~LightEngine() = default;

bool LightEngine::load()
{
    const bool loadState = Scene::load();

    SceneGraphNodeDescriptor lightParentNodeDescriptor;
    lightParentNodeDescriptor._serialize = false;
    lightParentNodeDescriptor._name = "Point Lights";
    lightParentNodeDescriptor._nodeHandle = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ lightParentNodeDescriptor._name } ) );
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
            lightNodeDescriptor._nodeHandle = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ lightNodeDescriptor._name } ) );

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

    if (BindingCheckEnabled())
    {
        SceneGraphNodeDescriptor checkNodeDescriptor;
        checkNodeDescriptor._serialize = false;
        checkNodeDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
        checkNodeDescriptor._componentMask = to_base(ComponentType::TRANSFORM) |
                                             to_base(ComponentType::BOUNDS) |
                                             to_base(ComponentType::NETWORKING);
        for (const char* name : { g_bindingCheckYawNode, g_bindingCheckPitchNode })
        {
            checkNodeDescriptor._name = name;
            checkNodeDescriptor._nodeHandle = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ checkNodeDescriptor._name } ) );
            _sceneGraph->getRoot()->addChildNode(checkNodeDescriptor)->get<BoundsComponent>()->collisionsEnabled(false);
        }

        // Give two nodes the same geometry and authored material, then animate just one.
        const Handle<Box3D> box = CreateResource(ResourceDescriptor<Box3D>{ "BindingCheck_Box" });
        auto& properties = Get(Get(box)->getMaterialTemplate())->properties();
        properties.emissive(g_bindingCheckEmission);
        properties.parallaxFactor(g_bindingCheckParallax);
        checkNodeDescriptor._componentMask |= to_base(ComponentType::RENDERING);
        checkNodeDescriptor._name = g_bindingCheckRollNode;
        checkNodeDescriptor._nodeHandle = FromSharedHandle(box);
        _sceneGraph->getRoot()->addChildNode(checkNodeDescriptor)->get<BoundsComponent>()->collisionsEnabled(false);
        checkNodeDescriptor._name = g_bindingCheckDestroyedNode;
        checkNodeDescriptor._nodeHandle = FromHandle(box);
        _sceneGraph->getRoot()->addChildNode(checkNodeDescriptor)->get<BoundsComponent>()->collisionsEnabled(false);
    }

    return loadState;
}

bool LightEngine::loadLightAnimationScript()
{
    _animateLights = {};
    _lightAnimationScript.reset();
    _scriptBindings.reset();

    const ResourcePath scriptPath = GetSceneFullPath(*this) / g_animationScriptFile;
    if (!fileExists(scriptPath))
    {
        Console::errorfn(LOCALE_STR( "ERROR_SCENE_LIGHTENGINE_LIGHT_ANIMATION_SCRIPT_MISSING" ), scriptPath.string());
        return false;
    }

    _scriptBindings = std::make_unique<SceneScriptBindings>(_sceneGraph.get());
    _lightAnimationScript = std::make_unique<Script>(scriptPath.string());
    _scriptBindings->registerWith(*_lightAnimationScript);

    // The grid layout is owned here; the script resolves the lights by name and derives their
    // home positions from the layout, so a reload does not take the animated positions as homes
    _lightAnimationScript->setGlobal("lightGridRows", to_I32(g_lightRowCount));
    _lightAnimationScript->setGlobal("lightGridCols", to_I32(g_lightColCount));
    _lightAnimationScript->setGlobal("lightGridStart", g_lightGridStart);
    _lightAnimationScript->setGlobal("lightGridSpacing", g_lightGridSpacing);
    _lightAnimationScript->setGlobal("lightGridHeight", g_lightGridHeight);

    _animateLights = _lightAnimationScript->followFunction("animateLights");

    const bool evaluated = _lightAnimationScript->eval();

    Console::printfn(LOCALE_STR( "LOG_SCENE_LIGHTENGINE_LIGHT_ANIMATION_SCRIPT_VM_USES" ), _lightAnimationScript->memoryBytes());
    return evaluated;
}

bool LightEngine::onSimulationReset()
{
    return Scene::onSimulationReset() && loadLightAnimationScript();
}

void LightEngine::postLoadMainThread()
{
    Scene::postLoadMainThread();

    // The DEFAULT camera is shared with the main thread, so it is positioned here rather than in load()
    // Frame all three fixed shadow examples with the orbiting field behind them.
    Camera* camera = Camera::GetUtilityCamera(Camera::UtilityCamera::DEFAULT);
    camera->lookAt(float3(0.f, 33.f, 250.f), float3(0.f, 1.f, 198.f), WORLD_Y_AXIS);
    camera->setHorizontalFoV(78);

    // Every scene node exists by now, so the script can resolve any of them
    DIVIDE_UNUSED(loadLightAnimationScript());

    if (BindingCheckEnabled())
    {
        loadBindingCheck();
    }
    else if (RenderSmokeTest::Enabled())
    {
        Console::printfn(LOCALE_STR( "LOG_SCENE_LIGHTENGINE_BINDING_SELF_CHECK_SKIPPED_SIMULATION" ));
    }
}

void LightEngine::loadBindingCheck()
{
    const ResourcePath scriptPath = GetSceneFullPath(*this) / g_bindingCheckScriptFile;
    if (!fileExists(scriptPath))
    {
        failBindingCheck("the binding self-check script is missing");
    }

    const SceneGraphNode* destroyedNode = _sceneGraph->findNode(Str<128>(g_bindingCheckDestroyedNode));
    if (destroyedNode == nullptr)
    {
        failBindingCheck("the binding self-check nodes are missing");
    }
    _bindingCheck._destroyedNodeGUID = destroyedNode->getGUID();

    // A script calls into its bindings when it is destroyed, so a repeated load must drop the script first
    _bindingCheck._script.reset();
    _bindingCheck._bindings = std::make_unique<SceneScriptBindings>(_sceneGraph.get());
    _bindingCheck._script = std::make_unique<Script>(scriptPath.string());
    if (!_bindingCheck._bindings->registerWith(*_bindingCheck._script) ||
        !_bindingCheck._script->registerFunction("checkFailed", [this](const std::string_view message)
        {
            if (_bindingCheck._failure.empty())
            {
                _bindingCheck._failure.assign(message.data(), message.size());
            }
        }) ||
        !_bindingCheck._script->eval())
    {
        failBindingCheck("the binding self-check script did not load");
    }

    _bindingCheck._stage = BindingCheckStage::CHECK_LIVE_NODES;
    RenderSmokeTest::BeginSceneCheck();
}

void LightEngine::failBindingCheck(const std::string_view detail) const
{
    Console::errorfn(LOCALE_STR( "ERROR_SCENE_LIGHTENGINE_BINDING_SELF_CHECK_FAILED" ), detail);
    const string message = Util::StringFormat("LightEngine binding self-check failed: {}", detail);
    RenderSmokeTest::Fail("scene_check", message.c_str(), RenderSmokeTest::SCENE_CHECK_FAILURE_EXIT);
}

void LightEngine::runBindingCheckStep()
{
    Script& script = *_bindingCheck._script;

    if (_bindingCheck._stage == BindingCheckStage::CHECK_LIVE_NODES)
    {
        const SceneGraphNode* area = _sceneGraph->findNode(Str<128>("AreaEmitter"));
        PointLightComponent* point = area != nullptr ? area->get<PointLightComponent>() : nullptr;
        if (point == nullptr || !point->rectangle().active())
        {
            failBindingCheck("AreaEmitter has no active rectangle");
        }

        const F32 radiance = point->rectangle()._radiance;
        const F32 intensity = point->intensity();
        constexpr F32 checkRadiance = 12.5f;
        if (!script.call(script.findFunction("checkLiveNodes"), radiance, checkRadiance))
        {
            failBindingCheck("checkLiveNodes raised an error");
        }
        if (point->rectangle()._radiance != checkRadiance || point->intensity() != intensity)
        {
            failBindingCheck("setRectangleRadiance must change the emitter radiance alone");
        }
        point->rectangle()._radiance = radiance;

        const SceneGraphNode* node = _sceneGraph->findNodeByGUID(_bindingCheck._destroyedNodeGUID);
        const RenderingComponent* rendering = node != nullptr ? node->get<RenderingComponent>() : nullptr;
        if (rendering == nullptr || rendering->getMaterialInstance() == INVALID_HANDLE<Material>)
        {
            failBindingCheck("the emissive check node has no material");
        }
        const auto& properties = Get(rendering->getMaterialInstance())->properties();
        if (properties.emissive() != g_bindingCheckEmission || properties.parallaxFactor() != g_bindingCheckParallax)
        {
            failBindingCheck("setEmissive changed the cached material");
        }
        NodeMaterialData data{};
        rendering->getMaterialData(data);
        if (data._emissiveAndParallax != float4(g_bindingCheckEmission * 4.f, g_bindingCheckParallax))
        {
            failBindingCheck("the node's render data has incorrect emission or parallax");
        }

        ViewEffects expectedEffects{};
        expectedEffects._noise        = 0.25f;
        expectedEffects._fadeStrength = 0.75f;
        expectedEffects._fadeColour   = { 0.f, 0.f, 1.f };
        const ViewEffects& effects = state()->playerState(0u).viewEffects();
        if (!script.call(script.findFunction("setEffects")) || effects != expectedEffects)
        {
            failBindingCheck("the player effect calls did not set player 0's effects");
        }
        if (!script.call(script.findFunction("clearEffects")) || effects != ViewEffects{})
        {
            failBindingCheck("clearPlayerEffects did not unset player 0's effects");
        }

        // Applied at frame end, so the next steps see the node gone and the rotations committed
        if (!_sceneGraph->removeNode(_bindingCheck._destroyedNodeGUID))
        {
            failBindingCheck("the node to destroy could not be removed");
        }
        _bindingCheck._stage = BindingCheckStage::WAIT_FOR_DESTROYED_NODE;
    }
    else if (_sceneGraph->findNodeByGUID(_bindingCheck._destroyedNodeGUID) != nullptr)
    {
        if (++_bindingCheck._stepsWaited > g_bindingCheckMaxWaitSteps)
        {
            failBindingCheck("the destroyed node was never removed from the graph");
        }
        return;
    }
    else
    {
        if (!script.call(script.findFunction("checkDestroyedNode")))
        {
            failBindingCheck("checkDestroyedNode raised an error");
        }

        const auto turnsQuarterAbout = [this](const char* name, const float3& axis, const float3& from, const float3& to)
        {
            const SceneGraphNode* node = _sceneGraph->findNode(Str<128>(name));
            return node != nullptr && TurnsQuarterAbout(node->get<TransformComponent>()->getLocalOrientation(), axis, from, to);
        };
        if (!turnsQuarterAbout(g_bindingCheckYawNode, WORLD_Y_AXIS, WORLD_Z_AXIS, WORLD_X_AXIS) ||
            !turnsQuarterAbout(g_bindingCheckPitchNode, WORLD_X_AXIS, WORLD_Y_AXIS, WORLD_Z_AXIS) ||
            !turnsQuarterAbout(g_bindingCheckRollNode, WORLD_Z_AXIS, WORLD_X_AXIS, WORLD_Y_AXIS))
        {
            failBindingCheck("setRotation(yaw, pitch, roll) did not turn positively about Y, X and Z respectively");
        }

        _bindingCheck._stage = BindingCheckStage::DONE;
    }

    if (!_bindingCheck._failure.empty())
    {
        failBindingCheck(_bindingCheck._failure);
    }
    if (script.errorCount() != 0u)
    {
        failBindingCheck("the script reported errors");
    }
    if (_bindingCheck._stage == BindingCheckStage::DONE)
    {
        RenderSmokeTest::EndSceneCheck();
        Console::printfn(LOCALE_STR( "LOG_SCENE_LIGHTENGINE_BINDING_SELF_CHECK_PASSED" ));
    }
}

void LightEngine::updateSceneStateInternal(const U64 deltaTimeUS)
{
    if (_lightAnimationScript != nullptr)
    {
        // Game time stands still while the editor is paused, and so do sounds
        if (deltaTimeUS > 0u)
        {
            _scriptBindings->onTick();
        }
        // Errors are logged once by the script; a broken step leaves the lights where they are
        _lightAnimationScript->call(_animateLights, Time::MicrosecondsToSeconds<D64>(deltaTimeUS));
    }

    if (_bindingCheck._stage != BindingCheckStage::OFF && _bindingCheck._stage != BindingCheckStage::DONE)
    {
        runBindingCheckStep();
    }
}

} //namespace Divide
