// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/Scene.h"
#include "Headers/SceneAssetIdentity.h"
#include "Headers/SceneInput.h"
#include "Headers/PhysicsPlayTools.h"
#include "Headers/SelectionPicking.h"
#include "Headers/SceneEnvironmentProbePool.h"

#include "Graphs/Headers/SceneGraph.h"
#include "ECS/Systems/Headers/ECSManager.h"
#include "ECS/Systems/Headers/TransformHierarchy.h"
#include "Core/Debugging/Headers/DebugInterface.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Headers/StartupLaunch.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Core/Resources/Headers/ResourcePreload.h"
#include "Editor/Headers/Editor.h"

#include "Managers/Headers/ProjectManager.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraAnimator.h"
#include "Rendering/Headers/Renderer.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/Lighting/Headers/LightingFrame.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Decals/Headers/DecalPool.h"
#include "ECS/Systems/Headers/DecalSystem.h"
#include "ECS/Systems/Headers/HeatHazeSystem.h"

#include <ECS/SystemManager.h>

#include "Utility/Headers/XMLParser.h"

#include "Environment/Sky/Headers/Sky.h"
#include "Environment/Terrain/Headers/InfinitePlane.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Environment/Terrain/Headers/TerrainDescriptor.h"
#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Environment/Water/Headers/Water.h"

#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Predefined/Headers/Box3D.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Geometry/Importer/Headers/DVDConverter.h"

#include "GUI/Headers/GUI.h"
#include "GUI/Headers/GUIConsole.h"
#include "GUI/Headers/SceneGUIElements.h"

#include "AI/Headers/AIManager.h"

#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/NavigationComponent.h"
#include "ECS/Components/Headers/RigidBodyComponent.h"
#include "ECS/Components/Headers/SelectionComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/BoundsComponent.h"

#include "Dynamics/Entities/Units/Headers/Player.h"
#include "Dynamics/Entities/Particles/Headers/ParticleEmitter.h"

#include "ECS/Components/Headers/UnitComponent.h"
#include "Physics/Headers/PXDevice.h"

#include "Platform/Headers/PlatformRuntime.h"
#include "Platform/Audio/Headers/SFXDevice.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Video/Headers/GFXDevice.h"
#include "Platform/Video/Headers/IMPrimitive.h"
#include "Platform/Video/Headers/RenderStateBlock.h"
#include "Platform/Video/Shaders/Headers/ShaderProgram.h"

#include <SDL3/SDL_gamepad.h>
#include "Utility/Headers/Localization.h"

namespace Divide
{

    namespace
    {
        constexpr U16 BYTE_BUFFER_VERSION = 1u;
        // The stream stores an index, three position components and four quaternion components without padding.
        constexpr size_t PLAYER_BYTES = sizeof( U8 ) + 7u * sizeof( F32 );
        constexpr const char* const g_defaultPlayerName = "Player_{}";
        constexpr U32 WATER_SETTLE_TICKS = TICKS_PER_SECOND / 4u;

        template <typename Func> void ForEachSimulationNode( SceneGraphNode& node, const Func& func )
        {
            func( node );

            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex>               r_lock( children._lock );
            for ( U32 i = 0u; i < children._count; ++i )
            {
                ForEachSimulationNode( *children._data[i], func );
            }
        }

        /// Also clears everything below the node, except for the kept nodes and what is below those
        void ClearSelectionFlags( SceneGraphNode& node, const Selections& kept )
        {
            node.clearFlag( SceneGraphNode::Flags::HOVERED, false );
            node.clearFlag( SceneGraphNode::Flags::SELECTED, false );

            const SceneGraphNode::ChildContainer& children = node.getChildren();
            SharedLock<SharedMutex>               r_lock( children._lock );
            for ( U32 i = 0u; i < children._count; ++i )
            {
                if ( !kept.contains( children._data[i]->getGUID() ) )
                {
                    ClearSelectionFlags( *children._data[i], kept );
                }
            }
        }
    }

    I64 Scene::DEFAULT_SCENE_GUID = 0;

    F32 SanitizeWindSpeed( const F32 windSpeed )
    {
        const F32 corrected = ValidWindSpeed( windSpeed );
        if ( corrected == windSpeed )
        {
            return windSpeed;
        }

        Console::warnfn( LOCALE_STR( "WARN_SCENE_WIND_SPEED_NEGATIVE" ), windSpeed, corrected );
        return corrected;
    }

    WindGustSettings SanitizeWindGustSettings( const WindGustSettings& settings )
    {
        const WindGustSettings defaults{};
        const auto sanitize = []( const char* name, const F32 value, const F32 fallback, const F32 minValue, const F32 maxValue )
        {
            if ( std::isfinite( value ) && value >= minValue && value <= maxValue )
            {
                return value;
            }

            const F32 corrected = std::isfinite( value ) ? std::clamp( value, minValue, maxValue ) : fallback;
            Console::warnfn( LOCALE_STR( "WARN_SCENE_WIND_GUST_OUTSIDE_RANGE" ), name, value, minValue, maxValue, corrected );
            return corrected;
        };

        WindGustSettings result{};
        result._size     = sanitize( "gustSize", settings._size, defaults._size, WindGustSettings::MIN_SIZE, WindGustSettings::MAX_SIZE );
        result._stretch  = sanitize( "gustStretch", settings._stretch, defaults._stretch, WindGustSettings::MIN_STRETCH, WindGustSettings::MAX_STRETCH );
        result._speed    = sanitize( "gustSpeed", settings._speed, defaults._speed, 0.f, WindGustSettings::MAX_SPEED );
        result._coverage = sanitize( "gustCoverage", settings._coverage, defaults._coverage, 0.f, 1.f );
        result._softness = sanitize( "gustSoftness", settings._softness, defaults._softness, WindGustSettings::MIN_SOFTNESS, 1.f );
        return result;
    }

    WindGustSettings LoadWindGustSettings( const XML::Node& sceneTree )
    {
        const XML::Node wind = sceneTree.child( "wind" );
        WindGustSettings settings{};
        settings._size     = wind.child( "gustSize" ).value( settings._size );
        settings._stretch  = wind.child( "gustStretch" ).value( settings._stretch );
        settings._speed    = wind.child( "gustSpeed" ).value( settings._speed );
        settings._coverage = wind.child( "gustCoverage" ).value( settings._coverage );
        settings._softness = wind.child( "gustSoftness" ).value( settings._softness );
        return SanitizeWindGustSettings( settings );
    }

    void SaveWindGustSettings( const XML::Node& sceneTree, const WindGustSettings& settings )
    {
        const XML::Node wind = sceneTree.ensureChild( "wind" );
        wind.ensureChild( "gustSize" ).setValue( settings._size );
        wind.ensureChild( "gustStretch" ).setValue( settings._stretch );
        wind.ensureChild( "gustSpeed" ).setValue( settings._speed );
        wind.ensureChild( "gustCoverage" ).setValue( settings._coverage );
        wind.ensureChild( "gustSoftness" ).setValue( settings._softness );
    }

    Scene::Scene( PlatformContext& context, Project& parent, const SceneEntry& entry )
        : Resource( entry._name, "Scene" )
        , PlatformContextComponent( context )
        , _entry( entry )
        , _parent( parent )
    {
        _loadingTasks.store( 0 );
        _currentHoverTarget.fill( -1 );
        _sceneGraph = std::make_unique<SceneGraph>( *this );
        _selectionPicker = std::make_unique<SelectionPicker>( *_sceneGraph );
        _rectPickHits.reserve( Config::Selection::MAX_RECT_CANDIDATES );
        _rectPickNodes.reserve( Selections::MAX_SELECTIONS );
        _state = std::make_unique<SceneState>( *this );
        _input = std::make_unique<SceneInput>( *this );
        _aiManager = std::make_unique<AI::AIManager>( *this, _context.taskPool( TaskPoolType::HIGH_PRIORITY ) );
        _lightPool = std::make_unique<LightPool>( _context );
        _decalPool = std::make_unique<DecalPool>( *this, _context );
        _envProbePool = std::make_unique<SceneEnvironmentProbePool>( *this );
        _GUI = std::make_unique<SceneGUIElements>( *this, _context.gui() );
        _physicsPlayTools = std::make_unique<PhysicsPlayTools>( *this );

        _linesPrimitive = _context.gfx().newIMP( "Generic Line Primitive" );

        PipelineDescriptor pipeDesc;
        pipeDesc._stateBlock._depthTestEnabled = false;
        pipeDesc._shaderProgramHandle = _context.gfx().imShaders()->imOverlayShaderNoTexture();
        _linesPrimitive->setPipelineDescriptor( pipeDesc );
    }

    Scene::~Scene()
    {
        // A scene whose load was cancelled or failed before it started is deleted without unload(), and the project manager outlives it
        for ( const size_t idx : _selectionCallbackIndices )
        {
            _parent.parent().removeSelectionCallback( idx );
        }

        if (_linesPrimitive != nullptr && !_context.gfx().destroyIMP( _linesPrimitive ))
        {
            DebugBreak();
        }
    }

    bool Scene::OnStartup( PlatformContext& context )
    {
        Sky::OnStartup( context );
        DVDConverter::OnStartup( context );
        return true;
    }

    bool Scene::OnShutdown( [[maybe_unused]] PlatformContext& context )
    {
        DVDConverter::OnShutdown();
        return true;
    }

    ResourcePath Scene::GetSceneFullPath( const Scene& scene )
    {
        return GetSceneRootFolder(scene.parent() ) / scene.resourceName();
    }

    ResourcePath Scene::GetSceneDataPath( const Scene& scene, const ResourcePath& root )
    {
        return root / scene.parent().id()._name / scene.resourceName();
    }

    ResourcePath Scene::GetSceneRootFolder( const Project& project )
    {
        return Paths::g_projectsLocation / project.id()._name / Paths::g_scenesLocation;
    }

    U64 Scene::GetNetworkID( const Scene& scene )
    {
        // _ID gives a name outside ASCII another value where char is unsigned
        U64 hash = val_64_const;
        const auto add = [&hash]( const char* text )
        {
            for ( ; *text != '\0'; ++text )
            {
                hash = (hash ^ static_cast<U8>( *text )) * prime_64_const;
            }
        };
        add( scene.parent().id()._name.c_str() );
        add( "/" );
        add( scene.resourceName().c_str() );
        return hash;
    }

    void Scene::beginSimulation()
    {
        if ( _simulationBaseline.active() )
        {
            // The defaults must come from the reset scene, so the capture waits for the queued reset
            _simulationBeginPending = _simulationResetPending;
            return;
        }

        _simulationBeginPending = false;

        const D64 startMS = Time::App::ElapsedMilliseconds();

        _simulationBaseline.begin( _sceneGraph->getTotalNodeCount() );
        ++_simulationRun;

        if ( SceneGraphNode* root = _sceneGraph->getRoot() )
        {
            ForEachSimulationNode( *root,
                                   [this]( SceneGraphNode& node )
                                   {
                                       if ( const TransformComponent* transform = node.get<TransformComponent>() )
                                       {
                                           _simulationBaseline.captureTransform(
                                               node.getGUID(),
                                               Attorney::TransformComponentScene::PendingLocalValues( *transform ) );
                                       }
                                   } );
        }

        SimulationBaseline::SceneDefaults& defaults = _simulationBaseline.sceneDefaults();
        defaults._timeOfDay                         = _dayNightData._time;
        defaults._sunDate                           = _dayNightData._date;
        defaults._dayNightSpeedFactor               = _dayNightData._speedFactor;

        for ( const Player_ptr& player : _scenePlayers )
        {
            if ( player != nullptr )
            {
                // A playing track has already moved the camera, so capture the pose it started from
                CameraPose pose = CaptureCameraPose( *player->camera() );
                CameraPose prePlaybackPose{};
                if ( CameraAnimator::GetPrePlaybackPose( *player->camera(), prePlaybackPose ) )
                {
                    pose = prePlaybackPose;
                }
                _simulationBaseline.playerCameras().emplace_back(
                    SimulationBaseline::PlayerCameraDefault{ ._orientation = pose._orientation,
                                                             ._eye         = pose._eye,
                                                             ._zPlanes     = pose._zPlanes,
                                                             ._fov         = pose._fov,
                                                             ._playerIndex = player->index() } );
            }
        }

        _sceneGraph->GetECSManager().onSimulationBegin();
        onSimulationBegin();

        SimulationBaseline::Stats& stats = _simulationBaseline.stats();
        stats._capturedTransforms        = _simulationBaseline.transformCount();
        stats._captureMS                 = to_F32( Time::App::ElapsedMilliseconds() - startMS );
        _simulationBaseline.refreshMemoryStat();
    }

    void Scene::requestSimulationReset() noexcept
    {
        if ( _simulationBaseline.active() )
        {
            _simulationResetPending = true;
            _simulationBeginPending = true;
        }
    }

    void Scene::requestSimulationStop() noexcept
    {
        if ( _simulationBaseline.active() )
        {
            _simulationResetPending = true;
            // A Play queued since the last reset is cancelled; a Play after this Stop queues it again
            _simulationBeginPending = false;
        }
    }

    bool Scene::simulationResetPending() const noexcept
    {
        return _simulationResetPending;
    }

    SimulationBaseline& Scene::simulationBaseline() noexcept
    {
        return _simulationBaseline;
    }

    const SimulationBaseline& Scene::simulationBaseline() const noexcept
    {
        return _simulationBaseline;
    }

    void Scene::rebaseSimulationDefault( const SceneGraphNode& node, const U32 transformPartsMask )
    {
        if ( const TransformComponent* transform = node.get<TransformComponent>() )
        {
            rebaseSimulationDefault( node,
                                     transformPartsMask,
                                     Attorney::TransformComponentScene::PendingLocalValues( *transform ) );
        }
    }

    void Scene::rebaseSimulationDefault( const SceneGraphNode&  node,
                                         const U32              transformPartsMask,
                                         const TransformValues& values )
    {
        if ( !_simulationBaseline.active() || !node.HasComponents( ComponentType::TRANSFORM ) )
        {
            return;
        }

        _simulationBaseline.rebaseTransform( node.getGUID(), transformPartsMask, values );
        ++_simulationBaseline.stats()._rebasedTransforms;
        _simulationBaseline.refreshMemoryStat();
    }

    TransformValues Scene::simulationDefaultTransform( const SceneGraphNode& node ) const
    {
        const TransformValues* defaultValues =
            _simulationBaseline.active() ? _simulationBaseline.findTransform( node.getGUID() ) : nullptr;
        if ( defaultValues != nullptr )
        {
            return *defaultValues;
        }

        const TransformComponent* transform = node.get<TransformComponent>();
        return transform != nullptr ? Attorney::TransformComponentScene::PendingLocalValues( *transform )
                                    : TransformValues{};
    }

    AuthoredTransform Scene::authoredTransform( const SceneGraphNode& node ) const
    {
        const TransformComponent* transform    = node.get<TransformComponent>();
        const TransformValues     defaultValue = simulationDefaultTransform( node );
        const TransformValues*    edit         =
            transform != nullptr ? Attorney::TransformComponentScene::EditedValues( *transform ) : nullptr;
        return { ._default = defaultValue, ._edit = edit != nullptr ? *edit : defaultValue };
    }

    bool Scene::authoredWorldTransform( const SceneGraphNode*                node,
                                        TransformValues AuthoredTransform::* source,
                                        TransformValues&                     worldOut ) const
    {
        if ( node == nullptr )
        {
            return false;
        }

        TransformValues           parentWorld{};
        const bool                hasParent = authoredWorldTransform( node->parent(), source, parentWorld );
        const TransformComponent* transform = node->get<TransformComponent>();
        if ( transform == nullptr )
        {
            worldOut = parentWorld;
            return hasParent;
        }

        const TransformValues local = authoredTransform( *node ).*source;
        worldOut = hasParent
                       ? ComposeWorldTransform( local,
                                                &parentWorld,
                                                transform->rotationMode() == TransformComponent::RotationMode::LOCAL )
                       : local;
        return true;
    }

    bool Scene::tryReparentAuthoredTransform( const SceneGraphNode& node,
                                              const SceneGraphNode& newParent,
                                              AuthoredTransform&    authoredOut ) const
    {
        const TransformComponent* transform = node.get<TransformComponent>();
        if ( transform == nullptr )
        {
            return true;
        }

        authoredOut = authoredTransform( node );
        const auto tryKeepPlace = [this, &node, &newParent, transform, &authoredOut]( TransformValues AuthoredTransform::* source ) -> bool
        {
            const TransformValues local = authoredOut.*source;

            TransformValues oldParentWorld{};
            TransformValues newParentWorld{};
            const bool      hasOldParent = authoredWorldTransform( node.parent(), source, oldParentWorld );
            const bool      hasNewParent = authoredWorldTransform( &newParent, source, newParentWorld );
            return TryReparentTransform( local,
                                         hasOldParent ? &oldParentWorld : nullptr,
                                         hasNewParent ? &newParentWorld : nullptr,
                                         transform->rotationMode() == TransformComponent::RotationMode::LOCAL,
                                         authoredOut.*source );
        };

        const bool hasEdit = Attorney::TransformComponentScene::EditedValues( *transform ) != nullptr;
        return ( !_simulationBaseline.active() || tryKeepPlace( &AuthoredTransform::_default ) ) &&
               ( !hasEdit || tryKeepPlace( &AuthoredTransform::_edit ) );
    }

    void Scene::onNodeReparented( SceneGraphNode& node, const AuthoredTransform& authored )
    {
        if ( _context.hasEditor() )
        {
            _context.editor().onNodeReparented( node );
        }

        rebaseSimulationDefault( node, to_base( TransformType::ALL ), authored._default );

        TransformComponent* transform = node.get<TransformComponent>();
        if ( transform != nullptr && Attorney::TransformComponentScene::EditedValues( *transform ) != nullptr )
        {
            Attorney::TransformComponentScene::OnEdited( *transform, authored._edit );
        }
    }

    void Scene::rebaseSimulationSceneDefault( const SceneDefaultsField field )
    {
        const SimulationBaseline::SceneDefaults live{ ._timeOfDay           = _dayNightData._time,
                                                      ._sunDate             = _dayNightData._date,
                                                      ._dayNightSpeedFactor = _dayNightData._speedFactor };
        _simulationBaseline.rebaseSceneDefault( field, live );
    }

    void Scene::onSimulationBegin()
    {
    }

    bool Scene::onSimulationReset()
    {
        return true;
    }

    size_t Scene::restoreSimulationTransforms()
    {
        size_t restored = 0u;
        if ( SceneGraphNode* root = _sceneGraph->getRoot() )
        {
            ForEachSimulationNode( *root, [this, &restored]( SceneGraphNode& node )
            {
                TransformComponent* transform = node.get<TransformComponent>();
                const TransformValues* defaultValues = transform != nullptr ? _simulationBaseline.findTransform( node.getGUID() ) : nullptr;
                if ( defaultValues != nullptr && Attorney::TransformComponentScene::PendingLocalValues( *transform ) != *defaultValues )
                {
                    transform->setTransform( *defaultValues );
                    ++restored;
                }
            } );
        }

        return restored;
    }

    void Scene::applySimulationReset()
    {
        _simulationResetPending = false;
        if ( !_simulationBaseline.active() )
        {
            return;
        }

        const D64 startMS = Time::App::ElapsedMilliseconds();

        // A scene can run before graphics initialisation. Once initialised, clear the fade before the hook starts its own.
        if ( _context.gfx().renderAPI() != RenderAPI::COUNT )
        {
            _context.gfx().getRenderer().postFX().clearSceneFade( getGUID() );
        }
        for ( U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
        {
            state()->playerState( i ).viewEffects( {} );
        }

        _physicsPlayTools->onSimulationReset();
        _decalPool->resetTransients();
        _sceneGraph->restoreSimulationNodes();

        // Scripts can cache the restored pose, so restore before their hook and again after it
        const size_t restored = restoreSimulationTransforms();
        _sceneGraph->GetECSManager().resetAnimationPlayback();
        if ( !onSimulationReset() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_RESET_HOOK_FAILED_SCENE_CONTINUES" ) );
        }

        DIVIDE_UNUSED( restoreSimulationTransforms() );
        const SimulationBaseline::SceneDefaults& defaults = _simulationBaseline.sceneDefaults();
        setTimeOfDay( defaults._timeOfDay );
        setSunDate( defaults._sunDate );
        setDayNightCycleTimeFactor( defaults._dayNightSpeedFactor );
        setCloudClock( std::nullopt );

        updateDayNight( 0u );
        _sceneGraph->GetECSManager().resetPhysics();
        _context.pfx().resetSimulationState();
        _sceneGraph->GetECSManager().resolveTransformsNow();
        _sceneGraph->invalidateStaticGeometryBounds();
        _sceneGraph->updateStaticGeometryBounds();
        // Water slots otherwise follow node notifications in the next scene update, after the underwater checks below
        rebuildWaterBodySlots();
        flushVegetation();

        for ( const SimulationBaseline::PlayerCameraDefault& cameraDefault : _simulationBaseline.playerCameras() )
        {
            // Removing a player leaves its slot empty, so the player count is not an index bound
            if ( cameraDefault._playerIndex < _scenePlayers.size() &&
                 _scenePlayers[cameraDefault._playerIndex] != nullptr )
            {
                Camera* cam = _scenePlayers[cameraDefault._playerIndex]->camera();
                // Synchronous and camera-scoped: no RESTORE end action may overwrite the pose set below
                CameraAnimator::ResetCamera( *cam );
                cam->setEye( cameraDefault._eye );
                cam->setRotation( cameraDefault._orientation );
                cam->setVerticalFoV( cameraDefault._fov );
                cam->setZPlanes( cameraDefault._zPlanes );
                cam->updateLookAt();
                state()->playerState( cameraDefault._playerIndex ).cameraUnderwater( checkCameraUnderwater( *cam ) );
            }
        }

        sceneRuntimeUS( 0ULL );

        SimulationBaseline::Stats& stats = _simulationBaseline.stats();
        stats._restoredTransforms        = restored;
        stats._resetMS                   = to_F32( Time::App::ElapsedMilliseconds() - startMS );
        RenderSmokeTest::ReportSimulationReset( *this );
        _simulationBaseline.end();
    }

    bool Scene::frameStarted()
    {
        if ( _simulationResetPending )
        {
            applySimulationReset();
            if ( _simulationBeginPending )
            {
                beginSimulation();
            }
        }

        if ( physicsToolsAvailable() )
        {
            _physicsPlayTools->frameStarted();
        }

        for (SceneGraphNode* node : sceneGraph()->getNodesByType(SceneNodeType::TYPE_PARTICLE_EMITTER))
        {
            DIVIDE_UNUSED(static_cast<ParticleEmitter&>(node->getNode()).applyPendingSettings(node));
        }
        return true;
    }

    bool Scene::frameEnded()
    {
        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            _decalPool->frameEnded();
        }

        if (RenderSmokeTest::PerfModeRequested()) [[unlikely]]
        {
            const U32 present = RenderSmokeTest::PresentCount();
            const auto& emitters = sceneGraph()->getNodesByType(SceneNodeType::TYPE_PARTICLE_EMITTER);
            if (present > 0u && present % Config::Particles::PERF_LOG_INTERVAL_PRESENTS == 0u && !emitters.empty())
            {
                U64 alive = 0u, emitted = 0u, retired = 0u, dropped = 0u, uploaded = 0u, overflow = 0u;
                for (const SceneGraphNode* node : emitters)
                {
                    const auto& emitter = static_cast<const ParticleEmitter&>(node->getNode());
                    alive += emitter.getAliveParticleCount();
                    emitted += emitter.emittedCount();
                    retired += emitter.retiredCount();
                    dropped += emitter.droppedCount();
                    uploaded += emitter.uploadedBytes();
                    overflow += emitter.uploadOverflowCount();
                }
                Console::printfn("[PerfMetrics] particles present={} alive={} emitted={} retired={} dropped={} uploadBytes={} uploadOverflow={}",
                                 present, alive, emitted, retired, dropped, uploaded, overflow);
            }

            const PickStats& pickStats = _selectionPicker->stats();
            if ( present > 0u && present % Config::Selection::PERF_LOG_INTERVAL_PRESENTS == 0u && pickStats._pointPicks + pickStats._rectPicks > 0u )
            {
                Console::printfn( "[PerfMetrics] selection present={} pointPicks={} rectPicks={} rays={} candidates={} timeUS={:.1f}",
                                  present, pickStats._pointPicks, pickStats._rectPicks, pickStats._rays, pickStats._candidates, pickStats._timeUS );
                _selectionPicker->resetStats();
            }
        }
        return true;
    }

    bool Scene::idle()
    {  
        if ( !_tasks.empty() )
        {
            PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

            // Check again to avoid race conditions
            {
                SharedLock<SharedMutex> r_lock( _tasksMutex );
                if ( _tasks.empty() )
                {
                    return true;
                }
            }

            LockGuard<SharedMutex> r_lock( _tasksMutex );
            dvd_erase_if( _tasks, []( Task* handle ) -> bool
            {
                return handle != nullptr && Finished( *handle );
            } );
        }

        return true;
    }

    void Scene::addMusic( const MusicType type, const std::string_view name, const ResourcePath& srcFile )
    {
        const auto [musicFile, musicFilePath] = splitPathToNameAndLocation( srcFile );

        ResourceDescriptor<AudioDescriptor> music( name );
        music.assetName( musicFile );
        music.assetLocation( musicFilePath );
        music.flag( true );

        Handle<AudioDescriptor> handle = CreateResource( music, _loadingTasks );

        if ( !insert( state()->music( type ), _ID( name ), handle ).second )
        {
            // The playlist keeps the first track registered under a name; drop the reference this call just acquired
            DestroyResource( handle );
        }
    }

    void Scene::releaseMusic()
    {
        for ( U32 i = 0u; i < to_base( MusicType::COUNT ); ++i )
        {
            SceneState::MusicPlaylist& playlist = state()->music( static_cast<MusicType>(i) );
            for ( auto& song : playlist )
            {
                _context.sfx().removeMusic( song.second );
                DestroyResource( song.second );
            }
            playlist.clear();
        }
    }

    bool Scene::saveNodeToXML( const SceneGraphNode* node ) const
    {
        return sceneGraph()->saveNodeToXML( node );
    }

    NodeLoadResult Scene::loadNodeFromXML( SceneGraphNode* node, const bool rebaseDefault )
    {
        bool transformLoaded = false;
        const NodeLoadResult result = sceneGraph()->loadNodeFromXML( ResourcePath{ "assets.xml" }, node, transformLoaded );
        if ( rebaseDefault && transformLoaded )
        {
            rebaseSimulationDefault( *node, to_U32( TransformType::ALL ) );
        }
        return result;
    }

    bool Scene::saveXML( const Str<256>& sceneName, XML::SaveSnapshot& snapshotOut ) const
    {
        const ResourcePath assetsFile{ "assets.xml" };

        Console::printfn( LOCALE_STR( "XML_SAVE_SCENE_START" ), sceneName.c_str() );

        const Str<256> sceneSaveFile = sceneName + ".xml";
        const ResourcePath scenesLocation = GetSceneRootFolder( parent() );
        const ResourcePath sceneLocation = scenesLocation / sceneName;

        snapshotOut._directories.emplace_back( sceneLocation / Paths::g_nodesSaveLocation );

        // A scene does not necessarily need external data files. Data can be added in code for simple scenes
        {
            XML::FileSnapshot& file = snapshotOut._files.emplace_back();
            file._folder = scenesLocation;
            file._fileName = sceneSaveFile.c_str();
            file._backupSource = file._fileName;
            file._backup = XML::FileSnapshot::Backup::IF_PRESENT;
            file._progressMessage = "Saving scene settings ...";

            const XML::Node pt = file._document.root();
            pt.ensureChild("assets").setText(assetsFile.string());
            StartupLaunch::WriteIconPath( pt, _icon );
            pt.ensureChild("musicPlaylist").setText("musicPlaylist.xml");

            pt.ensureChild("vegetation").ensureChild("grassVisibility").setValue(state()->renderState().grassVisibility());
            pt.ensureChild("vegetation").ensureChild("treeVisibility").setValue(state()->renderState().treeVisibility());

            pt.ensureChild("wind").ensureChild("windDirX").setValue(state()->windDirX());
            pt.ensureChild("wind").ensureChild("windDirZ").setValue(state()->windDirZ());
            pt.ensureChild("wind").ensureChild("windSpeed").setValue(state()->windSpeed());
            SaveWindGustSettings( pt, state()->windGusts() );

            pt.ensureChild("options").ensureChild("visibility").setValue(state()->renderState().generalVisibility());
            SaveSceneWorldAOCeiling( pt, state()->renderState().worldAOCeiling() );
            SaveSceneRain( pt, state()->renderState().rainIntensity() );

            const bool isDefaultScene = getGUID() == DEFAULT_SCENE_GUID; // its code turns saving off, which is not for its copies
            SaveSavedStateEnabled( pt, isDefaultScene || !state()->saveLoadDisabled() );
            SavePhysicsSceneSettings( pt, state()->physicsSettings() );
            pt.ensureChild("physicsPlayTools").setAttribute("enabled", state()->physicsPlayToolsEnabled());
            SaveSceneToneMapSettings( pt, state()->renderState().toneMapSettings() );
            ScreenSpaceShadows::SaveSceneScreenSpaceShadowSettings( pt, state()->renderState().screenSpaceShadowSettings() );
            SaveSceneReflectionSettings( pt, state()->renderState().reflectionSettings() );
            for ( U8 i = 0u; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
            {
                if ( _scenePlayers[i] == nullptr )
                {
                    continue;
                }
                const Camera* camera = _scenePlayers[i]->camera();

                CameraPose savedPose{};
                bool       poseReplaced = false;
                if ( _simulationBaseline.active() )
                {
                    for ( const SimulationBaseline::PlayerCameraDefault& cameraDefault :
                          _simulationBaseline.playerCameras() )
                    {
                        if ( cameraDefault._playerIndex == i )
                        {
                            savedPose              = CaptureCameraPose( *camera );
                            savedPose._orientation = cameraDefault._orientation;
                            savedPose._eye         = cameraDefault._eye;
                            savedPose._zPlanes     = cameraDefault._zPlanes;
                            savedPose._fov         = cameraDefault._fov;
                            poseReplaced           = true;
                            break;
                        }
                    }
                }
                // Otherwise a camera track may be mid-flight; save the pose it had before the playback started
                if ( !poseReplaced )
                {
                    poseReplaced = CameraAnimator::GetPrePlaybackPose( *camera, savedPose );
                }

                if ( poseReplaced )
                {
                    Camera savedCamera{ camera->resourceName().c_str(), camera->mode() };
                    savedCamera.fromCamera( *camera );
                    ApplyCameraPose( savedCamera, savedPose, CameraTrackChannel::ALL );
                    // Avoid double-reflecting the restored eye: clear for updateLookAt, then restore the plane flag
                    const bool reflecting = savedCamera.reflectionActive();
                    savedCamera.clearReflection();
                    savedCamera.updateLookAt();
                    if ( reflecting )
                    {
                        savedCamera.setReflection( savedCamera.reflectionPlane() );
                    }
                    savedCamera.saveToXML( pt );
                }
                else
                {
                    camera->saveToXML( pt );
                }
            }

            SaveSceneFog( pt, state()->renderState().fogDetails() );
            SaveSceneNightFogColour( pt, state()->renderState().nightFogColour() );

            pt.ensureChild("lod").ensureChild("lodThresholds").setAttribute("x", state()->renderState().lodThresholds().x);
            pt.ensureChild("lod").ensureChild("lodThresholds").setAttribute("y", state()->renderState().lodThresholds().y);
            pt.ensureChild("lod").ensureChild("lodThresholds").setAttribute("z", state()->renderState().lodThresholds().z);
            pt.ensureChild("lod").ensureChild("lodThresholds").setAttribute("w", state()->renderState().lodThresholds().w);

            pt.ensureChild("shadowing").setAttribute("lightBleedBias", state()->lightBleedBias());
            pt.ensureChild("shadowing").setAttribute("minShadowVariance", state()->minShadowVariance());

            const bool        savingDefaults = _simulationBaseline.active();
            const SimpleTime& savedTime =
                savingDefaults ? _simulationBaseline.sceneDefaults()._timeOfDay : _dayNightData._time;
            const SimpleDate& savedDate =
                savingDefaults ? _simulationBaseline.sceneDefaults()._sunDate : _dayNightData._date;

            pt.ensureChild("dayNight").setAttribute("enabled", dayNightCycleEnabled());
            pt.ensureChild( "dayNight" ).ensureChild( "timeOfDay" ).setAttribute( "hour", savedTime._hour );
            pt.ensureChild( "dayNight" ).ensureChild( "timeOfDay" ).setAttribute( "minute", savedTime._minutes );
            pt.ensureChild( "dayNight" ).ensureChild( "timeOfDay" ).setAttribute( "day", savedDate._day );
            pt.ensureChild( "dayNight" ).ensureChild( "timeOfDay" ).setAttribute( "month", savedDate._month );
            pt.ensureChild("dayNight").ensureChild("location").setAttribute("latitude", _dayNightData._location._latitude);
            pt.ensureChild("dayNight").ensureChild("location").setAttribute("longitude", _dayNightData._location._longitude);
            pt.ensureChild( "dayNight" )
                .ensureChild( "timeOfDay" )
                .setAttribute( "timeFactor",
                               savingDefaults ? _simulationBaseline.sceneDefaults()._dayNightSpeedFactor
                                              : _dayNightData._speedFactor );
            SaveCloudDrift( pt, _dayNightData._cloudDrift );
        }

        sceneGraph()->saveToXML( sceneLocation, assetsFile, snapshotOut );

        {
            //ToDo: Save music data :)
            XML::FileSnapshot& file = snapshotOut._files.emplace_back();
            file._folder = sceneLocation;
            file._fileName = "musicPlaylist.xml.dev";
            file._backupSource = "musicPlaylist.xml";
            file._backup = XML::FileSnapshot::Backup::REQUIRED_TO_WRITE;
            file._progressMessage = "Saving music data ...";
        }

        return true;
    }

    bool Scene::loadXML()
    {
        const Configuration& config = _context.config();

        const Str<256>& sceneName = resourceName();
        const ResourcePath sceneLocation = GetSceneFullPath( *this );
        const ResourcePath sceneDataFile( GetSceneRootFolder( parent() ) / (sceneName + ".xml") );

        Console::printfn( LOCALE_STR( "XML_LOAD_SCENE" ), sceneName );

        // A scene does not necessarily need external data files
        // Data can be added in code for simple scenes
        if ( !fileExists( sceneDataFile ) )
        {
            _icon.clear();
            state()->physicsSettings( PhysicsSceneSettings{} );
            state()->renderState().toneMapSettings( SceneToneMapSettings{} );
            state()->renderState().worldAOCeiling( F32_MAX );
            state()->renderState().screenSpaceShadowSettings( SceneScreenSpaceShadowSettings{} );
            state()->renderState().reflectionSettings( SceneReflectionSettings{} );
            state()->renderState().rainIntensity( 0.f );
            sceneGraph()->loadFromXML( ResourcePath{ "assets.xml" });
            loadMusicPlaylist( sceneLocation, "musicPlaylist.xml", this, config );
            return true;
        }

        XML::Document document;
        const bool sceneDataRead = XML::readXML( sceneDataFile, document );
        DIVIDE_UNUSED( sceneDataRead );
        const XML::Node pt = document.root();
        _icon = StartupLaunch::ReadIconPath( pt );

        state()->renderState().grassVisibility( pt.child("vegetation").child("grassVisibility").value(state()->renderState().grassVisibility()) );
        state()->renderState().treeVisibility( pt.child("vegetation").child("treeVisibility").value(state()->renderState().treeVisibility()) );
        state()->renderState().generalVisibility( pt.child("options").child("visibility").value(state()->renderState().generalVisibility()) );

        state()->windDirX( pt.child("wind").child("windDirX").value(state()->windDirX()) );
        state()->windDirZ( pt.child("wind").child("windDirZ").value(state()->windDirZ()) );
        state()->windSpeed( SanitizeWindSpeed( pt.child("wind").child("windSpeed").value(state()->windSpeed()) ) );
        state()->windGusts( LoadWindGustSettings( pt ) );

        state()->saveLoadDisabled( !LoadSavedStateEnabled( pt ) );
        state()->physicsSettings( LoadPhysicsSceneSettings( pt ) );
        state()->physicsPlayToolsEnabled( pt.child("physicsPlayTools").attribute("enabled", false) );
        state()->renderState().toneMapSettings( LoadSceneToneMapSettings( pt ) );
        state()->renderState().worldAOCeiling( LoadSceneWorldAOCeiling( pt ) );
        state()->renderState().screenSpaceShadowSettings( ScreenSpaceShadows::LoadSceneScreenSpaceShadowSettings( pt ) );
        state()->renderState().reflectionSettings( LoadSceneReflectionSettings( pt ) );
        state()->renderState().rainIntensity( LoadSceneRain( pt ) );
        state()->lightBleedBias( pt.child("shadowing").attribute("lightBleedBias", state()->lightBleedBias()) );
        state()->minShadowVariance( pt.child("shadowing").attribute("minShadowVariance", state()->minShadowVariance()) );

        dayNightCycleEnabled( pt.child("dayNight").attribute("enabled", false) );
        _dayNightData._time._hour = pt.child("dayNight").child("timeOfDay").attribute<U8>("hour", _dayNightData._time._hour);
        _dayNightData._time._minutes = pt.child("dayNight").child("timeOfDay").attribute<U8>("minute", _dayNightData._time._minutes);
        _dayNightData._date._day = pt.child("dayNight").child("timeOfDay").attribute<U8>("day", Config::DayNight::DEFAULT_SUN_DAY);
        _dayNightData._date._month = pt.child("dayNight").child("timeOfDay").attribute<U8>("month", Config::DayNight::DEFAULT_SUN_MONTH);
        _dayNightData._location._latitude = pt.child("dayNight").child("location").attribute<F32>("latitude", _dayNightData._location._latitude);
        _dayNightData._location._longitude = pt.child("dayNight").child("location").attribute<F32>("longitude", _dayNightData._location._longitude);
        _dayNightData._speedFactor = pt.child("dayNight").child("timeOfDay").attribute("timeFactor", _dayNightData._speedFactor);
        _dayNightData._cloudDrift = LoadCloudDrift( pt );
        _dayNightData._resetTime = true;

        FogDetails fogDefaults{};
        fogDefaults._colourAndDensity.set( config.rendering.fogColour, config.rendering.fogDensity );
        fogDefaults._colourSunScatter.a = config.rendering.fogScatter;
        state()->renderState().fogDetails( LoadSceneFog( pt, fogDefaults ) );
        state()->renderState().nightFogColour( LoadSceneNightFogColour( pt ) );

        vec4<U16> lodThresholds( config.rendering.lodThresholds );

        if ( pt.child( "lod" ).valid() )
        {
            lodThresholds.set( pt.child("lod").child("lodThresholds").attribute<U16>("x", lodThresholds.x),
                              pt.child("lod").child("lodThresholds").attribute<U16>("y", lodThresholds.y),
                              pt.child("lod").child("lodThresholds").attribute<U16>("z", lodThresholds.z),
                              pt.child("lod").child("lodThresholds").attribute<U16>("w", lodThresholds.w) );
        }

        state()->renderState().lodThresholds().set( lodThresholds );
        sceneGraph()->loadFromXML( ResourcePath{ pt.child( "assets" ).textOr( "assets.xml" ) } );
        loadMusicPlaylist( sceneLocation, pt.child( "musicPlaylist" ).text(), this, config );

        return true;
    }


    template<typename T>
    SceneGraphNode* addSGN( SceneGraphNode* parent, const std::string_view name, const U32 componentMask, const Handle<T> handle, const bool nodeStatic, const XML::Node& nodeTree)
    {
        SceneGraphNodeDescriptor nodeDescriptor = {};
        nodeDescriptor._name = name;
        nodeDescriptor._componentMask = componentMask;
        nodeDescriptor._nodeHandle = FromHandle(handle);
        nodeDescriptor._usageContext = nodeStatic ? NodeUsageContext::NODE_STATIC : NodeUsageContext::NODE_DYNAMIC;
        nodeDescriptor._persistOnReset = true;

        for ( auto i = 1u; i < to_base( ComponentType::COUNT ) + 1; ++i )
        {
            const U32 componentBit = 1u << i;
            const ComponentType type = static_cast<ComponentType>(componentBit);
            if ( nodeTree.child( TypeUtil::ComponentTypeToString( type ) ).valid() )
            {
                nodeDescriptor._componentMask |= componentBit;
            }
        }

        SceneGraphNode* crtNode = parent->addChildNode( nodeDescriptor );

        crtNode->loadFromXML( nodeTree );

        return crtNode;
    }

    SceneGraphNode* Scene::addNodeFromXML( const XML::SceneNode& sceneNode, SceneGraphNode* parent, const XML::Node& nodeTree, const U64 xmlLoadPath )
    {
        DIVIDE_ASSERT( parent != nullptr );

        U32 normalMask = to_base( ComponentType::TRANSFORM ) |
                         to_base( ComponentType::BOUNDS ) |
                         to_base( ComponentType::NETWORKING );

        SceneGraphNode* addedNode = nullptr;

        const auto IsPrimitive = []( const U64 nameHash )
        {
            constexpr U64 primitiveNames[3]
            {
                _ID( "BOX_3D" ),
                _ID( "QUAD_3D" ),
                _ID( "SPHERE_3D" )
            };

            for ( const U64 it : primitiveNames )
            {
                if ( nameHash == it )
                {
                    return true;
                }
            }

            return false;
        };

        const std::string modelName{ nodeTree.child( "model" ).text() };

        bool nodeStatic = true;

        if ( IsPrimitive( sceneNode.typeHash ) )
        {// Primitive types (only top level)
            normalMask |= to_base( ComponentType::RENDERING ) |
                          to_base( ComponentType::RIGID_BODY );

            Object3D* ret = nullptr;
            if ( !modelName.empty() )
            {
                if ( Util::CompareIgnoreCase( modelName, "BOX_3D" ) )
                {
                    const auto item = XMLPrimitiveDescriptor<Box3D>( sceneNode.name, modelName.c_str(), getGUID(), xmlLoadPath );
                    const Handle<Box3D> handle = CreateResource( item, _loadingTasks );
                    ret = Get<Box3D>(handle);

                    addedNode = addSGN( parent,         // parent
                                        sceneNode.name, // name
                                        normalMask,     // componentMask
                                        handle,         // handle
                                        nodeStatic,     // nodeStatic
                                        nodeTree );     // nodeTree
                }
                else if ( Util::CompareIgnoreCase( modelName, "SPHERE_3D" ) )
                {
                    const auto item = XMLPrimitiveDescriptor<Sphere3D>( sceneNode.name, modelName.c_str(), getGUID(), xmlLoadPath );
                    const Handle<Sphere3D> handle = CreateResource( item, _loadingTasks );
                    ret = Get<Sphere3D>(handle);

                    addedNode = addSGN( parent,         // parent
                                        sceneNode.name, // name
                                        normalMask,     // componentMask
                                        handle,         // handle
                                        nodeStatic,     // nodeStatic
                                        nodeTree );     // nodeTree
                }
                else if ( Util::CompareIgnoreCase( modelName, "QUAD_3D" ) )
                {
                    auto item = XMLPrimitiveDescriptor<Quad3D>( sceneNode.name, modelName.c_str(), getGUID(), xmlLoadPath );

                    P32 quadMask;
                    quadMask.i = 0;
                    quadMask.b[0] = 1;
                    item.mask( quadMask );
                    Handle<Quad3D> handle = CreateResource( item, _loadingTasks );
                    ret = Get<Quad3D>(handle);

                    Quad3D* quad = static_cast<Quad3D*>(ret);
                    quad->setCorner( Quad3D::CornerLocation::TOP_LEFT, float3( 0, 1, 0 ) );
                    quad->setCorner( Quad3D::CornerLocation::TOP_RIGHT, float3( 1, 1, 0 ) );
                    quad->setCorner( Quad3D::CornerLocation::BOTTOM_LEFT, float3( 0, 0, 0 ) );
                    quad->setCorner( Quad3D::CornerLocation::BOTTOM_RIGHT, float3( 1, 0, 0 ) );

                    addedNode = addSGN( parent,         // parent
                                        sceneNode.name, // name
                                        normalMask,     // componentMask
                                        handle,         // handle
                                        nodeStatic,     // nodeStatic
                                        nodeTree );     // nodeTree
                }
                else
                {
                    Console::errorfn( LOCALE_STR( "ERROR_SCENE_UNSUPPORTED_GEOM" ), sceneNode.name );
                }
            }
            if ( ret != nullptr )
            {
                ret->loadFromXML( nodeTree );
            }
        }
        else
        {
            switch ( sceneNode.typeHash )
            {
                case _ID( "ROOT" ):
                {
                    // Nothing to do with the root. This hasn't been used for a while
                } break;
                case _ID( "TERRAIN" ):
                {
                    addedNode = addTerrain( parent, nodeTree, sceneNode.name );
                } break;
                case _ID( "VEGETATION_GRASS" ):
                {
                    NOP(); //we rebuild grass every time
                } break;
                case _ID( "INFINITE_PLANE" ):
                {
                    addedNode = addInfPlane( parent, nodeTree, sceneNode.name );
                } break;
                case _ID( "WATER" ):
                {
                    addedNode = addWater( parent, nodeTree, sceneNode.name, xmlLoadPath );
                } break;
                case _ID( "PARTICLE_EMITTER" ):
                {
                    ParticleEmitterSettings settings;
                    if (!LoadParticleEmitterSettings(nodeTree, settings))
                    {
                        Console::errorfn( LOCALE_STR( "ERROR_SCENE_INVALID_PARTICLE_XML_USING_DEFAULTS" ), sceneNode.name );
                    }
                    SceneGraphNodeDescriptor emitterDescriptor;
                    emitterDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
                    emitterDescriptor._persistOnReset = true;
                    addedNode = addParticleEmitter(sceneNode.name, settings, parent, &emitterDescriptor, xmlLoadPath);
                    if (addedNode != nullptr)
                    {
                        addedNode->loadFromXML(nodeTree);
                    }
                } break;
                case _ID( "MESH" ):
                {
                    if ( !modelName.empty() )
                    {
                        Handle<Mesh> handle = CreateResource( XMLModelDescriptor<Mesh>( modelName ), _loadingTasks );
                        // The editor may still be loading the same model in the background
                        if ( !WaitForLoad( handle, _context.taskPool( TaskPoolType::ASSET_LOADER ) ) )
                        {
                            // A failed load has already reported why. The scene loads without this node.
                            DestroyResource( handle );
                            Console::errorfn( LOCALE_STR( "ERROR_SCENE_MODEL_NOT_LOADED" ), sceneNode.name, modelName );
                            break;
                        }
                        ResourcePtr<Mesh> meshPtr = Get( handle );
                        nodeStatic = meshPtr->animationCount() == 0u;
                        meshPtr->loadFromXML( nodeTree );

                        addedNode = addSGN( parent,         // parent
                                            sceneNode.name, // name
                                            normalMask,     // componentMask
                                            handle,         // handle
                                            nodeStatic,     // nodeStatic
                                            nodeTree );     // nodeTree
                    }
                } break;
                case _ID( "SUBMESH" ):
                {
                    NOP();
                } break;
                case _ID( "SKY" ):
                {
                    //ToDo: Change this - Currently, just load the default sky.
                    addedNode = addSky( parent, nodeTree, sceneNode.name );
                } break;
                // Everything else
                default:
                case _ID( "TRANSFORM" ):
                {
                    ResourceDescriptor<TransformNode> transform(sceneNode.name);
                    Handle<TransformNode> handle = CreateResource(transform);

                    normalMask &= ~to_base( ComponentType::BOUNDS );
                    addedNode = addSGN( parent,         // parent
                                        sceneNode.name, // name
                                        normalMask,     // componentMask
                                        handle,         // handle
                                        nodeStatic,     // nodeStatic
                                        nodeTree );     // nodeTree
                } break;
            }
        }

        return addedNode;
    }

    SceneGraphNode* Scene::addCapturedNode( const XML::SceneNode& capturedNode, SceneGraphNode& parent, const U64 xmlLoadPath )
    {
        DIVIDE_ASSERT( capturedNode.snapshot != nullptr );
        return loadAsset( capturedNode, &parent, parent.saveLocation(), xmlLoadPath );
    }

    SceneGraphNode* Scene::loadAsset( const XML::SceneNode& sceneNode, SceneGraphNode* parent, const NodeSaveLocation& parentLocation, const U64 xmlLoadPath )
    {
        DIVIDE_ASSERT( parent != nullptr );

        const NodeSaveLocation location = parentLocation.child( sceneNode.name.c_str(), sceneNode.generated, sceneNode.sameNameIndex );

        const ResourcePath nodePath = GetSceneFullPath( *this ) / Paths::g_nodesSaveLocation / (location.fileName() + ".xml");
        const bool captured = sceneNode.snapshot != nullptr;
        const bool hasState = captured || fileExists( nodePath );

        XML::Document nodeDocument;
        XML::Node nodeState;
        const auto readState = [&sceneNode, &nodePath, &nodeDocument, &nodeState, captured]() -> bool
        {
            const bool read = captured || XML::readXML( nodePath, nodeDocument );
            nodeState = captured ? sceneNode.snapshot->_document.root() : nodeDocument.root();
            return read;
        };

        SceneGraphNode* crtNode = parent;
        SceneGraphNode* loadedNode = nullptr;
        if ( sceneNode.generated )
        {
            // The parent's scene node already created this node on post-load: restore its saved state instead of adding a copy
            SceneGraphNode* generatedNode = parent->findGeneratedChild( _ID( sceneNode.name.c_str() ), sceneNode.sameNameIndex );
            if ( generatedNode == nullptr )
            {
                Console::warnfn( LOCALE_STR( "WARN_SCENE_GENERATED_NODE_MISSING" ), parent->name().c_str(), sceneNode.name.c_str(), sceneNode.sameNameIndex );

                // The model no longer has this part of its hierarchy: drop the generated subtree with one warning and move
                // the nodes that were added to it by hand to the parent. Their node files keep the location they were saved under
                const auto loadAddedDescendants = [this, parent]( const auto& self, const XML::SceneNode& entry, const NodeSaveLocation& entryLocation, const U64 entryPath ) -> void
                {
                    for ( U32 i = 0u; i < to_U32( entry.children.size() ); ++i )
                    {
                        const XML::SceneNode& child = entry.children[i];
                        const U64 childPath = XMLChildLoadPath( entryPath, i );
                        if ( child.generated )
                        {
                            self( self, child, entryLocation.child( child.name.c_str(), true, child.sameNameIndex ), childPath );
                        }
                        else
                        {
                            loadAsset( child, parent, entryLocation, childPath );
                        }
                    }
                };
                loadAddedDescendants( loadAddedDescendants, sceneNode, location, xmlLoadPath );
                return nullptr;
            }

            crtNode = loadedNode = generatedNode;
            if ( hasState && readState() )
            {
                crtNode->loadFromXML( nodeState );
            }
        }
        else if ( hasState )
        {
            const bool stateRead = readState();
            DIVIDE_UNUSED( stateRead );

            if ( sceneNode.typeHash == _ID( "SUBMESH" ) )
            {
                // SubMesh (change component properties, as the meshes should already be loaded)
                SceneGraphNode* subMesh = parent->findChild( _ID( sceneNode.name.c_str() ), false, true );
                if ( subMesh != nullptr )
                {
                    subMesh->loadFromXML( nodeState );
                    crtNode = loadedNode = subMesh;
                }
            }
            else
            {
                loadedNode = addNodeFromXML( sceneNode, parent, nodeState, xmlLoadPath );
                // Older scenes saved the sky's own geometry node
                if ( loadedNode != nullptr && ( captured || sceneNode.typeHash != _ID( "SKY" ) ) )
                {
                    crtNode = loadedNode;
                }
            }
        }

        if ( captured && loadedNode == nullptr )
        {
            return nullptr; // Its children stay out with it
        }

        const U32 childCount = to_U32( sceneNode.children.size() );
        if ( childCount > 0u && crtNode->getNode().type() == SceneNodeType::TYPE_MESH )
        {
            // Wait before dispatching siblings: waiting submesh tasks must not recursively steal each other.
            WAIT_FOR_CONDITION( crtNode->getNode().getState() == ResourceState::RES_LOADED ||
                                crtNode->getNode().getState() == ResourceState::RES_LOAD_FAILED );
            DIVIDE_ASSERT( crtNode->getNode().getState() == ResourceState::RES_LOADED,
                           "Cannot restore submeshes of a failed mesh resource!" );
        }
        // Children's files were saved under this node's saved location. A node moved up because its generated parent is missing
        // keeps that location for its whole subtree. Nodes that load into their parent (crtNode == parent) pass the parent's on
        const NodeSaveLocation& childrenParentLocation = crtNode != parent ? location : parentLocation;
        if ( childCount == 1u || captured ||
             (childCount > 1u && eastl::any_of( sceneNode.children.begin(), sceneNode.children.end(),
                 []( const XML::SceneNode& node ) { return node.typeHash == _ID( "SUBMESH" ); } )) )
        {
            // Synchronous material loads can contend on shared textures; do not enqueue sibling waiters.
            for ( U32 i = 0u; i < childCount; ++i )
            {
                loadAsset( sceneNode.children[i], crtNode, childrenParentLocation, XMLChildLoadPath( xmlLoadPath, i ) );
            }
        }
        else if ( childCount > 1u )
        {
            ParallelForDescriptor descriptor = {};
            descriptor._iterCount = childCount;
            descriptor._partitionSize = 3u;
            descriptor._priority = TaskPriority::HIGH;
            Parallel_For( _context.taskPool( TaskPoolType::ASSET_LOADER ), descriptor, [this, &sceneNode, &crtNode, &childrenParentLocation, xmlLoadPath]( const U32 start, const U32 end )
            {
                for ( U32 i = start; i < end; ++i )
                {
                    loadAsset( sceneNode.children[i], crtNode, childrenParentLocation, XMLChildLoadPath( xmlLoadPath, i ) );
                }
            });
        }
        return loadedNode;
    }

    SceneGraphNode* Scene::addParticleEmitter( const std::string_view name,
                                              std::shared_ptr<ParticleData> data,
                                              SceneGraphNode* parentNode,
                                              const ParticleEmitterSettings* settings,
                                              const SceneGraphNodeDescriptor* nodeDescriptor,
                                              const U64 xmlLoadPath )
    {
        DIVIDE_ASSERT( !name.empty(),
                      "Scene::addParticleEmitter error: invalid name specified!" );

        fixed_vector<std::string_view, 16, true> ancestorNames;
        for ( const SceneGraphNode* node = parentNode; node != nullptr; node = node->parent() )
        {
            ancestorNames.emplace_back( node->name().c_str() );
        }

        Handle<ParticleEmitter> emitter = INVALID_HANDLE<ParticleEmitter>;
        const Str<256> resourceName = ReserveParticleEmitterName( name,
                                                                  ParticleEmitterIdentityHash( name, { ancestorNames.data(), ancestorNames.size() }, xmlLoadPath ),
                                                                  [this, &emitter]( const std::string_view candidate )
        {
            ResourceDescriptor<ParticleEmitter> particleEmitter( candidate );
            particleEmitter.waitForReady( true );
            bool wasInCache = false;
            Handle<ParticleEmitter> handle = CreateResource( particleEmitter, wasInCache, _loadingTasks );
            if ( wasInCache )
            {
                DestroyResource( handle );
                return false;
            }
            emitter = handle;
            return true;
        });

        if ( resourceName.empty() || emitter == INVALID_HANDLE<ParticleEmitter> )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_ADDPARTICLEEMITTER_NO_FREE_RESOURCE_NAME" ), name );
            return nullptr;
        }

        WAIT_FOR_CONDITION(Get(emitter)->getState() == ResourceState::RES_LOADED);
        ParticleEmitter* particle = Get(emitter);
        if (settings != nullptr)
        {
            if (!particle->applySettings(*settings) || !particle->applyPendingSettings())
            {
                DestroyResource(emitter);
                return nullptr;
            }
        }

        if (data != nullptr)
        {
            if (settings != nullptr && settings->_capacity != data->totalCount())
            {
                DestroyResource(emitter);
                return nullptr;
            }
            if (!particle->initData(data))
            {
                DestroyResource(emitter);
                return nullptr;
            }
        }

        SceneGraphNodeDescriptor particleNodeDescriptor;
        if (nodeDescriptor != nullptr)
        {
            particleNodeDescriptor = *nodeDescriptor;
        }
        particleNodeDescriptor._name = name;
        particleNodeDescriptor._nodeHandle = FromHandle(emitter);
        if (nodeDescriptor == nullptr)
        {
            particleNodeDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
        }
        particleNodeDescriptor._componentMask |= to_base( ComponentType::TRANSFORM ) |
                                                 to_base( ComponentType::BOUNDS ) |
                                                 to_base( ComponentType::RENDERING ) |
                                                 to_base( ComponentType::SELECTION );
        particleNodeDescriptor._componentMask &= ~to_base( ComponentType::NETWORKING );

        return parentNode->addChildNode( particleNodeDescriptor );
    }

    SceneGraphNode* Scene::addParticleEmitter(const std::string_view name,
                                             const ParticleEmitterSettings& settings,
                                             SceneGraphNode* parentNode,
                                             const SceneGraphNodeDescriptor* nodeDescriptor,
                                             const U64 xmlLoadPath)
    {
        if (!ValidateParticleEmitterSettings(settings))
        {
            Console::errorfn(LOCALE_STR( "ERROR_SCENE_INVALID_PARTICLE_SETTINGS" ), name);
            return nullptr;
        }
        return addParticleEmitter(name, std::shared_ptr<ParticleData>{}, parentNode, &settings, nodeDescriptor, xmlLoadPath);
    }

    SceneGraphNode* Scene::addTerrain( SceneGraphNode* parentNode, const XML::Node& pt, const Str<64>& nodeName )
    {
        Console::printfn( LOCALE_STR( "XML_LOAD_TERRAIN" ), nodeName.c_str() );

        const auto descriptor = TerrainResourceDescriptor( pt, nodeName.c_str(), 0u );
        if ( !descriptor )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_TERRAIN_NOT_LOADED" ), nodeName );
            return nullptr;
        }

        Handle<Terrain> terrain = CreateResource( *descriptor, _loadingTasks );
        // The editor may still be loading the same terrain in the background
        if ( !WaitForLoad( terrain, _context.taskPool( TaskPoolType::ASSET_LOADER ) ) )
        {
            DestroyResource( terrain );
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_TERRAIN_NOT_LOADED" ), nodeName );
            return nullptr;
        }
        Get( terrain )->loadFromXML( pt );

        SceneGraphNodeDescriptor terrainNodeDescriptor;
        terrainNodeDescriptor._name = nodeName;
        terrainNodeDescriptor._nodeHandle = FromHandle( terrain );
        terrainNodeDescriptor._usageContext = NodeUsageContext::NODE_STATIC;
        terrainNodeDescriptor._persistOnReset = true;
        terrainNodeDescriptor._componentMask = to_base( ComponentType::NAVIGATION ) |
                                               to_base( ComponentType::TRANSFORM ) |
                                               to_base( ComponentType::RIGID_BODY ) |
                                               to_base( ComponentType::BOUNDS ) |
                                               to_base( ComponentType::RENDERING ) |
                                               to_base( ComponentType::NETWORKING );

        SceneGraphNode* terrainTemp = parentNode->addChildNode( terrainNodeDescriptor );

        NavigationComponent* nComp = terrainTemp->get<NavigationComponent>();
        nComp->navigationContext( NavigationComponent::NavigationContext::NODE_OBSTACLE );

        terrainTemp->loadFromXML( pt );

        return terrainTemp;
    }

    ResourceDescriptor<Sky> Scene::makeSkyDescriptor( const SceneGraphNode& parentNode, const Str<64>& nodeName ) const
    {
        ResourceDescriptor<Sky> skyDescriptor( Util::StringFormat( "Sky_{}_{}_{}", resourceName().c_str(), parentNode.getGUID(), nodeName.c_str() ) );

        //ToDo: Double check that this diameter is correct, otherwise fall back to default of "2"
        skyDescriptor.ID( to_U32( std::floor( _loadCameraFarPlane * 2 ) ) );

        return skyDescriptor;
    }

    SceneGraphNode* Scene::addSky( SceneGraphNode* parentNode, const XML::Node& pt, const Str<64>& nodeName )
    {
        const Handle<Sky> handle = CreateResource( makeSkyDescriptor( *parentNode, nodeName ), _loadingTasks );
        ResourcePtr<Sky> skyItem = Get(handle);
        skyItem->loadFromXML( pt );

        SceneGraphNodeDescriptor skyNodeDescriptor;
        skyNodeDescriptor._nodeHandle = FromHandle( handle );
        skyNodeDescriptor._name = nodeName;
        skyNodeDescriptor._usageContext = NodeUsageContext::NODE_STATIC;
        skyNodeDescriptor._persistOnReset = true;
        skyNodeDescriptor._componentMask = to_base( ComponentType::TRANSFORM ) |
                                           to_base( ComponentType::BOUNDS ) |
                                           to_base( ComponentType::RENDERING ) |
                                           to_base( ComponentType::NETWORKING );

        SceneGraphNode* skyNode = parentNode->addChildNode( skyNodeDescriptor );
        skyNode->setFlag( SceneGraphNode::Flags::VISIBILITY_LOCKED );
        skyNode->loadFromXML( pt );
        skyNode->get<BoundsComponent>()->collisionsEnabled( false );

        return skyNode;
    }

    SceneGraphNode* Scene::addWater( SceneGraphNode* parentNode, const XML::Node& pt, const Str<64>& nodeName, const U64 xmlLoadPath )
    {
        ResourceDescriptor<WaterPlane> waterDescriptor( Util::StringFormat( "Water_{}_{}_{}_{:016x}",
                                                                            resourceName().c_str(),
                                                                            parentNode->getGUID(),
                                                                            nodeName.c_str(),
                                                                            xmlLoadPath ) );
        Handle<WaterPlane> water = CreateResource( waterDescriptor, _loadingTasks );
        Get(water)->loadFromXML( pt );

        SceneGraphNodeDescriptor waterNodeDescriptor;
        waterNodeDescriptor._name = nodeName;
        waterNodeDescriptor._nodeHandle = FromHandle( water );
        waterNodeDescriptor._usageContext = NodeUsageContext::NODE_STATIC;
        waterNodeDescriptor._persistOnReset = true;
        waterNodeDescriptor._componentMask = to_base( ComponentType::NAVIGATION ) |
                                             to_base( ComponentType::TRANSFORM ) |
                                             to_base( ComponentType::RIGID_BODY ) |
                                             to_base( ComponentType::BOUNDS ) |
                                             to_base( ComponentType::RENDERING ) |
                                             to_base( ComponentType::NETWORKING );


        SceneGraphNode* waterNode = parentNode->addChildNode( waterNodeDescriptor );
        waterNode->loadFromXML( pt );
        return waterNode;
    }

    SceneGraphNode* Scene::addInfPlane( SceneGraphNode* parentNode, const XML::Node& pt, const Str<64>& nodeName )
    {
        ResourceDescriptor<InfinitePlane> planeDescriptor( ("InfPlane_" + nodeName).c_str() );

        const U32 cameraFarPlane = to_U32( _loadCameraFarPlane );
        planeDescriptor.data().set( cameraFarPlane, cameraFarPlane, 0u );
        Handle<InfinitePlane> planeItem = CreateResource( planeDescriptor, _loadingTasks );
        Get(planeItem)->loadFromXML( pt );

        DIVIDE_ASSERT( planeItem != INVALID_HANDLE<InfinitePlane>, "Scene::addInfPlane error: Could not create infinite plane resource!" );

        SceneGraphNodeDescriptor planeNodeDescriptor;
        planeNodeDescriptor._nodeHandle = FromHandle( planeItem );
        planeNodeDescriptor._name = nodeName;
        planeNodeDescriptor._usageContext = NodeUsageContext::NODE_STATIC;
        planeNodeDescriptor._persistOnReset = true;
        planeNodeDescriptor._componentMask = to_base( ComponentType::TRANSFORM ) |
                                             to_base( ComponentType::BOUNDS ) |
                                             to_base( ComponentType::RENDERING );

        SceneGraphNode* ret = parentNode->addChildNode( planeNodeDescriptor );
        ret->loadFromXML( pt );
        return ret;
    }

    U16 Scene::registerInputActions()
    {
        _input->flushCache();

        const auto none = []( [[maybe_unused]] const InputParams params) noexcept {};

        const auto deleteSelection = [this]( const InputParams params )
        {
            const PlayerIndex idx = getPlayerIndexForDevice( params._deviceType, params._deviceIndex );
            const Selections& playerSelections = _currentSelection[idx];
            // onNodeDestroy clears successful removals from the selection.
            for ( U8 i = 0u; i < playerSelections._selectionCount; ++i )
            {
                _sceneGraph->removeNode( playerSelections._selections[i] );
            }
        };

        const auto increaseCameraSpeed = [this]( const InputParams params )
        {
            Camera* cam = displayCamera( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) );
            if ( cam != nullptr &&
                 cam->mode() != Camera::Mode::STATIC &&
                 cam->mode() != Camera::Mode::SCRIPTED )
            {
                if ( cam->speedFactor().move < Camera::MAX_CAMERA_MOVE_SPEED )
                {
                    cam->speedFactor().move += 1.f;
                }
                if ( cam->speedFactor().turn < Camera::MAX_CAMERA_TURN_SPEED )
                {
                    cam->speedFactor().turn += 1.f;
                }
            }
        };

        const auto decreaseCameraSpeed = [this]( const InputParams params )
        {
            Camera* cam = displayCamera( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) );
            if ( cam != nullptr &&
                 cam->mode() != Camera::Mode::STATIC &&
                 cam->mode() != Camera::Mode::SCRIPTED )
            {
                if ( cam->speedFactor().move > 1.f )
                {
                    cam->speedFactor().move -= 1.f;
                }
                if ( cam->speedFactor().turn > 1.f )
                {
                    cam->speedFactor().turn -= 1.f;
                }
            }
        };

        const auto increaseResolution = [this]( [[maybe_unused]] const InputParams params )
        {
            _context.app().windowManager().increaseResolution();
        };
        const auto decreaseResolution = [this]( [[maybe_unused]] const InputParams params )
        {
            _context.app().windowManager().decreaseResolution();
        };

        const auto moveForward = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveFB.push( {255u, MoveDirection::POSITIVE} );
        };

        const auto moveBackwards = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveFB.push( {255u, MoveDirection::NEGATIVE} );
        };

        const auto stopMoveFWDBCK = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveFB.push( {255u, MoveDirection::NONE});
        };

        const auto strafeLeft = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveLR.push( {255u, MoveDirection::NEGATIVE} );
        };

        const auto strafeRight = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveLR.push( {255u, MoveDirection::POSITIVE} );
        };

        const auto stopStrafeLeftRight = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveLR.push( {255u, MoveDirection::NONE} );
        };

        const auto rollCCW = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._roll.push( {255u, MoveDirection::NEGATIVE} );
        };

        const auto rollCW = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._roll.push( {255u, MoveDirection::POSITIVE} );
        };

        const auto stopRollCCWCW = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._roll.push( {255u, MoveDirection::NONE} );
        };

        const auto turnLeft = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._angleLR.push( {255u, MoveDirection::NEGATIVE} );
        };

        const auto turnRight = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._angleLR.push( {255u, MoveDirection::POSITIVE} );
        };

        const auto stopTurnLeftRight = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._angleLR.push( {255u, MoveDirection::NONE} );
        };

        const auto turnUp = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._angleUD.push( {255u, MoveDirection::NEGATIVE} );
        };

        const auto turnDown = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._angleUD.push( {255u, MoveDirection::POSITIVE} );
        };

        const auto stopTurnUpDown = [this]( const InputParams params )
        {
            state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._angleUD.push( {255u, MoveDirection::NONE} );
        };

        const auto togglePauseState = [this]( [[maybe_unused]] const InputParams params )
        {
            _context.kernel().togglePause();
        };

        const auto takeScreenShot = [this]( [[maybe_unused]] const InputParams params )
        {
            state()->screenshotRequestQueued(true);
        };

        const auto toggleFullScreen = [this]( [[maybe_unused]] const InputParams params )
        {
            _context.app().windowManager().toggleFullScreen();
        };

        const auto lockCameraToMouse = [this]( const InputParams  params )
        {
            const PlayerIndex idx = getPlayerIndexForDevice( params._deviceType, params._deviceIndex );
            if ( physicsToolsOwnMouse( idx ) )
            {
                if ( !_physicsPlayTools->simulationPaused() )
                {
                    _physicsPlayTools->player( idx ).poke( int2( params._coords.x, params._coords.y ) );
                }
                return;
            }
            if ( !lockCameraToPlayerMouse( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ), true ) )
            {
                NOP();
            }
        };
        const auto releaseCameraFromMouse = [this]( const InputParams  params )
        {
            if ( !lockCameraToPlayerMouse( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ), false ) )
            {
                NOP();
            }
        };

        const auto shutdown = [this]( [[maybe_unused]] const InputParams params ) noexcept
        {
            _context.app().RequestShutdown(false);
        };

        const auto povNavigation = [this]( const InputParams params )
        {
            if ( params._povMask & to_base( Input::JoystickPovDirection::UP ) )
            {
                state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveFB.push( {255u, MoveDirection::POSITIVE} );
            }
            if ( params._povMask & to_base( Input::JoystickPovDirection::DOWN ) )
            {
                state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveFB.push( { 255u, MoveDirection::NEGATIVE} );
            }
            if ( params._povMask & to_base( Input::JoystickPovDirection::RIGHT ) )
            {
                state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveLR.push( { 255u, MoveDirection::POSITIVE} );
            }
            if ( params._povMask & to_base( Input::JoystickPovDirection::LEFT ) )
            {
                state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveLR.push( { 255u, MoveDirection::NEGATIVE} );
            }
            if ( params._povMask == to_base( Input::JoystickPovDirection::CENTERED ) )
            {
                state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveLR.push( { 255u, MoveDirection::NONE } );
                state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) )._moveFB.push( { 255u, MoveDirection::NONE } );
            }
        };

        const auto axisNavigation = [this]( const InputParams params )
        {
            const I16 value    = params._signedData[0];
            const I16 deadZone = params._signedData[1];
            SceneStatePerPlayer& player = state()->playerState( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) );

            // A stick reports right and down as positive
            switch ( params._elementIndex )
            {
                case SDL_GAMEPAD_AXIS_LEFTX:  player._moveLR.push( AxisMoveRequest( value, deadZone, MoveDirection::POSITIVE ) );  break;
                case SDL_GAMEPAD_AXIS_LEFTY:  player._moveFB.push( AxisMoveRequest( value, deadZone, MoveDirection::NEGATIVE ) );  break;
                case SDL_GAMEPAD_AXIS_RIGHTX: player._angleLR.push( AxisMoveRequest( value, deadZone, MoveDirection::POSITIVE ) ); break;
                case SDL_GAMEPAD_AXIS_RIGHTY: player._angleUD.push( AxisMoveRequest( value, deadZone, MoveDirection::POSITIVE ) ); break;
                default: break; // Triggers do not navigate
            }
        };

        const auto ballNavigation = []( const InputParams params )
        {
            const U8 axis = params._elementIndex;
            const I16 relX = params._signedData[0];
            const I16 relY = params._signedData[1];
            Console::d_printfn(LOCALE_STR( "LOG_SCENE_JOYSTICK_BALL_MOVED_AXIS_X_Y" ), axis, relX, relY ); 
        };
        const auto toggleDebugInterface = [this]( [[maybe_unused]] const InputParams params ) noexcept
        {
            _context.debug().enabled( !_context.debug().enabled() );
        };

        const auto toggleEditor = [this]( [[maybe_unused]] const InputParams params )
        {
            if constexpr( Config::Build::ENABLE_EDITOR )
            {
                _context.editor().toggle( !_context.editor().running() );
            }
        };

        const auto toggleConsole = [this]( [[maybe_unused]] const InputParams params )
        {
            if constexpr( Config::Build::ENABLE_EDITOR )
            {
                const bool isKey = params._deviceType == Input::InputDeviceType::KEYBOARD;
                _context.gui().getConsole().toggle( isKey ? static_cast<Input::KeyCode>( params._elementIndex ) : Input::KeyCode::KC_UNASSIGNED );
            }
        };

        const auto dragSelectBegin = [this]( const InputParams params )
        {
            const PlayerIndex idx = getPlayerIndexForDevice( params._deviceType, params._deviceIndex );
            if ( physicsToolsOwnMouse( idx ) )
            {
                _physicsPlayTools->player( idx ).pressGrab( int2( params._coords.x, params._coords.y ) );
                return;
            }
            beginDragSelection( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ), int2( params._coords.x, params._coords.y ) );
        };
        const auto dragSelectEnd = [this]( const InputParams params )
        {
            const PlayerIndex idx = getPlayerIndexForDevice( params._deviceType, params._deviceIndex );
            if ( _physicsPlayTools->player( idx ).ownsMouse() && !_dragSelectData[idx]._isDragging )
            {
                _physicsPlayTools->player( idx ).releaseGrab();
                return;
            }
            if ( endDragSelection( idx, true ) )
            {
                onSelectionGestureComplete( idx, _dragSelectData[idx]._simulationPaused );
            }
        };

        const auto physicsToolsToggle = [this]( const InputParams params )
        {
            if ( physicsToolsAvailable() )
            {
                const PlayerIndex idx = getPlayerIndexForDevice( params._deviceType, params._deviceIndex );
                PhysicsPlayTools::PlayerState& player = _physicsPlayTools->player( idx );
                player.toggleEnabled();
                if ( player._enabled && !lockCameraToPlayerMouse( idx, false ) )
                {
                    NOP();
                }
            }
        };
        const auto physicsToolsToggleMode = [this]( const InputParams params )
        {
            if ( physicsToolsAvailable() )
            {
                _physicsPlayTools->player( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) ).toggleMode();
            }
        };
        const auto physicsToolsSpawn = [this]( const InputParams params, const PhysicsPlayTools::SpawnShape shape )
        {
            if ( physicsToolsCanSpawn() )
            {
                _physicsPlayTools->player( getPlayerIndexForDevice( params._deviceType, params._deviceIndex ) ).requestSpawn( shape );
            }
        };
        const auto physicsToolsSpawnBox = [physicsToolsSpawn]( const InputParams params )
        {
            physicsToolsSpawn( params, PhysicsPlayTools::SpawnShape::BOX );
        };
        const auto physicsToolsSpawnBall = [physicsToolsSpawn]( const InputParams params )
        {
            physicsToolsSpawn( params, PhysicsPlayTools::SpawnShape::BALL );
        };
        const auto physicsToolsSpawnGrenade = [physicsToolsSpawn]( const InputParams params )
        {
            physicsToolsSpawn( params, PhysicsPlayTools::SpawnShape::GRENADE );
        };

        InputActionList& actions = _input->actionList();
        bool ret = true;
        U16 actionID = 0;
        ret = actions.registerInputAction( actionID++, none ) && ret;                   // 0
        ret = actions.registerInputAction( actionID++, deleteSelection ) && ret;        // 1
        ret = actions.registerInputAction( actionID++, increaseCameraSpeed ) && ret;    // 2
        ret = actions.registerInputAction( actionID++, decreaseCameraSpeed ) && ret;    // 3
        ret = actions.registerInputAction( actionID++, increaseResolution ) && ret;     // 4
        ret = actions.registerInputAction( actionID++, decreaseResolution ) && ret;     // 5
        ret = actions.registerInputAction( actionID++, moveForward ) && ret;            // 6
        ret = actions.registerInputAction( actionID++, moveBackwards ) && ret;          // 7
        ret = actions.registerInputAction( actionID++, stopMoveFWDBCK ) && ret;         // 8
        ret = actions.registerInputAction( actionID++, strafeLeft ) && ret;             // 9
        ret = actions.registerInputAction( actionID++, strafeRight ) && ret;            // 10
        ret = actions.registerInputAction( actionID++, stopStrafeLeftRight ) && ret;    // 11
        ret = actions.registerInputAction( actionID++, rollCCW ) && ret;                // 12
        ret = actions.registerInputAction( actionID++, rollCW ) && ret;                 // 13
        ret = actions.registerInputAction( actionID++, stopRollCCWCW ) && ret;          // 14
        ret = actions.registerInputAction( actionID++, turnLeft ) && ret;               // 15
        ret = actions.registerInputAction( actionID++, turnRight ) && ret;              // 16
        ret = actions.registerInputAction( actionID++, stopTurnLeftRight ) && ret;      // 17
        ret = actions.registerInputAction( actionID++, turnUp ) && ret;                 // 18
        ret = actions.registerInputAction( actionID++, turnDown ) && ret;               // 19
        ret = actions.registerInputAction( actionID++, stopTurnUpDown ) && ret;         // 20
        ret = actions.registerInputAction( actionID++, togglePauseState ) && ret;       // 21
        ret = actions.registerInputAction( actionID++, takeScreenShot ) && ret;         // 22
        ret = actions.registerInputAction( actionID++, toggleFullScreen ) && ret;       // 23
        ret = actions.registerInputAction( actionID++, none ) && ret;                   // 24
        ret = actions.registerInputAction( actionID++, lockCameraToMouse ) && ret;      // 25
        ret = actions.registerInputAction( actionID++, releaseCameraFromMouse ) && ret; // 26
        ret = actions.registerInputAction( actionID++, shutdown ) && ret;               // 27
        ret = actions.registerInputAction( actionID++, povNavigation ) && ret;          // 28
        ret = actions.registerInputAction( actionID++, axisNavigation ) && ret;         // 29
        ret = actions.registerInputAction( actionID++, ballNavigation ) && ret;         // 30
        ret = actions.registerInputAction( actionID++, toggleDebugInterface ) && ret;   // 31
        ret = actions.registerInputAction( actionID++, toggleEditor ) && ret;           // 32
        ret = actions.registerInputAction( actionID++, toggleConsole ) && ret;          // 33
        ret = actions.registerInputAction( actionID++, dragSelectBegin ) && ret;        // 34
        ret = actions.registerInputAction( actionID++, dragSelectEnd ) && ret;          // 35
        ret = actions.registerInputAction( actionID++, physicsToolsToggle ) && ret;       // 36
        ret = actions.registerInputAction( actionID++, physicsToolsToggleMode ) && ret;   // 37
        ret = actions.registerInputAction( actionID++, physicsToolsSpawnBox ) && ret;     // 38
        ret = actions.registerInputAction( actionID++, physicsToolsSpawnBall ) && ret;    // 39
        ret = actions.registerInputAction( actionID++, physicsToolsSpawnGrenade ) && ret; // 40

        DIVIDE_ASSERT( ret );

        return actionID;
    }

    // Unlock releases relative mode on the window recorded at lock time: by then focus may be gone or elsewhere.
    bool Scene::lockCameraToPlayerMouse( const PlayerIndex index, const bool lockState, const CameraUnlockCursor unlockCursor ) noexcept
    {
        const CameraLookLock::Transition transition = _cameraLookLock.setLocked( index, lockState );
        if ( transition == CameraLookLock::Transition::NONE )
        {
            return false;
        }

        if ( !lockState )
        {
            state()->playerState( index ).resetMoveDirections();
        }

        WindowManager& windowManager = _context.app().windowManager();
        if ( transition == CameraLookLock::Transition::FIRST_LOCK )
        {
            const DisplayWindow* window = windowManager.getFocusedWindow();
            if ( window == nullptr )
            {
                window = windowManager.mainWindow();
            }

            _cameraLookWindowID = window != nullptr ? window->windowID() : 0u;
            _cameraLookCursorRestorePos = WindowManager::GetGlobalCursorPosition();
            WindowManager::ToggleRelativeMouseMode( window, true );
        }
        else if ( transition == CameraLookLock::Transition::LAST_UNLOCK )
        {
            WindowManager::ToggleRelativeMouseMode( windowManager.getWindowByID( _cameraLookWindowID ), false );
            _cameraLookWindowID = 0u;

            if ( unlockCursor == CameraUnlockCursor::RESTORE_LOOK_START )
            {
                WindowManager::SetGlobalCursorPosition( _cameraLookCursorRestorePos.x, _cameraLookCursorRestorePos.y );
            }
        }

        return true;
    }

    // Walk every local-player index, not only existing Player objects: input can lock a free slot
    // when a second mouse maps there before a Player is created for it.
    void Scene::unlockAllCameraLook( const CameraUnlockCursor unlockCursor ) noexcept
    {
        for ( PlayerIndex idx = 0u; idx < Config::MAX_LOCAL_PLAYER_COUNT; ++idx )
        {
            if ( _cameraLookLock.isLocked( idx ) )
            {
                lockCameraToPlayerMouse( idx, false, unlockCursor );
            }
        }
    }

    bool Scene::load()
    {
        _sceneGraph->load();

        if ( !loadXML() )
        {
            return false;
        }

        const bool errorState = false;

        setState( ResourceState::RES_LOADING );

        SceneGraphNode* rootNode = _sceneGraph->getRoot();
        vector<XML::SceneNode>& rootChildren = _xmlSceneGraphRootNode.children;
        const size_t childCount = rootChildren.size();

        ParallelForDescriptor descriptor = {};
        descriptor._iterCount = to_U32( childCount );
        // One root child per task, so heavy assets such as terrain and large meshes never share a task and load in sequence
        descriptor._partitionSize = 1u;
        descriptor._priority = TaskPriority::HIGH;
        const NodeSaveLocation rootLocation = rootNode->saveLocation();
        Parallel_For( _context.taskPool( TaskPoolType::ASSET_LOADER ), descriptor, [this, &rootNode, &rootChildren, &rootLocation]( const U32 start, const U32 end )
        {
            for ( U32 i = start; i < end; ++i )
            {
                loadAsset( rootChildren[i], rootNode, rootLocation, XMLChildLoadPath( 0u, i ) );
            }
        });

        // A node without its file is left out of the scene. Skies with the same name share their settings, so use a name that no other node has
        const bool namesSky = std::ranges::any_of( rootChildren, []( const XML::SceneNode& entry ) { return entry.typeHash == _ID( "SKY" ); } );
        if ( namesSky && sceneGraph()->getNodesByType( SceneNodeType::TYPE_SKY ).empty() )
        {
            Console::warnfn( LOCALE_STR( "WARN_SCENE_NO_SKY" ), resourceName().c_str() );
            addSky( rootNode, {}, Util::StringFormat<Str<64>>( "Sky_{:016x}", _ID( resourceName().c_str() ) ) )->changeUsageContext( NodeUsageContext::NODE_STATIC );
        }

        // A loader thread runs queued tasks while it waits. The main thread services task completion callbacks instead.
        TaskPool& assetLoaderPool = _context.taskPool( TaskPoolType::ASSET_LOADER );
        while ( _loadingTasks.load() != 0u )
        {
            PlatformContextIdleCall();
            if ( !Runtime::isMainThread() && assetLoaderPool.threadWaiting() )
            {
                continue;
            }
            std::this_thread::yield();
        }

        linkSkyAndSun();

        if ( errorState )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_LOAD" ), "scene load function" );
            return false;
        }

        loadComplete( true );
        [[maybe_unused]] const U16 lastActionID = registerInputActions();

        XML::loadDefaultKeyBindings( Paths::g_xmlDataLocation / "KeyBindings.xml", this );

        return postLoad();
    }

    bool Scene::unload()
    {
        _simulationBaseline.releaseMemory();
        _simulationResetPending = false;
        _simulationBeginPending = false;

        _aiManager->stop();
        WAIT_FOR_CONDITION( !_aiManager->running() );
        _aiManager->destroy();

        U32 totalLoadingTasks = _loadingTasks.load();
        while ( totalLoadingTasks > 0 )
        {
            const U32 actualTasks = _loadingTasks.load();
            if ( totalLoadingTasks != actualTasks )
            {
                totalLoadingTasks = actualTasks;
            }
            std::this_thread::yield();
        }

        clearTasks();

        // Every pending load has finished, so no handle is in flight. Playlists drop their copies before the release.
        releaseMusic();

        for ( const size_t idx : _selectionCallbackIndices )
        {
            _parent.parent().removeSelectionCallback( idx );
        }
        _selectionCallbackIndices.clear();

        _context.pfx().destroyPhysicsScene( *this );

        _xmlSceneGraphRootNode = {};
        _sceneGraph->unload();

        {
            LockGuard<Mutex> w_lock( _dirtyNodeEventLock );
            _dirtyNodeEvents.clear();
        }
        resetWaterBodySlots();
        _waterBodiesDirty = true;
        _vegetationFinalizeDirty = true;

        loadComplete( false );
        DIVIDE_ASSERT( playerCount() == 0u );
        for ( const Player_ptr& player : _scenePlayers )
        {
            DIVIDE_ASSERT( player == nullptr );
        }

        return true;
    }

    bool Scene::postLoad()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        _sceneGraph->postLoad();

        // Every node has loaded, so the components name every definition the scene starts with
        if ( DecalSystem* decals = _sceneGraph->GetECSEngine().GetSystemManager()->GetSystem<DecalSystem>() )
        {
            vector<Str<64>> definitionNames;
            decals->collectDefinitionNames( definitionNames );
            collectRuntimeDecalDefinitions( definitionNames );
            _decalPool->loadDefinitions( definitionNames );
            if constexpr ( Config::Build::ENABLE_EDITOR )
            {
                decals->prepareDefinitionPicker();
            }
        }

        return _context.pfx().initPhysicsScene( *this );
    }

    void Scene::prepareLoadMainThread()
    {
        DIVIDE_ASSERT( Runtime::isMainThread() );

        // The main thread also changes this camera (resolution changes), so a loader thread must neither write nor read it
        Camera* baseCamera = Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT );
        const Angle::DEGREES_F hFoV = _context.config().runtime.horizontalFOV;
        const Angle::DEGREES_F vFoV = Angle::to_VerticalFoV( hFoV, to_D64( baseCamera->snapshot()._aspectRatio ) );
        baseCamera->setProjection( vFoV, { Camera::s_minNearZ, _context.config().runtime.cameraViewDistance } );
        baseCamera->speedFactor().move = Camera::DEFAULT_CAMERA_MOVE_SPEED;
        baseCamera->speedFactor().turn = Camera::DEFAULT_CAMERA_TURN_SPEED;
        baseCamera->updateLookAt();
        _loadCameraFarPlane = baseCamera->snapshot()._zPlanes.max;
    }

    void Scene::postLoadMainThread()
    {
        DIVIDE_ASSERT( Runtime::isMainThread() );
        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            // Reserve while loading, so Play and Stop do not allocate
            _simulationBaseline.reserve( _sceneGraph->getTotalNodeCount() + 64u );
        }
        setState( ResourceState::RES_LOADED );
    }

    string Scene::GetPlayerSGNName( const PlayerIndex idx )
    {
        return Util::StringFormat( g_defaultPlayerName, idx + 1 );
    }

    void Scene::currentPlayerPass( const PlayerIndex idx )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        //ToDo: These don't necessarily need to match -Ionut
        updateCameraControls( idx );
        state()->renderState().renderPass( idx );
        state()->playerPass( idx );
        updatePlayerCamera( idx );

        Camera* view = displayCamera( idx );
        view->updateLookAt();
        state()->playerState( idx ).cameraUnderwater( checkCameraUnderwater( *view ) );

        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            Editor& editor = _context.editor();
            if ( idx == _parent.parent().playerSlot( 0u ) )
            {
                editor.syncLinkedCameras( *view );
            }
            if ( editor.inEditMode() && editor.stepQueue() == 0u && editor.nodePreviewWindowVisible() )
            {
                editor.nodePreviewCamera()->updateLookAt();
            }
        }
    }

    void Scene::onSetActive()
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        // Before the ECS re-adds bodies; runs on every activation, including retained scenes that skip postLoad
        _context.pfx().applySceneSettings( state()->physicsSettings() );

        _aiManager->pauseUpdate( false );
        sceneGraph()->GetECSManager().sceneActive( true );

        input()->onSetActive();
        _context.sfx().stopMusic();
        _context.sfx().dumpPlaylists();

        for ( U32 i = 0u; i < to_base( MusicType::COUNT ); ++i )
        {
            const SceneState::MusicPlaylist& playlist = state()->music( static_cast<MusicType>(i) );
            if ( !playlist.empty() )
            {
                for ( const auto& song : playlist )
                {
                    _context.sfx().addMusic( i, song.second );
                }
            }
        }
        if ( !_context.sfx().playMusic( 0 ) )
        {
            NOP();
        }

        DIVIDE_ASSERT( playerCount() == 0 );
        addPlayerInternal( false );
    }

    bool Scene::setScreenFade( const bool toBlack, const D64 durationMS )
    {
        if ( !Runtime::isMainThread() || parent().getActiveScene() != this || parent().sceneLoadInFlight() )
        {
            return false;
        }
        return _context.gfx().getRenderer().postFX().setSceneFade( getGUID(), toBlack, durationMS );
    }

    ViewEffects* Scene::playerViewEffects( const PlayerIndex idx ) noexcept
    {
        for ( const Player_ptr& player : _scenePlayers )
        {
            if ( player != nullptr && player->index() == idx )
            {
                return &state()->playerState( idx ).viewEffects();
            }
        }
        return nullptr;
    }

    void Scene::onRemoveActive()
    {
        _decalPool->resetTransients();
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        _simulationBeginPending = false;
        if ( _simulationBaseline.active() )
        {
            applySimulationReset();
        }

        _context.gfx().getRenderer().postFX().clearSceneFade( getGUID() );
        _lightPool->releaseShadowMaps();
        _aiManager->pauseUpdate( true );
        sceneGraph()->GetECSManager().sceneActive( false );

        // Clear locks for every index before player teardown; a free slot can still hold a look bit.
        unlockAllCameraLook( CameraUnlockCursor::LEAVE_IN_PLACE );
        _physicsPlayTools->endAll();

        for ( Player_ptr& player : _scenePlayers )
        {
            if ( player != nullptr )
            {
                // The editor's gizmo points at the selected nodes, and this scene may be unloaded next
                Attorney::ProjectManagerScene::clearSelection( _parent.parent(), this, player->index() );
                Attorney::ProjectManagerScene::removePlayer( _parent.parent(), this, player->getBoundNode(), false );
                player = nullptr;
            }
        }
        // A reactivated scene starts its players from slot 0, so the adds still queued must not land later
        Attorney::ProjectManagerScene::dropQueuedPlayerAdds( _parent.parent(), this );
        _reservedPlayerSlots = 0u;

        input()->onRemoveActive();
    }

    void Scene::addPlayerInternal( const bool queue )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        // The lowest slot that holds no player and no queued add: the player count can't name it, because queued adds
        // don't count yet and a removed player leaves a gap below the players that remain
        PlayerIndex slot = 0u;
        while ( slot < Config::MAX_LOCAL_PLAYER_COUNT && ( _scenePlayers[slot] != nullptr || ( _reservedPlayerSlots & ( 1u << slot ) ) != 0u ) )
        {
            ++slot;
        }
        if ( slot == Config::MAX_LOCAL_PLAYER_COUNT )
        {
            return;
        }

        const string playerName = GetPlayerSGNName( slot );

        SceneGraphNode* playerSGN( _sceneGraph->findNode( playerName.c_str() ) );
        // The slot is free, so a node that still holds a unit is the previous player's: it stays in the graph until the end of the frame
        if ( !playerSGN || playerSGN->get<UnitComponent>()->getUnit() != nullptr )
        {
            ResourceDescriptor<TransformNode> playerDescriptor{ playerName };
            playerDescriptor.ID( slot );

            SceneGraphNode* root = _sceneGraph->getRoot();

            SceneGraphNodeDescriptor playerNodeDescriptor;
            playerNodeDescriptor._persistOnReset = true;
            playerNodeDescriptor._serialize      = false;
            playerNodeDescriptor._nodeHandle = FromHandle( CreateResource( playerDescriptor ) );
            playerNodeDescriptor._name = playerName.c_str();
            playerNodeDescriptor._usageContext = NodeUsageContext::NODE_DYNAMIC;
            playerNodeDescriptor._componentMask = to_base( ComponentType::UNIT ) |
                                                  to_base( ComponentType::TRANSFORM ) |
                                                  to_base( ComponentType::BOUNDS ) |
                                                  to_base( ComponentType::NETWORKING );
                                                  
            playerSGN = root->addChildNode( playerNodeDescriptor );
        }

        if ( queue )
        {
            _reservedPlayerSlots |= to_U8( 1u << slot );
        }
        Attorney::ProjectManagerScene::addPlayer( _parent.parent(), this, playerSGN, slot, queue );
    }

    void Scene::removePlayerInternal( const PlayerIndex idx )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        DIVIDE_ASSERT( idx < Config::MAX_LOCAL_PLAYER_COUNT);
        Player_ptr& player = _scenePlayers[getSceneIndexForPlayer( idx )];
        DIVIDE_ASSERT( player != nullptr );

        Attorney::ProjectManagerScene::removePlayer( _parent.parent(), this, player->getBoundNode(), true );
    }

    void Scene::onPlayerAdd( const Player_ptr& player )
    {
        DIVIDE_ASSERT( player != nullptr );
        state()->onPlayerAdd( player->index() );
        input()->onPlayerAdd( player->index() );
        // Mask in 8 bits: the complement of a wider mask doesn't fit the checked conversion
        const U8 slotBit = to_U8( 1u << player->index() );
        _reservedPlayerSlots &= static_cast<U8>( ~slotBit );
        ++_playerCount;
        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            _context.editor().onPlayerAdded( player->index() );
        }
    }

    void Scene::onPlayerRemove( const Player_ptr& player )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        const PlayerIndex idx = player->index();

        _physicsPlayTools->player( idx ).enable( false );
        endMouseGestures( idx );

        input()->onPlayerRemove( idx );

        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            _context.editor().onPlayerRemoved( idx, player->getBoundNode()->getGUID() );
        }

        state()->onPlayerRemove( idx );
        _sceneGraph->removeNode( player->getBoundNode()->getGUID(), true );

        DIVIDE_ASSERT( idx < Config::MAX_LOCAL_PLAYER_COUNT);
        _scenePlayers[getSceneIndexForPlayer( idx )] = nullptr;
        --_playerCount;
    }

    U8 Scene::getSceneIndexForPlayer( const PlayerIndex idx ) const
    {
        for ( U8 i = 0; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
        {
            if ( _scenePlayers[i] != nullptr && _scenePlayers[i]->index() == idx )
            {
                return i;
            }
        }

        DIVIDE_UNEXPECTED_CALL();
    }

    Player* Scene::getPlayerForIndex( const PlayerIndex idx ) const
    {
        for ( const Player_ptr& player : _scenePlayers )
        {
            if ( player != nullptr && player->index() == idx )
            {
                return player.get();
            }
        }
        return nullptr;
    }

    U8 Scene::getPlayerIndexForDevice( const Input::InputDeviceType deviceType, const U32 deviceIndex ) const
    {
        return input()->getPlayerIndexForDevice( deviceType, deviceIndex );
    }

    bool Scene::mouseMoved( const Input::MouseMoveEvent& arg )
    {
        if ( !arg._wheelEvent )
        {
            const PlayerIndex idx = getPlayerIndexForDevice( arg._deviceType, arg._deviceIndex );
            _physicsPlayTools->player( idx ).moveCursor( int2( arg.state().X.abs, arg.state().Y.abs ) );
            DragSelectData& data = _dragSelectData[idx];
            if ( data._isDragging )
            {
                data._endDragPos = vec2<U16>(arg.state().X.abs, arg.state().Y.abs);
                updateSelectionData( idx, data );
            }
            else
            {
                const bool sceneFocused = Config::Build::ENABLE_EDITOR ? !_context.editor().hasFocus() : true;
                const bool sceneHovered = Config::Build::ENABLE_EDITOR ? !_context.editor().isHovered() : true;

                if ( sceneFocused && sceneHovered && !_cameraLookLock.isLocked( idx ) )
                {
                    findHoverTarget( idx, vec2<U16>( arg.state().X.abs, arg.state().Y.abs ), data._simulationPaused );
                }
                else if ( !sceneHovered )
                {
                    clearHoverTarget( idx );
                }
            }
        }
        return false;
    }

    bool Scene::updateCameraControls( const PlayerIndex idx ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        SceneStatePerPlayer& playerState = state()->playerState( idx );
        Camera*              camera      = displayCamera( idx );
        const bool           canMove     = camera->mode() != Camera::Mode::STATIC &&
                             camera->mode() != Camera::Mode::SCRIPTED;
        const bool updated = canMove && camera->moveFromPlayerState( playerState );
        playerState.cameraUpdated( updated && camera == playerCamera( idx ) );

        if ( updated )
        {
            playerState._zoom.reset();
        }

        return updated;
    }

    void Scene::queueDirtyNodeEvent( const SceneGraphNode& node, const U8 eventMask )
    {
        const U8 dirtyMask = node.getNode().dirtyFlushMaskForEvent( eventMask );
        if ( dirtyMask == to_base( SceneNode::DirtyFlushType::NONE ) )
        {
            return;
        }

        const I64 guid = node.getGUID();
        LockGuard<Mutex> w_lock( _dirtyNodeEventLock );
        for ( DirtyNodeEvent& event : _dirtyNodeEvents )
        {
            if ( event._guid == guid )
            {
                event._eventMask |= eventMask;
                event._dirtyMask |= dirtyMask;
                return;
            }
        }

        _dirtyNodeEvents.emplace_back( DirtyNodeEvent
        {
            ._guid = guid,
            ._eventMask = eventMask,
            ._dirtyMask = dirtyMask
        } );
    }

    void Scene::resetWaterBodySlots()
    {
        _state->waterBodies().fill( WaterBodyData{} );
        _waterBodySlots.clear();
        _freeWaterBodySlots.clear();
        for ( U8 i = 0u; i < GLOBAL_WATER_BODIES_COUNT; ++i )
        {
            _freeWaterBodySlots.emplace_back( i );
        }
    }

    void Scene::rebuildWaterBodySlots()
    {
        resetWaterBodySlots();
        for ( const SceneGraphNode* node : _sceneGraph->getNodesByType( SceneNodeType::TYPE_WATER ) )
        {
            if ( node != nullptr )
            {
                upsertWaterBodySlot( *node );
            }
        }
    }

    void Scene::removeWaterBodySlot( const I64 guid )
    {
        for ( size_t i = 0u; i < _waterBodySlots.size(); ++i )
        {
            if ( _waterBodySlots[i].first == guid )
            {
                const U8 slot = _waterBodySlots[i].second;
                _state->waterBodies()[slot] = WaterBodyData{};
                _freeWaterBodySlots.emplace_back( slot );
                _waterBodySlots.erase( _waterBodySlots.begin() + to_I32( i ) );
                return;
            }
        }
    }

    void Scene::upsertWaterBodySlot( const SceneGraphNode& node )
    {
        WaterBodyData waterData{};
        if ( !node.getNode().extractWaterBodyData( &node, waterData ) )
        {
            removeWaterBodySlot( node.getGUID() );
            return;
        }

        U8 slot = GLOBAL_WATER_BODIES_COUNT;
        for ( const auto& entry : _waterBodySlots )
        {
            if ( entry.first == node.getGUID() )
            {
                slot = entry.second;
                break;
            }
        }

        if ( slot == GLOBAL_WATER_BODIES_COUNT )
        {
            if ( _freeWaterBodySlots.empty() )
            {
                return;
            }

            slot = _freeWaterBodySlots.back();
            _freeWaterBodySlots.pop_back();
            _waterBodySlots.emplace_back( node.getGUID(), slot );
        }

        _state->waterBodies()[slot] = waterData;
    }

    bool Scene::waterBodiesSettled()
    {
        if ( _state->waterBodies() != _lastWaterBodies )
        {
            _lastWaterBodies  = _state->waterBodies();
            _waterSettleTicks = WATER_SETTLE_TICKS;
            return false;
        }
        return _waterSettleTicks > 0u && --_waterSettleTicks == 0u;
    }

    void Scene::flushVegetation()
    {
        for ( SceneGraphNode* node : _sceneGraph->getNodesByType( SceneNodeType::TYPE_VEGETATION ) )
        {
            node->getNode().flushSceneData( node, *_state );
        }
        _vegetationFinalizeDirty = false;
        _lastWaterBodies         = _state->waterBodies();
        _waterSettleTicks        = 0u;
    }

    void Scene::flushDirtySceneData()
    {
        _dirtyNodeEventsPending.clear();
        {
            LockGuard<Mutex> w_lock( _dirtyNodeEventLock );
            for ( const DirtyNodeEvent& event : _dirtyNodeEvents )
            {
                _dirtyNodeEventsPending.push_back( event );
            }
            _dirtyNodeEvents.clear();
        }

        fixed_vector<I64, 256u, true> dirtyFinalizeNodes;

        if ( _waterBodiesDirty )
        {
            rebuildWaterBodySlots();
            _waterBodiesDirty = false;
        }

        for ( const DirtyNodeEvent& event : _dirtyNodeEventsPending )
        {
            if ( event._dirtyMask & to_base( SceneNode::DirtyFlushType::REBUILD_WATER_BODIES ) )
            {
                // A removed node can be back by now, so only its presence counts
                if ( const SceneGraphNode* node = _sceneGraph->findNode( event._guid ) )
                {
                    upsertWaterBodySlot( *node );
                }
                else
                {
                    removeWaterBodySlot( event._guid );
                }
            }

            if ( (event._dirtyMask & to_base( SceneNode::DirtyFlushType::FINALIZE_NODE )) &&
                 std::find( cbegin( dirtyFinalizeNodes ), cend( dirtyFinalizeNodes ), event._guid ) == cend( dirtyFinalizeNodes ) )
            {
                dirtyFinalizeNodes.emplace_back( event._guid );
            }
        }

        if ( _vegetationFinalizeDirty || waterBodiesSettled() )
        {
            flushVegetation();
        }
        else
        {
            for ( const I64 guid : dirtyFinalizeNodes )
            {
                SceneGraphNode* node = _sceneGraph->findNode( guid );
                if ( node == nullptr )
                {
                    continue;
                }

                node->getNode().flushSceneData( node, *_state );
            }
        }
    }

    void Scene::updateSceneState( const U64 deltaTimeUS, const U32 gameTimeMS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::GameLogic );

        sceneRuntimeUS( sceneRuntimeUS() + deltaTimeUS );

        _decalPool->beginStep( gameTimeMS );
        _lightPool->onSimulationTick();
        // Before game logic, so the sounds it starts are placed around the current view
        if ( const Camera* camera = playerCamera( to_U8( 0u ) ) )
        {
            _context.sfx().setListener( camera->viewMatrix() );
        }
        updateSceneStateInternal( deltaTimeUS );
        if ( physicsToolsAvailable() )
        {
            // After game logic, so a drag overrides the velocity the game wrote for a held character
            _physicsPlayTools->fixedUpdate( deltaTimeUS );
        }
        // After game logic so this tick's node edits reach the bodies, and before the ECS update so
        // write-back transforms, child transforms and bounds all resolve within this tick
        _sceneGraph->tickPhysics( deltaTimeUS );
        _sceneGraph->sceneUpdate( deltaTimeUS, *_state );
        flushDirtySceneData();
        // After the step's transforms and their events, so decals follow their nodes within the same step
        if ( DecalSystem* decals = _sceneGraph->GetECSEngine().GetSystemManager()->GetSystem<DecalSystem>() )
        {
            decals->syncToPool( *_decalPool );
            if constexpr ( Config::Build::ENABLE_EDITOR )
            {
                if ( _context.editor().running() )
                {
                    decals->drawSelectedBoxes( _context.gfx(), _context.editor().inEditMode() );
                }
            }
        }
        if ( HeatHazeSystem* heatHaze = _sceneGraph->GetECSEngine().GetSystemManager()->GetSystem<HeatHazeSystem>() )
        {
            heatHaze->gatherVolumes( _heatHazeVolumes );
        }

        _sceneGraph->updateStaticGeometryBounds();
        _aiManager->update( deltaTimeUS );
        _decalPool->finishStep( gameTimeMS );
    }

    void Scene::updateSceneStateInternal( [[maybe_unused]] const U64 deltaTimeUS )
    {
    }

    void Scene::updatePlayerCamera( [[maybe_unused]] const PlayerIndex idx )
    {
    }

    void Scene::onChangeFocus( const bool hasFocus )
    {
        if ( !hasFocus )
        {
            unlockAllCameraLook( CameraUnlockCursor::LEAVE_IN_PLACE );

            for ( const Player_ptr& player : _scenePlayers )
            {
                if ( player != nullptr )
                {
                    state()->playerState( player->index() ).resetMoveDirections();
                    endDragSelection( player->index(), false );
                    _physicsPlayTools->player( player->index() ).releaseGrab();
                    _physicsPlayTools->endPlayer( player->index() );
                }
            }
        }
        else
        {
            NOP();
        }
    }

    void Scene::registerTask( Task& taskItem, const bool start, const TaskPriority priority )
    {
        {
            LockGuard<SharedMutex> w_lock( _tasksMutex );
            _tasks.push_back( &taskItem );
        }
        if ( start )
        {
            _context.taskPool(TaskPoolType::HIGH_PRIORITY).enqueue( taskItem, priority );
        }
    }

    void Scene::clearTasks()
    {
        Console::printfn( LOCALE_STR( "STOP_SCENE_TASKS" ) );
        // Performance shouldn't be an issue here
        LockGuard<SharedMutex> w_lock( _tasksMutex );
        for ( const Task* task : _tasks )
        {
            _context.taskPool(TaskPoolType::HIGH_PRIORITY).wait( *task );
        }

        _tasks.clear();
    }

    void Scene::removeTask( const Task& task )
    {
        LockGuard<SharedMutex> w_lock( _tasksMutex );
        for ( vector<Task*>::iterator it = begin( _tasks ); it != end( _tasks ); ++it )
        {
            if ( (*it)->_globalId == task._globalId)
            {
                _context.taskPool(TaskPoolType::HIGH_PRIORITY).wait( **it );
                _tasks.erase( it );
                return;
            }
        }
    }

    void Scene::processInput( [[maybe_unused]] PlayerIndex idx, [[maybe_unused]] const U64 gameDeltaTimeUS, [[maybe_unused]] const U64 appDeltaTimeUS )
    {
    }

    void Scene::addGuiTimer( const TimerClass intervalClass, const U64 intervalUS, DELEGATE<void, U64/*elapsed time*/> cbk )
    {
        DIVIDE_EXPECTED_CALL( cbk );

        _guiTimers.emplace_back( TimerStruct
        {
            ._callbackIntervalUS = intervalUS,
            ._timerClass = intervalClass,
            ._cbk = cbk
        });
    }

    void Scene::addTaskTimer( const TimerClass intervalClass, const U64 intervalUS, DELEGATE<void, U64/*elapsed time*/> cbk )
    {
        DIVIDE_EXPECTED_CALL( cbk );

        _taskTimers.emplace_back( TimerStruct
        {
            ._callbackIntervalUS = intervalUS,
            ._timerClass = intervalClass,
            ._cbk = cbk
        });
    }

    void Scene::processInternalTimers( const U64 appDeltaUS, const U64 gameDeltaUS, vector<TimerStruct>& timers )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        eastl::for_each( begin( timers ),
                         end( timers ),
                         [appDeltaUS, gameDeltaUS]( TimerStruct& timer)
        {
            const U64 delta = timer._timerClass == TimerClass::APP_TIME ? appDeltaUS : gameDeltaUS;

            timer._internalTimer += delta;
            timer._internalTimerTotal += delta;

            if ( timer._internalTimer >= timer._callbackIntervalUS )
            {
                timer._cbk(timer._internalTimerTotal );
                timer._internalTimer = 0u;
            }

        });
    }

    void Scene::processGUI( const U64 gameDeltaTimeUS, const U64 appDeltaTimeUS )
    {
        processInternalTimers( appDeltaTimeUS, gameDeltaTimeUS, _guiTimers);
    }

    void Scene::processTasks( const U64 gameDeltaTimeUS, const U64 appDeltaTimeUS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        processInternalTimers( appDeltaTimeUS, gameDeltaTimeUS, _taskTimers );
        updateDayNight( gameDeltaTimeUS );
    }

    void Scene::updateDayNight( const U64 gameDeltaTimeUS )
    {

        if ( _dayNightData._skyInstance != nullptr )
        {
            bool updateSun = false, updateProbes = false;

            const SunClock previousClock = _dayNightData._sunClock;
            if ( _dayNightData._resetTime )
            {
                updateProbes = true;
                updateSun = true;

                _dayNightData._resetTime = false;
                _dayNightData._timeAccumulatorHour = 0.f;

                _dayNightData._sunClock.set( _dayNightData._date, _dayNightData._time );
            }

            const std::optional<D64> exactSeconds = std::exchange( _dayNightData._exactSecondsOfDay, std::nullopt );
            if ( exactSeconds.has_value() )
            {
                updateSun = _dayNightData._sunClock.follow( _dayNightData._date, *exactSeconds ) || updateSun;

                const F32 passedSeconds = to_F32( _dayNightData._sunClock.secondsSince( previousClock ) );
                _dayNightData._timeAccumulatorHour += passedSeconds;
                if ( std::abs( passedSeconds ) > Config::DayNight::CLOCK_JUMP_SECONDS )
                {
                    _dayNightData._skyInstance->redrawCloudShadows();
                }
            }
            _dayNightData._skyInstance->setCloudClock( _dayNightData._cloudSeconds );

            const bool wasReset = updateProbes;
            const F32 deltaSeconds = Time::MicrosecondsToSeconds<F32>( gameDeltaTimeUS );
            if ( !wasReset )
            {
                const F32 speedFactor = dayNightCycleEnabled() && !exactSeconds.has_value() ? _dayNightData._speedFactor : 0.f;
                const F32 addTime = speedFactor * deltaSeconds;
                // Negative factors are supported (see setDayNightCycleTimeFactor).
                _dayNightData._timeAccumulatorHour += addTime;
                updateSun = _dayNightData._sunClock.advance( addTime ) || updateSun;
            }

            // Real-time cloud drift, independent of the day/night speed factor
            const bool cloudsDriven = _dayNightData._cloudSeconds.has_value();
            if ( _dayNightData._cloudDrift._coveragePerSecond > 0.f && ( cloudsDriven || !wasReset ) )
            {
                Atmosphere atmosphere = _dayNightData._skyInstance->atmosphere();
                if ( cloudsDriven )
                {
                    atmosphere._cloudCoverage = CloudCoverageAt( _dayNightData._cloudDrift,
                                                                 *_dayNightData._cloudSeconds,
                                                                 _dayNightData._increaseWeatherScale );
                }
                else
                {
                    atmosphere._cloudCoverage = DriftCloudCoverage( atmosphere._cloudCoverage, _dayNightData._cloudDrift, _dayNightData._increaseWeatherScale, deltaSeconds );
                }
                _dayNightData._skyInstance->setAtmosphere( atmosphere );
            }

            if ( updateSun )
            {
                // Probe refresh once per simulated hour, not whenever the sun moves.
                constexpr F32 secondsPerHour = Time::Seconds<F32>( 3600.f );
                if ( std::abs( _dayNightData._timeAccumulatorHour ) >= secondsPerHour )
                {
                    _dayNightData._timeAccumulatorHour = std::fmod( _dayNightData._timeAccumulatorHour, secondsPerHour );
                    updateProbes = true;
                }

                std::tm timeOfDay = _dayNightData._sunClock.dateTime();
                _dayNightData._time._hour = to_U8( timeOfDay.tm_hour );
                _dayNightData._time._minutes = to_U8( timeOfDay.tm_min );
                if ( !exactSeconds.has_value() )
                {
                    _dayNightData._date._day = to_U8( timeOfDay.tm_mday );
                    _dayNightData._date._month = to_U8( timeOfDay.tm_mon + 1 );
                }

                const SunInfo details = _dayNightData._skyInstance->setDateTimeAndLocation( &timeOfDay, _dayNightData._location, _dayNightData._sunClock.secondFraction() );

                const Angle::DEGREES_F sunAltitude = Angle::to_DEGREES( details.altitude );
                const Angle::DEGREES_F sunAzimuth  = Angle::to_DEGREES( details.azimuth );

                const Angle::DEGREES_F twilightDegrees{ -18.f };
                const Angle::DEGREES_F sunriseAzimuth{ 70.f };
                const Angle::DEGREES_F sunsetAzimuth{ 280.f };

                const bool isNight = sunAltitude < twilightDegrees;
                const bool isTwilight = IS_IN_RANGE_INCLUSIVE( sunAltitude, twilightDegrees, Angle::DEGREES_F(0.f) );
                const bool isDawn  = isTwilight && sunAzimuth < sunriseAzimuth;
                const bool isDusk  = isTwilight && sunAzimuth > sunsetAzimuth;

                //Update sky direction
                const float3 sunPosition = _dayNightData._skyInstance->getSunPosition( _dayNightData._sunLight->range() );
                float3 sunDirection = Normalized( VECTOR3_ZERO - sunPosition );

                //Update sun/moon colour
                const FColour3 sunsetOrange{ 99.2f / 100.f, 36.9f / 100.f, 32.5f / 100.f };
                const FColour3 sunColour = DefaultColours::WHITE.rgb;
                const FColour3 moonColour = Normalized( _dayNightData._skyInstance->moonColour().rgb );

                // Dawn
                if ( isDawn )
                {
                    _dayNightData._sunLight->setDiffuseColour( Lerp( sunsetOrange, sunColour, std::abs(sunAltitude / twilightDegrees ) ) );
                }
                // Dusk
                else if ( isDusk )
                {
                    _dayNightData._sunLight->setDiffuseColour( Lerp( sunsetOrange, moonColour, std::abs( sunAltitude / twilightDegrees ) ) );
                }
                // Night
                else if ( isNight )
                {
                    _dayNightData._sunLight->setDiffuseColour( moonColour );
                }
                // Day
                else
                {
                    _dayNightData._sunLight->setDiffuseColour( sunColour );
                }
                _dayNightData._sunLight->sgn()->get<TransformComponent>()->setPosition( sunPosition );
                _dayNightData._sunLight->sgn()->get<TransformComponent>()->setDirection( sunDirection );
            }

            // Edits of the light itself. The clock's own changes of its colour wait for the next step of the sun.
            bool sunEdited = false;
            if ( const Light* sun = _dayNightData._sunLight; sun != nullptr )
            {
                const F32 intensity = _lightPool->isLit( *sun ) ? sun->intensity() : 0.f;
                const FColour3 colour = sun->getDiffuseColour();
                sunEdited = !COMPARE( intensity, _dayNightData._skyLightSunIntensity ) ||
                            (!updateSun && colour != _dayNightData._skyLightSunColour);
                _dayNightData._skyLightSunIntensity = intensity;
                _dayNightData._skyLightSunColour    = colour;
            }

            // The direction the sky is drawn with, which a rotated parent changes too
            const float3 toSun = -getSunDirection();
            if ( updateProbes || sunEdited || SkyLightOutdated( _dayNightData._skyLightSunDirection, toSun ) )
            {
                _dayNightData._skyLightSunDirection = toSun;
                SceneEnvironmentProbePool::SkyLightNeedsRefresh( true );
            }

            if ( updateProbes && _envProbePool != nullptr )
            {
                SceneEnvironmentProbePool::OnTimeOfDayChange( *_envProbePool );
            }
        }
    }

    void Scene::drawCustomUI( const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( _linesPrimitive->hasBatch() )
        {
            GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut )->_viewport = targetViewport;
            _linesPrimitive->getCommandBuffer( bufferInOut, memCmdInOut );
        }
    }

    void Scene::debugDraw( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        // Show NavMeshes
        _aiManager->debugDraw( bufferInOut, memCmdInOut, false );
        _lightPool->drawLightImpostors( bufferInOut );
    }

    bool Scene::checkCameraUnderwater( const Camera& camera ) const noexcept
    {
        const float3& eyePos = camera.snapshot()._eye;
        {
            const auto& waterBodies = state()->waterBodies();
            for ( const WaterBodyData& water : waterBodies )
            {
                if ( PointInsideWater( water, eyePos ) )
                {
                    return true;
                }
            }
        }

        return false;
    }

    PickQuery Scene::selectionQuery() const
    {
        PickQuery query{};
        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            if ( _context.editor().inEditMode() )
            {
                query._eligibility = PickEligibility::EDITOR;
                if ( DecalSystem* decals = _sceneGraph->GetECSEngine().GetSystemManager()->GetSystem<DecalSystem>() )
                {
                    query._editorBoxes = decals->editorPickBoxes();
                }
            }
        }
        return query;
    }

    void Scene::findHoverTarget( PlayerIndex idx, const int2 aimPos, const bool recursive )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const Camera* crtCamera = displayCamera( idx );
        if ( crtCamera == nullptr )
        {
            clearHoverTarget( idx );
            return;
        }
        const vec2<U16> resolution = _context.gfx().renderingResolution();
        const Rect<I32> viewport{ 0, 0, resolution.width, resolution.height };

        Ray ray{};
        float2 range{};
        SelectionPicker::ScreenPickRay( crtCamera->snapshot(), viewport, { to_F32( aimPos.x ), to_F32( resolution.height - aimPos.y ) }, ray, range );

        PickHit hit{};
        const bool found = _selectionPicker->pickPoint( ray, range, selectionQuery(), hit );

        clearHoverTarget( idx );

        SceneGraphNode* target = found ? _sceneGraph->findNodeByGUID( hit._guid ) : nullptr;
        if ( target != nullptr )
        {
            _currentHoverTarget[idx] = target->getGUID();
            if ( !target->hasFlag( SceneGraphNode::Flags::SELECTED ) )
            {
                target->setFlag( SceneGraphNode::Flags::HOVERED, recursive );
            }
        }
    }

    void Scene::clearHoverTarget( const PlayerIndex idx )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( _currentHoverTarget[idx] != -1 )
        {
            SceneGraphNode* oldTarget = _sceneGraph->findNode( _currentHoverTarget[idx] );
            if ( oldTarget != nullptr )
            {
                oldTarget->clearFlag( SceneGraphNode::Flags::HOVERED, true );
            }
        }

        _currentHoverTarget[idx] = -1;
    }

    void Scene::onNodeAdd( SceneGraphNode* node, [[maybe_unused]] const bool reparented )
    {
        if ( node != nullptr )
        {
            queueDirtyNodeEvent( *node, to_base( SceneNode::DirtyEventType::NODE_ADDED ) );
        }
    }

    void Scene::onNodeMoved( const SceneGraphNode& node )
    {
        queueDirtyNodeEvent( node, to_base( SceneNode::DirtyEventType::NODE_MOVED ) );
    }

    void Scene::onNodeSpatialChange(const SceneGraphNode& node)
    {
        queueDirtyNodeEvent( node, to_base( SceneNode::DirtyEventType::SPATIAL_CHANGE ) );

        if constexpr (Config::Build::ENABLE_EDITOR)
        {
            if (_context.editor().running() )
            {
                _context.editor().onNodeSpatialChange(node);
            }
        }
    }

    void Scene::onNodeDestroyInternal( [[maybe_unused]] SceneGraphNode& node )
    {
    }

    void Scene::onNodeDestroy( SceneGraphNode* node )
    {
        if ( node == nullptr )
        {
            return;
        }

        onSunRemoved( *node );
        if ( _dayNightData._skyInstance != nullptr && _dayNightData._skyInstance == &node->getNode() )
        {
            unlinkSkyAndSun();
        }
        onNodeDestroyInternal( *node );
        _simulationBaseline.forgetTransform( node->getGUID() );
        onNodeRemoved( node );
    }

    void Scene::onNodeRemoved( SceneGraphNode* node )
    {
        queueDirtyNodeEvent( *node, to_base( SceneNode::DirtyEventType::NODE_DESTROYED ) );
        const I64 guid = node->getGUID();

        for ( I64& target : _currentHoverTarget )
        {
            if ( target == guid )
            {
                target = -1;
            }
        }

        for ( PlayerIndex idx = 0u; idx < _currentSelection.size(); ++idx )
        {
            Selections& selection     = _currentSelection[idx];
            const U8    previousCount = selection._selectionCount;
            selection.remove( guid );
            if ( previousCount != selection._selectionCount )
            {
                _parent.parent().onSelectionPruned( *this, idx );
            }
        }
    }

    bool Scene::resetSelection( const PlayerIndex idx, const bool resetIfLocked )
    {
        Selections& tempSelections = _tempSelection[idx];
        Selections& playerSelections = _currentSelection[idx];
        const U8 selectionCount = playerSelections._selectionCount;

        tempSelections = {};

        std::array<SceneGraphNode*, Selections::MAX_SELECTIONS> clearedNodes{};
        U8 clearedCount = 0u;

        for ( U8 i = 0u; i < selectionCount; ++i )
        {
            SceneGraphNode* node = sceneGraph()->findNode( playerSelections._selections[i] );
            if ( node == nullptr )
            {
                continue;
            }

            if ( node->hasFlag( SceneGraphNode::Flags::SELECTION_LOCKED ) && !resetIfLocked )
            {
                tempSelections._selections[tempSelections._selectionCount++] = node->getGUID();
            }
            else
            {
                clearedNodes[clearedCount++] = node;
            }
        }

        for ( U8 i = 0u; i < clearedCount; ++i )
        {
            ClearSelectionFlags( *clearedNodes[i], tempSelections );
        }

        playerSelections = tempSelections;
        return tempSelections._selectionCount == 0u;
    }

    bool Scene::setSelected( const PlayerIndex idx, const vector<SceneGraphNode*>& SGNs, const bool recursive, vector<SceneGraphNode*>* committedOut )
    {
        Selections& playerSelections = _currentSelection[idx];
        const U8 prevCount = playerSelections._selectionCount;

        for ( SceneGraphNode* sgn : SGNs )
        {
            if ( playerSelections._selectionCount == Selections::MAX_SELECTIONS )
            {
                break;
            }
            if ( sgn != nullptr && !sgn->hasFlag( SceneGraphNode::Flags::SELECTED ) )
            {
                playerSelections._selections[playerSelections._selectionCount++] = sgn->getGUID();
                sgn->setFlag( SceneGraphNode::Flags::SELECTED, recursive );
            }
        }

        if ( playerSelections._selectionCount == prevCount )
        {
            return false;
        }

        if ( committedOut != nullptr )
        {
            committedOut->clear();
            committedOut->reserve( playerSelections._selectionCount );
            for ( U8 i = 0u; i < playerSelections._selectionCount; ++i )
            {
                if ( SceneGraphNode* node = _sceneGraph->findNodeByGUID( playerSelections._selections[i] ) )
                {
                    committedOut->push_back( node );
                }
            }
        }

        return true;
    }

    const Selections& Scene::getCurrentSelection( const PlayerIndex index ) const
    {
        return _currentSelection[index];
    }

    bool Scene::findSelection( const PlayerIndex idx, const bool clearOld, const bool recursive)
    {
        if ( clearOld )
        {
            if ( !_parent.parent().resetSelection( idx, false ) )
            {
                return false;
            }
        }

        const I64 hoverGUID = _currentHoverTarget[idx];
        // No hover target
        if ( hoverGUID == -1 )
        {
            return false;
        }

        Selections& playerSelections = _currentSelection[idx];
        for ( U8 i = 0u; i < playerSelections._selectionCount; ++i )
        {
            if ( playerSelections._selections[i] == hoverGUID )
            {
                //Already selected
                return true;
            }
        }

        SceneGraphNode* selectedNode = _sceneGraph->findNode( hoverGUID );
        if ( selectedNode != nullptr )
        {
            _rectPickNodes.resize( 0 );
            _rectPickNodes.push_back( selectedNode );
            _parent.parent().setSelected( idx, _rectPickNodes, recursive );
            return true;
        }
        if ( !_parent.parent().resetSelection( idx, false ) )
        {
            NOP();
        }
        return false;
    }

    bool Scene::physicsToolsAvailable() const
    {
        return Config::Build::ENABLE_EDITOR && state()->physicsPlayToolsEnabled();
    }

    bool Scene::physicsToolsOwnMouse( const PlayerIndex idx ) const
    {
        if constexpr( Config::Build::ENABLE_EDITOR )
        {
            if ( !_physicsPlayTools->player( idx ).ownsMouse() )
            {
                return false;
            }
            const Editor& editor = _context.editor();
            return physicsGrabActive( idx ) || !editor.running() || !editor.isHovered();
        }
        else
        {
            return false;
        }
    }

    bool Scene::physicsGrabActive( const PlayerIndex idx ) const
    {
        return _physicsPlayTools->player( idx ).grabActive();
    }

    bool Scene::physicsToolsCanSpawn() const
    {
        if constexpr( Config::Build::ENABLE_EDITOR )
        {
            if ( !physicsToolsAvailable() )
            {
                return false;
            }
            const Editor& editor = _context.editor();
            return !editor.running() || editor.windowFocusState()._hoveredScenePreview;
        }
        else
        {
            return false;
        }
    }

    void Scene::beginDragSelection( const PlayerIndex idx, const int2 mousePos )
    {
        bool simulationPaused = false;
        if constexpr( Config::Build::ENABLE_EDITOR )
        {
            if (_context.editor().running() )
            {
                if (_context.editor().isHovered())
                {
                    return;
                }

                simulationPaused = _context.editor().simulationPaused();
                if ( !_context.editor().hasFocus() )
                {
                    _context.kernel().lockInputToConsumer( Kernel::InputConsumerType::Scene );
                }
            }
        }

        DragSelectData& data = _dragSelectData[idx];
        data._startDragPos =  mousePos;
        data._endDragPos = data._startDragPos;
        data._isDragging = true;
        data._simulationPaused = simulationPaused;
        data._selectionApplied = false;
    }

    namespace
    {
        [[nodiscard]] Rect<I32> DragSelectionRect( const DragSelectData& data, const vec2<U16> resolution )
        {
            const int2 startPos = { data._startDragPos.x, resolution.height - data._startDragPos.y };
            const int2 endPos = { data._endDragPos.x, resolution.height - data._endDragPos.y };

            return Rect<I32>
            {
                std::min( startPos.x, endPos.x ),
                std::min( startPos.y, endPos.y ),
                std::abs( endPos.x - startPos.x ),
                std::abs( endPos.y - startPos.y )
            };
        }
    } // namespace

    void Scene::updateSelectionData( PlayerIndex idx, DragSelectData& data )
    {
        static std::array<Line, 4> s_lines = {
            Line{VECTOR3_ZERO, VECTOR3_UNIT, DefaultColours::GREEN_U8, DefaultColours::GREEN_U8, 2.0f, 1.0f},
            Line{VECTOR3_ZERO, VECTOR3_UNIT, DefaultColours::GREEN_U8, DefaultColours::GREEN_U8, 2.0f, 1.0f},
            Line{VECTOR3_ZERO, VECTOR3_UNIT, DefaultColours::GREEN_U8, DefaultColours::GREEN_U8, 2.0f, 1.0f},
            Line{VECTOR3_ZERO, VECTOR3_UNIT, DefaultColours::GREEN_U8, DefaultColours::GREEN_U8, 2.0f, 1.0f}
        };

        if constexpr( Config::Build::ENABLE_EDITOR )
        {
            const Editor& editor = _context.editor();
            if ( editor.hasFocus() )
            {
                endDragSelection( idx, false );
                return;
            }
        }

        _context.kernel().lockInputToConsumer(Kernel::InputConsumerType::Scene);

        const Rect<I32> selectionRect = DragSelectionRect( data, _context.gfx().renderingResolution() );

        //X0, Y0 -> X1, Y0
        s_lines[0]._positionStart =  { selectionRect.x, selectionRect.y, 0 };
        s_lines[0]._positionEnd =  { selectionRect.x + selectionRect.z, selectionRect.y, 0 };

        //X1 , Y0 -> X1, Y1
        s_lines[1]._positionStart = { selectionRect.x + selectionRect.z, selectionRect.y, 0 };
        s_lines[1]._positionEnd =  { selectionRect.x + selectionRect.z, selectionRect.y + selectionRect.w, 0 };

        //X1, Y1 -> X0, Y1
        s_lines[2]._positionStart =  s_lines[1]._positionEnd;
        s_lines[2]._positionEnd =  { selectionRect.x, selectionRect.y + selectionRect.w, 0 };

        //X0, Y1 -> X0, Y0
        s_lines[3]._positionStart = s_lines[2]._positionEnd;
        s_lines[3]._positionEnd =  s_lines[0]._positionStart;

        _linesPrimitive->fromLines( s_lines.data(), s_lines.size() );
    }

    bool Scene::endDragSelection( const PlayerIndex idx, const bool applySelection )
    {
        constexpr F32 DRAG_SELECTION_THRESHOLD_PX_SQ = 9.f;

        DragSelectData& data = _dragSelectData[idx];
        if ( !data._isDragging )
        {
            return false;
        }

        _linesPrimitive->clearBatch();
        _context.kernel().unlockInputFromConsumer(Kernel::InputConsumerType::Scene);

        data._isDragging = false;
        if ( !applySelection )
        {
            // Focus loss cancels a gesture. It must never pick the last hover target.
            return false;
        }
        if ( data._startDragPos.distanceSquared( data._endDragPos ) < DRAG_SELECTION_THRESHOLD_PX_SQ )
        {
            findHoverTarget( idx, data._endDragPos, data._simulationPaused );
            return findSelection( idx, true, data._simulationPaused );
        }

        pickDragRectangle( idx, data );
        return data._selectionApplied;
    }

    void Scene::endMouseGestures( const PlayerIndex idx )
    {
        lockCameraToPlayerMouse( idx, false, CameraUnlockCursor::LEAVE_IN_PLACE );
        endDragSelection( idx, false );
        _physicsPlayTools->player( idx ).releaseGrab();
        _physicsPlayTools->endPlayer( idx );
        clearHoverTarget( idx );
    }

    void Scene::pickDragRectangle( const PlayerIndex idx, DragSelectData& data )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        clearHoverTarget( idx );
        data._selectionApplied = false;
        if ( !_parent.parent().resetSelection( idx, false ) )
        {
            return;
        }

        Camera* camera = displayCamera( idx );
        if ( camera == nullptr )
        {
            return;
        }
        const vec2<U16> resolution = _context.gfx().renderingResolution();
        const Rect<I32> viewport{ 0, 0, resolution.width, resolution.height };
        _selectionPicker->pickRect( *camera, viewport, DragSelectionRect( data, resolution ), selectionQuery(), _rectPickHits );

        _rectPickNodes.resize( 0 );
        for ( const PickHit& hit : _rectPickHits )
        {
            if ( _rectPickNodes.size() == Selections::MAX_SELECTIONS )
            {
                break;
            }
            if ( SceneGraphNode* node = _sceneGraph->findNodeByGUID( hit._guid ); node != nullptr && !node->hasFlag( SceneGraphNode::Flags::SELECTED ) )
            {
                _rectPickNodes.push_back( node );
            }
        }

        _parent.parent().setSelected( idx, _rectPickNodes, false );
        data._selectionApplied = _currentSelection[idx]._selectionCount > 0u;
    }

    void Scene::onSelectionGestureComplete( [[maybe_unused]] const PlayerIndex idx, [[maybe_unused]] const bool simulationPaused )
    {
    }

    LightingFrame Scene::lightingFrame() const noexcept
    {
        const SceneRenderState& renderState = _state->renderState();
        LightingFrame frame{};
        frame._sceneGUID = getGUID();
        frame._worldAORevision = _sceneGraph->worldAORevision();
        frame._worldAOCeiling = renderState.worldAOCeiling();
        frame._visibilityDistances = { renderState.generalVisibility(), renderState.treeVisibility() };
        frame._renderGeometry = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_GEOMETRY );
        frame._renderWireframe = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_WIREFRAME );

        BoundingBox bounds{};
        if ( _sceneGraph->staticGeometryBounds( bounds ) )
        {
            frame._staticHeightRange = { bounds._min.y, bounds._max.y };
        }

        if ( const Light* sun = _dayNightData._sunLight )
        {
            frame._modulatedLightGUID = sun->getGUID();
            const Angle::RADIANS_F altitude = getCurrentSunDetails().altitude;
            frame._intensityScale = Sun::LightVisibility( altitude, sun->directionCache() );
            frame._ambientScale   = Sun::AmbientShare( altitude, sun->directionCache() );
        }
        return frame;
    }

    F32 Scene::sunIntensity() const noexcept
    {
        const Light* sun = _dayNightData._sunLight;
        if ( sun == nullptr || !_lightPool->isLit( *sun ) )
        {
            return 0.f;
        }
        return lightingFrame().resolve( sun->getGUID(), sun->intensity() )._intensity;
    }

    void Scene::linkSkyAndSun()
    {
        if ( _dayNightData._skyInstance != nullptr && _dayNightData._sunLight != nullptr )
        {
            return;
        }

        const auto& skies = sceneGraph()->getNodesByType( SceneNodeType::TYPE_SKY );
        DirectionalLightComponent* sun = findSun();

        if ( !skies.empty() && sun != nullptr )
        {
            sun->castsShadows( true );
            _dayNightData._resetTime = true;
            initDayNightCycle( skies[0]->getNode<Sky>(), *sun );
        }
    }

    DirectionalLightComponent* Scene::findSun() const
    {
        DirectionalLightComponent* sun = nullptr;
        _lightPool->forEachLight( LightType::DIRECTIONAL, [&sun]( Light* light )
        {
            if ( sun == nullptr && light->tag() == SUN_LIGHT_TAG )
            {
                sun = light->sgn()->get<DirectionalLightComponent>();
            }
        });
        return sun;
    }

    void Scene::setSun( DirectionalLightComponent* const sun )
    {
        _lightPool->forEachLight( LightType::DIRECTIONAL, []( Light* light )
        {
            if ( light->tag() == SUN_LIGHT_TAG )
            {
                light->tag( 0u );
            }
        });
        if ( sun != nullptr )
        {
            sun->tag( SUN_LIGHT_TAG );
        }
        unlinkSkyAndSun();
        linkSkyAndSun();
    }

    void Scene::onSunRemoved( const SceneGraphNode& node ) noexcept
    {
        if ( _dayNightData._sunLight != nullptr && _dayNightData._sunLight->sgn() == &node )
        {
            unlinkSkyAndSun();
        }
    }

    void Scene::unlinkSkyAndSun() noexcept
    {
        if ( _dayNightData._sunLight != nullptr )
        {
            _dayNightData._sunLight->lockDirection( false );
            SceneEnvironmentProbePool::SkyLightNeedsRefresh( true );
        }
        _dayNightData._sunLight = nullptr;
        _dayNightData._skyInstance = nullptr;
    }

    void Scene::initDayNightCycle( Sky& skyInstance, DirectionalLightComponent& sunLight ) noexcept
    {
        _dayNightData._skyInstance = &skyInstance;
        _dayNightData._sunLight = &sunLight;
        if ( !_dayNightData._resetTime )
        {
            // Usually loaded from XML/save data
            _dayNightData._time = skyInstance.GetTimeOfDay();
            _dayNightData._resetTime = true;
        }
        _dayNightData._timeAccumulatorHour = 0.f;
        sunLight.lockDirection( true );

        const float3 sunPosition = _dayNightData._skyInstance->getSunPosition( sunLight.range() );
        sunLight.sgn()->get<TransformComponent>()->setDirection( Normalized( VECTOR3_ZERO - sunPosition ) );
    }

    void Scene::setDayNightCycleTimeFactor( const F32 factor ) noexcept
    {
        _dayNightData._speedFactor = factor;
    }

    F32 Scene::getDayNightCycleTimeFactor() const noexcept
    {
        return _dayNightData._speedFactor;
    }

    void Scene::setTimeOfDay( const SimpleTime& time ) noexcept
    {
        _dayNightData._time = time;
        _dayNightData._resetTime = true;
        _dayNightData._exactSecondsOfDay.reset();
    }

    const SimpleTime& Scene::getTimeOfDay() const noexcept
    {
        return _dayNightData._time;
    }

    void Scene::setSecondsOfDay( const D64 seconds ) noexcept
    {
        if ( std::isfinite( seconds ) )
        {
            _dayNightData._exactSecondsOfDay = seconds;
        }
    }

    void Scene::setCloudClock( const std::optional<D64> seconds ) noexcept
    {
        if ( !seconds.has_value() || std::isfinite( *seconds ) )
        {
            _dayNightData._cloudSeconds = seconds;
        }
    }

    void Scene::setSunDate( const SimpleDate& date ) noexcept
    {
        _dayNightData._date = date;
        _dayNightData._resetTime = true;
    }

    const SimpleDate& Scene::getSunDate() const noexcept
    {
        return _dayNightData._date;
    }

    void Scene::setGeographicLocation( const SimpleLocation& location ) noexcept
    {
        _dayNightData._location = location;
        _dayNightData._resetTime = true;
    }

    const SimpleLocation& Scene::getGeographicLocation() const noexcept
    {
        return _dayNightData._location;
    }

    [[nodiscard]] float3 Scene::getSunPosition() const
    {
        if ( _dayNightData._sunLight != nullptr )
        {
            return _dayNightData._sunLight->sgn()->get<TransformComponent>()->getWorldPosition();
        }
        return float3(500, 500, 500);
    }

    [[nodiscard]] float3 Scene::getSunDirection() const
    {
        if ( _dayNightData._sunLight != nullptr )
        {
            return _dayNightData._sunLight->sgn()->get<TransformComponent>()->getWorldDirection();
        }

        return float3(WORLD_Y_NEG_AXIS);
    }

    SunInfo Scene::getCurrentSunDetails() const noexcept
    {
        if ( _dayNightData._skyInstance != nullptr )
        {
            return _dayNightData._skyInstance->getCurrentDetails();
        }

        return {};
    }

    F32 Scene::getHazeDarkness() const noexcept
    {
        return _dayNightData._skyInstance != nullptr ? Sun::HazeDarkness( getCurrentSunDetails().altitude ) : 0.f;
    }

    Atmosphere Scene::getCurrentAtmosphere() const noexcept
    {
        if ( _dayNightData._skyInstance != nullptr )
        {
            return _dayNightData._skyInstance->atmosphere();
        }

        return {};
    }

    void Scene::setCurrentAtmosphere( const Atmosphere& atmosphere ) const noexcept
    {
        if ( _dayNightData._skyInstance != nullptr )
        {
            return _dayNightData._skyInstance->setAtmosphere( atmosphere );
        }
    }

    bool Scene::save( ByteBuffer& outputBuffer ) const
    {
        outputBuffer << BYTE_BUFFER_VERSION;
        const U8 plCount = playerCount();
        outputBuffer << plCount;
        for ( const Player_ptr& player : _scenePlayers )
        {
            if ( player != nullptr )
            {
                const Camera* cam = player->camera();
                outputBuffer << player->index() << cam->snapshot()._eye << cam->snapshot()._orientation;
            }
        }

        return _sceneGraph->saveCache( outputBuffer );
    }

    bool Scene::load( ByteBuffer& inputBuffer )
    {
        if ( inputBuffer.bufferSize() < sizeof( BYTE_BUFFER_VERSION ) + sizeof( U8 ) )
        {
            return false;
        }

        U16 version = 0u;
        U8 previousPlayerCount = 0u;
        inputBuffer >> version >> previousPlayerCount;
        if ( version != BYTE_BUFFER_VERSION || inputBuffer.bufferSize() <= previousPlayerCount * PLAYER_BYTES )
        {
            return false;
        }

        for ( U8 i = 0; i < previousPlayerCount; ++i )
        {
            U8 currentPlayerIndex = 0u;
            float3 camPos{};
            quatf camOrientation{};
            inputBuffer >> currentPlayerIndex >> camPos >> camOrientation;
            if ( currentPlayerIndex < _scenePlayers.size() && _scenePlayers[currentPlayerIndex] != nullptr )
            {
                Camera* cam = _scenePlayers[currentPlayerIndex]->camera();
                cam->setEye( camPos );
                cam->setRotation( camOrientation );
                state()->playerState( currentPlayerIndex ).cameraUnderwater( checkCameraUnderwater( *cam ) );
            }
        }

        if ( !_sceneGraph->loadCache( inputBuffer ) )
        {
            return false;
        }
        _decalPool->resetTransients();
        return true;
    }

    bool Scene::dropSavedTransformEdits( ByteBuffer& bufferInOut ) const
    {
        U16 version = 0u;
        U8 savedPlayerCount = 0u;
        bufferInOut >> version >> savedPlayerCount;
        if ( version != BYTE_BUFFER_VERSION || bufferInOut.bufferSize() <= savedPlayerCount * PLAYER_BYTES )
        {
            return false;
        }
        bufferInOut.readSkip( savedPlayerCount * PLAYER_BYTES );
        return _sceneGraph->dropSavedTransformEdits( bufferInOut );
    }

    Camera* Scene::displayCamera() const noexcept
    {
        return displayCamera( _parent.parent().playerPass() );
    }

    Camera* Scene::displayCamera( const PlayerIndex index ) const noexcept
    {
        return Attorney::ProjectManagerCameraAccessor::DisplayCamera( _parent.parent(), index );
    }

    Camera* Scene::playerCamera( const bool skipOverride ) const
    {
        return Attorney::ProjectManagerCameraAccessor::playerCamera( _parent.parent(), skipOverride );
    }

    Camera* Scene::playerCamera( const U8 index, const bool skipOverride ) const
    {
        return Attorney::ProjectManagerCameraAccessor::playerCamera( _parent.parent(), index, skipOverride );
    }

    void Attorney::SceneEnvironmentProbeComponent::registerProbe( Scene* scene, EnvironmentProbeComponent* probe )
    {
        DIVIDE_ASSERT( scene->_envProbePool != nullptr );

        scene->_envProbePool->registerProbe( probe );
    }

    void Attorney::SceneEnvironmentProbeComponent::unregisterProbe( Scene* scene, const EnvironmentProbeComponent* const probe )
    {
        DIVIDE_ASSERT( scene->_envProbePool != nullptr );

        scene->_envProbePool->unregisterProbe( probe );
    }

    void Attorney::SceneProjectManager::clearHoverTarget(Scene* scene, const Input::MouseMoveEvent& arg)
    {
        scene->clearHoverTarget(scene->input()->getPlayerIndexForDevice(arg._deviceType, arg._deviceIndex));
    }

} //namespace Divide
