// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Headers/ProjectManager.h"
#include "Headers/FrameListenerManager.h"
#include "Headers/RenderPassManager.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderSmokeTest.h"
#include "Core/Headers/SmokeCameraScript.h"
#include "Core/Headers/StartupLaunch.h"
#include "Core/Time/Headers/ApplicationTimer.h"
#include "Core/Time/Headers/ProfileTimer.h"
#include "Core/Resources/Headers/ResourceCache.h"

#include "Editor/Headers/Editor.h"

#include "GUI/Headers/GUI.h"
#include "GUI/Headers/GUIButton.h"

#include "AI/PathFinding/Headers/DivideRecast.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Camera/Headers/CameraAnimator.h"
#include "Rendering/Headers/Renderer.h"
#include "Rendering/PostFX/Headers/PostFX.h"
#include "Rendering/Lighting/Headers/LightPool.h"
#include "Rendering/Decals/Headers/DecalPool.h"

#include "Scenes/Headers/ScenePool.h"
#include "Scenes/Headers/SceneInput.h"
#include "Scenes/Headers/SceneShaderData.h"
#include "Graphs/Headers/SceneGraph.h"

#include "Platform/Video/Headers/GFXDevice.h"
#include "Physics/Headers/PXDevice.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/ConditionalWait.h"
#include "Platform/Headers/PlatformRuntime.h"

#include "Environment/Vegetation/Headers/Vegetation.h"
#include "Environment/Sky/Headers/Sky.h"
#include "Environment/Water/Headers/Water.h"

#include "Dynamics/Entities/Units/Headers/Player.h"
#include "Geometry/Importer/Headers/DVDConverter.h"

#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/SelectionComponent.h"
#include "ECS/Components/Headers/TransformComponent.h"
#include "ECS/Components/Headers/UnitComponent.h"

namespace Divide
{

    constexpr U16 BYTE_BUFFER_VERSION = 1u;

    namespace
    {
        void AppendPreviewNode( SceneGraphNode* sgn, const float3& cameraEye, VisibleNodeList<>& nodesOut )
        {
            const BoundsComponent* bComp = sgn->get<BoundsComponent>();
            VisibleNode temp{};
            temp._node = sgn;
            temp._distanceToCameraSq = bComp == nullptr
                                           ? 0.f
                                           : bComp->getBoundingBox().nearestPoint( cameraEye ).distanceSquared( cameraEye );
            nodesOut.append( temp );
        }

        void AppendPreviewSubtree( SceneGraphNode* sgn, const float3& cameraEye, VisibleNodeList<>& nodesOut )
        {
            AppendPreviewNode( sgn, cameraEye, nodesOut );

            const auto& children = sgn->getChildren();
            SharedLock<SharedMutex> r_lock( children._lock );
            const U32 childCount = children._count;
            for ( U32 i = 0u; i < childCount; ++i )
            {
                AppendPreviewSubtree( children._data[i], cameraEye, nodesOut );
            }
        }
    }

    bool operator==( const SceneEntry& lhs, const SceneEntry& rhs ) noexcept
    {
        return Util::CompareIgnoreCase(lhs._name.c_str(), rhs._name.c_str());
    }

    bool Project::CreateNewProject( const ProjectID& projectID )
    {
        const ResourcePath sourceProjectPath = Paths::g_projectsLocation / Config::DEFAULT_PROJECT_NAME;
        const ResourcePath targetProjectPath = Paths::g_projectsLocation / projectID._name;
        const FileError ret = copyDirectory( sourceProjectPath, targetProjectPath, true, true );

        return ret == FileError::NONE;

    }

    bool Project::CreateNewScene( const SceneEntry& scene, const ProjectID& projectID )
    {
        const ResourcePath scenePath = Paths::g_projectsLocation / projectID._name / Paths::g_scenesLocation;
        
        FileError ret = copyDirectory( scenePath / Config::DEFAULT_SCENE_NAME, scenePath / scene._name, true, false );
        if ( ret != FileError::NONE )
        {
            return false;
        }

        ret = copyFile( scenePath,
                        (Config::DEFAULT_SCENE_NAME + string( ".xml" )).c_str(),
                        scenePath,
                        (scene._name + ".xml").c_str(),
                        true );

        if ( ret != FileError::NONE )
        {
            ret = removeDirectory( scenePath / scene._name );
            DIVIDE_EXPECTED_CALL( ret == FileError::NONE );

            return false;
        }

        return true;
    }

    Project::Project( ProjectManager& parentMgr, const ProjectID& projectID )
        : _id( projectID )
        , _scenePool( *this )
        , _parentManager( parentMgr )
    {
        const std::filesystem::path scenesPath = (Paths::g_projectsLocation / projectID._name / Paths::g_scenesLocation).fileSystemPath();
        std::string listingError;
        for ( const std::string& name : StartupLaunch::ListFolderNames( scenesPath, listingError ) )
        {
            if ( name.size() > StartupLaunch::MAX_NAME_BYTES )
            {
                Console::errorfn( "Scene name [ {} ] in project [ {} ] exceeds {} bytes", name, projectID._name, StartupLaunch::MAX_NAME_BYTES );
                continue;
            }
            _sceneEntries.emplace_back( SceneEntry{ ._name = name.c_str() } );
        }
        if ( !listingError.empty() )
        {
            Console::errorfn( "{}", listingError );
        }

        const ResourcePath projectPath = Paths::g_projectsLocation / projectID._name;
        XML::detail::SerializerContext SerializerContext;
        if (SerializerContext.read( projectPath, Config::PROJECT_CONFIG_FILE_NAME, "config" ) )
        {
            SerializerContext.get( "startupScene", _startupSceneConfig.startupScene );
        }
    }

    Project::~Project()
    {
        Console::printfn( LOCALE_STR( "SCENE_MANAGER_REMOVE_SCENES" ) );
        // ScenePool destruction should unload our active scene
    }

    void Project::idle()
    {
    
        if ( getActiveScene()->idle() )
        {
            NOP();
        }
    }

    bool Project::onFrameStart()
    {
        PostFX& postFX = parent().platformContext().gfx().getRenderer().postFX();

        // The previous scene keeps updating and rendering (faded out) while the next one loads on a loader thread
        if ( _sceneLoad.inFlight() )
        {
            const SceneLoadPoll result = pollSceneLoad();
            if ( result == SceneLoadPoll::ACTIVATED || result == SceneLoadPoll::FAILED )
            {
                postFX.setFadeIn( 2750.0 );
            }
            return true;
        }

        if ( IsSet( _sceneSwitchTarget ) )
        {
            postFX.setFadeOut( UColour3( 0 ), 1000.0, 0.0 );
            if ( !switchSceneInternal() )
            {
                return false;
            }
            if ( !_sceneLoad.inFlight() )
            {
                getActiveScene()->context().taskPool( TaskPoolType::HIGH_PRIORITY ).waitForAllTasks( true );
                postFX.setFadeIn( 2750.0 );
            }
        }

        return true;
    }

    bool Project::onFrameEnd()
    {
        return true;
    }

    Scene* Project::getActiveScene() const noexcept
    {
        return _scenePool.activeScene();
    }

    bool Project::switchScene( const SwitchSceneTarget& scene )
    {
        const ResourcePath scenePath = Paths::g_projectsLocation / id()._name / Paths::g_scenesLocation / scene._targetScene._name;
        if ( !pathExists( scenePath ) )
        {
            if (!scene._createIfNotExist || !CreateNewScene( scene._targetScene, id() ) )
            {
                return false;
            }
        }

        if ( !fileExists( ResourcePath{ scenePath.string() + ".xml" } ) )
        {
            return false;
        }

        _sceneSwitchTarget = scene;

        if ( !_sceneSwitchTarget._deferToStartOfFrame )
        {
            return switchSceneInternal();
        }

        return true;
    }

    bool Project::switchSceneInternal()
    {
        SwitchSceneTarget target = std::exchange( _sceneSwitchTarget, {} );
        const SceneEntry& scene = target._targetScene;

        DIVIDE_ASSERT( !scene._name.empty() );

        if ( _sceneLoad.inFlight() )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_LOAD" ), scene._name.c_str() );
            return false;
        }

        Scene* sceneToUnload = _scenePool.activeScene();
        bool unloadPrevious = target._unloadPreviousScene;
        if ( sceneToUnload != nullptr && sceneToUnload->resourceName().compare( scene._name ) == 0 )
        {
            unloadPrevious = false;
        }

        // A scene owns GUI elements, a light pool and an immediate-mode primitive, none of which may be created off the main thread
        bool foundInCache = false;
        Scene* loadingScene = _scenePool.getOrCreateScene( parent().platformContext(), *this, scene, foundInCache );
        if ( loadingScene == nullptr )
        {
            Console::errorfn( LOCALE_STR( "ERROR_XML_LOAD_INVALID_SCENE" ) );
            return false;
        }

        if ( loadingScene->getState() != ResourceState::RES_LOADED )
        {
            Attorney::SceneProjectManager::prepareLoadMainThread( loadingScene );
        }

        _pendingSceneLoad = PendingSceneLoad{ ._scene = loadingScene, ._previousScene = sceneToUnload, ._unloadPrevious = unloadPrevious };
        DIVIDE_EXPECTED_CALL( _sceneLoad.begin() );

        if ( !target._loadInSeparateThread )
        {
            runSceneLoad();
            return pollSceneLoad() != SceneLoadPoll::FAILED;
        }

        // ASSET_LOADER threads own graphics contexts (OpenGL) and Scene::load() fans out over the same pool without ever
        // waiting on a thread that cannot run its work. DONT_CARE_NO_IDLE keeps task waits from running the whole load inside a wait.
        parent().platformContext().taskPool( TaskPoolType::ASSET_LOADER ).enqueue(
            *CreateTask( [this]( const Task& /*parentTask*/ )
            {
                runSceneLoad();
            } ),
            TaskPriority::DONT_CARE_NO_IDLE );

        return true;
    }

    void Project::runSceneLoad() noexcept
    {
        bool success = false;
        if ( !_sceneLoad.cancelRequested() )
        {
            success = loadScene( _pendingSceneLoad._scene->entry() ) != nullptr;
        }
        _sceneLoad.finish( success );
    }

    void Project::drainSceneLoad()
    {
        if ( !_sceneLoad.inFlight() )
        {
            return;
        }

        _sceneLoad.requestCancel();
        while ( !_sceneLoad.finished() )
        {
            PlatformContextIdleCall();
            std::this_thread::yield();
        }

        DIVIDE_UNUSED( pollSceneLoad() );
    }

    Project::SceneLoadPoll Project::pollSceneLoad()
    {
        if ( !_sceneLoad.inFlight() )
        {
            return SceneLoadPoll::IDLE;
        }
        if ( !_sceneLoad.finished() )
        {
            return SceneLoadPoll::RUNNING;
        }

        return completeSceneLoad() ? SceneLoadPoll::ACTIVATED : SceneLoadPoll::FAILED;
    }

    bool Project::completeSceneLoad()
    {
        DIVIDE_ASSERT( Runtime::isMainThread() );

        const std::optional<bool> success = _sceneLoad.consume();
        DIVIDE_ASSERT( success.has_value() );

        const PendingSceneLoad load = std::exchange( _pendingSceneLoad, {} );
        Scene* loadedScene = load._scene;

        if ( !success.value_or( false ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_LOAD" ), loadedScene->resourceName().c_str() );
            // Keep the previous scene, if there is one. A scene that started loading has nodes to release
            if ( loadedScene != load._previousScene )
            {
                if ( loadedScene->getState() == ResourceState::RES_LOADING )
                {
                    DIVIDE_UNUSED( unloadScene( loadedScene ) );
                }
                DIVIDE_UNUSED( _scenePool.deleteScene( loadedScene->getGUID() ) );
            }
            return false;
        }

        // Load first, unload after to make sure we don't reload common resources
        if ( load._unloadPrevious && load._previousScene != nullptr )
        {
            Attorney::SceneProjectManager::onRemoveActive( load._previousScene );
            DIVIDE_EXPECTED_CALL( unloadScene( load._previousScene ) );
        }

        if ( loadedScene->getState() == ResourceState::RES_LOADING )
        {
            Attorney::SceneProjectManager::postLoadMainThread( loadedScene );
        }
        DIVIDE_ASSERT( loadedScene->getState() == ResourceState::RES_LOADED );
        setActiveScene( loadedScene );

        if ( load._unloadPrevious && load._previousScene != nullptr )
        {
            _scenePool.deleteScene( load._previousScene->getGUID() );
        }

        parent().platformContext().app().timer().resetFPSCounter();
        return true;
    }

    Scene* Project::loadScene( const SceneEntry& sceneEntry )
    {
        bool foundInCache = false;
        Scene* loadingScene = _scenePool.getOrCreateScene( parent().platformContext(), *this, sceneEntry, foundInCache );

        if ( !loadingScene )
        {
            Console::errorfn( LOCALE_STR( "ERROR_XML_LOAD_INVALID_SCENE" ) );
            return nullptr;
        }

        if ( loadingScene->getState() != ResourceState::RES_LOADED && !Attorney::SceneProjectManager::load( loadingScene ) )
        {
            return nullptr;
        }

        return loadingScene;
    }

    bool Project::unloadScene( Scene* scene )
    {
        DIVIDE_ASSERT( scene != nullptr );
        Attorney::ProjectManagerProject::waitForSaveTask( parent() );

        parent().platformContext().gui().onUnloadScene( scene );
        Attorney::SceneProjectManager::onRemoveActive( scene );
        return Attorney::SceneProjectManager::unload( scene );
    }

    void Project::setActiveScene( Scene* const scene )
    {
        DIVIDE_ASSERT( scene != nullptr );

        Attorney::ProjectManagerProject::waitForSaveTask( parent() );
        Attorney::SceneProjectManager::onRemoveActive( _scenePool.defaultSceneActive() ? _scenePool.defaultScene()
                                                                                        : getActiveScene() );

        _scenePool.activeScene( *scene );

        Attorney::SceneProjectManager::onSetActive( scene );
        if ( parent().sceneSaveCacheEnabled() && !LoadSave::loadScene( scene ) )
        {
            //corrupt save
        }

        parent().platformContext().gui().onChangeScene( scene );
        parent().platformContext().editor().onChangeScene( scene );
    }

    bool ProjectManager::OnStartup( PlatformContext& context )
    {
        return Attorney::SceneProjectManager::onStartup( context );
    }

    bool ProjectManager::OnShutdown( PlatformContext& context )
    {
        return Attorney::SceneProjectManager::onShutdown( context );
    }

    ProjectManager::ProjectManager( Kernel& parentKernel )
        : FrameListener( "ProjectManager", parentKernel.frameListenerMgr(), 2 )
        , InputAggregatorInterface()
        , KernelComponent( parentKernel )
    {
        processInput(false);
    }

    ProjectManager::~ProjectManager()
    {
        destroy();
    }


    bool ProjectManager::sceneLoadInFlight() const noexcept
    {
        return activeProject() != nullptr && activeProject()->sceneLoadInFlight();
    }

    Project::SceneLoadPoll ProjectManager::pollSceneLoad()
    {
        return activeProject() != nullptr ? activeProject()->pollSceneLoad() : Project::SceneLoadPoll::IDLE;
    }

    void ProjectManager::cancelSceneLoad() noexcept
    {
        if ( activeProject() != nullptr )
        {
            activeProject()->cancelSceneLoad();
        }
    }

    bool ProjectManager::loadComplete() const noexcept
    {
        if ( activeProject() == nullptr )
        {
            return false;
        }

        Scene* activeScene = activeProject()->scenePool().activeScene();
        return activeScene != nullptr && Attorney::SceneProjectManager::loadComplete( activeScene );
    }

    void ProjectManager::idle()
    {
        if ( _playerQueueDirty )
        {
            while ( !_playerAddQueue.empty() )
            {
                auto& [targetScene, playerSGN] = _playerAddQueue.front();
                addPlayerInternal( targetScene, playerSGN );
                _playerAddQueue.pop();
            }
            while ( !_playerRemoveQueue.empty() )
            {
                auto& [targetScene, playerSGN] = _playerRemoveQueue.front();
                removePlayerInternal( targetScene, playerSGN );
                _playerRemoveQueue.pop();
            }
            _playerQueueDirty = false;
        }
        else
        {
            Attorney::ProjectManagerProject::idle( activeProject() );
        }
    }

    ProjectIDs& ProjectManager::init()
    {
        if (!_init)
        {
            _init = true;
            DIVIDE_ASSERT( _availableProjects.empty() );
            parent().frameListenerMgr().registerFrameListener( this, 1 );

            _recast = std::make_unique<AI::Navigation::DivideRecast>();

            for ( U8 i = 0u; i < to_base( RenderStage::COUNT ); ++i )
            {
                _sceneGraphCullTimers[i] = &Time::ADD_TIMER( Util::StringFormat( "SceneGraph cull timer: {}", TypeUtil::RenderStageToString( static_cast<RenderStage>(i) ) ).c_str() );
            }

            LightPool::InitStaticData( parent().platformContext() );
        }

        _availableProjects.clear();
        std::string listingError;
        for ( const std::string& projectName : StartupLaunch::ListFolderNames( Paths::g_projectsLocation.fileSystemPath(), listingError ) )
        {
            if ( projectName.size() > StartupLaunch::MAX_NAME_BYTES )
            {
                Console::errorfn( "Project name [ {} ] exceeds {} bytes", projectName, StartupLaunch::MAX_NAME_BYTES );
                continue;
            }

            _availableProjects.emplace_back( ProjectID
            {
                ._guid = _ID( projectName ),
                ._name = projectName.c_str()
            });
        }
        if ( !listingError.empty() )
        {
            Console::errorfn( "{}", listingError );
        }

        return _availableProjects;
    }

    void ProjectManager::destroy()
    {
        if ( _init )
        {
            LightPool::DestroyStaticData();
            Console::printfn( LOCALE_STR( "STOP_SCENE_MANAGER" ) );
            // Console::printfn(Locale::Get("SCENE_MANAGER_DELETE"));
            _recast.reset();
            _init = false;
        }
    }

    ErrorCode ProjectManager::loadProject( const ProjectID& targetProject, const bool deferToStartOfFrame )
    {
        if (!deferToStartOfFrame)
        {
            _projectSwitchTarget = {};
            return loadProjectInternal( targetProject );
        }

        _projectSwitchTarget._targetProject = targetProject;
        return ErrorCode::NO_ERR;
    }


    ErrorCode ProjectManager::loadProjectInternal( const ProjectID& project, const std::optional<std::string>& sceneOverride, const bool asyncSceneLoad )
    {
        if ( _activeProject != nullptr )
        {
            Console::warnfn( LOCALE_STR( "WARN_PROJECT_CHANGE" ), _activeProject->id()._name, project._name );
            // A loader task still reads and writes the Project that is about to be destroyed
            _activeProject->drainSceneLoad();
        }

        _activeProject = std::make_unique<Project>( *this, project );

        const SceneEntries& sceneEntries = _activeProject->getSceneEntries();

        std::vector<std::string_view> sceneNames;
        sceneNames.reserve( sceneEntries.size() );
        for ( const SceneEntry& entry : sceneEntries )
        {
            sceneNames.emplace_back( entry._name.c_str(), entry._name.size() );
        }

        const auto sceneChoice = StartupLaunch::ChooseScene( sceneOverride, sceneNames, _activeProject->startupSceneConfig().startupScene, Config::DEFAULT_SCENE_NAME );
        if ( !sceneChoice._index.has_value() )
        {
            Console::errorfn( "Startup scene selection failed for project [ {} ]: {}", project._name, sceneChoice._error );
            return ErrorCode::MISSING_SCENE_DATA;
        }

        const SceneEntry* startupScene = &sceneEntries[*sceneChoice._index];
        SwitchSceneTarget sceneTarget
        {
            ._targetScene = *startupScene,
            ._unloadPreviousScene = true,
            ._loadInSeparateThread = asyncSceneLoad,
            ._deferToStartOfFrame = false,
            ._createIfNotExist = false
        };

        if ( !_activeProject->switchScene( sceneTarget ) )
        {
            Console::errorfn( LOCALE_STR( "ERROR_SCENE_LOAD" ), startupScene->_name.c_str() );
            return ErrorCode::MISSING_SCENE_DATA;
        }

        return ErrorCode::NO_ERR;
    }

    void ProjectManager::waitForSaveTask()
    {
        if ( _saveTask == nullptr )
        {
            return;
        }

        parent().platformContext().taskPool(TaskPoolType::LOW_PRIORITY).wait( *_saveTask );
    }

    bool ProjectManager::sceneSaveCacheEnabled() const
    {
        if constexpr( Config::Build::ENABLE_EDITOR )
        {
            const PlatformContext& context = platformContext();
            return !_openEditorAtStartup && !( context.hasEditor() && context.editor().running() );
        }
        else
        {
            return true;
        }
    }

    void ProjectManager::initPostLoadState( const bool openEditor ) noexcept
    {
        _openEditorAtStartup = openEditor;
        processInput(true);

        bool editorRunning = false;
        if constexpr( Config::Build::ENABLE_EDITOR )
        {
            if ( openEditor )
            {
                platformContext().editor().toggle( true );
            }
            editorRunning = platformContext().editor().running();
        }
        Console::printfn( LOCALE_STR( "START_ACTIVE_SCENE" ), activeProject()->id()._name, activeProject()->getActiveScene()->resourceName(),
                          editorRunning ? "Editor" : "Game" );
    }

    void ProjectManager::onResolutionChange( const SizeChangeParams& params )
    {
        if ( _init )
        {
            const F32 aspectRatio = to_F32( params.width ) / params.height;
            const Angle::DEGREES_F vFoV = Angle::to_VerticalFoV( Angle::DEGREES_F(platformContext().config().runtime.horizontalFOV), to_D64( aspectRatio ) );
            const float2 zPlanes( Camera::s_minNearZ, platformContext().config().runtime.cameraViewDistance );

            Scene* scene = activeSceneOrNull();
            if ( scene == nullptr )
            {
                return;
            }

            auto& players = Attorney::SceneProjectManager::getPlayers( scene );
            for ( const auto& crtPlayer : players )
            {
                if ( crtPlayer != nullptr )
                {
                    crtPlayer->camera()->setProjection( aspectRatio, vFoV, zPlanes );
                }
            }
        }
    }

    void ProjectManager::addPlayer( Scene* parentScene, SceneGraphNode* playerNode, const bool queue )
    {
        if ( queue )
        {
            _playerAddQueue.push( std::make_pair( parentScene, playerNode ) );
            _playerQueueDirty = true;
        }
        else
        {
            addPlayerInternal( parentScene, playerNode );
        }
    }

    void ProjectManager::addPlayerInternal( Scene* parentScene, SceneGraphNode* playerNode )
    {
        const I64 sgnGUID = playerNode->getGUID();

        auto& players = Attorney::SceneProjectManager::getPlayers( parentScene );

        for ( const auto& crtPlayer : players )
        {
            if ( crtPlayer && crtPlayer->getBoundNode()->getGUID() == sgnGUID )
            {
                return;
            }
        }

        U32 i = 0u;
        for ( ; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
        {
            if ( players[i] == nullptr )
            {
                break;
            }
        }

        if ( i < Config::MAX_LOCAL_PLAYER_COUNT )
        {
            players[i] = std::make_shared<Player>( to_U8( i ) );
            players[i]->camera()->fromCamera( *Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT ) );
            players[i]->camera()->setGlobalAxis(true, false, false);

            {
                const ResourcePath sceneDataFile = Scene::GetSceneRootFolder( parentScene->parent() ) / (parentScene->resourceName() + ".xml");
                XML::Document document;
                if ( XML::readXML( sceneDataFile, document ) )
                {
                    players[i]->camera()->loadFromXML( document.root() );
                }
            }

            playerNode->get<UnitComponent>()->setUnit( players[i] );
            Attorney::SceneProjectManager::onPlayerAdd( parentScene, players[i] );
        }
    }

    void ProjectManager::removePlayer( Scene* parentScene, SceneGraphNode* playerNode, const bool queue )
    {
        if ( queue )
        {
            _playerRemoveQueue.push( std::make_pair( parentScene, playerNode ) );
            _playerQueueDirty = true;
        }
        else
        {
            removePlayerInternal( parentScene, playerNode );
        }
    }

    void ProjectManager::removePlayerInternal( Scene* parentScene, SceneGraphNode* playerNode )
    {
        if ( playerNode == nullptr )
        {
            return;
        }

        const I64 targetGUID = playerNode->getGUID();

        auto& players = Attorney::SceneProjectManager::getPlayers( parentScene );
        for ( U32 i = 0; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
        {
            if ( players[i] != nullptr && players[i]->getBoundNode()->getGUID() == targetGUID )
            {
                Attorney::SceneProjectManager::onPlayerRemove( parentScene, players[i] );
                players[i] = nullptr;
                break;
            }
        }
    }

    void ProjectManager::getNodesInScreenRect( const Rect<I32>& screenRect, const Camera& camera, vector<SceneGraphNode*>& nodesOut, vector<SGNRayResult>& rayResults, PhysicsRayQueryScratch& rayScratch ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        constexpr SceneNodeType s_ignoredNodes[6]
        {
            SceneNodeType::TYPE_TRANSFORM,
            SceneNodeType::TYPE_WATER,
            SceneNodeType::TYPE_SKY,
            SceneNodeType::TYPE_PARTICLE_EMITTER,
            SceneNodeType::TYPE_INFINITEPLANE,
            SceneNodeType::TYPE_VEGETATION
        };

        constexpr size_t maxBoxSelectionNodes = 1024u;
        static VisibleNodeList<VisibleNode> inRectList;
        static VisibleNodeList<VisibleNode> LoSList;

        nodesOut.clear();
        inRectList.reset();
        LoSList.reset();
        inRectList.reserveForAppend( maxBoxSelectionNodes );
        rayResults.clear();

        const auto& sceneGraph = activeProject()->getActiveScene()->sceneGraph();
        const float3& eye = camera.snapshot()._eye;
        const float2  zPlanes = camera.snapshot()._zPlanes;

        SGNIntersectionParams intersectionParams = {};
        intersectionParams._includeTransformNodes = false;
        intersectionParams._ignoredTypes = &s_ignoredNodes[0];
        intersectionParams._ignoredTypesCount = std::size(s_ignoredNodes);

        const GFXDevice& gfx = parent().platformContext().gfx();

        const auto CheckPointLoS = [&]( const float3& point, const I64 nodeGUID, const I64 parentNodeGUID ) -> bool
        {
            intersectionParams._ray = { point, point.direction( eye ) };
            intersectionParams._range = { 0.f, zPlanes.y };

            const F32 distanceToPoint = eye.distance( point );

            sceneGraph->intersect( intersectionParams, rayResults, rayScratch );

            for ( const SGNRayResult& result : rayResults )
            {
                if ( result.sgnGUID == nodeGUID ||
                    result.sgnGUID == parentNodeGUID )
                {
                    continue;
                }

                // A ray that starts inside a volume (the sky dome, a neighbour's bounds) is not occluded by it.
                // Hover picking skips these hits for the same reason.
                if ( !result.inside && result.dist < distanceToPoint )
                {
                    return false;
                }
            }
            return true;
        };

        const auto HasLoSToCamera = [&]( SceneGraphNode* node, const float3& point )
        {
            I64 parentNodeGUID = -1;
            const I64 nodeGUID = node->getGUID();
            if ( Is3DObject( node->getNode().type() ) )
            {
                parentNodeGUID = node->parent()->getGUID();
            }
            return CheckPointLoS( point, nodeGUID, parentNodeGUID );
        };

        const auto IsNodeInRect = [&screenRect, &camera, &gfx]( SceneGraphNode* node )
        {
            DIVIDE_ASSERT( node != nullptr );
            const SceneNode& sNode = node->getNode();
            if ( Is3DObject( sNode.type() ))
            {
                auto* sComp = node->get<SelectionComponent>();
                if ( sComp == nullptr &&
                    (sNode.type() == SceneNodeType::TYPE_SUBMESH) )
                {
                    if ( node->parent() != nullptr )
                    {
                        // Already selected. Skip.
                        if ( node->parent()->hasFlag( SceneGraphNode::Flags::SELECTED ) )
                        {
                            return false;
                        }
                        sComp = node->parent()->get<SelectionComponent>();
                    }
                }
                if ( sComp != nullptr && sComp->enabled() )
                {
                    const BoundsComponent* bComp = node->get<BoundsComponent>();
                    if ( bComp != nullptr )
                    {
                        const float3& center = bComp->getBoundingSphere()._sphere.center;
                        const vec2<U16> resolution = gfx.renderingResolution();
                        const Rect<I32> targetViewport( 0, 0, to_I32( resolution.width ), to_I32( resolution.height ) );
                        return screenRect.contains( camera.project( center, targetViewport ) );
                    }
                }
            }

            return false;
        };

        //Step 1: Grab ALL nodes in rect
        for ( size_t i = 0u; i < _recentlyRenderedNodes.size(); ++i )
        {
            const VisibleNode& node = _recentlyRenderedNodes.node( i );
            if ( IsNodeInRect( node._node ) )
            {
                inRectList.append( node );
                if ( inRectList.size() == maxBoxSelectionNodes )
                {
                    break;
                }
            }
        }

        //Step 2: Check Straight LoS to camera
        LoSList.reserveForAppend( inRectList.size() );
        for ( size_t i = 0u; i < inRectList.size(); ++i )
        {
            const VisibleNode& node = inRectList.node( i );
            if ( HasLoSToCamera( node._node, node._node->get<BoundsComponent>()->getBoundingSphere()._sphere.center ) )
            {
                LoSList.append( node );
            }
            else
            {
                // This is gonna hurt.The raycast failed, but the node might still be visible
                const OBB& obb = node._node->get<BoundsComponent>()->getOBB();
                for ( U8 p = 0; p < 8; ++p )
                {
                    if ( HasLoSToCamera( node._node, obb.cornerPoint( p ) ) )
                    {
                        LoSList.append( node );
                        break;
                    }
                }
            }
        }

        //Step 3: Create list of visible nodes
        for ( size_t i = 0; i < LoSList.size(); ++i )
        {
            SceneGraphNode* parsedNode = LoSList.node( i )._node;
            if ( parsedNode != nullptr )
            {
                while ( true )
                {
                    const SceneNode& node = parsedNode->getNode();
                    if ( node.type() == SceneNodeType::TYPE_SUBMESH )
                    {
                        parsedNode = parsedNode->parent();
                    }
                    else
                    {
                        break;
                    }
                }

                if ( eastl::find( cbegin( nodesOut ), cend( nodesOut ), parsedNode ) == cend( nodesOut ) )
                {
                    nodesOut.push_back( parsedNode );
                }
            }
        }
    }

    bool ProjectManager::frameStarted( [[maybe_unused]] const FrameEvent& evt )
    {
        if ( _init )
        {
            if ( IsSet(_projectSwitchTarget) && !sceneLoadInFlight() && loadProjectInternal( std::exchange( _projectSwitchTarget, {} )._targetProject ) != ErrorCode::NO_ERR )
            {
                return false;
            }

            if ( !Attorney::ProjectManagerProject::onFrameStart( *activeProject() ) )
            {
                return false;
            }

            Scene* activeScene = activeProject()->getActiveScene();
            if ( RenderSmokeTest::Enabled() ) [[unlikely]]
            {
                const U32 resetAtPresent = RenderSmokeTest::ResetSimulationAtPresent();
                if ( resetAtPresent != 0u && !_smokeSimulationResetRequested && RenderSmokeTest::PresentCount() >= resetAtPresent )
                {
                    _smokeSimulationResetRequested = true;
                    activeScene->requestSimulationReset();
                    // Captures the defaults again once the reset has been applied, so the run carries on as a fresh simulation
                    activeScene->beginSimulation();
                }
            }

            return Attorney::SceneProjectManager::frameStarted( activeScene );
        }

        return true;
    }

    bool ProjectManager::frameEnded( [[maybe_unused]] const FrameEvent& evt )
    {
        if ( _init )
        {
            if (!Attorney::ProjectManagerProject::onFrameEnd( *activeProject() ))
            {
                return false;
            }

            if ( _autoSaveQueued )
            {
                _autoSaveQueued = false;
                if ( sceneSaveCacheEnabled() && !saveActiveScene( true, true ) )
                {
                    NOP();
                }
            }

            return Attorney::SceneProjectManager::frameEnded( activeProject()->getActiveScene() );
        }

        return true;
    }

    void ProjectManager::updateSceneState( const U64 deltaGameTimeUS, const U64 deltaAppTimeUS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Scene* activeScene = activeProject()->getActiveScene();
        DIVIDE_ASSERT( activeScene->getState() == ResourceState::RES_LOADED );
        // Update internal timers
        _elapsedGameTime += deltaGameTimeUS;
        _elapsedGameTimeMS = Time::MicrosecondsToMilliseconds<U32>( _elapsedGameTime );
        _elapsedAppTime += deltaAppTimeUS;
        _elapsedAppTimeMS = Time::MicrosecondsToMilliseconds<U32>( _elapsedAppTime );

        const Scene::DayNightData& dayNightData = activeScene->dayNightData();

        const FColour3 sunColour = dayNightData._sunLight != nullptr
            ? dayNightData._sunLight->getDiffuseColour()
            : DefaultColours::WHITE.rgb;

        const GFXDevice& gfx = parent().platformContext().gfx();
        SceneShaderData* sceneData = gfx.sceneData().get();

        const Angle::DEGREES_F sunAltitudeMax =                  ( activeScene->getCurrentSunDetails().altitudeMax );
        const Angle::DEGREES_F sunAltitude    = Angle::to_DEGREES( activeScene->getCurrentSunDetails().altitude );
        const Angle::DEGREES_F sunAzimuth     = Angle::to_DEGREES( activeScene->getCurrentSunDetails().azimuth );

        sceneData->sunDetails( activeScene->getSunDirection(), sunColour, (sunAltitude / sunAltitudeMax), sunAzimuth);
        sceneData->appData( _elapsedGameTimeMS, _elapsedAppTimeMS, gfx.materialDebugFlag() );

        //_sceneData->skyColour(horizonColour, zenithColour);

        FogDetails fog = activeScene->state()->renderState().fogDetails();
        fog._colourSunScatter.rgb = sunColour;

        if ( !platformContext().config().rendering.enableFog )
        {
            fog._colourAndDensity.a = 0.f;
        }
        sceneData->fogDetails( fog );

        const auto& activeSceneState = activeScene->state();
        sceneData->windDetails( activeSceneState->windDirX(),
                               0.0f,
                               activeSceneState->windDirZ(),
                               activeSceneState->windSpeed() );

        Attorney::GFXDeviceProjectManager::shadowingSettings( _parent.platformContext().gfx(), activeSceneState->lightBleedBias(), activeSceneState->minShadowVariance() );

        activeScene->updateSceneState( deltaGameTimeUS );

        U8 index = 0u;

        const auto& waterBodies = activeSceneState->waterBodies();
        for ( const auto& body : waterBodies )
        {
            if ( index >= GLOBAL_WATER_BODIES_COUNT )
            {
                break;
            }
            sceneData->waterDetails( index++, body );
        }
        for ( ; index < GLOBAL_WATER_BODIES_COUNT; ++index )
        {
            sceneData->waterDetails( index, WaterBodyData{} );
        }
        _saveTimer += deltaGameTimeUS;

        if ( !RenderSmokeTest::Enabled() && sceneSaveCacheEnabled() && _saveTimer >= Time::SecondsToMicroseconds<U64>( Config::Build::IS_DEBUG_BUILD ? 5 : 10 ) )
        {
            // Serialized at frame end: the scene must not be read while the update loop is still changing it.
            _autoSaveQueued = true;
            _saveTimer = 0ULL;
        }
        if ( dayNightData._skyInstance != nullptr )
        {
            _parent.platformContext().gfx().getRenderer().postFX().isDayTime( dayNightData._skyInstance->isDay() );
        }
    }

    void ProjectManager::updateCameraAnimations( const U64 deltaSimTimeUS, const U64 deltaAppTimeUS, const bool simulationPaused )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( RenderSmokeTest::CameraScriptRequested() ) [[unlikely]]
        {
            RenderSmokeTest::UpdateCameraScript( activePlayerCount() > 0u ? playerCamera( 0u, false ) : nullptr );
        }

        const SceneGraph* sceneGraph = activeProject()->getActiveScene()->sceneGraph().get();
        const F32 interpolationFactor = to_F32( GFXDevice::FrameInterpolationFactor() );

        // Aim at the interpolated position that rendering uses, so a camera tracking a moving node doesn't jitter
        CameraAnimator::Update( deltaSimTimeUS, deltaAppTimeUS, simulationPaused, [sceneGraph, interpolationFactor]( const I64 nodeGUID, float3& positionOut )
        {
            const SceneGraphNode* node = sceneGraph->findNode( nodeGUID );
            const TransformComponent* transform = node != nullptr ? node->get<TransformComponent>() : nullptr;
            if ( transform == nullptr )
            {
                return false;
            }

            const TransformComponent::Values& world = transform->world();
            positionOut = Lerp( world._previousValues._translation, world._values._translation, interpolationFactor );
            return true;
        }, interpolationFactor );

        // Depth of field is a global PostFX setting, so only the camera rendering the first player drives it
        PostFX& postFX = _parent.platformContext().gfx().getRenderer().postFX();
        constexpr PlayerIndex firstPlayer = 0u;
        const Camera* renderCamera = activePlayerCount() > firstPlayer ? playerCamera( firstPlayer, false ) : nullptr;
        float2 depthOfField{};
        if ( renderCamera != nullptr && CameraAnimator::GetDepthOfField( *renderCamera, depthOfField ) )
        {
            postFX.depthOfFieldOverride( depthOfField );
        }
        else
        {
            postFX.clearDepthOfFieldOverride();
        }
    }

    void ProjectManager::drawCustomUI( const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        //Set a 2D camera for rendering
        GFX::EnqueueCommand<GFX::SetCameraCommand>( bufferInOut)->_cameraSnapshot = Camera::GetUtilityCamera( Camera::UtilityCamera::_2D )->snapshot();
        GFX::EnqueueCommand<GFX::SetViewportCommand>( bufferInOut )->_viewport = targetViewport;

        Attorney::SceneProjectManager::drawCustomUI( activeProject()->getActiveScene(), targetViewport, bufferInOut, memCmdInOut );
    }

    void ProjectManager::postRender( GFX::CommandBuffer& bufferInOut, [[maybe_unused]] GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Scene* activeScene = activeProject()->getActiveScene();
        if ( activeScene->state()->screenshotRequestQueued() )
        {
            platformContext().gfx().screenshot( Util::StringFormat("Frame_{}", GFXDevice::FrameCount()), bufferInOut);
            activeScene->state()->screenshotRequestQueued(false);
        }
    }

    void ProjectManager::debugDraw( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Scene* activeScene = activeProject()->getActiveScene();

        Attorney::SceneProjectManager::debugDraw( activeScene, bufferInOut, memCmdInOut );
        platformContext().pfx().debugDraw(playerCamera()->snapshot()._eye, bufferInOut, memCmdInOut);
        // Draw bounding boxes, skeletons, axis gizmo, etc.
        platformContext().gfx().debugDraw( activeScene->state()->renderState(), bufferInOut, memCmdInOut );
    }

    Camera* ProjectManager::playerCamera( const PlayerIndex idx, const bool skipOverride ) const noexcept
    {
        if ( activePlayerCount() <= idx )
        {
            return nullptr;
        }

        Scene* activeScene = activeProject()->getActiveScene();
        if ( !skipOverride )
        {
            Camera* overrideCamera = activeScene->state()->playerState( idx ).overrideCamera();
            if ( overrideCamera != nullptr )
            {
                return overrideCamera;
            }
        }

        return Attorney::SceneProjectManager::getPlayers(activeScene)[idx]->camera();
    }

    Camera* ProjectManager::playerCamera( const bool skipOverride ) const noexcept
    {
        return playerCamera( _currentPlayerPass, skipOverride );
    }

    void ProjectManager::currentPlayerPass( const PlayerIndex idx )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        _currentPlayerPass = idx;
        Attorney::SceneProjectManager::currentPlayerPass( activeProject()->getActiveScene(), _currentPlayerPass );
    }

    void ProjectManager::editorPreviewNode( const I64 editorPreviewNode ) noexcept
    {
        activeProject()->getActiveScene()->state()->renderState().singleNodeRenderGUID( editorPreviewNode );
    }

    BoundingSphere ProjectManager::moveCameraToNode( Camera* camera, const SceneGraphNode* targetNode ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        BoundingSphere bSphere;
        float3 targetPos = WORLD_Z_NEG_AXIS;
        float3 eyePos = VECTOR3_ZERO;

        if ( camera == nullptr )
        {
            camera = playerCamera();
        }

        /// Root node just means a teleport to (0,0,0)
        if ( targetNode->parent() != nullptr )
        {
            bSphere = SceneGraph::GetBounds(targetNode);
            targetPos = bSphere._sphere.center;
            eyePos = targetPos - (bSphere._sphere.radius * 1.5f * camera->viewMatrix().getForwardDirection());
        }
        else
        {
            bSphere.setCenter(VECTOR3_ZERO);
            bSphere.setRadius(1.f);
        }

        camera->lookAt( eyePos, targetPos );
        return bSphere;
    }

    bool ProjectManager::saveNode( const SceneGraphNode* targetNode ) const
    {
        return LoadSave::saveNodeToXML( activeProject()->getActiveScene(), targetNode );
    }

    bool ProjectManager::loadNode( SceneGraphNode* targetNode, const bool rebaseDefault ) const
    {
        return LoadSave::loadNodeFromXML( activeProject()->getActiveScene(), targetNode, rebaseDefault );
    }

    
    void ProjectManager::getSortedReflectiveNodes( const Camera* camera, const bool inView, VisibleNodeList<>& nodesOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        static vector<SceneGraphNode*> allNodes = {};
        activeProject()->getActiveScene()->sceneGraph()->getNodesByType( { SceneNodeType::TYPE_WATER, SceneNodeType::TYPE_SUBMESH, SceneNodeType::TYPE_SPHERE_3D, SceneNodeType::TYPE_BOX_3D, SceneNodeType::TYPE_QUAD_3D }, allNodes );

        erase_if( allNodes,
                 []( SceneGraphNode* node ) noexcept ->  bool
        {
            Handle<Material> mat = node->get<RenderingComponent>()->getMaterialInstance();
            return node->getNode().type() != SceneNodeType::TYPE_WATER && (mat == INVALID_HANDLE<Material> || !Get(mat)->isReflective());
        } );

        if ( inView )
        {
            NodeCullParams cullParams = {};
            cullParams._lodThresholds = activeProject()->getActiveScene()->state()->renderState().lodThresholds();
            cullParams._stagePass._stage = RenderStage::DISPLAY;
            cullParams._cameraEyePos = camera->snapshot()._eye;
            cullParams._rangeCameraEyePos = cullParams._cameraEyePos;
            cullParams._frustum = &camera->getFrustum();
            cullParams._cullMaxDistance = activeProject()->getActiveScene()->state()->renderState().generalVisibility();

            RenderPassCuller::FrustumCull( parent().platformContext(), cullParams, to_base( CullOptions::DEFAULT_CULL_OPTIONS ), allNodes, nodesOut );
        }
        else
        {
            RenderPassCuller::ToVisibleNodes( camera, allNodes, nodesOut );
        }
    }

    void ProjectManager::getSortedRefractiveNodes( const Camera* camera, const bool inView, VisibleNodeList<>& nodesOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        static vector<SceneGraphNode*> allNodes = {};
        activeProject()->getActiveScene()->sceneGraph()->getNodesByType( { SceneNodeType::TYPE_WATER, SceneNodeType::TYPE_SUBMESH, SceneNodeType::TYPE_SPHERE_3D, SceneNodeType::TYPE_BOX_3D, SceneNodeType::TYPE_QUAD_3D }, allNodes );

        erase_if( allNodes,
                 []( SceneGraphNode* node ) noexcept ->  bool
        {
            Handle<Material> mat = node->get<RenderingComponent>()->getMaterialInstance();
            return node->getNode().type() != SceneNodeType::TYPE_WATER && (mat == INVALID_HANDLE<Material> || !Get(mat)->isRefractive());
        } );
        if ( inView )
        {
            NodeCullParams cullParams = {};
            cullParams._lodThresholds = activeProject()->getActiveScene()->state()->renderState().lodThresholds();
            cullParams._stagePass._stage = RenderStage::DISPLAY;
            cullParams._cameraEyePos = camera->snapshot()._eye;
            cullParams._rangeCameraEyePos = cullParams._cameraEyePos;
            cullParams._frustum = &camera->getFrustum();
            cullParams._cullMaxDistance = activeProject()->getActiveScene()->state()->renderState().generalVisibility();

            RenderPassCuller::FrustumCull( parent().platformContext(), cullParams, to_base( CullOptions::DEFAULT_CULL_OPTIONS ), allNodes, nodesOut );
        }
        else
        {
            RenderPassCuller::ToVisibleNodes( camera, allNodes, nodesOut );
        }
    }

    const VisibleNodeList<>& ProjectManager::getRenderedNodeList() const noexcept
    {
        return _recentlyRenderedNodes;
    }

    void ProjectManager::initDefaultCullValues( const RenderStage stage, NodeCullParams& cullParamsInOut ) noexcept
    {
        Scene* activeScene = activeProject()->getActiveScene();

        cullParamsInOut._stagePass._stage = stage;
        cullParamsInOut._lodThresholds = activeScene->state()->renderState().lodThresholds( stage );
        if ( stage != RenderStage::SHADOW )
        {
            cullParamsInOut._cullMaxDistance = activeScene->state()->renderState().generalVisibility();
        }
        else
        {
            cullParamsInOut._cullMaxDistance = F32_MAX;
        }
    }

    void ProjectManager::cullSceneGraph( const NodeCullParams& params, const U16 cullFlags, VisibleNodeList<>& nodesOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Time::ScopedTimer timer( *_sceneGraphCullTimers[to_U32( params._stagePass._stage )] );

        Scene* activeScene = activeProject()->getActiveScene();
        RenderPassCuller::FrustumCull( params, cullFlags, *activeScene->sceneGraph(), *activeScene->state(), _parent.platformContext(), nodesOut );

        if ( params._stagePass._stage == RenderStage::DISPLAY )
        {
            _recentlyRenderedNodes = nodesOut;
        }
    }

    void ProjectManager::findNode( const float3& cameraEye, const I64 nodeGUID, const bool includeSky, VisibleNodeList<>& nodesOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( nodeGUID != -1 )
        {
            SceneGraph* sceneGraph = activeProject()->getActiveScene()->sceneGraph().get();
            SceneGraphNode* sgn = sceneGraph->findNode( nodeGUID );
            if ( sgn != nullptr )
            {
                // A preview adds a subtree and optionally the sky, all of them scene graph nodes
                nodesOut.reserveForAppend( sceneGraph->getTotalNodeCount() );
                AppendPreviewSubtree( sgn, cameraEye, nodesOut );

                if ( includeSky )
                {
                    const auto& skies = sceneGraph->getNodesByType( SceneNodeType::TYPE_SKY );
                    if ( !skies.empty() )
                    {
                        AppendPreviewNode( skies.front(), cameraEye, nodesOut );
                    }
                }
                nodesOut.settle();
            }
        }
    }

    LightDataBinding ProjectManager::prepareLightData( const RenderStagePass stagePass, const CameraSnapshot& cameraSnapshot, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        const RenderStage stage = stagePass._stage;
        if ( stage != RenderStage::SHADOW )
        {
            Scene* scene = activeProject()->getActiveScene();
            LightPool* pool = scene->lightPool().get();
            pool->sortLightData( stage, cameraSnapshot );
            LightDataBinding binding = pool->uploadLightData( stage, cameraSnapshot, memCmdInOut );
            const Decals::ViewBinding decals = scene->decalPool()->prepareView( stage, stagePass._variant, cameraSnapshot, memCmdInOut );
            binding._decals = decals._visibleList;
            binding._decalCount = decals._visibleCount;
            return binding;
        }
        return {};
    }

    void ProjectManager::onChangeFocus( const bool hasFocus )
    {
        if ( !_init )
        {
            return;
        }

        if ( Scene* scene = activeSceneOrNull() )
        {
            scene->onChangeFocus( hasFocus );
        }
    }

    // returns selection callback id
    size_t ProjectManager::addSelectionCallback(const DELEGATE<void, U8, const vector<SceneGraphNode*>&>& selectionCallback)
    {
        static std::atomic_size_t index = 0u;

        const size_t idx = index.fetch_add(1u);
        _selectionChangeCallbacks.push_back(std::make_pair(idx, selectionCallback));
        return idx;
    }

    bool ProjectManager::removeSelectionCallback(const size_t idx)
    {
        return dvd_erase_if(_selectionChangeCallbacks, [idx](const auto& entry) noexcept
            {
                return entry.first == idx;
            });
    }

    bool ProjectManager::resetSelection( const PlayerIndex idx, const bool resetIfLocked )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( Attorney::SceneProjectManager::resetSelection( activeProject()->getActiveScene(), idx, resetIfLocked ) )
        {
            for ( auto& cbk : _selectionChangeCallbacks )
            {
                cbk.second( idx, {} );
            }
            return true;
        }

        return false;
    }

    void ProjectManager::setSelected( const PlayerIndex idx, const vector<SceneGraphNode*>& SGNs, const bool recursive )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Attorney::SceneProjectManager::setSelected( activeProject()->getActiveScene(), idx, SGNs, recursive );
        for ( auto& cbk : _selectionChangeCallbacks )
        {
            cbk.second( idx, SGNs );
        }
    }

    void ProjectManager::onNodeDestroy( Scene* parentScene, [[maybe_unused]] SceneGraphNode* node )
    {
        auto& players = Attorney::SceneProjectManager::getPlayers( parentScene );
        for ( U32 i = 0; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
        {
            if ( players[i] != nullptr && !resetSelection( players[i]->index(), true ) )
            {
                DIVIDE_UNEXPECTED_CALL();
            }
        }
    }

    void ProjectManager::mouseMovedExternally( const Input::MouseMoveEvent& arg )
    {
        if ( Scene* scene = activeSceneOrNull() )
        {
            Attorney::SceneProjectManager::clearHoverTarget( scene, arg );
        }
    }

    Scene* ProjectManager::activeSceneOrNull() const noexcept
    {
        return _activeProject != nullptr ? _activeProject->getActiveScene() : nullptr;
    }

    SceneEnvironmentProbePool* ProjectManager::getEnvProbes() const noexcept
    {
        return Attorney::SceneProjectManager::getEnvProbes( activeProject()->getActiveScene() );
    }

    U8 ProjectManager::activePlayerCount() const noexcept
    {
        return activeProject()->getActiveScene()->playerCount();
    }

    std::pair<Handle<Texture>, SamplerDescriptor> ProjectManager::getSkyTexture() const
    {
        const auto& skies = activeProject()->getActiveScene()->sceneGraph()->getNodesByType( SceneNodeType::TYPE_SKY );
        if ( !skies.empty() )
        {
            const Sky& sky = skies.front()->getNode<Sky>();
            return std::make_pair( sky.activeSkyBox(), sky.skyboxSampler() );
        }

        return { INVALID_HANDLE<Texture>, {} };
    }

    ///--------------------------Input Management-------------------------------------///

    bool ProjectManager::onKeyInternal( Input::KeyEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onKey(argInOut);
    }

    bool ProjectManager::onMouseMovedInternal( Input::MouseMoveEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onMouseMoved(argInOut);
    }

    bool ProjectManager::onMouseButtonInternal( Input::MouseButtonEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onMouseButton(argInOut);
    }

    bool ProjectManager::onJoystickButtonInternal( Input::JoystickEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onJoystickButton(argInOut);
    }

    bool ProjectManager::onJoystickAxisMovedInternal( Input::JoystickEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onJoystickAxisMoved(argInOut);
    }

    bool ProjectManager::onJoystickPovMovedInternal( Input::JoystickEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onJoystickPovMoved(argInOut);
    }

    bool ProjectManager::onJoystickBallMovedInternal( Input::JoystickEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onJoystickBallMoved(argInOut);
    }

    bool ProjectManager::onJoystickRemapInternal( Input::JoystickEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onJoystickRemap(argInOut);
    }

    bool ProjectManager::onTextInputInternal( Input::TextInputEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onTextInput(argInOut);
    }

    bool ProjectManager::onTextEditInternal( Input::TextEditEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onTextEdit(argInOut);
    }

    bool ProjectManager::onDeviceAddOrRemoveInternal( Input::InputEvent& argInOut)
    {
        Scene* scene = activeSceneOrNull();
        return scene != nullptr && scene->input()->onDeviceAddOrRemove(argInOut);
    }

    PlatformContext& ProjectManager::platformContext() noexcept
    {
        return parent().platformContext();
    }

    const PlatformContext& ProjectManager::platformContext() const noexcept
    {
        return parent().platformContext();
    }

    namespace
    {
        constexpr const char* g_saveFile = "current_save.sav";
        constexpr const char* g_bakSaveFile = "save.bak";
    }

    bool LoadSave::loadScene( Scene* activeScene )
    {
        if ( activeScene->state()->saveLoadDisabled() )
        {
            return true;
        }

        const Str<256>& sceneName = activeScene->resourceName();

        const ResourcePath path = Paths::g_saveLocation / sceneName;

        bool isLoadFromBackup = false;
        // If file is missing, restore from bak
        if ( !fileExists( path / g_saveFile ) )
        {
            isLoadFromBackup = true;

            // Save file might be deleted if it was corrupted
            if ( copyFile( path, g_bakSaveFile, path, g_saveFile, false ) != FileError::NONE )
            {
                NOP();
            }
        }

        ByteBuffer save;
        if ( save.loadFromFile( path, g_saveFile ) )
        {
            auto tempVer = decltype(BYTE_BUFFER_VERSION){0};
            save >> tempVer;
            if ( tempVer == BYTE_BUFFER_VERSION )
            {
                if ( !Attorney::SceneLoadSave::load( activeScene, save ) )
                {
                    //Remove the save and try the backup
                    if ( deleteFile( path, g_saveFile ) != FileError::NONE )
                    {
                        NOP();
                    }
                    if ( !isLoadFromBackup )
                    {
                        return loadScene( activeScene );
                    }
                }
            }
        }
        return false;
    }


    bool LoadSave::saveNodeToXML( Scene* activeScene, const SceneGraphNode* node )
    {
        return Attorney::SceneLoadSave::saveNodeToXML( activeScene, node );
    }

    bool LoadSave::loadNodeFromXML( Scene* activeScene, SceneGraphNode* node, const bool rebaseDefault )
    {
        return Attorney::SceneLoadSave::loadNodeFromXML( activeScene, node, rebaseDefault );
    }

    bool LoadSave::serializeSceneCache( Scene* activeScene, ByteBuffer& dataOut )
    {
        dataOut.clear();
        if ( activeScene->state()->saveLoadDisabled() )
        {
            return true;
        }

        dataOut << BYTE_BUFFER_VERSION;
        return Attorney::SceneLoadSave::save( activeScene, dataOut );
    }

    bool LoadSave::writeSceneCache( const std::string_view sceneName, ByteBuffer& data )
    {
        if ( data.bufferEmpty() )
        {
            return true;
        }

        const ResourcePath path = Paths::g_saveLocation / sceneName;
        if ( copyFile( path, g_saveFile, path, g_bakSaveFile, true ) != FileError::NONE )
        {
            return false;
        }

        const bool ret = data.dumpToFile( path, g_saveFile );
        DIVIDE_ASSERT( ret );
        return ret;
    }

    bool LoadSave::snapshotSceneXML( const Scene* activeScene, XML::SaveSnapshot& snapshotOut )
    {
        return Attorney::SceneLoadSave::saveXML( activeScene, snapshotOut );
    }

    bool ProjectManager::saveActiveScene( bool toCache, const bool deferred, const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, bool>& finishCallback )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Scene* activeScene = activeProject()->getActiveScene();

        // Ignore any auto-save (or manual saves) on the default scene
        if ( activeScene->getGUID() == Scene::DEFAULT_SCENE_GUID )
        {
            return true;
        }

        TaskPool& pool = parent().platformContext().taskPool( TaskPoolType::LOW_PRIORITY );
        if ( _saveTask != nullptr )
        {
            if ( !Finished( *_saveTask ) )
            {
                if ( toCache )
                {
                    return false;
                }
            }
            // A manual save waits for any autosave that is still writing.
            pool.wait( *_saveTask );
        }

        // Serialize here, on the calling thread; the task only writes the files.
        if ( toCache )
        {
            auto saveData = std::make_shared<ByteBuffer>();
            const bool serialized = LoadSave::serializeSceneCache( activeScene, *saveData );
            const string sceneName = activeScene->resourceName().c_str();
            _saveTask = CreateTask( nullptr,
                                   [saveData, serialized, sceneName, finishCallback]( const Task& /*parentTask*/ )
            {
                const bool ret = serialized && LoadSave::writeSceneCache( sceneName, *saveData );
                if ( finishCallback )
                {
                    finishCallback( ret );
                }
            });
        }
        else
        {
            auto snapshot = std::make_shared<XML::SaveSnapshot>();
            const bool snapshotted = LoadSave::snapshotSceneXML( activeScene, *snapshot );
            const string sceneName = activeScene->resourceName().c_str();
            _saveTask = CreateTask( nullptr,
                                   [snapshot, snapshotted, sceneName, msgCallback, finishCallback]( const Task& /*parentTask*/ )
            {
                const bool ret = snapshotted && XML::writeSnapshot( *snapshot, msgCallback );
                Console::printfn( LOCALE_STR( "XML_SAVE_SCENE_END" ), sceneName );
                if ( finishCallback )
                {
                    finishCallback( ret );
                }
            });
        }
        pool.enqueue( *_saveTask, deferred ? TaskPriority::HIGH : TaskPriority::REALTIME );

        return true;
    }

    bool ProjectManager::networkUpdate( [[maybe_unused]] const U64 frameCount )
    {
        return true;
    }

} //namespace Divide
