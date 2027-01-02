// Copyright (c) 2026 DIVIDE-Studio
// Copyright (c) 2009-2026 Ionut Cava

#include "Core/Headers/RenderResolution.h"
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
#include "Rendering/Lighting/Headers/VolumetricScattering.h"
#include "Rendering/Decals/Headers/DecalPool.h"

#include "Scenes/Headers/ScenePool.h"
#include "Scenes/Headers/SceneInput.h"
#include "Scenes/Headers/SceneShaderData.h"
#include "Scripting/Headers/SceneScript.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneStateCache.h"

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
#include "ECS/Systems/Headers/RigidBodySystem.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{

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
            nodesOut.reserveForAppend( 1u );
            nodesOut.append( temp );
        }

        [[nodiscard]] VolumetricScattering::DistantGlow SceneHazeGlow( PlatformContext& context, const Scene& scene )
        {
            const DirectionalLightComponent* sunLight = scene.dayNightData()._sunLight;
            if ( sunLight == nullptr )
            {
                return {};
            }

            const Configuration::Rendering& config = context.config().rendering;
            const bool isMarched = config.shadowMapping.enabled &&
                                   config.shadowMapping.csm.enabled &&
                                   sunLight->castsShadows() &&
                                   sunLight->volumetricScattering() &&
                                   context.gfx().getRenderer().postFX().getFilterState( FilterType::FILTER_VOLUMETRIC_SCATTERING );

            const FColour3 glowColour = sunLight->getDiffuseColour() * Sun::HazeGlowTint( scene.getCurrentSunDetails().altitude );
            return VolumetricScattering::ComputeDistantGlow( VolumetricScattering::Sanitise( config.postFX.volumetricScattering ),
                                                             glowColour * scene.sunIntensity(),
                                                             isMarched ? std::optional<F32>{ sunLight->volumetricIntensity() } : std::nullopt,
                                                             scene.state()->renderState().fogSunGlow() );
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

        /// Ignores case and also finds a scene file or folder on its own. True if the folder can't be listed
        [[nodiscard]] bool IsSceneOnDisk( const ResourcePath& scenesPath, const std::string_view name )
        {
            vector<DirectoryEntry> entries;
            if ( listDirectory( scenesPath, false, entries ) != FileError::NONE )
            {
                return true;
            }

            const string sceneFile = string{ name } + ".xml";
            const string temporaryFile = sceneFile + ".tmp"; // Writing the scene's file would replace it
            return std::ranges::any_of( entries, [name, &sceneFile, &temporaryFile]( const DirectoryEntry& entry )
            {
                const std::string entryName = StartupLaunch::Utf8Name( entry._path.fileSystemPath() );
                return Util::CompareIgnoreCase( std::string_view{ entryName }, name ) ||
                       Util::CompareIgnoreCase( std::string_view{ entryName }, std::string_view{ sceneFile } ) ||
                       Util::CompareIgnoreCase( std::string_view{ entryName }, std::string_view{ temporaryFile } );
            } );
        }

        /// Fails for an empty content, as an empty file doesn't count as a scene
        [[nodiscard]] bool WriteSceneFile( const ResourcePath& scenesPath, const std::string_view fileName, const std::string_view content )
        {
            const string temporaryFile = string{ fileName } + ".tmp";
            if ( writeNewFile( scenesPath, temporaryFile, std::as_bytes( std::span{ content } ) ) != FileError::NONE )
            {
                return false;
            }
            if ( moveFile( scenesPath, temporaryFile, scenesPath, fileName ) == FileError::NONE )
            {
                return true;
            }
            const FileError removeError = deleteFile( scenesPath, temporaryFile );
            DIVIDE_UNUSED( removeError );
            return false;
        }

        /// Copies the folder of another scene. The scene's own file is claimed empty first and filled last, as an empty one
        /// doesn't count as a scene. A failure removes only what this call created
        [[nodiscard]] bool CreateSceneFiles( const ResourcePath& sourceFolder,
                                             const ResourcePath& scenesPath,
                                             const std::string_view name,
                                             const DELEGATE<bool>& fillSceneFile )
        {
            const string sceneFile = string{ name } + ".xml";
            if ( !Project::IsValidSceneName( name ) || IsSceneOnDisk( scenesPath, name ) || !createNewFile( scenesPath / sceneFile ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_SCENE_FILE_CREATE" ), name, scenesPath / sceneFile );
                return false;
            }

            const ResourcePath sceneFolder = scenesPath / name;
            const bool createdFolder = createNewDirectory( sceneFolder );
            const FileError copyError = createdFolder ? copyDirectory( sourceFolder, sceneFolder, true, true ) : FileError::FILE_CREATE_ERROR;
            if ( copyError == FileError::NONE && fillSceneFile() )
            {
                return true;
            }

            const char* reason = copyError == FileError::NONE ? "a file could not be written" : Names::fileError[to_base( copyError )];
            Console::errorfn( LOCALE_STR( "ERROR_PROJECT_MGR_FAILED_COPY_SCENE" ), sourceFolder, sceneFolder, reason );
            // The empty file keeps a folder that can't be removed out of the scene list
            if ( ( createdFolder && removeDirectory( sceneFolder ) != FileError::NONE ) ||
                 deleteFile( scenesPath, sceneFile ) != FileError::NONE )
            {
                Console::errorfn( LOCALE_STR( "ERROR_PROJECT_MGR_FAILED_REMOVE_UNFINISHED_SCENE" ), sceneFolder );
            }
            return false;
        }

        /// Scripts and other files that a save doesn't write come from the source folder
        [[nodiscard]] XML::WriteResult WriteSceneCopy( const ResourcePath& source,
                                                       const string& name,
                                                       XML::SaveSnapshot& snapshot,
                                                       const DELEGATE<void, std::string_view>& msgCallback )
        {
            const XML::FileSnapshot sceneFile = MOV( snapshot._files.front() );
            DIVIDE_ASSERT( sceneFile._fileName == name + ".xml" );
            snapshot._files.erase( snapshot._files.begin() );

            XML::WriteResult result = XML::WriteResult::FAILED;
            const auto writeFiles = [&sceneFile, &snapshot, &msgCallback, &result]()
            {
                result = XML::writeSnapshot( snapshot, msgCallback );
                if ( result == XML::WriteResult::FAILED )
                {
                    return false;
                }
                if ( msgCallback )
                {
                    msgCallback( sceneFile._progressMessage );
                }
                return WriteSceneFile( sceneFile._folder, sceneFile._fileName, sceneFile._document.toString( XML::Indent::FOUR_SPACES ) );
            };
            return CreateSceneFiles( source, sceneFile._folder, name, writeFiles ) ? result : XML::WriteResult::FAILED;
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
        const bool hasOwnTemplate = pathExists( scenePath / Config::DEFAULT_SCENE_NAME );
        const ResourcePath templatePath = hasOwnTemplate ? scenePath : Paths::g_projectsLocation / Config::DEFAULT_PROJECT_NAME / Paths::g_scenesLocation;
        const string name{ scene._name.c_str() };
        const auto copySceneFile = [&templatePath, &scenePath, &name]()
        {
            const string templateFile = string{ Config::DEFAULT_SCENE_NAME } + ".xml";
            string content;
            U64 templateSize = 0u;
            return readFile( templatePath, templateFile, FileType::BINARY, content ) == FileError::NONE &&
                   fileSize( templatePath / templateFile, templateSize ) == FileError::NONE &&
                   content.size() == templateSize &&
                   WriteSceneFile( scenePath, name + ".xml", content );
        };
        return CreateSceneFiles( templatePath / Config::DEFAULT_SCENE_NAME, scenePath, name, copySceneFile );
    }

    bool Project::IsValidSceneName( const std::string_view name )
    {
        constexpr std::string_view LONGEST_SUFFIX = ".xml.bak"; // Of the files that a save writes next to the scene's folder
        return isPlainFileName( name ) &&
               name.find_first_of( "<>\"|?*" ) == std::string_view::npos &&
               !name.ends_with( '.' ) && !name.ends_with( ' ' ) && // Windows drops both
               name.size() + LONGEST_SUFFIX.size() <= StartupLaunch::MAX_NAME_BYTES &&
               !Util::CompareIgnoreCase( name, std::string_view{ Config::DELETED_FOLDER_NAME } );
    }

    bool Project::isSceneNameTaken( const std::string_view name ) const
    {
        return IsSceneOnDisk( Scene::GetSceneRootFolder( *this ), name );
    }

    Project::Project( ProjectManager& parentMgr, const ProjectID& projectID )
        : _id( projectID )
        , _scenePool( *this )
        , _parentManager( parentMgr )
    {
        readSceneEntries();
    }

    void Project::readSceneEntries()
    {
        _sceneEntries.clear();

        const ResourcePath projectPath = Paths::g_projectsLocation / id()._name;
        const ResourcePath scenesPath = projectPath / Paths::g_scenesLocation;
        std::string listingError;
        for ( const std::string& name : StartupLaunch::ListFolderNames( scenesPath.fileSystemPath(), listingError ) )
        {
            if ( name.size() > StartupLaunch::MAX_NAME_BYTES )
            {
                Console::errorfn( LOCALE_STR( "ERROR_PROJECT_MGR_SCENE_NAME_PROJECT_EXCEEDS_BYTES" ), name, id()._name, StartupLaunch::MAX_NAME_BYTES );
                continue;
            }
            if ( fileIsEmpty( scenesPath, name + ".xml" ) )
            {
                Console::warnfn( LOCALE_STR( "WARN_PROJECT_MGR_SCENE_PROJECT_NOT_WRITTEN_END_AND" ), name, id()._name );
                continue;
            }
            _sceneEntries.emplace_back( SceneEntry{ ._name = name.c_str() } );
        }
        if ( !listingError.empty() )
        {
            Console::errorfn( "{}", listingError );
        }

        XML::detail::SerializerContext SerializerContext;
        if (SerializerContext.read( projectPath, Config::PROJECT_CONFIG_FILE_NAME, "config" ) )
        {
            SerializerContext.get( "startupScene", _startupSceneConfig.startupScene );
            SerializerContext.get( "lowLatency", _lowLatency );
            for ( SceneEntry& entry : _sceneEntries )
            {
                entry._scriptEnabled = SceneScript::EnabledFor( SerializerContext.rootNode(), entry._name.c_str() );
            }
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
        const bool sceneExists = isPlainFileName( scene._targetScene._name.c_str() ) && pathExists( scenePath );
        if ( !sceneExists )
        {
            if (!scene._createIfNotExist || !CreateNewScene( scene._targetScene, id() ) )
            {
                return false;
            }
            readSceneEntries();
        }

        const ResourcePath sceneFile{ scenePath.string() + ".xml" };
        if ( !fileExists( sceneFile ) || fileIsEmpty( sceneFile ) )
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
        parent().platformContext().beginAssetLoad();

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
        SCOPE_EXIT
        {
            parent().platformContext().endAssetLoad();
        };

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

        if ( parent().platformContext().hasEditor() && scene == getActiveScene() )
        {
            parent().platformContext().editor().onUnloadActiveScene();
        }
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
        startActiveScene( *scene );

        parent().platformContext().networking().onChangeScene( Scene::GetSceneFullPath( *scene ), Scene::GetNetworkID( *scene ) );
        parent().platformContext().gui().onChangeScene( scene );
    }

    void Project::startActiveScene( Scene& scene )
    {
        // Capture authored defaults before a game checkpoint can change the live pose.
        PlatformContext& context = parent().platformContext();
        bool changedInEditor = false;
        if ( context.hasEditor() )
        {
            changedInEditor = context.editor().onChangeScene( &scene );
        }
        else
        {
            scene.beginSimulation();
        }

        if ( parent().sceneSaveCacheEnabled() )
        {
            DIVIDE_UNUSED( LoadSave::loadScene( &scene ) );
        }
        else
        {
            parent().dropSavedTransformEdits( scene );
        }

        if ( changedInEditor )
        {
            context.editor().onSceneStateRestored( scene );
        }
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
        _committedSelection.reserve( Selections::MAX_SELECTIONS );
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
                const QueuedPlayerAdd& add = _playerAddQueue.front();
                addPlayerInternal( add._scene, add._node, add._slot );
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
                Console::errorfn( LOCALE_STR( "ERROR_PROJECT_MGR_PROJECT_NAME_EXCEEDS_BYTES" ), projectName, StartupLaunch::MAX_NAME_BYTES );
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
            // Destroy the active project (and its scenes) before clearing the project override path.
            // Do not reload and notify during teardown.
            _activeProject.reset();
            Locale::ClearProjectOverridePath( false );
            LightPool::DestroyStaticData();
            Console::printfn( LOCALE_STR( "STOP_SCENE_MANAGER" ) );
            _recast.reset();
            for ( Time::ProfileTimer* timer : _sceneGraphCullTimers )
            {
                Time::ProfileTimer::removeTimer( *timer );
            }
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
            // The next scene may take a while to load or fail to, and until it is active nobody may ask for files of the old project.
            // Draining can still activate a scene, so this comes after it
            parent().platformContext().networking().onChangeScene( {}, 0u );
        }

        if ( Locale::IsInitialized() )
        {
            const ResourcePath projectLocalisationPath = Paths::g_projectsLocation / project._name / Paths::g_projectLocalisationLocation;
            DIVIDE_EXPECTED_CALL( Locale::SetProjectOverridePath( projectLocalisationPath ) == ErrorCode::NO_ERR );
        }

        _activeProject = std::make_unique<Project>( *this, project );
        platformContext().gfx().framesInFlight( _activeProject->lowLatency() ? Config::LOW_LATENCY_FRAMES_IN_FLIGHT : Config::MAX_FRAMES_IN_FLIGHT );

        if ( DisplayWindow* mainWindow = parent().platformContext().app().windowManager().mainWindow(); mainWindow != nullptr )
        {
            mainWindow->title( project._name.c_str() );
        }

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
            Console::errorfn( LOCALE_STR( "ERROR_PROJECT_MGR_STARTUP_SCENE_SELECTION_FAILED_PROJECT" ), project._name, sceneChoice._error );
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

    void ProjectManager::saveQueuedSceneState()
    {
        if ( _autoSaveQueued )
        {
            _autoSaveQueued = sceneSaveCacheEnabled() && !saveActiveScene( true, true );
        }
    }

    bool ProjectManager::sceneSaveCacheEnabled() const
    {
        if ( !parent().userDataEnabled() )
        {
            return false;
        }

        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            const PlatformContext& context = platformContext();
            return !_openEditorAtStartup && !( context.hasEditor() && context.editor().running() );
        }
        else
        {
            return true;
        }
    }

    void ProjectManager::dropSavedTransformEdits( const Scene& scene )
    {
        if ( parent().userDataEnabled() && !scene.state()->saveLoadDisabled() )
        {
            waitForSaveTask();
            LoadSave::dropTransformEdits( scene );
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
        if ( _init && params.isMainWindow && params.width > 0 && params.height > 0 )
        {
            const F32 aspectRatio = to_F32( params.width ) / params.height;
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
                    ResizePerspectiveCamera( *crtPlayer->camera(), aspectRatio );
                }
            }
        }
    }

    void ProjectManager::addPlayer( Scene* parentScene, SceneGraphNode* playerNode, const PlayerIndex slot, const bool queue )
    {
        if ( queue )
        {
            _playerAddQueue.push( QueuedPlayerAdd{ ._scene = parentScene, ._node = playerNode, ._slot = slot } );
            _playerQueueDirty = true;
        }
        else
        {
            addPlayerInternal( parentScene, playerNode, slot );
        }
    }

    void ProjectManager::addPlayerInternal( Scene* parentScene, SceneGraphNode* playerNode, const PlayerIndex slot )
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

        DIVIDE_ASSERT( slot < Config::MAX_LOCAL_PLAYER_COUNT && players[slot] == nullptr, "ProjectManager::addPlayerInternal: the scene picked a slot that is taken" );
        const U32 i = slot;
        players[i] = std::make_shared<Player>( to_U8( i ) );
        const Camera& defaultCamera = *Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT );
        players[i]->camera()->fromCamera( defaultCamera );
        players[i]->camera()->setGlobalAxis(true, false, false);

        {
            const ResourcePath sceneDataFile = Scene::GetSceneRootFolder( parentScene->parent() ) / (parentScene->resourceName() + ".xml");
            XML::Document document;
            if ( XML::readXML( sceneDataFile, document ) )
            {
                players[i]->camera()->loadFromXML( document.root() );
                FitSavedCamera( *players[i]->camera(), defaultCamera );
            }
        }

        const bool isBound = playerNode->get<UnitComponent>()->setUnit( players[i] );
        DIVIDE_ASSERT( isBound, "ProjectManager::addPlayerInternal: the node already belongs to another player" );
        Attorney::SceneProjectManager::onPlayerAdd( parentScene, players[i] );
    }

    void ProjectManager::dropQueuedPlayerAdds( const Scene* parentScene )
    {
        eastl::queue<QueuedPlayerAdd> kept;
        while ( !_playerAddQueue.empty() )
        {
            if ( _playerAddQueue.front()._scene != parentScene )
            {
                kept.push( _playerAddQueue.front() );
            }
            _playerAddQueue.pop();
        }
        _playerAddQueue = MOV( kept );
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
            refreshPlayerPass();
            if ( RenderSmokeTest::Enabled() ) [[unlikely]]
            {
                RenderSmokeTest::OnSceneFrameStart( *activeScene );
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

            saveQueuedSceneState();

            return Attorney::SceneProjectManager::frameEnded( activeProject()->getActiveScene() );
        }

        return true;
    }

    void ProjectManager::updateSceneState( const U64 deltaGameTimeUS, const U64 deltaAppTimeUS )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Scene* activeScene = activeProject()->getActiveScene();
        DIVIDE_ASSERT( activeScene->getState() == ResourceState::RES_LOADED );
        _elapsedGameTime += deltaGameTimeUS;
        _elapsedGameTimeMS = Time::MicrosecondsToMilliseconds<U32>( _elapsedGameTime );
        _elapsedAppTime += deltaAppTimeUS;
        _elapsedAppTimeMS = Time::MicrosecondsToMilliseconds<U32>( _elapsedAppTime );

        const Scene::DayNightData& dayNightData = activeScene->dayNightData();

        // The moon's at night: the scene has one directional light for both
        const FColour3 sunColour = dayNightData._sunLight != nullptr
            ? dayNightData._sunLight->getDiffuseColour()
            : DefaultColours::WHITE.rgb;

        const GFXDevice& gfx = parent().platformContext().gfx();
        SceneShaderData* sceneData = gfx.sceneData().get();

        const Angle::DEGREES_F sunAltitudeMax =                  ( activeScene->getCurrentSunDetails().altitudeMax );
        const Angle::DEGREES_F sunAltitude    = Angle::to_DEGREES( activeScene->getCurrentSunDetails().altitude );
        const Angle::DEGREES_F sunAzimuth     = Angle::to_DEGREES( activeScene->getCurrentSunDetails().azimuth );
        // Without a sun, the light comes from straight above
        const F32 altitudeShare = IS_ZERO( sunAltitudeMax.value ) ? 1.f : (sunAltitude / sunAltitudeMax).value;

        sceneData->sunDetails( activeScene->getSunDirection(), sunColour, altitudeShare, sunAzimuth);
        const auto& parallax = parent().platformContext().config().rendering.parallax;
        sceneData->appData( _elapsedGameTimeMS,
                            _elapsedAppTimeMS,
                            gfx.materialDebugFlag(),
                            parallax.quality,
                            parallax.selfShadow );

        const SceneRenderState& renderState = activeScene->state()->renderState();
        FogDetails fog = renderState.fogDetails();

        const VolumetricScattering::DistantGlow hazeGlow = SceneHazeGlow( parent().platformContext(), *activeScene );
        fog._colourSunScatter.rgb = hazeGlow.radiance;
        sceneData->hazeGlow( hazeGlow.startDistance, hazeGlow.anisotropy );

        fog._colourAndDensity.rgb = FogColourInDarkness( fog._colourAndDensity.rgb, renderState.nightFogColour(), activeScene->getHazeDarkness() );

        if ( !platformContext().config().rendering.enableFog )
        {
            fog._colourAndDensity.a = 0.f;
        }
        sceneData->fogDetails( fog );

        const auto& activeSceneState = activeScene->state();
        sceneData->windDetails( activeSceneState->windDirX(),
                               0.0f,
                               activeSceneState->windDirZ(),
                               ValidWindSpeed( activeSceneState->windSpeed() ) );
        sceneData->windGusts( PackWindGusts( activeSceneState->windGusts() ) );

        Attorney::GFXDeviceProjectManager::shadowingSettings( _parent.platformContext().gfx(), activeSceneState->lightBleedBias(), activeSceneState->minShadowVariance() );

        activeScene->updateSceneState( deltaGameTimeUS );

        // After the update, which moves the clouds and the light
        sceneData->sunIntensity( activeScene->sunIntensity() );
        sceneData->nightfall( activeScene->getDusk(), activeScene->getDarkness() );
        sceneData->cloudShadow( dayNightData._skyInstance != nullptr ? dayNightData._skyInstance->cloudShadowDetails( dayNightData._sunLight ) : float4{ VECTOR4_ZERO } );
        sceneData->groundAlbedo( dayNightData._skyInstance != nullptr ? FColour4{ dayNightData._skyInstance->groundAlbedo() } : FColour4{ VECTOR4_ZERO } );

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
        if ( LoadSave::AutoSaveDue( _saveTimer, deltaGameTimeUS, sceneSaveCacheEnabled() && !activeSceneState->saveLoadDisabled() ) )
        {
            // Serialized at frame end: the scene must not be read while the update loop is still changing it.
            _autoSaveQueued = true;
        }
        if ( dayNightData._skyInstance != nullptr )
        {
            _parent.platformContext().gfx().getRenderer().postFX().isDayTime( dayNightData._skyInstance->isDay() );
        }
    }

    void ProjectManager::updateRenderTime( const D64 interpolation, const U64 tickDurationUS, const bool gameTimeFrozen )
    {
        const U64 renderTimeUS = RenderGameTimeUS( _elapsedGameTime, tickDurationUS, interpolation, gameTimeFrozen );
        parent().platformContext().gfx().sceneData()->renderTime( RenderClockSeconds( renderTimeUS ) );
    }

    void ProjectManager::updateCameraAnimations( const U64 deltaSimTimeUS, const U64 deltaAppTimeUS, const bool simulationPaused )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( RenderSmokeTest::CameraScriptRequested() ) [[unlikely]]
        {
            RenderSmokeTest::UpdateCameraScript( activePlayerCount() > 0u ? displayCamera( playerSlot( 0u ) ) : nullptr );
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
    }

    void ProjectManager::drawCustomUI( const Rect<I32>& targetViewport, GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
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
            if ( parent().userDataEnabled() )
            {
                platformContext().gfx().screenshot( Util::StringFormat( "Frame_{}", GFXDevice::FrameCount() ), bufferInOut );
            }
            activeScene->state()->screenshotRequestQueued(false);
        }
    }

    void ProjectManager::debugDraw( GFX::CommandBuffer& bufferInOut, GFX::MemoryBarrierCommand& memCmdInOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Scene* activeScene = activeProject()->getActiveScene();

        Attorney::SceneProjectManager::debugDraw( activeScene, bufferInOut, memCmdInOut );

        const SceneRenderState& renderState  = activeScene->state()->renderState();
        const bool              allColliders = renderState.isEnabledOption( SceneRenderState::RenderOptions::RENDER_COLLIDERS );
        const RigidBodySystem*  rigidBodies  = activeScene->sceneGraph()->GetECSEngine().GetSystemManager()->GetSystem<RigidBodySystem>();
        if ( allColliders || rigidBodies->showsCollider() )
        {
            platformContext().pfx().debugDraw( displayCamera( _currentPlayerPass )->snapshot()._eye, allColliders, bufferInOut, memCmdInOut );
        }
        // Draw bounding boxes, skeletons, axis gizmo, etc.
        platformContext().gfx().debugDraw( renderState, bufferInOut, memCmdInOut );
    }

    Camera* ProjectManager::playerCamera( const PlayerIndex idx, const bool skipOverride ) const noexcept
    {
        Scene* activeScene = activeProject()->getActiveScene();
        if ( activeScene == nullptr )
        {
            return nullptr;
        }

        const auto& players = Attorney::SceneProjectManager::getPlayers( activeScene );
        // A player who leaves keeps their slot empty, so the player count is not an index bound
        if ( idx >= players.size() || players[idx] == nullptr )
        {
            return nullptr;
        }

        if ( !skipOverride )
        {
            Camera* overrideCamera = activeScene->state()->playerState( idx ).overrideCamera();
            if ( overrideCamera != nullptr )
            {
                return overrideCamera;
            }
        }

        return players[idx]->camera();
    }

    I64 ProjectManager::playerNodeGUID( const PlayerIndex idx ) const noexcept
    {
        const auto& players = Attorney::SceneProjectManager::getPlayers( activeProject()->getActiveScene() );
        return idx < players.size() && players[idx] != nullptr ? players[idx]->getBoundNode()->getGUID() : I64{ -1 };
    }

    PlayerIndex ProjectManager::playerSlot( U8 view ) const noexcept
    {
        const auto& players = Attorney::SceneProjectManager::getPlayers( activeProject()->getActiveScene() );
        for ( PlayerIndex slot = 0u; slot < players.size(); ++slot )
        {
            if ( players[slot] != nullptr && view-- == 0u )
            {
                return slot;
            }
        }
        return Config::MAX_LOCAL_PLAYER_COUNT;
    }

    void ProjectManager::refreshPlayerPass() noexcept
    {
        if ( playerCamera( _currentPlayerPass, true ) == nullptr && activePlayerCount() > 0u )
        {
            _currentPlayerPass = playerSlot( 0u );
        }
    }

    Camera* ProjectManager::playerCamera( const bool skipOverride ) const noexcept
    {
        return playerCamera( _currentPlayerPass, skipOverride );
    }

    Camera* ProjectManager::displayCamera( const PlayerIndex idx ) const noexcept
    {
        if constexpr ( Config::Build::ENABLE_EDITOR )
        {
            if ( platformContext().hasEditor() )
            {
                if ( Camera* camera = platformContext().editor().editingCamera() )
                {
                    return camera;
                }
            }
        }
        return playerCamera( idx );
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

    bool ProjectManager::saveNode( const SceneGraphNode* targetNode )
    {
        // A scene save can still be writing the same file
        waitForSaveTask();
        const bool saved = LoadSave::saveNodeToXML( activeProject()->getActiveScene(), targetNode );
        // The last saved state can hold the edit of another node that shares the file, and still knows the file as it was
        _autoSaveQueued = _autoSaveQueued || parent().userDataEnabled();
        return saved;
    }

    NodeLoadResult ProjectManager::loadNode( SceneGraphNode* targetNode, const bool rebaseDefault )
    {
        // A scene save can still be writing the same file
        waitForSaveTask();
        return LoadSave::loadNodeFromXML( activeProject()->getActiveScene(), targetNode, rebaseDefault );
    }

    
    void ProjectManager::getSortedReflectiveNodes( const Camera* camera, const bool inView, VisibleNodeList<>& nodesOut ) const
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        static vector<SceneGraphNode*> allNodes = {};
        activeProject()->getActiveScene()->sceneGraph()->getNodesDrawingViews( allNodes );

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
        activeProject()->getActiveScene()->sceneGraph()->getNodesDrawingViews( allNodes );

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

    void ProjectManager::findNode( const float3& cameraEye,
                                   const I64 nodeGUID,
                                   SceneGraphNode* const detachedRoot,
                                   const bool includeSky,
                                   VisibleNodeList<>& nodesOut )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( nodeGUID != -1 )
        {
            SceneGraph*     sceneGraph = activeProject()->getActiveScene()->sceneGraph().get();
            SceneGraphNode* sgn        = detachedRoot;
            if ( sgn == nullptr || sgn->getGUID() != nodeGUID )
            {
                sgn = sceneGraph->findNodeByGUID( nodeGUID );
            }
            if ( sgn != nullptr )
            {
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
            // With the filter off the decal cull is skipped, so every cluster keeps a decal count of 0
            if ( platformContext().config().debug.renderFilter.decals )
            {
                const Decals::ViewBinding decals = scene->decalPool()->prepareView( stage, stagePass._variant, cameraSnapshot, memCmdInOut );
                binding._decals = decals._visibleList;
                binding._decalCount = decals._visibleCount;
            }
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
        return resetSelection( activeProject()->getActiveScene(), idx, resetIfLocked );
    }

    bool ProjectManager::resetSelection( Scene* scene, const PlayerIndex idx, const bool resetIfLocked )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( Attorney::SceneProjectManager::resetSelection( scene, idx, resetIfLocked ) )
        {
            for ( auto& cbk : _selectionChangeCallbacks )
            {
                cbk.second( idx, {} );
            }
            return true;
        }

        onSelectionPruned( *scene, idx ); // Locked nodes stay selected
        return false;
    }

    void ProjectManager::setSelected( const PlayerIndex idx, const vector<SceneGraphNode*>& SGNs, const bool recursive )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( !Attorney::SceneProjectManager::setSelected( activeProject()->getActiveScene(), idx, SGNs, recursive, &_committedSelection ) )
        {
            return;
        }
        for ( auto& cbk : _selectionChangeCallbacks )
        {
            cbk.second( idx, _committedSelection );
        }
    }

    void ProjectManager::onSelectionPruned( Scene& scene, const PlayerIndex idx )
    {
        if ( &scene != activeSceneOrNull() )
        {
            return;
        }

        const Selections& selection = scene.getCurrentSelection( idx );
        _committedSelection.clear();
        for ( U8 i = 0u; i < selection._selectionCount; ++i )
        {
            if ( SceneGraphNode* node = scene.sceneGraph()->findNode( selection._selections[i] ) )
            {
                _committedSelection.push_back( node );
            }
        }
        for ( auto& callback : _selectionChangeCallbacks )
        {
            callback.second( idx, _committedSelection );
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
        constexpr const char* g_tempSaveFile = "current_save.sav.tmp";

        /// Renames the temporary file over a save if that is ready, and deletes it otherwise.
        /// A current save that is only half written would become the backup on the next save.
        [[nodiscard]] bool ReplaceSave( const ResourcePath& path, const char* saveFile, const bool isTempFileReady )
        {
            if ( isTempFileReady && moveFile( path, g_tempSaveFile, path, saveFile ) == FileError::NONE )
            {
                return true;
            }

            if ( fileExists( path, g_tempSaveFile ) )
            {
                const FileError error = deleteFile( path, g_tempSaveFile );
                DIVIDE_UNUSED( error );
            }
            return false;
        }
    }

    bool LoadSave::loadScene( Scene* activeScene )
    {
        if ( activeScene->state()->saveLoadDisabled() )
        {
            return true;
        }

        const ResourcePath path = Scene::GetSceneDataPath( *activeScene, Paths::g_saveLocation );

        for ( const char* file : { g_saveFile, g_bakSaveFile } )
        {
            if ( !fileExists( path, file ) )
            {
                continue;
            }

            ByteBuffer save;
            U16 version = 0u;
            const SceneStateCache::OpenResult result = save.loadFromFile( path, file, 0u ) ? SceneStateCache::OpenFile( save, version )
                                                                                           : SceneStateCache::OpenResult::DAMAGED;
            if ( result == SceneStateCache::OpenResult::OTHER_VERSION )
            {
                Console::warnfn( LOCALE_STR( "WARN_PROJECT_MGR_IGNORING_SAVED_SCENE_STATE_IT_HAS" ),
                                 path / file, version, SceneStateCache::VERSION );
                continue;
            }
            if ( result == SceneStateCache::OpenResult::DAMAGED )
            {
                Console::warnfn( LOCALE_STR( "WARN_PROJECT_MGR_IGNORING_DAMAGED_SAVED_SCENE_STATE" ), path / file );
                continue;
            }

            if ( Attorney::SceneLoadSave::load( activeScene, save ) )
            {
                if ( file == g_bakSaveFile )
                {
                    return restoreBackupSave( path );
                }
                return true;
            }
        }
        return false;
    }

    bool LoadSave::saveNodeToXML( Scene* activeScene, const SceneGraphNode* node )
    {
        return Attorney::SceneLoadSave::saveNodeToXML( activeScene, node );
    }

    NodeLoadResult LoadSave::loadNodeFromXML( Scene* activeScene, SceneGraphNode* node, const bool rebaseDefault )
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

        SceneStateCache::BeginFile( dataOut );
        if ( !Attorney::SceneLoadSave::save( activeScene, dataOut ) )
        {
            return false;
        }
        SceneStateCache::EndFile( dataOut );
        return true;
    }

    bool LoadSave::writeSceneCache( const ResourcePath& path, ByteBuffer& data )
    {
        if ( data.bufferEmpty() )
        {
            return true;
        }

        if ( createDirectory( path ) != FileError::NONE )
        {
            return false;
        }

        // The backup may be the only save that can be read, so it is replaced last: by renaming, once the new save is complete
        const bool isTempFileReady = data.dumpToFile( path, g_tempSaveFile ) &&
                                     ( !fileExists( path / g_saveFile ) || moveFile( path, g_saveFile, path, g_bakSaveFile ) == FileError::NONE );
        return ReplaceSave( path, g_saveFile, isTempFileReady );
    }

    bool LoadSave::AutoSaveDue( U64& timerUSInOut, const U64 deltaTimeUS, const bool savesState ) noexcept
    {
        constexpr U64 INTERVAL_US = Time::SecondsToMicroseconds<U64>( Config::Build::IS_DEBUG_BUILD ? 5 : 10 );

        timerUSInOut += deltaTimeUS;
        if ( savesState && timerUSInOut < INTERVAL_US )
        {
            return false;
        }

        timerUSInOut = 0u;
        return savesState;
    }

    bool LoadSave::restoreBackupSave( const ResourcePath& path )
    {
        return ReplaceSave( path, g_saveFile, copyFile( path, g_bakSaveFile, path, g_tempSaveFile, true ) == FileError::NONE );
    }

    void LoadSave::dropTransformEdits( const Scene& scene )
    {
        const ResourcePath path = Scene::GetSceneDataPath( scene, Paths::g_saveLocation );
        for ( const char* file : { g_saveFile, g_bakSaveFile } )
        {
            ByteBuffer save;
            U16 version = 0u;
            if ( !fileExists( path, file ) ||
                 !save.loadFromFile( path, file, 0u ) ||
                 SceneStateCache::OpenFile( save, version ) != SceneStateCache::OpenResult::READY ||
                 !Attorney::SceneLoadSave::dropSavedTransformEdits( scene, save ) )
            {
                continue;
            }

            SceneStateCache::UpdateHash( save );
            if ( !ReplaceSave( path, file, save.dumpToFile( path, g_tempSaveFile ) ) )
            {
                Console::errorfn( LOCALE_STR( "ERROR_PROJECT_MGR_FAILED_REMOVE_EDITOR_S_OBJECT_MOVES" ), path / file );
            }
        }
    }

    bool LoadSave::snapshotSceneXML( const Scene* activeScene, const Str<256>& sceneName, XML::SaveSnapshot& snapshotOut )
    {
        return Attorney::SceneLoadSave::saveXML( activeScene, sceneName, snapshotOut );
    }

    bool ProjectManager::saveActiveScene( bool toCache, const bool deferred, const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, bool>& finishCallback )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        Scene* activeScene = activeProject()->getActiveScene();

        if ( !parent().userDataEnabled() )
        {
            return false;
        }

        // Ignore any auto-save (or manual saves) on the default scene
        if ( activeScene->getGUID() == Scene::DEFAULT_SCENE_GUID )
        {
            return true;
        }

        TaskPool& pool = parent().platformContext().taskPool( TaskPoolType::LOW_PRIORITY );
        if ( _saveTask != nullptr )
        {
            // An autosave can skip its turn
            if ( toCache && deferred && !Finished( *_saveTask ) )
            {
                return false;
            }
            // A manual save and the last save on exit wait for any autosave that is still writing.
            pool.wait( *_saveTask );
        }

        // Serialize here, on the calling thread; the task only writes the files.
        const TaskPriority priority = deferred ? TaskPriority::HIGH : TaskPriority::REALTIME;
        if ( toCache )
        {
            auto saveData = std::make_shared<ByteBuffer>();
            const bool serialized = LoadSave::serializeSceneCache( activeScene, *saveData );
            const ResourcePath path = Scene::GetSceneDataPath( *activeScene, Paths::g_saveLocation );
            startSaveTask( priority, [saveData, serialized, path]()
            {
                return serialized && LoadSave::writeSceneCache( path, *saveData );
            }, finishCallback );
        }
        else
        {
            auto snapshot = std::make_shared<XML::SaveSnapshot>();
            const bool snapshotted = LoadSave::snapshotSceneXML( activeScene, activeScene->resourceName(), *snapshot );
            const string sceneName = activeScene->resourceName().c_str();
            startSaveTask( priority, [snapshot, snapshotted, sceneName, msgCallback]()
            {
                const bool saved = snapshotted && XML::writeSnapshot( *snapshot, msgCallback ) == XML::WriteResult::COMPLETE;
                Console::printfn( LOCALE_STR( "XML_SAVE_SCENE_END" ), sceneName );
                return saved;
            }, finishCallback );
            // Edits in the last saved state belong to the files as they were before this save
            _autoSaveQueued = true;
        }

        return true;
    }

    bool ProjectManager::saveActiveSceneCopy( const SceneEntry& copy, const DELEGATE<void, std::string_view>& msgCallback, const DELEGATE<void, bool>& finishCallback )
    {
        PROFILE_SCOPE_AUTO( Profiler::Category::Scene );

        if ( !parent().userDataEnabled() )
        {
            return false;
        }

        waitForSaveTask();

        const Scene* activeScene = activeProject()->getActiveScene();
        const ResourcePath source = Scene::GetSceneFullPath( *activeScene );
        auto snapshot = std::make_shared<XML::SaveSnapshot>();
        const bool snapshotted = LoadSave::snapshotSceneXML( activeScene, copy._name, *snapshot );
        auto result = std::make_shared<XML::WriteResult>( XML::WriteResult::FAILED );
        startSaveTask( TaskPriority::HIGH, [snapshot, snapshotted, source, name = string{ copy._name.c_str() }, msgCallback, result]()
        {
            if ( snapshotted )
            {
                *result = WriteSceneCopy( source, name, *snapshot, msgCallback );
            }
            return *result == XML::WriteResult::COMPLETE;
        },
        [this, projectName = activeProject()->id()._name, finishCallback, result]( const bool saved )
        {
            if ( *result != XML::WriteResult::FAILED && activeProject() != nullptr && activeProject()->id()._name == projectName )
            {
                activeProject()->readSceneEntries();
            }
            if ( finishCallback )
            {
                finishCallback( saved );
            }
        } );

        return true;
    }

    void ProjectManager::startSaveTask( const TaskPriority priority, DELEGATE<bool>&& write, const DELEGATE<void, bool>& finishCallback )
    {
        auto saved = std::make_shared<bool>( false );
        _saveTask = CreateTask( nullptr, [saved, write = MOV( write )]( const Task& /*parentTask*/ )
        {
            *saved = write();
        } );

        TaskPool::Completion onFinished{};
        if ( finishCallback )
        {
            onFinished = [saved, finishCallback]()
            {
                finishCallback( *saved );
            };
        }
        parent().platformContext().taskPool( TaskPoolType::LOW_PRIORITY ).enqueue( *_saveTask, priority, MOV( onFinished ) );
    }

    bool ProjectManager::networkUpdate( [[maybe_unused]] const U64 frameCount )
    {
        return true;
    }

} //namespace Divide
