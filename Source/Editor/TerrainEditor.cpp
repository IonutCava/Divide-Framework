// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TerrainEditor.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/NodeCreator.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/TaskPool.h"
#include "Core/Resources/Headers/ResourcePreload.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Scenes/Headers/Scene.h"
#include "Utility/Headers/Localization.h"

namespace Divide
{
    namespace
    {
        enum class JobKind : U8
        {
            CREATE = 0,
            APPLY,
            SAVE_AS,
            USE_FOLDER,
            UNDO,
            REDO
        };

        /// The vegetation nodes a terrain adds to its own node. Returns false if there are none
        bool RemoveOwnChildren( const SceneGraphNode& terrainNode )
        {
            vector<I64> guids;
            {
                const SceneGraphNode::ChildContainer& children = terrainNode.getChildren();
                SharedLock<SharedMutex> r_lock( children._lock );
                for ( U32 i = 0u; i < children._count; ++i )
                {
                    if ( !children._data[i]->serialize() && !children._data[i]->simulationSpawned() )
                    {
                        guids.push_back( children._data[i]->getGUID() );
                    }
                }
            }
            for ( const I64 guid : guids )
            {
                DIVIDE_EXPECTED_CALL( terrainNode.sceneGraph()->removeNode( guid, true ) );
            }
            return !guids.empty();
        }
    }

    struct TerrainEditor::Failure
    {
        TerrainSettings _settings;
        string          _folder; ///< The one the form shows
        string          _reason;
    };

    struct TerrainEditor::Files
    {
        vector<TerrainFile> _other; ///< What Undo or Redo puts back. The files of the current state are only on disk
        string              _folder;
        bool                _applied = false;
    };

    struct TerrainEditor::Job
    {
        TerrainSettings        _settings;
        TerrainSettings        _oldSettings; ///< APPLY and SAVE_AS: what the user started from
        string                 _error;
        string                 _sourceFolder; ///< What SAVE_AS copies
        std::shared_ptr<Files> _files;
        I64                    _nodeGUID   = -1; ///< The parent of a new terrain, or the terrain that gets another folder
        JobKind                _kind       = JobKind::APPLY;
        bool                   _started    = false;
        bool                   _abandoned  = false; ///< Its scene closed while it ran
        std::atomic_bool       _done{ false };
    };

    TerrainEditor::TerrainEditor( Editor& parent, NodeCreator& nodeCreator ) noexcept
        : _parent( parent )
        , _nodeCreator( nodeCreator )
    {
    }

    TerrainEditor::~TerrainEditor() = default;

    void TerrainEditor::create( const string& folder, const TerrainSettings& settings, const I64 parentGUID )
    {
        const auto job = std::make_shared<Job>();
        job->_files          = std::make_shared<Files>();
        job->_files->_folder = folder;
        job->_settings       = settings;
        job->_nodeGUID       = parentGUID;
        job->_kind           = JobKind::CREATE;
        _jobs.push_back( job );
        showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_CREATING" ), folder ), false );
    }

    void TerrainEditor::apply( const string& folder, const TerrainSettings& oldSettings, const TerrainSettings& settings )
    {
        const auto job = std::make_shared<Job>();
        job->_files          = std::make_shared<Files>();
        job->_files->_folder = folder;
        job->_oldSettings    = oldSettings;
        job->_settings       = settings;
        _jobs.push_back( job );
        showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_CHANGING" ), folder ), false );
    }

    void TerrainEditor::saveAs( const string& folder,
                                const string& newFolder,
                                const TerrainSettings& oldSettings,
                                const TerrainSettings& settings,
                                const I64 nodeGUID )
    {
        const auto job = std::make_shared<Job>();
        job->_files          = std::make_shared<Files>();
        job->_files->_folder = newFolder;
        job->_sourceFolder   = folder;
        job->_oldSettings    = oldSettings;
        job->_settings       = settings;
        job->_nodeGUID       = nodeGUID;
        job->_kind           = JobKind::SAVE_AS;
        _jobs.push_back( job );
        showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_CREATING" ), newFolder ), false );
    }

    const char* TerrainEditor::blockedReason() const
    {
        if ( _parent.simulationState() == SimulationState::PLAYING )
        {
            return LOCALE_TEXT( "EDITOR_TERRAIN_BLOCKED_PLAYING" );
        }
        return _jobs.empty() && _reloads.empty() ? nullptr : LOCALE_TEXT( "EDITOR_TERRAIN_BLOCKED_BUSY" );
    }

    const char* TerrainEditor::undoBlockedReason() const
    {
        const bool changing = std::ranges::any_of( _jobs, []( const std::shared_ptr<Job>& job )
        {
            return job->_kind != JobKind::UNDO && job->_kind != JobKind::REDO;
        } );
        return changing || std::ranges::any_of( _reloads, &Reload::_newFolder ) ? LOCALE_TEXT( "EDITOR_TERRAIN_BLOCKED_BUSY" ) : nullptr;
    }

    const char* TerrainEditor::failure( const string& folder, const TerrainSettings& settings ) const noexcept
    {
        return _failure != nullptr && _failure->_folder == folder && _failure->_settings == settings ? _failure->_reason.c_str() : nullptr;
    }

    bool TerrainEditor::creating() const noexcept
    {
        return std::ranges::any_of( _jobs, []( const std::shared_ptr<Job>& job ) { return job->_kind == JobKind::CREATE; } );
    }

    void TerrainEditor::RunJob( Job& job )
    {
        Files&             files  = *job._files;
        const ResourcePath folder = Paths::g_heightmapLocation / files._folder;
        if ( job._kind == JobKind::USE_FOLDER )
        {
            return;
        }
        const ResourcePath source = job._kind == JobKind::SAVE_AS ? Paths::g_heightmapLocation / job._sourceFolder : folder;
        TerrainSettings    current;
        if ( ( job._kind == JobKind::SAVE_AS || job._kind == JobKind::APPLY ) && !( LoadTerrainSettings( source, current ) && current == job._oldSettings ) )
        {
            job._error = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_FILES_CHANGED" ), source.string() );
            return;
        }
        if ( job._kind == JobKind::SAVE_AS )
        {
            const bool copied = CopyTerrainFolder( source, folder, job._settings, job._error );
            DIVIDE_UNUSED( copied );
            return;
        }
        if ( job._kind == JobKind::CREATE && pathExists( folder ) )
        {
            job._error = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_EXISTS" ), folder.string() );
            return;
        }
        if ( ( job._kind == JobKind::CREATE || job._kind == JobKind::APPLY ) && !BuildTerrainFiles( folder, job._settings, files._other, job._error ) )
        {
            return;
        }

        const bool apply = job._kind != JobKind::UNDO;
        if ( files._applied != apply && SwapTerrainFiles( folder, files._other, job._error ) )
        {
            files._applied = apply;
        }
    }

    void TerrainEditor::process()
    {
        const Scene* activeScene = Attorney::EditorTerrainEditor::activeScene( _parent );
        // Terrains wait while the editor is hidden
        const bool canApply = activeScene != nullptr &&
                              _parent.running() &&
                              activeScene->getState() == ResourceState::RES_LOADED &&
                              _parent.simulationState() != SimulationState::PLAYING;

        for ( size_t i = 0u; i < _reloads.size(); )
        {
            Reload& reload = _reloads[i];
            const bool cancelled = reload._nodeGUID == -1;
            const bool isLoading = GetPreloadState( reload._terrain, _loadTasks ) == PreloadState::LOADING;
            if ( !isLoading && ( cancelled || ( canApply && processReload( *activeScene, reload ) ) ) )
            {
                DestroyResource( reload._terrain );
                _reloads.erase( _reloads.begin() + i );
            }
            else
            {
                ++i;
            }
        }
        if ( !canApply || _jobs.empty() || !_reloads.empty() )
        {
            return;
        }
        const Scene& scene = *activeScene;

        const std::shared_ptr<Job> job = _jobs.front();
        if ( !job->_started )
        {
            if ( _nodeCreator.busy() )
            {
                return; // It may load the same files, or still have to put the node back
            }
            job->_started = true;
            TaskPool& pool = _parent.context().taskPool( TaskPoolType::LOW_PRIORITY );
            pool.enqueue( *CreateTask( [job]( const Task& )
            {
                RunJob( *job );
                job->_done.store( true, std::memory_order_release );
            } ) );
        }
        else if ( job->_done.load( std::memory_order_acquire ) )
        {
            _jobs.erase( _jobs.begin() );
            finishJob( scene, *job );
        }
    }

    void TerrainEditor::finishJob( const Scene& scene, const Job& job )
    {
        ++_changeCount;
        if ( !job._error.empty() )
        {
            // The entry moved to the other list when it queued this job
            const bool  undoFailed = !job._abandoned && job._kind == JobKind::UNDO;
            const bool  redoFailed = !job._abandoned && job._kind == JobKind::REDO;
            const char* message    = undoFailed   ? LOCALE_TEXT( "EDITOR_TERRAIN_ERR_UNDO" )
                                     : redoFailed ? LOCALE_TEXT( "EDITOR_TERRAIN_ERR_REDO" )
                                                  : LOCALE_TEXT( "EDITOR_TERRAIN_ERR" );
            showMessage( Util::StringFormat( message, job._error ), true );
        }
        if ( job._abandoned )
        {
            // This scene may have loaded the files while they changed
            reloadTerrains( scene, job._files->_folder );
        }
        else if ( job._kind == JobKind::CREATE || job._kind == JobKind::APPLY || job._kind == JobKind::SAVE_AS )
        {
            _failure.reset();
            if ( !job._error.empty() )
            {
                _failure = std::make_unique<const Failure>( Failure{ ._settings = job._settings,
                                                                     ._folder   = job._kind == JobKind::SAVE_AS ? job._sourceFolder : job._files->_folder,
                                                                     ._reason   = job._error } );
            }
        }
        if ( job._abandoned || !job._error.empty() )
        {
            return;
        }

        const string& folder = job._files->_folder;
        if ( job._kind == JobKind::CREATE )
        {
            _nodeCreator.addTerrain( folder, folder, job._nodeGUID );
            return;
        }
        if ( job._kind == JobKind::SAVE_AS || job._kind == JobKind::USE_FOLDER )
        {
            const SceneGraphNode* node = scene.sceneGraph()->findNodeByGUID( _nodeCreator.currentGUID( job._nodeGUID ) );
            if ( node == nullptr )
            {
                showMessage( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_GONE" ), true );
                return;
            }
            if ( job._kind == JobKind::SAVE_AS )
            {
                registerFolderUndo( scene, job._sourceFolder, folder, job._nodeGUID );
            }
            startReload( *node, folder, true );
            return;
        }
        if ( job._files->_other.empty() )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_UNCHANGED" ), folder ), false );
            return;
        }
        if ( job._kind == JobKind::APPLY )
        {
            registerUndo( scene, job._files );
        }
        reloadTerrains( scene, folder );
    }

    void TerrainEditor::reloadTerrains( const Scene& scene, const string& folder )
    {
        for ( const SceneGraphNode* node : scene.sceneGraph()->getNodesByType( SceneNodeType::TYPE_TERRAIN ) )
        {
            // Scene files can spell the same folder in another way
            const string& nodeFolder = GetVariable( node->getNode<Terrain>().descriptor(), "descriptor" );
            if ( nodeFolder == folder || pathsAreEquivalent( Paths::g_heightmapLocation / nodeFolder, Paths::g_heightmapLocation / folder ) )
            {
                startReload( *node, folder, false );
            }
        }
    }

    void TerrainEditor::startReload( const SceneGraphNode& node, const string& folder, const bool newFolder )
    {
        const Terrain& terrain = node.getNode<Terrain>();
        XML::Document  nodeState;
        terrain.saveToXML( nodeState.root() );
        nodeState.root().ensureChild( "descriptor" ).setText( folder );
        auto descriptor = TerrainResourceDescriptor( nodeState.root(), terrain.resourceName().c_str(), ++_revision );
        if ( !descriptor )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_READ_NODE" ), folder ), true );
            return;
        }

        Reload reload;
        reload._nodeGUID  = node.getGUID();
        reload._newFolder = newFolder;
        descriptor->waitForReady( false );
        reload._terrain = CreateResource( *descriptor, _loadTasks );
        _reloads.push_back( MOV( reload ) );
    }

    bool TerrainEditor::processReload( const Scene& scene, Reload& reload )
    {
        SceneGraphNode* node = scene.sceneGraph()->findNodeByGUID( reload._nodeGUID );
        if ( node == nullptr )
        {
            return true;
        }
        if ( GetPreloadState( reload._terrain, _loadTasks ) != PreloadState::READY )
        {
            showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_ERR_RELOAD" ), node->name() ), true );
            return true;
        }
        if ( RemoveOwnChildren( *node ) )
        {
            return false; // They leave the graph when the frame ends
        }

        XML::Document nodeState;
        node->getNode<Terrain>().saveToXML( nodeState.root() );
        Get( reload._terrain )->loadFromXML( nodeState.root() );

        const bool selected = node->hasFlag( SceneGraphNode::Flags::SELECTED );
        node->clearFlag( SceneGraphNode::Flags::SELECTED, false ); // New children copy the flag
        node->replaceNode( FromHandle( std::exchange( reload._terrain, INVALID_HANDLE<Terrain> ) ) );
        if ( selected )
        {
            node->setFlag( SceneGraphNode::Flags::SELECTED, false );
        }
        if ( reload._newFolder )
        {
            Attorney::EditorTerrainEditor::registerUnsavedSceneChanges( _parent );
        }
        showMessage( Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_CHANGED" ), node->name() ), false );
        return true;
    }

    void TerrainEditor::registerUndo( const Scene& scene, const std::shared_ptr<Files>& files )
    {
        UndoEntry<bool> undo = {};
        undo._name      = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_UNDO_CHANGE" ), files->_folder );
        undo._ownerGUID = scene.getGUID();
        undo._oldVal    = false;
        undo._newVal    = true;
        undo._dataSetter = [this, files]( const bool& applied )
        {
            const auto job = std::make_shared<Job>();
            job->_files = files;
            job->_kind  = applied ? JobKind::REDO : JobKind::UNDO;
            _jobs.push_back( job );
        };
        _parent.registerUndoEntry( undo );
    }

    void TerrainEditor::registerFolderUndo( const Scene& scene, const string& oldFolder, const string& newFolder, const I64 nodeGUID )
    {
        UndoEntry<string> undo = {};
        undo._name      = Util::StringFormat( LOCALE_TEXT( "EDITOR_TERRAIN_UNDO_SAVE_AS" ), oldFolder, newFolder );
        undo._ownerGUID = scene.getGUID();
        undo._oldVal    = oldFolder;
        undo._newVal    = newFolder;
        undo._dataSetter = [this, nodeGUID]( const string& folder )
        {
            const auto job = std::make_shared<Job>();
            job->_files          = std::make_shared<Files>();
            job->_files->_folder = folder;
            job->_nodeGUID       = nodeGUID;
            job->_kind           = JobKind::USE_FOLDER;
            _jobs.push_back( job );
        };
        _parent.registerUndoEntry( undo );
    }

    bool TerrainEditor::writing() const noexcept
    {
        return !_jobs.empty() && _jobs.front()->_started && !_jobs.front()->_done.load( std::memory_order_acquire );
    }

    void TerrainEditor::cancel() noexcept
    {
        ++_changeCount; // The next scene may open long after the files were last read
        _failure.reset();
        // A running job keeps its place, so the next one can't touch the same files
        const bool running = !_jobs.empty() && _jobs.front()->_started;
        if ( running )
        {
            _jobs.front()->_abandoned = true;
        }
        _jobs.resize( running ? 1u : 0u );
        for ( Reload& reload : _reloads )
        {
            reload._nodeGUID = -1;
        }
    }

    void TerrainEditor::showMessage( const std::string_view message, const bool error ) const
    {
        _parent.showStatusMessage( message, Time::SecondsToMilliseconds<F32>( 3.f ), error );
    }
}
