// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/TerrainEditor.h"

#include "Editor/Headers/Editor.h"
#include "Editor/Headers/NodeCreator.h"

#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/TaskPool.h"
#include "Environment/Terrain/Headers/Terrain.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Scenes/Headers/Scene.h"

namespace Divide
{
    namespace
    {
        enum class JobKind : U8
        {
            CREATE = 0,
            APPLY,
            UNDO,
            REDO
        };

        constexpr const char* WAIT_REASON = "Wait until the last terrain change is done";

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

    struct TerrainEditor::Files
    {
        vector<TerrainFile> _other; ///< What Undo or Redo puts back. The files of the current state are only on disk
        string              _folder;
        bool                _applied = false;
    };

    struct TerrainEditor::Job
    {
        TerrainSettings        _settings;
        string                 _error;
        std::shared_ptr<Files> _files;
        I64                    _parentGUID = -1;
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

    TerrainEditor::~TerrainEditor()
    {
        reset();
    }

    void TerrainEditor::create( const string& folder, const TerrainSettings& settings, const I64 parentGUID )
    {
        const auto job = std::make_shared<Job>();
        job->_files          = std::make_shared<Files>();
        job->_files->_folder = folder;
        job->_settings       = settings;
        job->_parentGUID     = parentGUID;
        job->_kind           = JobKind::CREATE;
        _jobs.push_back( job );
        showMessage( Util::StringFormat( "Creating [ {} ] ...", folder ), false );
    }

    void TerrainEditor::apply( const string& folder, const TerrainSettings& settings )
    {
        const auto job = std::make_shared<Job>();
        job->_files          = std::make_shared<Files>();
        job->_files->_folder = folder;
        job->_settings       = settings;
        _jobs.push_back( job );
        showMessage( Util::StringFormat( "Changing [ {} ] ...", folder ), false );
    }

    const char* TerrainEditor::blockedReason() const noexcept
    {
        if ( _parent.simulationState() == SimulationState::PLAYING )
        {
            return "Pause or stop the simulation to change terrains";
        }
        return _jobs.empty() && _reloads.empty() ? nullptr : WAIT_REASON;
    }

    const char* TerrainEditor::undoBlockedReason() const noexcept
    {
        const bool changing = std::ranges::any_of( _jobs, []( const std::shared_ptr<Job>& job )
        {
            return job->_kind == JobKind::CREATE || job->_kind == JobKind::APPLY;
        } );
        return changing ? WAIT_REASON : nullptr;
    }

    void TerrainEditor::RunJob( Job& job )
    {
        Files&             files  = *job._files;
        const ResourcePath folder = Paths::g_heightmapLocation / files._folder;
        if ( job._kind == JobKind::CREATE && pathExists( folder ) )
        {
            job._error = Util::StringFormat( "[ {} ] already exists", folder.string() );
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
        if ( activeScene == nullptr || activeScene->getState() != ResourceState::RES_LOADED )
        {
            return;
        }
        const Scene& scene = *activeScene;

        for ( size_t i = 0u; i < _reloads.size(); )
        {
            if ( processReload( scene, _reloads[i] ) )
            {
                _reloads.erase( _reloads.begin() + i );
            }
            else
            {
                ++i;
            }
        }
        if ( _jobs.empty() || !_reloads.empty() )
        {
            return;
        }

        const std::shared_ptr<Job> job = _jobs.front();
        if ( !job->_started )
        {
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
            showMessage( Util::StringFormat( "ERROR: {}", job._error ), true );
        }
        if ( job._abandoned )
        {
            // This scene may have loaded the files while they changed
            reloadTerrains( scene, job._files->_folder );
        }
        if ( job._abandoned || !job._error.empty() )
        {
            return;
        }

        const string& folder = job._files->_folder;
        if ( job._kind == JobKind::CREATE )
        {
            _nodeCreator.addTerrain( folder, folder, job._parentGUID );
            return;
        }
        if ( job._files->_other.empty() )
        {
            showMessage( Util::StringFormat( "[ {} ] already has these settings", folder ), false );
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
            const Terrain& terrain = node->getNode<Terrain>();
            if ( GetVariable( terrain.descriptor(), "descriptor" ) != folder )
            {
                continue;
            }

            XML::Document nodeState;
            terrain.saveToXML( nodeState.root() );
            const auto descriptor = TerrainResourceDescriptor( nodeState.root(), terrain.resourceName().c_str(), ++_revision );
            if ( !descriptor )
            {
                showMessage( Util::StringFormat( "ERROR: Couldn't read the terrain in [ {} ]", folder ), true );
                continue;
            }

            Reload reload;
            reload._nodeGUID = node->getGUID();
            reload._terrain.start( *descriptor );
            _reloads.push_back( MOV( reload ) );
        }
    }

    bool TerrainEditor::processReload( const Scene& scene, Reload& reload )
    {
        const PreloadState state = reload._terrain.state();
        if ( state == PreloadState::LOADING )
        {
            return false;
        }

        SceneGraphNode* node = scene.sceneGraph()->findNodeByGUID( reload._nodeGUID );
        if ( node == nullptr )
        {
            return reload._terrain.release();
        }
        if ( state != PreloadState::READY )
        {
            showMessage( Util::StringFormat( "ERROR: Couldn't load the changed files of [ {} ]. The scene keeps the old terrain", node->name() ), true );
            return reload._terrain.release();
        }
        if ( RemoveOwnChildren( *node ) )
        {
            return false; // They leave the graph when the frame ends
        }

        XML::Document nodeState;
        node->getNode<Terrain>().saveToXML( nodeState.root() );
        reload._terrain.get()->loadFromXML( nodeState.root() );

        const bool selected = node->hasFlag( SceneGraphNode::Flags::SELECTED );
        node->clearFlag( SceneGraphNode::Flags::SELECTED, false ); // New children copy the flag
        node->replaceNode( FromHandle( reload._terrain.take() ) );
        if ( selected )
        {
            node->setFlag( SceneGraphNode::Flags::SELECTED, false );
        }
        showMessage( Util::StringFormat( "Changed [ {} ]", node->name() ), false );
        return true;
    }

    void TerrainEditor::registerUndo( const Scene& scene, const std::shared_ptr<Files>& files )
    {
        UndoEntry<bool> undo = {};
        undo._name      = Util::StringFormat( "Change {}", files->_folder );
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

    void TerrainEditor::reset()
    {
        // A running job keeps its place, so the next one can't touch the same files
        const bool running = !_jobs.empty() && _jobs.front()->_started;
        if ( running )
        {
            _jobs.front()->_abandoned = true;
        }
        _jobs.resize( running ? 1u : 0u );
        for ( size_t i = 0u; i < _reloads.size(); )
        {
            _reloads[i]._nodeGUID = -1;
            if ( _reloads[i]._terrain.release() )
            {
                _reloads.erase( _reloads.begin() + i );
            }
            else
            {
                ++i;
            }
        }
    }

    void TerrainEditor::showMessage( const std::string_view message, const bool error ) const
    {
        _parent.showStatusMessage( message, Time::SecondsToMilliseconds<F32>( 3.f ), error );
    }
}
