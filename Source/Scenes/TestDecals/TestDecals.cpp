// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TestDecals.h"

#include "Core/Headers/Console.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Scripting/Headers/SceneScriptBindings.h"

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
    if ( loadState && decalPool()->enabled() && RenderSmokeTest::Enabled() &&
         !RenderSmokeTest::PausedEditorRequested() && !RenderSmokeTest::FreezeSimulationRequested() )
    {
        SceneGraphNodeDescriptor probe{};
        probe._serialize     = false;
        probe._name          = "TransientOwner";
        probe._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ probe._name } ) );
        probe._componentMask = to_base( ComponentType::TRANSFORM );
        _probeOwner = _sceneGraph->getRoot()->addChildNode( probe )->getGUID();
    }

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

    if ( decalPool()->enabled() )
    {
        DIVIDE_UNUSED( loadImpactScript() );
        if ( _probeOwner != -1 )
        {
            RenderSmokeTest::BeginSceneCheck();
        }
    }
    _movingBox = _sceneGraph->findNode(g_movingBoxNode);
    if (_movingBox == nullptr)
    {
        Console::errorfn(LOCALE_STR( "ERROR_SCENE_TESTDECALS_MOVING_BOX_NODE_MISSING" ), g_movingBoxNode);
    }
}

bool TestDecals::loadImpactScript()
{
    _spawn = {};
    _impacts.reset();
    _bindings = std::make_unique<SceneScriptBindings>( _sceneGraph.get() );
    _impacts  = std::make_unique<Script>( ( GetSceneFullPath( *this ) / "scripts/impacts.luau" ).string() );
    _impacts->onReload( [this]( Script& script )
    {
        _spawn = script.findFunction( "tickImpacts" );
    } );
    if ( !_bindings->registerWith( *_impacts ) || !_impacts->eval() )
    {
        return false;
    }
    _spawn = _impacts->findFunction( "tickImpacts" );
    return true;
}

bool TestDecals::onSimulationReset()
{
    _checkStep            = 0u;
    _movingBoxTimeS       = 0.0;
    _fixedStepsBeforeHome = FIXED_STEPS_BEFORE_HOME;
    return Scene::onSimulationReset() && ( !decalPool()->enabled() || loadImpactScript() );
}

void TestDecals::onNodeDestroyInternal( SceneGraphNode& node )
{
    if ( _movingBox == &node )
    {
        _movingBox = nullptr;
    }
}

void TestDecals::tickImpacts()
{
    if ( !_impacts || !decalPool()->enabled() )
    {
        return;
    }
    if ( _probeOwner != -1 )
    {
        const Decals::DecalStore& store = decalPool()->store();
        ++_checkStep;
        if ( _checkStep == 1u )
        {
            _authoredCount = store.liveCount();
            Decals::Placement probe{};
            probe._definition = decalPool()->findDefinition( "greybox_blood" );
            if ( !decalPool()->spawnDecal( 1u, probe, _probeOwner ) )
            {
                RenderSmokeTest::Fail( "scene_check", "Could not enqueue attached decal", RenderSmokeTest::SCENE_CHECK_FAILURE_EXIT );
            }
        }
        else if ( _checkStep == 2u )
        {
            if ( store.transientCount() != 4u || store.liveCount() != _authoredCount + 4u ||
                 store.spawnedCount() != 4u || store.evictedCount() != 0u || !_sceneGraph->removeNode( _probeOwner ) )
            {
                RenderSmokeTest::Fail( "scene_check", "Unexpected decal spawn counts", RenderSmokeTest::SCENE_CHECK_FAILURE_EXIT );
            }
        }
        else if ( _sceneGraph->findNodeByGUID( _probeOwner ) == nullptr && store.transientCount() == 3u &&
                  store.liveCount() == _authoredCount + 3u && store.evictedCount() == 0u )
        {
            _probeOwner = -1;
            Console::printfn( LOCALE_STR( "LOG_SCENE_TESTDECALS_SPAWN_CHECK_PASSED" ) );
            RenderSmokeTest::EndSceneCheck();
        }
        else if ( _checkStep > 24u )
        {
            RenderSmokeTest::Fail( "scene_check", "Attached decal survived owner removal", RenderSmokeTest::SCENE_CHECK_FAILURE_EXIT );
        }
    }
    if ( !_impacts->call( _spawn ) && RenderSmokeTest::Enabled() )
    {
        RenderSmokeTest::Fail( "scene_check", "Decal script failed", RenderSmokeTest::SCENE_CHECK_FAILURE_EXIT );
    }
}

void TestDecals::updateSceneStateInternal(const U64 deltaTimeUS)
{
    if ( deltaTimeUS > 0u && ( _fixedStepsBeforeHome == 0u || _movingBox == nullptr ) )
    {
        tickImpacts();
    }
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
