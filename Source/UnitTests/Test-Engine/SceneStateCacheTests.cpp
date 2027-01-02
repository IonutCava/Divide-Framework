// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/AnimationComponent.h"
#include "ECS/Components/Headers/BoundsComponent.h"
#include "ECS/Components/Headers/DirectionalLightComponent.h"
#include "ECS/Components/Headers/HeatHazeComponent.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "ECS/Components/Headers/SelectionComponent.h"
#include "ECS/Components/Headers/SpotLightComponent.h"
#include "ECS/Systems/Headers/ECSManager.h"
#include "Dynamics/Entities/Units/Headers/Player.h"
#include "Editor/Headers/Editor.h"
#include "Editor/Headers/NodeCreator.h"
#include "Editor/Headers/UndoManager.h"
#include "Environment/Sky/Headers/Sky.h"
#include "Geometry/Animations/Headers/GreyboxCharacter.h"
#include "Geometry/Animations/Headers/SkinBounds.h"
#include "Geometry/Material/Headers/Material.h"
#include "Geometry/Shapes/Headers/Mesh.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Geometry/Shapes/Predefined/Headers/Box3D.h"
#include "Geometry/Shapes/Predefined/Headers/Quad3D.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneStateCache.h"
#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Networking/Headers/Client.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Platform/Headers/PlatformRuntime.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Rendering/Lighting/ShadowMapping/Headers/ShadowMap.h"
#include "Scenes/Headers/Scene.h"
#include "Scripting/Headers/Script.h"
#include "Scripting/Headers/SceneScript.h"
#include "Scripting/Headers/SceneScriptBindings.h"
#include "UnitTests/Test-Engine/AnimationTestAccess.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Engine/LightPoolTestAccess.h"
#include "UnitTests/Test-Engine/SceneGraphTestAccess.h"
#include "UnitTests/Test-Engine/TransformTestHelpers.h"
#include "UnitTests/Test-Platform/TemporaryDirectory.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace Attorney
    {
        class EditorTestAccess
        {
          public:
            static void SetSimulationState( Editor& editorInOut, const SimulationState state )
            {
                editorInOut._simulationState = state;
            }

            [[nodiscard]] static bool SaveScene( Editor& editorInOut, const DELEGATE<void, std::string_view>& onMessage, const DELEGATE<void, bool>& onFinished )
            {
                return editorInOut.saveSceneChanges( onMessage, onFinished );
            }

            [[nodiscard]] static bool SaveSceneCopy( Editor& editorInOut, const char* name, const bool openCopy, const DELEGATE<void, SceneCopyResult>& onFinished )
            {
                return editorInOut.saveSceneCopy( SceneEntry{ ._name = name }, openCopy, {}, onFinished );
            }

            static void OnTransformEdited( const Editor& editor, const SceneGraphNode& node, const TransformType part )
            {
                editor.onNodeTransformEdited( node, to_base( part ) );
            }

            static void OnTransformRestored( const Editor& editor, const SceneGraphNode& node, const TransformType part, const AuthoredTransform& authored )
            {
                editor.onNodeTransformRestored( node, to_base( part ), authored );
            }

            [[nodiscard]] static AuthoredTransform GetAuthoredTransform( const Editor& editor, const SceneGraphNode& node )
            {
                return editor.authoredTransform( node );
            }

            static void SetEditorCamera( Editor& editorInOut, Camera* camera )
            {
                editorInOut._editorCamera = camera;
            }

            static void CopyCamera( Editor& editorInOut, const bool toEditor )
            {
                editorInOut.copySceneViewCamera( toEditor );
            }

            static void LinkCameras( Editor& editorInOut )
            {
                editorInOut._cameraLinkEnabled = true;
            }

            [[nodiscard]] static SceneViewCamera::CameraPair Cameras( const Editor& editor )
            {
                return editor.sceneViewCameras();
            }

            [[nodiscard]] static bool CamerasLinked( const Editor& editor )
            {
                return editor._cameraLinkEnabled;
            }

            /// Opening the editor needs a renderer
            static void SetRunning( Editor& editorInOut, const bool running )
            {
                editorInOut.running( running );
            }

            [[nodiscard]] static NodeCreator& GetNodeCreator( Editor& editorInOut )
            {
                return *editorInOut._nodeCreator;
            }

            [[nodiscard]] static size_t UndoStackSize( const Editor& editor )
            {
                return editor._undoManager->UndoStackSize();
            }

            [[nodiscard]] static bool Undo( Editor& editorInOut )
            {
                return editorInOut._undoManager->Undo();
            }

            [[nodiscard]] static bool Redo( Editor& editorInOut )
            {
                return editorInOut._undoManager->Redo();
            }
        };
    }

    namespace
    {
        using Attorney::EditorTestAccess;
        using Attorney::TransformComponentTestAccess;

        constexpr F32 LARGE_CASTER_EXTENT = 2.f * Config::Lighting::WORLD_AO_MIN_CASTER_EXTENT;
        constexpr F32 SMALL_CASTER_EXTENT = 0.5f * Config::Lighting::WORLD_AO_MIN_CASTER_EXTENT;

        [[nodiscard]] BoundingBox CasterBounds( const F32 extent ) noexcept
        {
            return BoundingBox{ float3{ extent * -0.5f }, float3{ extent * 0.5f } };
        }

        /// Keeps the transforms of a node from draw to draw, as the renderer does
        struct DrawnNode
        {
            NodeTransformData     _data{};
            DrawnTransformHistory _history{};

            void draw( const TransformComponent& transform, const F32 factor )
            {
                const U32 snapCount            = transform.world()._snapCount;
                const TransformData lastDrawn  = _data._transform;
                _data._transform._position.xyz = transform.getInterpolatedWorldValues( factor )._translation;
                _data._prevTransform           = _history.advance( lastDrawn, _data._transform, snapCount );
            }
        };

        /// Position of a child at each level, from the root down
        using NodePath = std::initializer_list<size_t>;

        struct TestNode
        {
            const char*           _name      = "";
            /// Edited position of the node, or 0 for a node without an edit
            I32                   _state     = 0;
            bool                  _generated = false;
            std::vector<TestNode> _children{};
            /// Models create their submeshes without marking them as generated
            bool                  _subMesh   = false;
        };

        /// A scene without content, whose graph holds the given nodes
        class TestScene
        {
          public:
            TestScene( PlatformContext& context, Project& project, const TestNode& root )
                : _scene( context, project, SceneEntry{ ._name = "SceneStateCacheTest" } )
            {
                graph().load();
                apply( root, *graph().getRoot() );
            }

            ~TestScene()
            {
                graph().unload();
            }

            TestScene( const TestScene& ) = delete;
            TestScene& operator=( const TestScene& ) = delete;

            [[nodiscard]] ByteBuffer save()
            {
                ByteBuffer state;
                REQUIRE( graph().saveCache( state ) );
                return state;
            }

            void load( ByteBuffer state )
            {
                REQUIRE( graph().loadCache( state ) );
                CHECK( state.bufferEmpty() );
            }

            [[nodiscard]] SceneGraphNode& node( const NodePath path )
            {
                SceneGraphNode* node = graph().getRoot();
                for ( const size_t index : path )
                {
                    REQUIRE( index < node->getChildren()._data.size() );
                    node = node->getChildren()._data[index];
                }
                return *node;
            }

            /// Adds a node under the root. Shapes get no material
            template<typename T>
            [[nodiscard]] T& add( const char* name )
            {
                ResourceDescriptor<T> resource{ name };
                resource.flag( true );
                const Handle<T> handle = CreateResource( resource );

                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( handle );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
                REQUIRE( graph().getRoot()->addChildNode( descriptor ) != nullptr );
                return *Get( handle );
            }

            [[nodiscard]] I32 state( const NodePath path )
            {
                return to_I32( TransformComponentTestAccess::PendingLocalValues( *node( path ).get<TransformComponent>() )._translation.x );
            }

            /// Edits the node and applies the edit like the next frame does
            void edit( const NodePath path, const I32 value )
            {
                TransformComponent& transform = *node( path ).get<TransformComponent>();
                TransformValues values{};
                values._translation.x = to_F32( value );
                TransformComponentTestAccess::Edit( transform, values );
                TransformComponentTestAccess::ResolvePendingValues( transform );
            }

            void remove( const NodePath path )
            {
                SceneGraphNode* removed = &node( path );
                REQUIRE( removed->parent()->removeChildNode( removed, false, false ) );
                graph().destroySceneGraphNode( removed );
                REQUIRE( removed == nullptr );
            }

            [[nodiscard]] Scene& scene() noexcept { return _scene; }

          private:
            [[nodiscard]] SceneGraph& graph() const { return *_scene.sceneGraph(); }

            static void apply( const TestNode& source, SceneGraphNode& node )
            {
                if ( source._state != 0 )
                {
                    TransformValues values{};
                    values._translation.x = to_F32( source._state );
                    TransformComponentTestAccess::Edit( *node.get<TransformComponent>(), values );
                }

                for ( const TestNode& child : source._children )
                {
                    SceneGraphNodeDescriptor descriptor{};
                    descriptor._name = child._name;
                    if ( child._subMesh )
                    {
                        descriptor._nodeHandle = FromHandle( CreateResource( ResourceDescriptor<SubMesh>{ child._name } ) );
                    }
                    else
                    {
                        descriptor._nodeHandle = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ child._name } ) );
                    }
                    descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
                    descriptor._generated = child._generated;
                    apply( child, *node.addChildNode( descriptor ) );
                }
            }

            Scene _scene;
        };

        /// Gets its nodes from the files that a TestScene saved
        class LoadedScene final : public Scene
        {
          public:
            LoadedScene( PlatformContext& context, Project& project )
                : Scene( context, project, SceneEntry{ ._name = "SceneStateCacheTest" } )
            {
                sceneGraph()->load();
                sceneGraph()->loadFromXML( ResourcePath{ "assets.xml" } );
                SceneGraphNode* root = sceneGraph()->getRoot();
                for ( const XML::SceneNode& node : _xmlSceneGraphRootNode.children )
                {
                    loadAsset( node, root, root->saveLocation(), 0u );
                }
            }

            ~LoadedScene() override
            {
                sceneGraph()->unload();
            }

            /// Edited position of the node with these names from the root down, or -1 without one
            [[nodiscard]] I32 state( const std::initializer_list<const char*> path ) const
            {
                const SceneGraphNode* node = sceneGraph()->getRoot();
                for ( const char* name : path )
                {
                    node = node->findChild( _ID( name ) );
                    if ( node == nullptr )
                    {
                        return -1;
                    }
                }
                const TransformComponent& transform = *node->get<TransformComponent>();
                return to_I32( TransformComponentTestAccess::PendingLocalValues( transform )._translation.x );
            }
        };

        /// The editor only changes the nodes of a loaded scene
        class EditedScene final : public Scene
        {
          public:
            EditedScene( PlatformContext& context, Project& project )
                : Scene( context, project, SceneEntry{ ._name = "SceneStateCacheTest" } )
            {
                setState( ResourceState::RES_LOADED );
                sceneGraph()->load();
            }

            ~EditedScene() override
            {
                sceneGraph()->unload();
            }

            [[nodiscard]] SceneGraphNode& addNode( const char* name, const bool saved )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM );
                descriptor._serialize     = saved;
                return *sceneGraph()->getRoot()->addChildNode( descriptor );
            }
        };

        /// Runs body( context, project ) with everything a scene without content needs
        template<typename Body>
        void WithProject( Body&& body )
        {
            platformInitRunListener::PlatformInit();
            const platformInitRunListener::LocalizationScope localization{};
            Application app;
            Kernel kernel{ EngineCommandLine{}, app };
            PlatformContext& context = kernel.platformContext();
            SCOPE_EXIT
            {
                Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
                context.terminate();
            };
            context.config().rendering.decals.enabled = false;

            TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
            REQUIRE( loader.init( 1u ) );
            SCOPE_EXIT
            {
                loader.shutdown();
            };
            ResourceCache::Init( RenderAPI::None, context );
            SCOPE_EXIT
            {
                ResourceCache::Stop();
            };

            std::atomic_uint loadTasks{ 0u };
            Attorney::GFXDeviceTestAccess::CreateImShaders( context.gfx(), loadTasks );
            WAIT_FOR_CONDITION( loadTasks.load() == 0u );
            SCOPE_EXIT
            {
                Attorney::GFXDeviceTestAccess::DestroyImShaders( context.gfx() );
                ResourceCache::OnFrameStart();
            };

            ProjectManager& manager = *kernel.projectManager();
            Attorney::ProjectManagerTestAccess::SetProject( manager, std::make_unique<Project>( manager, ProjectID{ ._name = "SceneStateCacheTest" } ) );
            SCOPE_EXIT
            {
                Attorney::ProjectManagerTestAccess::SetProject( manager, nullptr );
            };
            body( context, *manager.activeProject() );
        }

        /// Runs body( nodeCreator, editor, scene ) with an empty scene that the editor can change
        template<typename Body>
        void WithEditedScene( Body&& body )
        {
            WithProject( [&body]( PlatformContext& context, Project& project )
            {
                context.networking()._client = std::make_unique<Networking::Client>();
                EditedScene scene{ context, project };
                Attorney::ProjectManagerTestAccess::SetActiveScene( *context.kernel().projectManager(), scene );

                Editor& editor = context.editor();
                EditorTestAccess::SetRunning( editor, true );
                SCOPE_EXIT
                {
                    EditorTestAccess::SetRunning( editor, false );
                };
                body( EditorTestAccess::GetNodeCreator( editor ), editor, scene );
            } );
        }

        class PlaybackScene final : public Scene
        {
          public:
            using Scene::Scene;

            void stop()
            {
                requestSimulationStop();
                REQUIRE( simulationResetPending() );
                REQUIRE( frameStarted() );
                REQUIRE_FALSE( simulationBaseline().active() );
            }

            bool restartScript()
            {
                _script.emplace( GetSceneFullPath( *this ), sceneGraph().get() );
                return _script->evaluated();
            }

            std::optional<SceneScript> _script;

          private:
            bool onSimulationReset() override
            {
                return !_script || restartScript();
            }
        };

        AnimationComponent* AddAnimatedPart( SceneGraphNode& nodeInOut, SceneAnimator* const animator, const char* const name )
        {
            SceneGraphNodeDescriptor child{};
            child._name           = name;
            child._nodeHandle     = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
            child._componentMask  = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::ANIMATION ) | to_base( ComponentType::BOUNDS );
            child._persistOnReset = true;
            SceneGraphNode* const added = nodeInOut.addChildNode( child );
            REQUIRE( added != nullptr );
            AnimationComponent* const part = added->get<AnimationComponent>();
            REQUIRE( part != nullptr );
            part->setAnimator( animator );
            return part;
        }

        template<typename Body>
        void WithAnimatedCharacter( const Body& body )
        {
            WithProject( [&body]( PlatformContext& context, Project& project )
            {
                Animation::GreyboxCharacter character = Animation::BuildGreyboxCharacter( {} );
                SceneAnimator               animator{ false };
                Attorney::SceneAnimatorTestAccess::RegisterAnimations( animator, MOV( character._clips ) );
                REQUIRE( animator.init( context, MOV( character._root ) ) );

                Mesh model{ ResourceDescriptor<Mesh>{ "Actor" } };
                model.setState( ResourceState::RES_LOADED );
                PlaybackScene scene{ context, project, SceneEntry{ ._name = "AnimationScriptTest" } };
                SceneGraph& graph = *scene.sceneGraph();
                graph.load();
                SCOPE_EXIT
                {
                    graph.unload();
                };

                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = "Actor";
                descriptor._nodeHandle    = { ._handle  = { ._generation = 0u, ._index = 0u },
                                              ._nodePtr = &model,
                                              ._type    = SceneNodeType::TYPE_MESH,
                                              ._deleter = [](){} };
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::ANIMATION ) | to_base( ComponentType::BOUNDS );
                SceneGraphNode* const node = graph.getRoot()->addChildNode( descriptor );
                REQUIRE( node != nullptr );
                AnimationComponent* const root = node->get<AnimationComponent>();
                REQUIRE( root != nullptr );
                root->animationSpeed( 1.5f );
                root->timeOffset( 0.25f );

                AnimationComponent* const part = AddAnimatedPart( *node, &animator, "Body" );
                AnimationComponent* const other = AddAnimatedPart( *node, &animator, "Arm" );
                AnimationComponent saved{ nullptr, context };
                saved.playAnimations( false );
                saved.playInReverse( true );
                XML::Document document{};
                saved.saveToXML( document.root() );
                part->loadFromXML( document.root() );
                body( scene, root, part, other );
            } );
        }

        class PlayerScene final : public Scene
        {
          public:
            using Scene::getPlayerForIndex;

            PlayerScene( PlatformContext& context, Project& project )
                : Scene( context, project, SceneEntry{ ._name = "PlayerScene" } )
            {
                sceneGraph()->load();
            }

            ~PlayerScene() override
            {
                _scenePlayers.fill( nullptr );
                sceneGraph()->unload();
            }

            [[nodiscard]] Camera& addPlayer( const PlayerIndex expectedSlot )
            {
                addPlayerInternal( false );
                REQUIRE( _scenePlayers[expectedSlot] != nullptr );
                return *_scenePlayers[expectedSlot]->camera();
            }

            void removePlayer( const PlayerIndex slot )
            {
                removePlayerInternal( slot );
                _parent.parent().idle();
                REQUIRE( _scenePlayers[slot] == nullptr );
            }
        };

        /// Keeps the files and the saved states of the test project in a temporary folder and saves scenes on a worker thread
        class SceneFiles
        {
          public:
            using ManagerAccess = Attorney::ProjectManagerTestAccess;

            SceneFiles( PlatformContext& context, Project& project )
                : _manager( project.parent() )
                , _pool( context.taskPool( TaskPoolType::LOW_PRIORITY ) )
                , _projectsLocation( Paths::g_projectsLocation )
                , _saveLocation( Paths::g_saveLocation )
                , _folder( getTemporaryDirectory() / ( "divide-scene-files-" + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) ) )
            {
                Paths::g_projectsLocation = _folder / "Projects";
                Paths::g_saveLocation     = _folder / "Saves";
                Attorney::KernelTestAccess::EnableUserData( context.kernel() );
                DIVIDE_UNUSED( _pool.init( 1u ) );
            }

            ~SceneFiles()
            {
                ManagerAccess::WaitForSave( _manager );
                _pool.shutdown();
                Paths::g_projectsLocation = _projectsLocation;
                Paths::g_saveLocation     = _saveLocation;
                const FileError removeError = removeDirectory( _folder );
                DIVIDE_UNUSED( removeError );
            }

            SceneFiles( const SceneFiles& ) = delete;
            SceneFiles& operator=( const SceneFiles& ) = delete;

            /// Saves the scene, or its state like an autosave, and returns whether every file was written
            [[nodiscard]] bool save( TestScene& scene, const bool toCache = false )
            {
                bool written = false;
                ManagerAccess::SetActiveScene( _manager, scene.scene() );
                REQUIRE( _manager.saveActiveScene( toCache, true, {}, [&written]( const bool result ) { written = result; } ) );
                waitForSave();
                return written;
            }

            [[nodiscard]] bool saveCopy( TestScene& scene, const char* name, const DELEGATE<void, std::string_view>& onMessage = {} )
            {
                bool written = false;
                ManagerAccess::SetActiveScene( _manager, scene.scene() );
                REQUIRE( _manager.saveActiveSceneCopy( SceneEntry{ ._name = name }, onMessage, [&written]( const bool result ) { written = result; } ) );
                waitForSave();
                return written;
            }

            /// Starts to save the scene. The write is held up before the file of every node
            void startSlowSave( TestScene& scene )
            {
                ManagerAccess::SetActiveScene( _manager, scene.scene() );
                REQUIRE( _manager.saveActiveScene( false, true, []( const std::string_view message )
                {
                    if ( message.starts_with( "Saving node" ) )
                    {
                        std::this_thread::sleep_for( std::chrono::milliseconds( 250 ) );
                    }
                }, {} ) );
            }

            /// Saves the state like quitting does and returns whether it was saved
            [[nodiscard]] bool saveOnQuit( TestScene& scene )
            {
                bool written = false;
                ManagerAccess::SetActiveScene( _manager, scene.scene() );
                const bool started = _manager.saveActiveScene( true, false, {}, [&written]( const bool result ) { written = result; } );
                waitForSave();
                return started && written;
            }

            [[nodiscard]] bool saveNode( TestScene& scene, const NodePath path )
            {
                ManagerAccess::SetActiveScene( _manager, scene.scene() );
                return ManagerAccess::SaveNode( _manager, scene.node( path ) );
            }

            void open( TestScene& scene )
            {
                ManagerAccess::OpenScene( _manager, scene.scene() );
            }

            void loadNode( TestScene& scene, const NodePath path, const NodeLoadResult expected = NodeLoadResult::COMPLETE )
            {
                ManagerAccess::SetActiveScene( _manager, scene.scene() );
                REQUIRE( ManagerAccess::LoadNode( _manager, scene.node( path ) ) == expected );
            }

            /// Does what the end of a frame does after a save. The program can stop at any time after that
            void endFrame( TestScene& scene )
            {
                ManagerAccess::SetActiveScene( _manager, scene.scene() );
                ManagerAccess::SaveQueuedState( _manager );
            }

            /// Also runs the callback of the save
            void waitForSave()
            {
                ManagerAccess::WaitForSave( _manager );
                _pool.waitForAllTasks( true );
            }

            /// Opens the editor on the scene while an autosave of its state waits behind another task
            void openEditorDuringSave( TestScene& scene )
            {
                ManagerAccess::SetActiveScene( _manager, scene.scene() );
                Task* blocker = CreateTask( []( const Task& ) { std::this_thread::sleep_for( std::chrono::milliseconds( 250 ) ); } );
                _pool.enqueue( *blocker, TaskPriority::HIGH );
                REQUIRE( _manager.saveActiveScene( true, true ) );
                _manager.dropSavedTransformEdits( scene.scene() );
            }

            /// Asks the file system. Both nodes must have been saved
            [[nodiscard]] static bool haveOneFile( TestScene& scene, const NodePath lhs, const NodePath rhs )
            {
                const ResourcePath nodes = Scene::GetSceneFullPath( scene.scene() ) / Paths::g_nodesSaveLocation;
                return pathsAreEquivalent( nodes / ( scene.node( lhs ).saveFileName() + ".xml" ),
                                           nodes / ( scene.node( rhs ).saveFileName() + ".xml" ) );
            }

            /// Runs body while the file of the node cannot be written. The file keeps its content
            template<typename Body>
            void whileBlocked( TestScene& scene, const NodePath path, Body&& body )
            {
                const ResourcePath nodes = Scene::GetSceneFullPath( scene.scene() ) / Paths::g_nodesSaveLocation;
                const ResourcePath file  = nodes / ( scene.node( path ).saveFileName() + ".xml" );
                const ResourcePath aside = nodes / "aside.xml";
                REQUIRE( movePath( file, aside ) == FileError::NONE );
                REQUIRE( createDirectory( file ) == FileError::NONE );
                body();
                REQUIRE( removeDirectory( file ) == FileError::NONE );
                REQUIRE( movePath( aside, file ) == FileError::NONE );
            }

          private:
            ProjectManager& _manager;
            TaskPool&       _pool;
            ResourcePath    _projectsLocation;
            ResourcePath    _saveLocation;
            ResourcePath    _folder;
        };

        /// Gives one node a version that no build writes, so that the node refuses its state. Parents come first in the state
        [[nodiscard]] ByteBuffer WithUnreadableNode( ByteBuffer state, const U32 nodeIndex )
        {
            ByteBuffer reader = state;
            U16 version   = 0u;
            U32 nodeCount = 0u;
            reader >> version >> nodeCount;
            REQUIRE( nodeIndex < nodeCount );
            for ( U32 i = 0u; ; ++i )
            {
                U64 nodeID = 0u;
                size_t blockEnd = 0u;
                reader >> nodeID;
                REQUIRE( reader.readBlock( blockEnd ) );
                if ( i == nodeIndex )
                {
                    state.put( reader.rpos(), U16_MAX );
                    return state;
                }
                DIVIDE_UNUSED( reader.rpos( blockEnd ) );
            }
        }

        [[nodiscard]] TestNode MakeScene( const bool withState )
        {
            const auto state = [withState]( const I32 value )
            {
                return withState ? value : 0;
            };
            const auto robot = [&state]( const char* name, const I32 base )
            {
                return TestNode{ name, state( base ), false, {
                    { "Arm", state( base + 1 ), true, { { "Hand", state( base + 2 ), true } } },
                    { "Arm", state( base + 3 ), true, { { "Hand", state( base + 4 ), true } } },
                    { "Arm", state( base + 5 ) },
                    { "Body", state( base + 6 ), false, {}, true }
                } };
            };
            return TestNode{ "ROOT", state( 1 ), false, { robot( "Robot1", 10 ), robot( "Robot2", 20 ), { "Lamp", state( 30 ) } } };
        }
    }

    TEST_CASE( "A detached node never marks the scene's world AO or shadows as changed", "[scene_graph][shadows][editor]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            using RenderOptions = RenderingComponent::RenderOptions;
            using Flags         = SceneGraphNode::Flags;

            TaskPool& updatePool = context.taskPool( TaskPoolType::HIGH_PRIORITY );
            REQUIRE( updatePool.init( 1u ) );
            SCOPE_EXIT
            {
                updatePool.shutdown();
            };

            Scene scene{ context, project, SceneEntry{ ._name = "DetachedNodeTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            Attorney::ProjectManagerTestAccess::SetActiveScene( project.parent(), scene );
            const auto update = [&graph, &scene]()
            {
                graph.GetECSEngine().OnFrameStart();
                graph.sceneUpdate( Time::MillisecondsToMicroseconds( 16u ), *scene.state() );
            };
            update();
            update();

            const bool detached = GENERATE( false, true );
            CAPTURE( detached );

            const auto check = [&graph, &scene, detached]( const char* step, const bool marksShadows, const auto& change )
            {
                CAPTURE( step );
                const U64    revision = graph.worldAORevision();
                const size_t shadows  = Attorney::LightPoolTestAccess::PendingShadowChanges( *scene.lightPool() );
                change();
                CHECK( (graph.worldAORevision() != revision) == !detached );
                if ( detached || marksShadows )
                {
                    CHECK( (Attorney::LightPoolTestAccess::PendingShadowChanges( *scene.lightPool() ) != shadows) == !detached );
                }
            };

            SceneGraphNode* node = nullptr;
            check( "create", false, [&]()
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = "Preview";
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<SubMesh>{ "Preview" } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );
                node = detached ? graph.createDetachedNode( descriptor ) : graph.getRoot()->addChildNode( descriptor );
                REQUIRE( node != nullptr );
                node->get<BoundsComponent>()->setWorldBoundsOverride( CasterBounds( LARGE_CASTER_EXTENT ) );
                update();
                update();
            } );

            RenderingComponent& rendering = *node->get<RenderingComponent>();
            check( "hide", true, [&]() { rendering.toggleRenderOption( RenderOptions::IS_VISIBLE, false ); } );
            check( "show", true, [&]() { rendering.toggleRenderOption( RenderOptions::IS_VISIBLE, true ); } );
            check( "override", true, [&]() { rendering.setDrawStateOverride( ShadowMap::WorldAOStagePass(), false ); } );
            check( "clear override", true, [&]() { rendering.clearDrawStateOverride( ShadowMap::WorldAOStagePass() ); } );
            check( "stop drawing", true, [&]() { node->getNode().renderState().drawState( false ); update(); } );
            check( "draw again", true, [&]() { node->getNode().renderState().drawState( true ); update(); } );
            check( "deactivate", false, [&]() { node->clearFlag( Flags::ACTIVE ); update(); } );
            check( "activate", false, [&]() { node->setFlag( Flags::ACTIVE ); update(); } );
            check( "shadow size", false, [&]() { node->setFlag( Flags::SHADOW_AT_ANY_SIZE ); update(); } );
            check( "move", true, [&]() { node->get<TransformComponent>()->setPosition( float3( 5.f, 0.f, 0.f ) ); update(); } );
            check( "remove component", true, [&]() { node->RemoveComponents( to_base( ComponentType::RENDERING ) ); } );
            check( "add component", false, [&]() { node->AddComponents( to_base( ComponentType::RENDERING ), false ); } );
            check( "destroy", false, [&]()
            {
                if ( !detached )
                {
                    REQUIRE( node->parent()->removeChildNode( node, false, false ) );
                }
                graph.destroySceneGraphNode( node );
            } );
        } );
    }

    TEST_CASE( "Only static casters redraw the cached static shadows, and small casters leave world AO alone", "[scene_graph][shadows][worldAO]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            using RenderOptions = RenderingComponent::RenderOptions;
            using Flags         = SceneGraphNode::Flags;

            TaskPool& updatePool = context.taskPool( TaskPoolType::HIGH_PRIORITY );
            REQUIRE( updatePool.init( 1u ) );
            SCOPE_EXIT
            {
                updatePool.shutdown();
            };

            Scene scene{ context, project, SceneEntry{ ._name = "StaticShadowTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            Attorney::ProjectManagerTestAccess::SetActiveScene( project.parent(), scene );
            const auto settle = [&graph, &scene]()
            {
                for ( U8 i = 0u; i < 4u; ++i )
                {
                    graph.GetECSEngine().OnFrameStart();
                    graph.sceneUpdate( Time::MillisecondsToMicroseconds( 16u ), *scene.state() );
                }
            };
            settle();

            const bool isStatic = GENERATE( false, true );
            const bool isLarge  = GENERATE( false, true );
            CAPTURE( isStatic, isLarge );

            const NodeUsageContext usage      = isStatic ? NodeUsageContext::NODE_STATIC : NodeUsageContext::NODE_DYNAMIC;
            const NodeUsageContext otherUsage = isStatic ? NodeUsageContext::NODE_DYNAMIC : NodeUsageContext::NODE_STATIC;

            const auto check = [&graph, &settle]( const char* step, const bool refreshesWorldAO, const bool redrawsStaticShadows, const auto& change )
            {
                CAPTURE( step );
                const U64 worldAO       = graph.worldAORevision();
                const U64 staticShadows = graph.staticShadowRevision();
                change();
                settle();
                CHECK( (graph.worldAORevision() != worldAO) == refreshesWorldAO );
                CHECK( (graph.staticShadowRevision() != staticShadows) == redrawsStaticShadows );
            };

            SceneGraphNode* node = nullptr;
            const auto resize = [&node]( const F32 extent )
            {
                node->get<BoundsComponent>()->setWorldBoundsOverride( CasterBounds( extent ) );
            };
            check( "create", true, isStatic, [&graph, &node, &resize, usage, isLarge]()
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = "Caster";
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<SubMesh>{ "Caster" } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );
                descriptor._usageContext  = usage;
                node = graph.getRoot()->addChildNode( descriptor );
                REQUIRE( node != nullptr );
                resize( isLarge ? LARGE_CASTER_EXTENT : SMALL_CASTER_EXTENT );
            } );

            RenderingComponent& rendering = *node->get<RenderingComponent>();
            TransformComponent& transform = *node->get<TransformComponent>();
            check( "nothing", false, false, []() {} );
            check( "move", isLarge, isStatic, [&transform]() { transform.setPosition( float3( 5.f, 0.f, 0.f ) ); } );
            check( "change usage", isLarge, true, [node, otherUsage]() { node->changeUsageContext( otherUsage ); } );
            check( "restore usage", isLarge, true, [node, usage]() { node->changeUsageContext( usage ); } );
            check( "hide", true, isStatic, [&rendering]() { rendering.toggleRenderOption( RenderOptions::IS_VISIBLE, false ); } );
            check( "show", true, isStatic, [&rendering]() { rendering.toggleRenderOption( RenderOptions::IS_VISIBLE, true ); } );
            check( "stop drawing", isLarge, isStatic, [node]() { node->getNode().renderState().drawState( false ); } );
            check( "draw again", isLarge, isStatic, [node]() { node->getNode().renderState().drawState( true ); } );
            check( "lock shadow LoD", isLarge, isStatic, [&rendering]() { rendering.lockLoD( RenderStage::SHADOW, 2u ); } );
            check( "lock the same shadow LoD", false, false, [&rendering]() { rendering.lockLoD( RenderStage::SHADOW, 2u ); } );
            check( "lock display LoD", false, false, [&rendering]() { rendering.lockLoD( RenderStage::DISPLAY, 1u ); } );
            check( "lock every LoD", isLarge, isStatic, [&rendering]() { rendering.lockLoD( 1u ); } );
            check( "unlock shadow LoD", isLarge, isStatic, [&rendering]() { rendering.unlockLoD( RenderStage::SHADOW ); } );
            check( "unlock every other LoD", false, false, [&rendering]() { rendering.unlockLoD(); } );
            check( "lower the maximum range", isLarge, isStatic, [&rendering]() { rendering.setMaxRenderRange( 100.f ); } );
            check( "raise the minimum range", isLarge, isStatic, [&rendering]() { rendering.setMinRenderRange( 1.f ); } );
            check( "set the same range", false, false, [&rendering]() { rendering.setRenderRange( 1.f, 100.f ); } );
            check( "hide geometry", isLarge, isStatic, [&rendering]() { rendering.toggleRenderOption( RenderOptions::RENDER_GEOMETRY, false ); } );
            check( "show geometry", isLarge, isStatic, [&rendering]() { rendering.toggleRenderOption( RenderOptions::RENDER_GEOMETRY, true ); } );
            check( "show wireframe", isLarge, isStatic, [&rendering]() { rendering.toggleRenderOption( RenderOptions::RENDER_WIREFRAME, true ); } );
            check( "stop casting", true, isStatic, [&rendering]() { rendering.toggleRenderOption( RenderOptions::CAST_SHADOWS, false ); } );
            check( "hide without a shadow", true, false, [&rendering]() { rendering.toggleRenderOption( RenderOptions::IS_VISIBLE, false ); } );
            check( "show without a shadow", true, false, [&rendering]() { rendering.toggleRenderOption( RenderOptions::IS_VISIBLE, true ); } );
            check( "move without a shadow", false, false, [&transform]() { transform.setPosition( float3( 7.f, 0.f, 0.f ) ); } );
            check( "cast again", true, isStatic, [&rendering]() { rendering.toggleRenderOption( RenderOptions::CAST_SHADOWS, true ); } );
            check( "deactivate", true, isStatic, [node]() { node->clearFlag( Flags::ACTIVE ); } );
            check( "activate", true, isStatic, [node]() { node->setFlag( Flags::ACTIVE ); } );
            check( "shrink", isLarge, isStatic, [&resize]() { resize( SMALL_CASTER_EXTENT * 0.5f ); } );
            check( "move while small", false, isStatic, [&transform]() { transform.setPosition( float3( 10.f, 0.f, 0.f ) ); } );
            check( "grow", true, isStatic, [&resize]() { resize( LARGE_CASTER_EXTENT ); } );
            check( "destroy", true, isStatic, [&graph, &node]()
            {
                REQUIRE( node->parent()->removeChildNode( node, false, false ) );
                graph.destroySceneGraphNode( node );
            } );

            SceneGraphNode* nonCaster = nullptr;
            check( "create a node that never casts", true, false, [&graph, &nonCaster, usage]()
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = "NonCaster";
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "NonCaster" } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );
                descriptor._usageContext  = usage;
                nonCaster = graph.getRoot()->addChildNode( descriptor );
                REQUIRE( nonCaster != nullptr );
            } );
            RenderingComponent& nonCasterRendering = *nonCaster->get<RenderingComponent>();
            check( "hide a node that never casts", true, false, [&nonCasterRendering]() { nonCasterRendering.toggleRenderOption( RenderOptions::IS_VISIBLE, false ); } );
            check( "show a node that never casts", true, false, [&nonCasterRendering]() { nonCasterRendering.toggleRenderOption( RenderOptions::IS_VISIBLE, true ); } );
            check( "limit the range of a node that never casts", false, false, [&nonCasterRendering]() { nonCasterRendering.setMaxRenderRange( 100.f ); } );
            check( "deactivate a node that never casts", true, false, [nonCaster]() { nonCaster->clearFlag( Flags::ACTIVE ); } );
        } );
    }

    TEST_CASE( "Clearing the selection keeps the locked nodes and tells which ones are left", "[scene][selection]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            ProjectManager& manager = project.parent();
            TestScene scene{ context, project, { "ROOT", 0, false, { { "Locked" }, { "Free" } } } };
            Attorney::ProjectManagerTestAccess::SetActiveScene( manager, scene.scene() );
            SceneGraphNode& locked = scene.node( { 0u } );
            SceneGraphNode& free   = scene.node( { 1u } );
            locked.setFlag( SceneGraphNode::Flags::SELECTION_LOCKED );

            vector<SceneGraphNode*> selection;
            const size_t callback = manager.addSelectionCallback( [&selection]( const PlayerIndex, const vector<SceneGraphNode*>& nodes ) { selection = nodes; } );
            SCOPE_EXIT
            {
                manager.removeSelectionCallback( callback );
            };

            manager.setSelected( 0u, { &locked, &free }, false );
            REQUIRE( selection.size() == 2u );

            CHECK_FALSE( manager.resetSelection( 0u, false ) );
            CHECK( selection == vector<SceneGraphNode*>{ &locked } );
            CHECK_FALSE( free.hasFlag( SceneGraphNode::Flags::SELECTED ) );

            CHECK( manager.resetSelection( 0u, true ) );
            CHECK( selection.empty() );
        } );
    }

    TEST_CASE( "A snapped node and its children take the new pose while others blend", "[transform][scene_graph]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            TaskPool& updatePool = context.taskPool( TaskPoolType::HIGH_PRIORITY );
            REQUIRE( updatePool.init( 1u ) );
            SCOPE_EXIT
            {
                updatePool.shutdown();
            };

            Scene scene{ context, project, SceneEntry{ ._name = "TransformSnapTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            Attorney::ProjectManagerTestAccess::SetActiveScene( project.parent(), scene );

            const auto addNode = []( SceneGraphNode& parent, const char* name ) -> SceneGraphNode&
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM );
                descriptor._usageContext  = NodeUsageContext::NODE_DYNAMIC;
                return *parent.addChildNode( descriptor );
            };
            SceneGraphNode&     parentNode = addNode( *graph.getRoot(), "SnapParent" );
            TransformComponent& parent     = *parentNode.get<TransformComponent>();
            TransformComponent& child      = *addNode( parentNode, "SnapChild" ).get<TransformComponent>();
            TransformComponent& other      = *addNode( *graph.getRoot(), "SnapOther" ).get<TransformComponent>();
            child.setPosition( 2.f, 0.f, 0.f );

            const auto update = [&graph, &scene]()
            {
                graph.GetECSEngine().OnFrameStart();
                graph.sceneUpdate( Time::MillisecondsToMicroseconds( 16u ), *scene.state() );
            };
            const auto drawnX = []( const TransformComponent& transform, const F32 factor )
            {
                return transform.getInterpolatedWorldValues( factor )._translation.x;
            };
            update();
            update();
            const U32 parentSnaps = parent.world()._snapCount;
            const U32 childSnaps  = child.world()._snapCount;
            const U32 otherSnaps  = other.world()._snapCount;

            SECTION( "The snap covers the node and its children until the next update" )
            {
                parent.setPosition( 10.f, 0.f, 0.f );
                parent.snap();
                other.setPosition( 10.f, 0.f, 0.f );
                update();
                CHECK( drawnX( parent, 0.f ) == Catch::Approx( 10.f ) );
                CHECK( drawnX( child, 0.f ) == Catch::Approx( 12.f ) );
                CHECK( drawnX( other, 0.5f ) == Catch::Approx( 5.f ) );
                CHECK( parent.world()._snapCount != parentSnaps );
                CHECK( child.world()._snapCount != childSnaps );
                CHECK( other.world()._snapCount == otherSnaps );

                parent.setPosition( 20.f, 0.f, 0.f );
                update();
                CHECK( drawnX( parent, 0.5f ) == Catch::Approx( 15.f ) );
                CHECK( drawnX( child, 0.5f ) == Catch::Approx( 17.f ) );
            }

            SECTION( "A snapped child leaves its parent blending" )
            {
                parent.setPosition( 10.f, 0.f, 0.f );
                child.setPosition( 5.f, 0.f, 0.f );
                child.snap();
                update();
                CHECK( drawnX( parent, 0.5f ) == Catch::Approx( 5.f ) );
                CHECK( drawnX( child, 0.f ) == Catch::Approx( 15.f ) );
            }

            SECTION( "A snap after the update takes effect in the next one" )
            {
                parent.setPosition( 10.f, 0.f, 0.f );
                update();
                parent.snap();
                CHECK( drawnX( parent, 0.5f ) == Catch::Approx( 5.f ) );
                parent.setPosition( 20.f, 0.f, 0.f );
                update();
                CHECK( drawnX( parent, 0.f ) == Catch::Approx( 20.f ) );
            }

            SECTION( "A reset or a snap of the whole scene counts as a jump" )
            {
                other.reset();
                other.setPosition( 10.f, 0.f, 0.f );
                update();
                CHECK( drawnX( other, 0.f ) == Catch::Approx( 10.f ) );
                CHECK( other.world()._snapCount != otherSnaps );

                parent.setPosition( 10.f, 0.f, 0.f );
                graph.GetECSManager().resolveTransformsNow();
                CHECK( drawnX( child, 0.f ) == Catch::Approx( 12.f ) );
                CHECK( child.world()._snapCount != childSnaps );
            }

            SECTION( "The first draw after a snap has no motion, however many updates came in between" )
            {
                DrawnNode drawn;
                parent.setPosition( 10.f, 0.f, 0.f );
                update();
                drawn.draw( parent, 0.5f );
                CHECK( drawn._data._transform._position.x == Catch::Approx( 5.f ) );
                CHECK( drawn._data._prevTransform._position.x == Catch::Approx( 5.f ) );
                drawn.draw( parent, 1.f );
                CHECK( drawn._data._prevTransform._position.x == Catch::Approx( 5.f ) );

                parent.setPosition( 100.f, 0.f, 0.f );
                parent.snap();
                update();
                parent.setPosition( 102.f, 0.f, 0.f );
                update();
                parent.setPosition( 104.f, 0.f, 0.f );
                update();
                drawn.draw( parent, 0.5f );
                CHECK( drawn._data._transform._position.x == Catch::Approx( 103.f ) );
                CHECK( drawn._data._prevTransform._position.x == Catch::Approx( 103.f ) );

                drawn.draw( parent, 1.f );
                CHECK( drawn._data._transform._position.x == Catch::Approx( 104.f ) );
                CHECK( drawn._data._prevTransform._position.x == Catch::Approx( 103.f ) );
            }

            SECTION( "Scripts snap nodes" )
            {
                SceneScriptBindings bindings( &graph );
                Script script( R"(
                    local parent = findNode("SnapParent")
                    setPosition(parent, vector.create(10, 0, 0))
                    snapTransform(parent)
                    function move()
                        setPosition(parent, vector.create(20, 0, 0))
                        snapTransform(parent)
                    end
                )" );
                REQUIRE( bindings.registerWith( script ) );
                REQUIRE( bindings.evaluateBody( script ) );
                update();
                CHECK( drawnX( child, 0.f ) == Catch::Approx( 12.f ) );
                REQUIRE( script.call( script.findFunction( "move" ) ) );
                update();
                CHECK( drawnX( child, 0.f ) == Catch::Approx( 22.f ) );
            }
        } );
    }

    TEST_CASE( "A locked node stays marked as selected when its parent or its child is cleared", "[scene][selection]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            constexpr auto SELECTED = SceneGraphNode::Flags::SELECTED;

            ProjectManager& manager = project.parent();
            TestScene scene{ context, project, { "ROOT", 0, false, { { "Parent", 0, false, { { "Child", 0, false, { { "Part" } } } } } } } };
            Attorney::ProjectManagerTestAccess::SetActiveScene( manager, scene.scene() );
            SceneGraphNode& parent = scene.node( { 0u } );
            SceneGraphNode& child  = scene.node( { 0u, 0u } );
            SceneGraphNode& part   = scene.node( { 0u, 0u, 0u } );

            manager.setSelected( 0u, { &child }, true ); // A click in the scene view also marks everything below the node
            manager.setSelected( 0u, { &parent }, false );
            REQUIRE( part.hasFlag( SELECTED ) );

            SECTION( "Locked child" )
            {
                child.setFlag( SceneGraphNode::Flags::SELECTION_LOCKED, false );
                CHECK_FALSE( manager.resetSelection( 0u, false ) );
                CHECK_FALSE( parent.hasFlag( SELECTED ) );
                CHECK( child.hasFlag( SELECTED ) );
                CHECK( part.hasFlag( SELECTED ) );
            }
            SECTION( "Locked parent" )
            {
                parent.setFlag( SceneGraphNode::Flags::SELECTION_LOCKED, false );
                CHECK_FALSE( manager.resetSelection( 0u, false ) );
                CHECK( parent.hasFlag( SELECTED ) );
                CHECK_FALSE( child.hasFlag( SELECTED ) );
                CHECK_FALSE( part.hasFlag( SELECTED ) );
            }
        } );
    }

    TEST_CASE( "A render switch changes the nodes below it, but its undo and its file keep their own values", "[scene_graph][editor][serialisation]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            using RenderOptions = RenderingComponent::RenderOptions;

            Scene scene{ context, project, SceneEntry{ ._name = "RenderSwitchTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            const auto addNode = []( SceneGraphNode& parent, const char* name, const bool renders, const bool saved = true )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._serialize     = saved;
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | (renders ? to_base( ComponentType::RENDERING ) : 0u);
                return parent.addChildNode( descriptor );
            };
            SceneGraphNode* model = addNode( *graph.getRoot(), "Model", true );
            SceneGraphNode* body  = addNode( *model, "Body", true );
            SceneGraphNode* bone  = addNode( *model, "Bone", false );
            SceneGraphNode* grass = addNode( *model, "Grass", false, false );
            const std::array<RenderingComponent*, 5> nodes
            {
                model->get<RenderingComponent>(),
                body->get<RenderingComponent>(),
                addNode( *body, "Hand", true )->get<RenderingComponent>(),
                addNode( *bone, "Sleeve", true )->get<RenderingComponent>(),
                addNode( *grass, "Chunk", true )->get<RenderingComponent>()
            };

            const auto [name, option] = GENERATE( table<const char*, RenderOptions>( { { "Visible", RenderOptions::IS_VISIBLE },
                                                                                       { "Casts Shadows", RenderOptions::CAST_SHADOWS },
                                                                                       { "Receives Shadows", RenderOptions::RECEIVE_SHADOWS } } ) );
            CAPTURE( name );
            using States = std::array<bool, 5>;
            const auto states = [&nodes, option]()
            {
                States ret{};
                std::ranges::transform( nodes, ret.begin(), [option]( const RenderingComponent* node ) { return node->renderOptionEnabled( option ); } );
                return ret;
            };
            constexpr States BODY_OFF{ true, false, true, true, true };
            constexpr States ALL_OFF{};
            nodes[1]->toggleRenderOption( option, false, false );
            REQUIRE( states() == BODY_OFF );

            vector<EditorComponentField>& fields = nodes[0]->editorComponent().fields();
            const auto field = std::ranges::find_if( fields, [name]( const EditorComponentField& it ) { return it._name == name; } );
            REQUIRE( field != fields.end() );

            SECTION( "Undo and redo" )
            {
                constexpr bool OLD_VALUE = true;
                constexpr bool NEW_VALUE = false;
                const EditorComponentField::UndoSetter undoSetter = field->_undoDataSetterFactory( &OLD_VALUE, &NEW_VALUE );
                field->set<bool>( NEW_VALUE );
                CHECK( states() == ALL_OFF );
                undoSetter( &OLD_VALUE );
                CHECK( states() == BODY_OFF );
                undoSetter( &NEW_VALUE );
                CHECK( states() == ALL_OFF );
            }

            SECTION( "Loading" )
            {
                XML::Document file;
                nodes[0]->toggleRenderOption( option, false, false );
                nodes[0]->saveToXML( file.root() );
                nodes[0]->toggleRenderOption( option, true, false );
                nodes[0]->loadFromXML( file.root() );
                CHECK( states() == States{ false, false, true, true, false } );
            }

            SECTION( "Loading a file without the switch" )
            {
                XML::Document file;
                nodes[0]->toggleRenderOption( option, false, false );
                nodes[0]->saveToXML( file.root() );
                const XML::Node component = file.root().firstChild();
                REQUIRE( component.removeChild( component.child( Util::MakeXMLSafe( name ) ) ) );
                nodes[0]->loadFromXML( file.root() );
                CHECK( states() == States{ false, false, true, true, true } );
            }

            SECTION( "The node itself changes before the nodes below it" )
            {
                std::thread edit;
                {
                    // The edit cannot reach the children while this is held
                    LockGuard<SharedMutex> lock( model->getChildren()._lock );
                    edit = std::thread( [node = nodes[0], option]() { node->toggleRenderOption( option, false ); } );
                    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds( 5 );
                    while ( nodes[0]->renderOptionEnabled( option ) && std::chrono::steady_clock::now() < deadline )
                    {
                        std::this_thread::yield();
                    }
                    CHECK_FALSE( nodes[0]->renderOptionEnabled( option ) );
                }
                edit.join();
                CHECK( states() == ALL_OFF );
            }

            SECTION( "Nodes added later" )
            {
                nodes[0]->toggleRenderOption( option, false, false );
                CHECK( addNode( *bone, "Shoe", true )->get<RenderingComponent>()->renderOptionEnabled( option ) );
                CHECK_FALSE( addNode( *grass, "Tree", true )->get<RenderingComponent>()->renderOptionEnabled( option ) );

                scene.simulationBaseline().begin( 1u );
                SceneGraphNode* spawned = addNode( *bone, "Spawned", true );
                REQUIRE( spawned->simulationSpawned() );
                CHECK_FALSE( spawned->get<RenderingComponent>()->renderOptionEnabled( option ) );
            }
        } );
    }

    TEST_CASE( "The select widget switch changes a selected node at once and no other node", "[scene_graph][selection][editor]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            TaskPool& updatePool = context.taskPool( TaskPoolType::HIGH_PRIORITY );
            REQUIRE( updatePool.init( 1u ) );
            SCOPE_EXIT
            {
                updatePool.shutdown();
            };

            Scene scene{ context, project, SceneEntry{ ._name = "SelectWidgetTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };
            Attorney::ProjectManagerTestAccess::SetActiveScene( project.parent(), scene );

            const auto addNode = []( SceneGraphNode& parent, const char* name ) -> SceneGraphNode&
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<SubMesh>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) |
                                            to_base( ComponentType::RENDERING ) | to_base( ComponentType::SELECTION );
                SceneGraphNode& node = *parent.addChildNode( descriptor );
                node.get<BoundsComponent>()->setWorldBoundsOverride( CasterBounds( LARGE_CASTER_EXTENT ) );
                return node;
            };
            SceneGraphNode& model = addNode( *graph.getRoot(), "Model" );
            SceneGraphNode& part  = addNode( model, "Part" );

            const auto selectModel = [&graph, &scene, &model]()
            {
                model.setFlag( SceneGraphNode::Flags::SELECTED );
                graph.GetECSEngine().OnFrameStart();
                graph.sceneUpdate( Time::MillisecondsToMicroseconds( 16u ), *scene.state() );
            };
            const auto showsWidget = []( const SceneGraphNode& node )
            {
                return node.get<RenderingComponent>()->renderOptionEnabled( RenderingComponent::RenderOptions::RENDER_SELECTION );
            };

            const char* name = "Show Select Widget";
            vector<EditorComponentField>& fields = model.get<SelectionComponent>()->editorComponent().fields();
            const auto field = std::ranges::find_if( fields, [name]( const EditorComponentField& it ) { return it._name == name; } );
            REQUIRE( field != fields.end() );

            SECTION( "Selected" )
            {
                selectModel();
                REQUIRE( showsWidget( model ) );
                REQUIRE( showsWidget( part ) );

                field->set<bool>( false );
                CHECK_FALSE( showsWidget( model ) );
                CHECK( showsWidget( part ) );
                field->set<bool>( true );
                CHECK( showsWidget( model ) );
            }

            SECTION( "Selected while the switch is off" )
            {
                field->set<bool>( false );
                selectModel();
                CHECK_FALSE( showsWidget( model ) );
                CHECK( showsWidget( part ) );

                field->set<bool>( true );
                CHECK( showsWidget( model ) );
            }

            SECTION( "Not selected" )
            {
                field->set<bool>( false );
                CHECK_FALSE( showsWidget( model ) );
                field->set<bool>( true );
                CHECK_FALSE( showsWidget( model ) );
                CHECK_FALSE( showsWidget( part ) );
            }
        } );
    }

    TEST_CASE( "A visit below a node takes parents first and can skip a branch or stop", "[scene_graph]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            using VisitResult = SceneGraphNode::VisitResult;

            const TestNode arm{ "Arm", 0, false, { { "Hand", 0, false, { { "Finger" } } }, { "Sleeve" } } };
            const TestNode body{ "Body", 0, false, { arm, { "Leg" } } };
            TestScene scene{ context, project, { "ROOT", 0, false, { body, { "Crate" } } } };

            std::string visited;
            const auto visit = [&visited]( const SceneGraphNode& top, std::string_view name, const VisitResult atName )
            {
                visited.clear();
                return top.visitDescendants( [&visited, name, atName]( const SceneGraphNode& node )
                {
                    visited.append( node.name().c_str() ).append( " " );
                    return name == node.name().c_str() ? atName : VisitResult::CONTINUE;
                } );
            };
            const SceneGraphNode& bodyNode = scene.node( { 0u } );

            CHECK( visit( bodyNode, "", VisitResult::CONTINUE ) );
            CHECK( visited == "Arm Hand Finger Sleeve Leg " );

            CHECK( visit( bodyNode, "Hand", VisitResult::SKIP_CHILDREN ) );
            CHECK( visited == "Arm Hand Sleeve Leg " );

            CHECK_FALSE( visit( bodyNode, "Finger", VisitResult::STOP ) );
            CHECK( visited == "Arm Hand Finger " );

            CHECK( visit( scene.node( { 1u } ), "", VisitResult::STOP ) );
            CHECK( visited.empty() );
        } );
    }

    TEST_CASE( "Every node has a material of its own, also when names repeat", "[scene_graph][materials]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
            Scene scene{ context, project, SceneEntry{ ._name = "OwnMaterialTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            const auto addCrate = [&graph]() -> Material&
            {
                const Handle<TransformNode> crate = CreateResource( ResourceDescriptor<TransformNode>{ "Crate" } );
                if ( Get( crate )->getMaterialTemplate() == INVALID_HANDLE<Material> )
                {
                    const Handle<Material> material = CreateResource( ResourceDescriptor<Material>{ "CrateMaterial" } );
                    Get( material )->setPipelineLayout( PrimitiveTopology::TRIANGLES, AttributeMap{} );
                    Get( crate )->setMaterialTemplate( material );
                }

                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = "Crate";
                descriptor._nodeHandle    = FromHandle( crate );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::RENDERING );
                const SceneGraphNode* node = graph.getRoot()->addChildNode( descriptor );
                REQUIRE( node != nullptr );
                return *Get( node->get<RenderingComponent>()->getMaterialInstance() );
            };

            Material& edited = addCrate();
            edited.properties().roughness( 0.25f );
            const Material& other = addCrate();
            CHECK( edited.properties().roughness() == 0.25f );

            edited.properties().roughness( 0.75f );
            CHECK( other.properties().roughness() != 0.75f );
        } );
    }

    TEST_CASE( "Attaching a node to a view takes it out of the world's lighting and ray queries", "[scene_graph][view_attachment]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            Scene scene{ context, project, SceneEntry{ ._name = "ViewAttachmentTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            const auto addNode = []( SceneGraphNode& parent, const char* name )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = name;
                descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ name } ) );
                descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS ) | to_base( ComponentType::RENDERING );
                return parent.addChildNode( descriptor );
            };
            SceneGraphNode* weapon = addNode( *graph.getRoot(), "Weapon" );
            SceneGraphNode* sight  = addNode( *weapon, "Sight" );
            RenderingComponent& rendering = *weapon->get<RenderingComponent>();

            const auto hits = [&graph]()
            {
                const Ray ray{ float4{ 0.f, 0.f, 10.f, 1.f }, float4{ WORLD_Z_NEG_AXIS, 0.f } };
                vector<SGNRayResult> results;
                graph.getRoot()->intersect( GetIntersectionRay( ray ), float2{ 0.f, 100.f }, true, results );
                vector<I64> ret;
                std::ranges::transform( results, std::back_inserter( ret ), []( const SGNRayResult& it ) { return it.sgnGUID; } );
                return ret;
            };
            const vector<I64> both{ weapon->getGUID(), sight->getGUID() };
            REQUIRE( hits() == both );

            const U64 inWorld = graph.worldAORevision();
            ViewAttachment attachment{ ._player = 0u };
            rendering.setViewAttachment( attachment, false );
            const U64 attached = graph.worldAORevision();
            CHECK( attached != inWorld );
            CHECK( hits() == vector<I64>{ sight->getGUID() } );

            // The pose changes every frame while the node stays out of the world
            attachment._poseTranslation.set( 0.f, 0.1f, 0.f );
            rendering.setViewAttachment( attachment, false );
            CHECK( graph.worldAORevision() == attached );

            rendering.setViewAttachment( attachment, true );
            CHECK( hits().empty() );

            rendering.setViewAttachment( {}, true );
            CHECK( graph.worldAORevision() != attached );
            CHECK( hits() == both );
        } );
    }

    TEST_CASE( "The saved state of a scene graph returns to the nodes it came from", "[scene_graph][serialisation]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const ByteBuffer save = TestScene{ context, project, MakeScene( true ) }.save();
            TestNode description = MakeScene( false );

            SECTION( "Nodes that share a name keep their own state" )
            {
                TestScene scene{ context, project, description };
                scene.load( save );
                CHECK( scene.state( {} ) == 1 );
                for ( const size_t robot : { 0u, 1u } )
                {
                    const I32 base = to_I32( robot + 1u ) * 10;
                    CHECK( scene.state( { robot } ) == base );
                    CHECK( scene.state( { robot, 0u } ) == base + 1 );
                    CHECK( scene.state( { robot, 0u, 0u } ) == base + 2 );
                    CHECK( scene.state( { robot, 1u } ) == base + 3 );
                    CHECK( scene.state( { robot, 1u, 0u } ) == base + 4 );
                    CHECK( scene.state( { robot, 2u } ) == base + 5 );
                    CHECK( scene.state( { robot, 3u } ) == base + 6 );
                }
                CHECK( scene.state( { 2u } ) == 30 );

                // Saving twice without a new edit
                DIVIDE_UNUSED( scene.save() );
                const ByteBuffer secondSave = scene.save();
                TestScene nextScene{ context, project, description };
                nextScene.load( secondSave );
                CHECK( nextScene.state( { 0u, 1u, 0u } ) == 14 );
                CHECK( nextScene.state( { 2u } ) == 30 );
            }

            SECTION( "Siblings with different names can change places" )
            {
                std::ranges::reverse( description._children );
                TestScene scene{ context, project, description };
                scene.load( save );
                CHECK( scene.state( { 0u } ) == 30 );
                CHECK( scene.state( { 1u } ) == 20 );
                CHECK( scene.state( { 2u, 1u, 0u } ) == 14 );
            }

            SECTION( "A removed node loses its state together with its children" )
            {
                description._children.erase( description._children.begin() );
                TestScene scene{ context, project, description };
                scene.load( save );
                CHECK( scene.state( { 0u } ) == 20 );
                CHECK( scene.state( { 0u, 1u, 0u } ) == 24 );
                CHECK( scene.state( { 1u } ) == 30 );
            }

            SECTION( "An added node keeps the state from the scene" )
            {
                description._children.insert( description._children.begin(), TestNode{ "Crate", 7 } );
                TestScene scene{ context, project, description };
                scene.load( save );
                CHECK( scene.state( { 0u } ) == 7 );
                CHECK( scene.state( { 1u } ) == 10 );
                CHECK( scene.state( { 3u } ) == 30 );
            }

            SECTION( "A node under another parent does not take its old state along" )
            {
                description._children[0]._children.push_back( description._children[2] );
                description._children.pop_back();
                TestScene scene{ context, project, description };
                scene.load( save );
                CHECK( scene.state( { 0u, 4u } ) == 0 );
            }

            SECTION( "A node that no longer fits its state keeps it from the parts it generated" )
            {
                TestScene scene{ context, project, description };
                scene.load( WithUnreadableNode( save, 1u ) );
                CHECK( scene.state( {} ) == 1 );
                CHECK( scene.state( { 0u } ) == 0 );
                CHECK( scene.state( { 0u, 0u } ) == 0 );
                CHECK( scene.state( { 0u, 0u, 0u } ) == 0 );
                CHECK( scene.state( { 0u, 1u, 0u } ) == 0 );
                CHECK( scene.state( { 0u, 3u } ) == 0 );
                // This child comes from the scene file
                CHECK( scene.state( { 0u, 2u } ) == 15 );
                CHECK( scene.state( { 1u, 0u, 0u } ) == 22 );
                CHECK( scene.state( { 2u } ) == 30 );
            }

            SECTION( "Without one of two namesakes nothing tells which one is left" )
            {
                std::vector<TestNode>& arms = description._children[0]._children;
                arms.erase( arms.begin() );
                TestScene scene{ context, project, description };
                scene.load( save );
                CHECK( scene.state( { 0u, 0u } ) == 0 );
                CHECK( scene.state( { 0u, 0u, 0u } ) == 0 );
                CHECK( scene.state( { 0u, 1u } ) == 15 );
                CHECK( scene.state( { 1u, 0u } ) == 21 );
            }
        } );
    }

    TEST_CASE( "A transform edit is in the scene file or in the saved state after every write", "[scene_graph][scene_save][transform_edit]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp  = { 0u };
            const NodePath crate = { 1u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" }, { "Crate" } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );

            // Ends the session and starts the next one
            const auto checkNextSession = [&]( const I32 lampState, const I32 crateState )
            {
                const ByteBuffer state = scene.save();
                TestScene nextScene{ context, project, description };
                files.loadNode( nextScene, lamp );
                files.loadNode( nextScene, crate );
                nextScene.load( state );
                CHECK( nextScene.state( lamp ) == lampState );
                CHECK( nextScene.state( crate ) == crateState );
            };

            SECTION( "One of the files cannot be written" )
            {
                scene.edit( lamp, 5 );
                scene.edit( crate, 6 );
                files.whileBlocked( scene, crate, [&]()
                {
                    CHECK_FALSE( files.save( scene ) );
                } );
                scene.edit( lamp, 7 );
                checkNextSession( 7, 6 );
            }

            SECTION( "A second scene save fails right after the first" )
            {
                scene.edit( lamp, 5 );
                REQUIRE( files.save( scene ) );
                files.whileBlocked( scene, lamp, [&]()
                {
                    CHECK_FALSE( files.save( scene ) );
                } );
                scene.edit( lamp, 7 );
                checkNextSession( 7, 0 );
            }

            SECTION( "Saving one node fails right after a scene save" )
            {
                scene.edit( lamp, 5 );
                REQUIRE( files.save( scene ) );
                files.whileBlocked( scene, lamp, [&]()
                {
                    CHECK_FALSE( files.saveNode( scene, lamp ) );
                } );
                scene.edit( lamp, 7 );
                checkNextSession( 7, 0 );
            }

            SECTION( "Only one node is saved" )
            {
                scene.edit( lamp, 5 );
                scene.edit( crate, 6 );
                REQUIRE( files.saveNode( scene, lamp ) );
                scene.edit( lamp, 7 );
                checkNextSession( 7, 6 );
            }

            SECTION( "A node is read again after another program changed its file" )
            {
                scene.edit( lamp, 5 );
                REQUIRE( files.save( scene ) );
                {
                    TestScene otherProgram{ context, project, description };
                    otherProgram.edit( lamp, 6 );
                    REQUIRE( files.saveNode( otherProgram, lamp ) );
                }
                files.loadNode( scene, lamp );
                REQUIRE( scene.state( lamp ) == 6 );
                scene.edit( lamp, 7 );
                checkNextSession( 7, 0 );
            }
        } );
    }

    TEST_CASE( "A copy of a scene takes the unsaved edits and leaves the open scene alone", "[scene_graph][scene_save]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp = { 0u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            scene.edit( lamp, 5 );
            REQUIRE( files.save( scene ) );

            const ResourcePath source = Scene::GetSceneFullPath( scene.scene() );
            const ResourcePath target = Scene::GetSceneRootFolder( project ) / "Copy";
            REQUIRE( writeFile( source, "scene.luau", "-- script", 9u, FileType::TEXT ) == FileError::NONE );

            const auto isListed = [&project]( const char* name )
            {
                return std::ranges::any_of( project.getSceneEntries(), [name]( const SceneEntry& entry ) { return entry._name == name; } );
            };
            // Position of the lamp in the files of a scene
            const auto savedLamp = [&]( const ResourcePath& folder )
            {
                TestScene reader{ context, project, description };
                bool transformLoaded = false;
                REQUIRE( reader.node( lamp ).loadFromXML( folder, transformLoaded ) == NodeLoadResult::COMPLETE );
                return reader.state( lamp );
            };

            const ResourcePath targetFile{ target.string() + ".xml" };
            scene.edit( lamp, 6 );
            U32 messageCount = 0u;
            U32 unfinishedCount = 0u;
            REQUIRE( files.saveCopy( scene, "Copy", [&]( const std::string_view )
            {
                ++messageCount;
                unfinishedCount += fileIsEmpty( targetFile ) ? 1u : 0u;
            } ) );
            // The scene's own file is written last
            CHECK( messageCount > 1u );
            CHECK( unfinishedCount == messageCount );
            CHECK( isListed( "Copy" ) );
            CHECK( fileExists( targetFile ) );
            CHECK_FALSE( fileIsEmpty( targetFile ) );
            CHECK( fileExists( target / "scene.luau" ) );
            CHECK( savedLamp( target ) == 6 );
            CHECK( savedLamp( source ) == 5 );

            SECTION( "The open scene still knows that its file misses the edit" )
            {
                const ByteBuffer state = scene.save();
                TestScene nextScene{ context, project, description };
                files.loadNode( nextScene, lamp );
                nextScene.load( state );
                CHECK( nextScene.state( lamp ) == 6 );
            }

            SECTION( "A scene that exists is not replaced" )
            {
                scene.edit( lamp, 7 );
                CHECK_FALSE( files.saveCopy( scene, "Copy" ) );
                CHECK( savedLamp( target ) == 6 );
                CHECK_FALSE( files.saveCopy( scene, "copy" ) );
                CHECK( savedLamp( target ) == 6 );
            }

            SECTION( "A copy that can't be written leaves nothing behind" )
            {
                // A folder in the place of a file
                REQUIRE( deleteFile( source, "assets.xml" ) == FileError::NONE );
                REQUIRE( createDirectory( source / "assets.xml" ) == FileError::NONE );
                CHECK_FALSE( files.saveCopy( scene, "Broken" ) );
                CHECK_FALSE( isListed( "Broken" ) );
                CHECK_FALSE( project.isSceneNameTaken( "Broken" ) );
            }

            SECTION( "The project's config decides about the scripts of a copy" )
            {
                constexpr std::string_view CONFIG = "<config><sceneScripts><scene>Scripted</scene></sceneScripts></config>";
                REQUIRE( writeFile( Scene::GetSceneRootFolder( project ) / "..", Config::PROJECT_CONFIG_FILE_NAME, CONFIG.data(), CONFIG.size(), FileType::TEXT ) == FileError::NONE );
                for ( const char* name : { "Scripted", "Plain" } )
                {
                    REQUIRE( files.saveCopy( scene, name ) );
                }
                for ( const SceneEntry& entry : project.getSceneEntries() )
                {
                    INFO( "scene: " << entry._name.c_str() );
                    CHECK( entry._scriptEnabled == ( entry._name == "Scripted" ) );
                }
            }

            SECTION( "A copy stays even if another node with the same file name replaced an edit" )
            {
                TestScene twins{ context, project, TestNode{ "ROOT", 0, false, { { "Lamp" }, { "Lamp" } } } };
                twins.edit( lamp, 8 );
                CHECK_FALSE( files.saveCopy( twins, "Twins" ) );
                CHECK( isListed( "Twins" ) );
                CHECK( savedLamp( Scene::GetSceneRootFolder( project ) / "Twins" ) == 0 );
            }
        } );
    }

    TEST_CASE( "A transform edit survives a crash after a save of another node with the same file name", "[scene_graph][scene_save][transform_edit]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath first = { 0u };
            const NodePath last  = { 1u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" }, { "Lamp" } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );
            files.endFrame( scene );
            files.waitForSave();
            scene.edit( first, 5 );
            REQUIRE( files.save( scene, true ) );
            scene.edit( last, 6 );

            SECTION( "The other node is saved" )
            {
                REQUIRE( files.saveNode( scene, last ) );
            }

            SECTION( "The scene is saved" )
            {
                files.startSlowSave( scene );
                // The files are not written yet, so the state has to wait for a later frame
                files.endFrame( scene );
                files.waitForSave();
            }

            files.endFrame( scene );
            files.waitForSave();

            TestScene nextScene{ context, project, description };
            files.loadNode( nextScene, first );
            REQUIRE( nextScene.state( first ) == 6 );
            REQUIRE( LoadSave::loadScene( &nextScene.scene() ) );
            CHECK( nextScene.state( first ) == 5 );
        } );
    }

    TEST_CASE( "A transform edit survives a save of another node with the same file name", "[scene_graph][scene_save][transform_edit]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            // The later one owns the file after a scene save
            const NodePath first = { 0u };
            const NodePath last  = { 1u };
            const char* lastName = GENERATE( "Lamp", "lamp" );
            CAPTURE( lastName );
            TestNode description{ "ROOT", 0, false, { { "Lamp" }, { lastName } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );
            // Names that differ only in letter case are two files on Linux
            const bool isOneFile = files.haveOneFile( scene, first, last );
            I32 ownFileState = 5;
            scene.edit( first, 5 );
            scene.edit( last, 6 );

            SECTION( "Both are saved" )
            {
                REQUIRE( files.save( scene ) != isOneFile );
            }

            SECTION( "Only the other node is saved" )
            {
                REQUIRE( files.saveNode( scene, last ) );
                ownFileState = 0;
            }

            SECTION( "The other node is gone before the end of the save is noticed" )
            {
                REQUIRE( files.save( scene ) != isOneFile );
                scene.remove( last );
                description._children.pop_back();
            }

            const ByteBuffer state = scene.save();
            TestScene nextScene{ context, project, description };
            files.loadNode( nextScene, first );
            REQUIRE( nextScene.state( first ) == ( isOneFile ? 6 : ownFileState ) );
            nextScene.load( state );
            CHECK( nextScene.state( first ) == 5 );
        } );
    }

    TEST_CASE( "A node renamed by a move comes back from the scene's files", "[scene_graph][scene_save][editor]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            context.networking()._client = std::make_unique<Networking::Client>();
            const TestNode description{ "ROOT", 0, false, {
                { "A", 1 },
                { "A_B", 2, false, { { "C", 3 } } },
                { "B_C", 4, false, { { "Child", 5 } } }
            } };
            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );

            SceneGraphNode& moved = scene.node( { 2u } );
            moved.setParent( &scene.node( { 0u } ) );
            NodeCreator::SeparateSavedFiles( *moved.sceneGraph(), moved );
            scene.edit( { 0u, 0u }, 6 );
            REQUIRE( files.save( scene ) );

            const LoadedScene loaded{ context, project };
            CHECK( loaded.state( { "A" } ) == 1 );
            CHECK( loaded.state( { "A_B" } ) == 2 );
            CHECK( loaded.state( { "A_B", "C" } ) == 3 );
            CHECK( loaded.state( { "A", "B_C 2" } ) == 6 );
            CHECK( loaded.state( { "A", "B_C 2", "Child" } ) == 5 );
            CHECK( loaded.state( { "B_C" } ) == -1 );
            CHECK( loaded.sceneGraph()->getTotalNodeCount() == 6u );
        } );
    }

    TEST_CASE( "A removal that had to wait takes no more than the user agreed to lose", "[scene_graph][editor][undo]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithEditedScene( []( NodeCreator& nodeCreator, const Editor& editor, EditedScene& scene )
        {
            SceneGraphNode& box    = scene.addNode( "Box", true );
            SceneGraphNode& player = scene.addNode( "Player", false );
            SceneGraphNode& guest  = scene.addNode( "Guest", false );
            const I64 boxGUID = box.getGUID();

            NodeCreator::NodeSet removal = nodeCreator.checkRemoval( std::array{ boxGUID } );
            REQUIRE( removal._blockedReason == nullptr );

            bool leaves = true;
            DELEGATE<void> changeScene = []() {};
            SECTION( "Nothing changed" )
            {
            }

            SECTION( "A node that isn't saved moved below it" )
            {
                changeScene = [&]() { player.setParent( &box ); };
                leaves = false;
            }

            SECTION( "It moved below a node that isn't saved" )
            {
                changeScene = [&]() { box.setParent( &player ); };
                leaves = false;
            }

            SECTION( "The selection was locked" )
            {
                changeScene = [&]() { box.setFlag( SceneGraphNode::Flags::SELECTION_LOCKED ); };
                leaves = false;
            }

            SECTION( "The user agreed to lose a node below it" )
            {
                player.setParent( &box );
                removal._lostGUIDs.push_back( player.getGUID() );

                SECTION( "Nothing changed since" )
                {
                }

                SECTION( "Another one followed" )
                {
                    changeScene = [&]() { guest.setParent( &player ); };
                    leaves = false;
                }
            }

            nodeCreator.remove( removal );
            changeScene();
            nodeCreator.processRequests();
            CHECK_FALSE( nodeCreator.busy() );
            REQUIRE( Attorney::SceneGraphTestAccess::FrameEnded( *scene.sceneGraph() ) );
            CHECK( ( scene.sceneGraph()->findNodeByGUID( boxGUID ) == nullptr ) == leaves );
            CHECK( EditorTestAccess::UndoStackSize( editor ) == ( leaves ? 1u : 0u ) );
        } );
    }

    TEST_CASE( "Undo waits for a copy that is still to come", "[scene_graph][editor][undo]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithEditedScene( []( NodeCreator& nodeCreator, const Editor& editor, EditedScene& scene )
        {
            const SceneGraphNode& box = scene.addNode( "Box", true );
            const NodeCreator::NodeSet nodes = nodeCreator.checkDuplication( std::array{ box.getGUID() } );
            REQUIRE( nodes._blockedReason == nullptr );

            nodeCreator.duplicate( nodes );
            CHECK( nodeCreator.undoBlockedReason() != nullptr );
            nodeCreator.processRequests();
            CHECK( nodeCreator.undoBlockedReason() == nullptr );
            CHECK( EditorTestAccess::UndoStackSize( editor ) == 1u );
            const SceneGraphNode* copy = scene.sceneGraph()->findNode( "Box 2" );
            REQUIRE( copy != nullptr );
            CHECK( copy->parent() == box.parent() );
        } );
    }

    TEST_CASE( "A copy leaves no selected node out", "[scene_graph][editor]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithEditedScene( []( const NodeCreator& nodeCreator, const Editor&, EditedScene& scene )
        {
            SceneGraphNode& box   = scene.addNode( "Box", true );
            SceneGraphNode& below = scene.addNode( "Below", GENERATE( true, false ) );
            below.setParent( &box );

            const bool allowed = below.serialize();
            CHECK( ( nodeCreator.checkDuplication( std::array{ box.getGUID(), below.getGUID() } )._blockedReason == nullptr ) == allowed );
            CHECK( ( nodeCreator.checkDuplication( std::array{ below.getGUID(), box.getGUID() } )._blockedReason == nullptr ) == allowed );
            CHECK( nodeCreator.checkDuplication( std::array{ box.getGUID() } )._blockedReason == nullptr );
        } );
    }

    TEST_CASE( "Undo takes back a copy that Redo restored only in part", "[scene_graph][editor][undo]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithEditedScene( []( NodeCreator& nodeCreator, Editor& editor, EditedScene& scene )
        {
            static constexpr const char* MODEL_FILE = "triangle.obj";

            PlatformContext& context = editor.context();
            context.config().debug.cache.geometry = false;
            REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( context.gfx() ) == ErrorCode::NO_ERR );
            Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
            SCOPE_EXIT
            {
                Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( context.gfx() );
            };
            const TemporaryDirectory models{ "divide-copied-model" };
            const ResourcePath previousModels = Paths::g_modelsLocation;
            Paths::g_modelsLocation = models._path;
            SCOPE_EXIT
            {
                Paths::g_modelsLocation = previousModels;
            };
            const auto writeModel = [&models]()
            {
                WriteBinary( models._path, MODEL_FILE, "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n" );
            };

            SceneGraph& sceneGraph = *scene.sceneGraph();
            TaskPool&   loader     = context.taskPool( TaskPoolType::ASSET_LOADER );
            const auto finishRequests = [&nodeCreator, &sceneGraph, &loader]()
            {
                while ( nodeCreator.busy() )
                {
                    nodeCreator.processRequests();
                    loader.waitForAllTasks( true );
                }
                REQUIRE( Attorney::SceneGraphTestAccess::FrameEnded( sceneGraph ) );
                ResourceCache::OnFrameStart();
            };
            const auto countModels = [&sceneGraph]()
            {
                return sceneGraph.getNodesByType( SceneNodeType::TYPE_MESH ).size();
            };
            const auto hasCopy = [&sceneGraph]()
            {
                return sceneGraph.findNode( "Group 2" ) != nullptr;
            };

            writeModel();
            const SceneGraphNode& group = scene.addNode( "Group", true );
            nodeCreator.addModel( MODEL_FILE, group.getGUID() );
            finishRequests();
            REQUIRE( countModels() == 1u );
            nodeCreator.duplicate( nodeCreator.checkDuplication( std::array{ group.getGUID() } ) );
            finishRequests();
            REQUIRE( hasCopy() );
            REQUIRE( countModels() == 2u );

            REQUIRE( EditorTestAccess::Undo( editor ) );
            finishRequests();
            REQUIRE( EditorTestAccess::Undo( editor ) );
            finishRequests();
            REQUIRE_FALSE( hasCopy() );
            REQUIRE( countModels() == 0u );

            REQUIRE( deleteFile( models._path, MODEL_FILE ) == FileError::NONE );
            REQUIRE( EditorTestAccess::Redo( editor ) );
            finishRequests();
            REQUIRE( EditorTestAccess::Redo( editor ) );
            finishRequests();
            CHECK( hasCopy() );
            CHECK( countModels() == 0u );

            REQUIRE( EditorTestAccess::Undo( editor ) );
            finishRequests();
            CHECK_FALSE( hasCopy() );

            writeModel();
            REQUIRE( EditorTestAccess::Redo( editor ) );
            finishRequests();
            CHECK( hasCopy() );
            CHECK( countModels() == 1u );

            REQUIRE( EditorTestAccess::Undo( editor ) );
            finishRequests();
            CHECK_FALSE( hasCopy() );
            CHECK( countModels() == 0u );
        } );
    }

    TEST_CASE( "A rename that had to wait respects a lock set since", "[scene_graph][editor][undo]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithEditedScene( []( NodeCreator& nodeCreator, const Editor& editor, EditedScene& scene )
        {
            SceneGraphNode& box = scene.addNode( "Box", true );
            nodeCreator.rename( box.getGUID(), "Crate" );
            const bool locked = GENERATE( false, true );
            CAPTURE( locked );
            if ( locked )
            {
                box.setFlag( SceneGraphNode::Flags::SELECTION_LOCKED );
            }
            nodeCreator.processRequests();
            CHECK( box.name() == ( locked ? "Box" : "Crate" ) );
            CHECK( EditorTestAccess::UndoStackSize( editor ) == ( locked ? 0u : 1u ) );
        } );
    }

    TEST_CASE( "A renamed node comes back from the scene's files", "[scene_graph][scene_save][editor]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            context.networking()._client = std::make_unique<Networking::Client>();
            const TestNode description{ "ROOT", 0, false, { { "Lamp", 1, false, { { "Child", 2 } } }, { "Torch", 3 } } };
            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );

            const char* newName = GENERATE( "Light", R"(a/b\c: <"d" & 'e'> %s)", "\xC3\x89t\xC3\xA9" );
            CAPTURE( newName );
            SceneGraphNode& lamp = scene.node( { 0u } );
            NodeCreator::Rename( *lamp.sceneGraph(), lamp, newName );
            REQUIRE( lamp.name() == newName );
            scene.edit( { 0u }, 4 );
            REQUIRE( files.save( scene ) );

            const LoadedScene loaded{ context, project };
            CHECK( loaded.state( { newName } ) == 4 );
            CHECK( loaded.state( { newName, "Child" } ) == 2 );
            CHECK( loaded.state( { "Lamp" } ) == -1 );
            CHECK( loaded.sceneGraph()->getTotalNodeCount() == 4u );
        } );
    }

    TEST_CASE( "A scene takes its state from the backup when the last save cannot be used", "[scene_graph][scene_save]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp = { 0u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            scene.edit( lamp, 5 );
            REQUIRE( files.save( scene, true ) );
            scene.edit( lamp, 6 );
            REQUIRE( files.save( scene, true ) );

            const ResourcePath folder = Scene::GetSceneDataPath( scene.scene(), Paths::g_saveLocation );
            constexpr const char* FILE_NAME = "current_save.sav";
            ByteBuffer lastSave;
            REQUIRE( lastSave.loadFromFile( folder, FILE_NAME, 0u ) );

            I32 expectedState = 5;
            SECTION( "The last save is intact" )
            {
                expectedState = 6;
            }
            SECTION( "The last save is damaged" )
            {
                const size_t position = lastSave.wpos() / 2u;
                lastSave.put( position, static_cast<Byte>( to_U8( lastSave[position] ) ^ 0x10u ) );
            }
            SECTION( "The last save has another version" )
            {
                lastSave.put( 0u, U16{ 1u } );
            }
            REQUIRE( lastSave.dumpToFile( folder, FILE_NAME ) );

            TestScene nextScene{ context, project, description };
            CHECK( LoadSave::loadScene( &nextScene.scene() ) );
            CHECK( nextScene.state( lamp ) == expectedState );
        } );
    }

    TEST_CASE( "A copy saves its state unless the original's file turned that off", "[scene_save]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const TestNode description{ "ROOT", 0, false, {} };
            TestScene scene{ context, project, description };
            scene.scene().state()->saveLoadDisabled( true );

            const auto copySavesState = [&scene]()
            {
                XML::SaveSnapshot copy;
                REQUIRE( LoadSave::snapshotSceneXML( &scene.scene(), "Copy", copy ) );
                const auto file = std::ranges::find( copy._files, "Copy.xml", &XML::FileSnapshot::_fileName );
                REQUIRE( file != copy._files.end() );
                return LoadSavedStateEnabled( file->_document.root() );
            };
            CHECK_FALSE( copySavesState() );

            const I64 previousDefault = Scene::DEFAULT_SCENE_GUID;
            SCOPE_EXIT
            {
                Scene::DEFAULT_SCENE_GUID = previousDefault;
            };
            Scene::DEFAULT_SCENE_GUID = scene.scene().getGUID();
            CHECK( copySavesState() );
        } );
    }

    TEST_CASE( "Opening the editor removes only its own moves from the saved state", "[scene_graph][scene_save][transform_edit]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp  = { 0u };
            const NodePath crate = { 1u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" }, { "Crate" } } };
            static constexpr std::array<const char*, 2> SAVES{ "current_save.sav", "save.bak" };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );
            const ResourcePath folder = Scene::GetSceneDataPath( scene.scene(), Paths::g_saveLocation );
            const auto readSaves = [&folder]()
            {
                std::array<ByteBuffer, 2> saves;
                for ( size_t i = 0u; i < SAVES.size(); ++i )
                {
                    REQUIRE( saves[i].loadFromFile( folder, SAVES[i], 0u ) );
                }
                return saves;
            };
            const auto checkNextGame = [&]()
            {
                TestScene nextScene{ context, project, description };
                files.loadNode( nextScene, lamp );
                files.loadNode( nextScene, crate );
                CHECK( LoadSave::loadScene( &nextScene.scene() ) );
                CHECK( nextScene.state( lamp ) == 0 );
                CHECK( nextScene.state( crate ) == 0 );
            };

            scene.edit( lamp, 5 );
            scene.edit( crate, 6 );
            REQUIRE( files.save( scene, true ) );
            REQUIRE( files.save( scene, true ) );
            const std::array<ByteBuffer, 2> before = readSaves();

            SECTION( "The next game starts from the scene file" )
            {
                files.openEditorDuringSave( scene );
                checkNextGame();

                scene.edit( lamp, 0 );
                scene.edit( crate, 0 );
                REQUIRE( files.save( scene ) );
                checkNextGame();

                ByteBuffer damaged = readSaves()[0];
                damaged.put( damaged.wpos() / 2u, static_cast<Byte>( to_U8( damaged[damaged.wpos() / 2u] ) ^ 0x10u ) );
                REQUIRE( damaged.dumpToFile( folder, SAVES[0] ) );
                checkNextGame();
            }

            SECTION( "A scene that does not save its state keeps an older save as it is" )
            {
                scene.scene().state()->saveLoadDisabled( true );
                files.open( scene );
                files.openEditorDuringSave( scene );
                files.waitForSave();
                const std::array<ByteBuffer, 2> after = readSaves();
                for ( size_t i = 0u; i < SAVES.size(); ++i )
                {
                    REQUIRE( after[i].wpos() == before[i].wpos() );
                    CHECK( std::memcmp( after[i].contents(), before[i].contents(), before[i].wpos() ) == 0 );
                }
            }

            SECTION( "Everything else stays the same byte for byte" )
            {
                files.openEditorDuringSave( scene );
                const std::array<ByteBuffer, 2> after = readSaves();
                constexpr size_t STATE_OFFSET = sizeof( SceneStateCache::VERSION ) + 2u * sizeof( U64 );
                for ( size_t i = 0u; i < SAVES.size(); ++i )
                {
                    REQUIRE( after[i].wpos() == before[i].wpos() );
                    size_t changedBytes = 0u;
                    for ( size_t position = STATE_OFFSET; position < after[i].wpos(); ++position )
                    {
                        changedBytes += after[i][position] != before[i][position] ? 1u : 0u;
                    }
                    CHECK( changedBytes == 2u );
                }
            }
        } );
    }

    TEST_CASE( "The last save on quit waits for a save that still writes", "[scene_graph][scene_save]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp = { 0u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            files.startSlowSave( scene );
            scene.edit( lamp, 5 );
            CHECK( files.saveOnQuit( scene ) );

            TestScene nextScene{ context, project, description };
            files.loadNode( nextScene, lamp );
            CHECK( LoadSave::loadScene( &nextScene.scene() ) );
            CHECK( nextScene.state( lamp ) == 5 );
        } );
    }

    TEST_CASE( "Saving or loading one node waits for a scene save that still writes", "[scene_graph][scene_save]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp = { 0u };
            SceneFiles files{ context, project };
            TestScene scene{ context, project, TestNode{ "ROOT", 0, false, { { "Lamp" } } } };
            REQUIRE( files.save( scene ) );

            scene.edit( lamp, 5 );
            files.startSlowSave( scene );

            SECTION( "The scene save does not replace a newer node file" )
            {
                scene.edit( lamp, 6 );
                REQUIRE( files.saveNode( scene, lamp ) );
                files.loadNode( scene, lamp );
                CHECK( scene.state( lamp ) == 6 );
            }

            SECTION( "The node is read from the new file" )
            {
                files.loadNode( scene, lamp );
                CHECK( scene.state( lamp ) == 5 );
            }
        } );
    }

    TEST_CASE( "Loading a shape from its file restores the saved size", "[scene_graph][scene_save]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( context.gfx() ) == ErrorCode::NO_ERR );
            SCOPE_EXIT
            {
                Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( context.gfx() );
            };

            const NodePath shape = { 0u };
            SceneFiles files{ context, project };
            TestScene scene{ context, project, TestNode{ "ROOT" } };
            REQUIRE( files.save( scene ) );

            SECTION( "Box" )
            {
                Box3D& box = scene.add<Box3D>( "Shape" );
                box.setHalfExtent( { 1.f, 2.f, 3.f } );
                REQUIRE( files.saveNode( scene, shape ) );
                box.setHalfExtent( { 4.f, 5.f, 6.f } );
                files.loadNode( scene, shape );
                CHECK( box.getHalfExtent() == float3{ 1.f, 2.f, 3.f } );
            }

            SECTION( "Sphere" )
            {
                Sphere3D& sphere = scene.add<Sphere3D>( "Shape" );
                sphere.setRadius( 2.f );
                sphere.setResolution( 8u );
                REQUIRE( files.saveNode( scene, shape ) );
                sphere.setRadius( 3.f );
                sphere.setResolution( 32u );
                sphere.rebuildDrawCommands( false );
                files.loadNode( scene, shape );
                CHECK( sphere.radius() == 2.f );
                CHECK( sphere.resolution() == 8u );
                CHECK( sphere.rebuildDrawCommands() );
            }

            SECTION( "Quad" )
            {
                constexpr Quad3DGeometry::Edges SAVED{ ._left = -1.f, ._bottom = -2.f, ._right = 3.f, ._top = 4.f };
                Quad3D& quad = scene.add<Quad3D>( "Shape" );
                quad.edges( SAVED );
                REQUIRE( files.saveNode( scene, shape ) );
                quad.edges( {} );
                files.loadNode( scene, shape );
                CHECK( quad.edges() == SAVED );

                const XML::Document withoutArea;
                Quad3DGeometry::SaveEdges( { ._left = 1.f, ._bottom = 0.f, ._right = 1.f, ._top = 2.f }, withoutArea.root() );
                quad.loadFromXML( withoutArea.root() );
                CHECK( quad.edges() == SAVED );

                const XML::Document withoutSize;
                quad.loadFromXML( withoutSize.root() );
                CHECK( quad.edges() == Quad3DGeometry::Edges{} );
            }

            SECTION( "The file belongs to a removed node of another type" )
            {
                const bool isBox = GENERATE( true, false );
                CAPTURE( isBox );
                if ( isBox )
                {
                    DIVIDE_UNUSED( scene.add<Box3D>( "Shape" ) );
                }
                else
                {
                    DIVIDE_UNUSED( scene.add<TransformNode>( "Shape" ) );
                }
                REQUIRE( files.saveNode( scene, shape ) );
                scene.remove( shape );

                Sphere3D& sphere = scene.add<Sphere3D>( "Shape" );
                sphere.setRadius( 3.f );
                files.loadNode( scene, shape, NodeLoadResult::COMPONENTS_ONLY );
                CHECK( sphere.radius() == 3.f );
            }
        } );
    }

    TEST_CASE( "The state of a scene node is complete with an editor component on one side only", "[scene_graph][serialisation]" )
    {
        /// Mesh creates its editor component after it was loaded, so the test does it by hand
        struct TestSceneNode final : SceneNode
        {
            TestSceneNode() : SceneNode( ResourceDescriptorBase{ "SceneStateCacheTest" }, SceneNodeType::TYPE_TRANSFORM, 0u ) {}
            using SceneNode::registerEditorComponent;
        };

        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        PlatformContext context{ app };

        const bool whenSaving = GENERATE( false, true );
        const bool whenLoading = GENERATE( false, true );
        CAPTURE( whenSaving, whenLoading );

        TestSceneNode saved;
        TestSceneNode loaded;
        if ( whenSaving )
        {
            saved.registerEditorComponent( context );
        }
        if ( whenLoading )
        {
            loaded.registerEditorComponent( context );
        }

        constexpr U32 NEXT_STATE = 0x01020304u;
        ByteBuffer state;
        REQUIRE( saved.saveCache( state ) );
        state << NEXT_STATE;

        REQUIRE( loaded.loadCache( state ) );
        U32 nextState = 0u;
        state >> nextState;
        CHECK( nextState == NEXT_STATE );
    }

    TEST_CASE( "The ID of a node does not depend on siblings with other names or types", "[scene_graph][serialisation]" )
    {
        constexpr U64 PARENT_ID = 42u;
        const auto computeIDs = []( const std::vector<SceneStateCache::ChildKey>& keys )
        {
            std::vector<U64> ids( keys.size() );
            SceneStateCache::ComputeChildIDs( PARENT_ID, keys, ids );
            return ids;
        };

        // Three namesakes, then children that differ from them in one thing each
        std::vector<SceneStateCache::ChildKey> keys( 3u, { ._nameHash = _ID( "Arm" ), ._type = SceneNodeType::TYPE_TRANSFORM } );
        const std::vector<U64> namesakeIDs = computeIDs( keys );
        keys.push_back( { ._nameHash = _ID( "Arm" ), ._type = SceneNodeType::TYPE_BOX_3D } );
        keys.push_back( { ._nameHash = _ID( "Arm" ), ._type = SceneNodeType::TYPE_TRANSFORM, ._generated = true } );

        // Enough children for every way ComputeChildIDs has of counting namesakes
        while ( keys.size() < 200u )
        {
            const std::vector<U64> ids = computeIDs( keys );
            CAPTURE( keys.size() );
            REQUIRE( std::equal( namesakeIDs.begin(), namesakeIDs.end(), ids.begin() ) );
            REQUIRE( std::set<U64>( ids.begin(), ids.end() ).size() == ids.size() );
            keys.push_back( { ._nameHash = 1000u + keys.size(), ._type = SceneNodeType::TYPE_TRANSFORM } );
        }
    }

    TEST_CASE( "A saved scene state is refused whole unless it is intact and current", "[scene_graph][serialisation]" )
    {
        ByteBuffer save;
        SceneStateCache::BeginFile( save );
        for ( U32 i = 0u; i < 64u; ++i )
        {
            save << i;
        }
        SceneStateCache::EndFile( save );
        U16 version = 0u;

        const auto copyBytes = [&save]( const size_t size )
        {
            ByteBuffer copy;
            copy.append( save.contents(), size );
            return copy;
        };

        SECTION( "The format byte at the end of a file is no damage" )
        {
            ByteBuffer file = copyBytes( save.wpos() );
            file << ByteBuffer::BUFFER_FORMAT_VERSION;
            CHECK( SceneStateCache::OpenFile( file, version ) == SceneStateCache::OpenResult::READY );
        }

        SECTION( "A shortened file" )
        {
            for ( size_t size = 0u; size < save.wpos(); ++size )
            {
                ByteBuffer file = copyBytes( size );
                CHECK( SceneStateCache::OpenFile( file, version ) == SceneStateCache::OpenResult::DAMAGED );
            }
        }

        SECTION( "A changed byte" )
        {
            for ( size_t position = sizeof( SceneStateCache::VERSION ); position < save.wpos(); ++position )
            {
                ByteBuffer file = copyBytes( save.wpos() );
                file.put( position, static_cast<Byte>( to_U8( save[position] ) ^ 0x10u ) );
                CHECK( SceneStateCache::OpenFile( file, version ) == SceneStateCache::OpenResult::DAMAGED );
            }
        }

        SECTION( "Another version" )
        {
            ByteBuffer file = copyBytes( save.wpos() );
            file.put( 0u, U16{ 1u } );
            CHECK( SceneStateCache::OpenFile( file, version ) == SceneStateCache::OpenResult::OTHER_VERSION );
            CHECK( version == 1u );
        }
    }

    TEST_CASE( "The rendering switches of a node with a material survive a save and load", "[scene_graph][editor][serialisation]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            using RenderOptions = RenderingComponent::RenderOptions;

            Attorney::GFXDeviceTestAccess::InitializeShaderQueue( context.gfx() );
            Scene scene{ context, project, SceneEntry{ ._name = "MaterialSwitchTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            Handle<Material> material = CreateResource( ResourceDescriptor<Material>{ "MaterialSwitchTest" } );
            SCOPE_EXIT
            {
                graph.unload();
                DestroyResource( material );
            };

            SceneGraphNodeDescriptor descriptor{};
            descriptor._name          = "Body";
            descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "Body" } ) );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::RENDERING );
            RenderingComponent& node = *graph.getRoot()->addChildNode( descriptor )->get<RenderingComponent>();

            node.toggleRenderOption( RenderOptions::RECEIVE_SHADOWS, false );
            node.instantiateMaterial( material );
            CHECK_FALSE( node.renderOptionEnabled( RenderOptions::RECEIVE_SHADOWS ) );
            CHECK_FALSE( Get( node.getMaterialInstance() )->properties().receivesShadows() );

            node.occlusionCull( false );
            node.lockLoD( RenderStage::DISPLAY, 1u );
            XML::Document file;
            node.saveToXML( file.root() );

            const auto reset = [&node]()
            {
                node.toggleRenderOption( RenderOptions::RECEIVE_SHADOWS, true );
                node.occlusionCull( true );
                node.unlockLoD();
            };
            reset();
            REQUIRE( node.renderOptionEnabled( RenderOptions::RECEIVE_SHADOWS ) );
            node.loadFromXML( file.root() );
            CHECK_FALSE( node.renderOptionEnabled( RenderOptions::RECEIVE_SHADOWS ) );
            CHECK_FALSE( node.occlusionCull() );
            CHECK( node.lodLocked( RenderStage::DISPLAY ) );

            // Older files hold the shadow choice only in the material
            reset();
            const XML::Node component = file.root().firstChild();
            REQUIRE( component.removeChild( component.child( Util::MakeXMLSafe( "Receives Shadows" ) ) ) );
            node.loadFromXML( file.root() );
            CHECK_FALSE( node.renderOptionEnabled( RenderOptions::RECEIVE_SHADOWS ) );
        } );
    }

    TEST_CASE( "A scene has unsaved changes until a save that holds them succeeds", "[editor][scene_save]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp      = { 0u };
            const NodePath otherLamp = { 1u };
            SceneFiles files{ context, project };
            TestScene scene{ context, project, TestNode{ "ROOT", 0, false, { { "Lamp" }, { "Lamp" } } } };
            REQUIRE( files.save( scene ) );

            Editor& editor = context.editor();
            const auto edit = [&editor]( const bool editsScene )
            {
                UndoEntry<I32> entry{};
                entry._dataSetter = []( const I32& ) {};
                entry._editsScene = editsScene;
                editor.registerUndoEntry( entry );
            };
            const auto save = [&editor, &files]( const DELEGATE<void>& whileWriting = {} )
            {
                std::atomic_bool blocked{ whileWriting != nullptr };
                bool             saved = false;
                REQUIRE( EditorTestAccess::SaveScene( editor,
                                                      [&blocked]( std::string_view ) { blocked.wait( true ); },
                                                      [&saved]( const bool result ) { saved = Runtime::isMainThread() && result; } ) );
                if ( whileWriting )
                {
                    whileWriting();
                    blocked.store( false );
                    blocked.notify_all();
                }
                files.waitForSave();
                return saved;
            };

            edit( false );
            REQUIRE( editor.Undo() );
            CHECK_FALSE( editor.unsavedSceneChanges() );
            edit( true );
            REQUIRE( editor.unsavedSceneChanges() );

            SECTION( "Undo and redo change the saved scene" )
            {
                CHECK( save() );
                CHECK_FALSE( editor.unsavedSceneChanges() );
                REQUIRE( editor.Undo() );
                CHECK( editor.unsavedSceneChanges() );
                CHECK( save() );
                REQUIRE( editor.Redo() );
                CHECK( editor.unsavedSceneChanges() );
            }

            SECTION( "An edit made while the files are written is not in them" )
            {
                CHECK( save( [&edit]() { edit( true ); } ) );
                CHECK( editor.unsavedSceneChanges() );
                CHECK( save() );
                CHECK_FALSE( editor.unsavedSceneChanges() );
            }

            SECTION( "A file cannot be written" )
            {
                files.whileBlocked( scene, lamp, [&save]()
                {
                    CHECK_FALSE( save() );
                } );
                CHECK( editor.unsavedSceneChanges() );
            }

            SECTION( "Another node with the same file name replaces a move" )
            {
                scene.edit( lamp, 5 );
                CHECK_FALSE( save() );
                CHECK( editor.unsavedSceneChanges() );
                CHECK_FALSE( save() );
                scene.edit( otherLamp, 5 );
                CHECK( save() );
                CHECK_FALSE( editor.unsavedSceneChanges() );
            }
        } );
    }

    TEST_CASE( "Undo and redo move the player camera between the poses around a copy", "[editor][camera]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithProject( []( PlatformContext& context, Project& project )
        {
            context.networking()._client = std::make_unique<Networking::Client>();
            Camera::InitPool();
            SCOPE_EXIT
            {
                Camera::DestroyPool();
            };

            PlayerScene scene{ context, project };
            Attorney::ProjectManagerTestAccess::SetActiveScene( project.parent(), scene );
            Camera& player = scene.addPlayer( 0u );
            Camera  view{ "undo-editor-view", Camera::Mode::FREE_FLY };

            Editor& editor = context.editor();
            EditorTestAccess::SetEditorCamera( editor, &view );
            SCOPE_EXIT
            {
                EditorTestAccess::SetEditorCamera( editor, nullptr );
            };

            const float3 playerEye{ 1.f, 2.f, 3.f };
            const float3 viewEye{ 40.f, 50.f, 60.f };
            player.setEye( playerEye );
            player.setRotation( Angle::DEGREES_F{ 20.f }, Angle::DEGREES_F{ 10.f } );
            view.setEye( viewEye );
            view.setRotation( Angle::DEGREES_F{ 75.f }, Angle::DEGREES_F{ -30.f } );
            player.updateLookAt();
            view.updateLookAt();
            const quatf playerOrientation = player.snapshot()._orientation;
            const quatf viewOrientation   = view.snapshot()._orientation;
            REQUIRE_FALSE( playerOrientation.compare( viewOrientation, 0.01f ) );

            SECTION( "Editor to player" )
            {
                EditorTestAccess::CopyCamera( editor, false );
                CHECK( editor.unsavedSceneChanges() );
                REQUIRE( player.snapshot()._eye == viewEye );

                player.setVerticalFoV( Angle::DEGREES_F{ 35.f } );
                EditorTestAccess::LinkCameras( editor );
                REQUIRE( editor.Undo() );
                CHECK( player.snapshot()._eye == playerEye );
                CHECK( player.snapshot()._orientation.compare( playerOrientation, 0.001f ) );
                CHECK( F32{ player.snapshot()._fov } == Catch::Approx( 35.f ) );
                CHECK( view.snapshot()._eye == viewEye );
                // Link would copy the editor's pose over the restored one
                CHECK_FALSE( EditorTestAccess::CamerasLinked( editor ) );

                REQUIRE( editor.Redo() );
                CHECK( player.snapshot()._eye == viewEye );
                CHECK( player.snapshot()._orientation.compare( viewOrientation, 0.001f ) );

                // A copy that moves nothing leaves nothing to undo
                EditorTestAccess::CopyCamera( editor, false );
                REQUIRE( editor.Undo() );
                CHECK_FALSE( editor.Undo() );
            }

            SECTION( "Another player takes the slot" )
            {
                using PoseAccess = SceneViewCamera::PoseAccess;

                const Camera& other = scene.addPlayer( 1u );
                EditorTestAccess::CopyCamera( editor, false );
                EditorTestAccess::LinkCameras( editor );
                scene.removePlayer( 0u );
                REQUIRE( scene.playerCount() == 1u );
                CHECK( scene.playerCamera( 0u, true ) == nullptr );
                CHECK( scene.playerCamera( 1u, true ) == &other );
                CHECK( scene.getPlayerForIndex( 0u ) == nullptr );
                CHECK_FALSE( EditorTestAccess::CamerasLinked( editor ) );
                CHECK_FALSE( editor.Undo() );

                // Copy and Link go on with the player who stayed
                CHECK( EditorTestAccess::Cameras( editor )._gameplay == &other );
                CHECK( EditorTestAccess::Cameras( editor ).access( false ) == PoseAccess::WRITABLE );
                const float3 otherEye = other.snapshot()._eye;
                EditorTestAccess::CopyCamera( editor, false );
                CHECK( other.snapshot()._eye == viewEye );
                EditorTestAccess::LinkCameras( editor );

                // A new first player neither gets linked nor takes over the undo of the copy
                Camera& next = scene.addPlayer( 0u );
                next.setEye( float3{ 7.f, 8.f, 9.f } );
                next.updateLookAt();
                CHECK_FALSE( EditorTestAccess::CamerasLinked( editor ) );
                CHECK( EditorTestAccess::Cameras( editor )._gameplay == &next );
                REQUIRE( editor.Undo() );
                CHECK( other.snapshot()._eye == otherEye );
                CHECK( next.snapshot()._eye == float3{ 7.f, 8.f, 9.f } );

                scene.removePlayer( 0u );
                scene.removePlayer( 1u );
                CHECK( EditorTestAccess::Cameras( editor ).access( false ) == PoseAccess::NO_CAMERA );
                CHECK( EditorTestAccess::Cameras( editor ).access( true ) == PoseAccess::NO_CAMERA );
            }

            SECTION( "A camera track drives the player" )
            {
                EditorTestAccess::CopyCamera( editor, false );
                player.mode( Camera::Mode::SCRIPTED );
                CHECK_FALSE( editor.Undo() );
                CHECK( player.snapshot()._eye == viewEye );
                player.mode( Camera::Mode::FREE_FLY );
                REQUIRE( editor.Undo() );
                CHECK( player.snapshot()._eye == playerEye );
            }

            SECTION( "Editor to player during a simulation" )
            {
                // Stop discards the copied pose
                scene.simulationBaseline().begin( 1u );
                EditorTestAccess::CopyCamera( editor, false );
                CHECK( player.snapshot()._eye == viewEye );
                CHECK_FALSE( editor.unsavedSceneChanges() );
                CHECK_FALSE( editor.Undo() );
            }

            SECTION( "Player to editor" )
            {
                EditorTestAccess::CopyCamera( editor, true );
                CHECK( view.snapshot()._eye == playerEye );
                CHECK_FALSE( editor.unsavedSceneChanges() );
                CHECK_FALSE( editor.Undo() );
            }
        } );
    }

    TEST_CASE( "A node loads its components through their own load step", "[scene_graph][serialisation]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            Scene scene{ context, project, SceneEntry{ ._name = "ComponentLoadTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            SceneGraphNodeDescriptor descriptor{};
            descriptor._name          = "Lamp";
            descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "Lamp" } ) );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::SPOT_LIGHT );
            SceneGraphNode& lamp = *graph.getRoot()->addChildNode( descriptor );
            const SpotLightComponent& light = *lamp.get<SpotLightComponent>();

            XML::Document file;
            const XML::Node saved = file.root().appendChild( TypeUtil::ComponentTypeToString( ComponentType::SPOT_LIGHT ) );
            saved.appendChild( Util::MakeXMLSafe( "Cutoff Angle" ) ).setValue( 40.f );
            saved.appendChild( Util::MakeXMLSafe( "Outer Cutoff Angle" ) ).setValue( 20.f );
            lamp.loadFromXML( file.root() );

            // The spot light puts the angles of a file in order
            CHECK( light.coneCutoffAngle().value == 20.f );
            CHECK( light.outerConeCutoffAngle().value == 40.f );
        } );
    }

    TEST_CASE( "The day and night cycle lets go of a sun that is removed", "[scene][sky]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            Scene scene{ context, project, SceneEntry{ ._name = "SunRemovalTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            SceneGraphNodeDescriptor descriptor{};
            descriptor._name          = "Sun";
            descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "Sun" } ) );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::DIRECTIONAL_LIGHT );
            SceneGraphNode* const sun = graph.getRoot()->addChildNode( descriptor );
            sun->get<TransformComponent>()->setPosition( float3( 1.f, 2.f, 3.f ) );

            Sky sky{ ResourceDescriptor<Sky>{ "sun_removal_test" } };
            const float3 withoutSun = scene.getSunPosition();
            scene.initDayNightCycle( sky, *sun->get<DirectionalLightComponent>() );
            CHECK( scene.getSunPosition() != withoutSun );

            const bool wholeNode = GENERATE( false, true );
            CAPTURE( wholeNode );
            if ( wholeNode )
            {
                REQUIRE( sun->parent()->removeChildNode( sun, false, false ) );
                SceneGraphNode* removed = sun;
                graph.destroySceneGraphNode( removed );
            }
            else
            {
                sun->RemoveComponents( to_base( ComponentType::DIRECTIONAL_LIGHT ) );
            }
            CHECK( scene.getSunPosition() == withoutSun );
        } );
    }

    TEST_CASE( "A copy of a scene opens unless the scene was edited after the copy began", "[editor][scene_save]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithProject( []( PlatformContext& context, Project& project )
        {
            const bool openCopy = GENERATE( false, true );
            const bool edited   = GENERATE( false, true );
            CAPTURE( openCopy, edited );

            SceneFiles files{ context, project };
            TestScene scene{ context, project, { "ROOT", 0, false, { { "Lamp" } } } };
            REQUIRE( files.save( scene ) );
            files.open( scene );

            Editor& editor = context.editor();
            SceneCopyResult result = SceneCopyResult::COUNT;
            REQUIRE( EditorTestAccess::SaveSceneCopy( editor, "Copy", openCopy, [&result]( const SceneCopyResult copyResult ) { result = copyResult; } ) );
            if ( edited )
            {
                editor.registerUndoEntry( UndoEntry<I32>{} );
            }
            files.waitForSave();
            CHECK( result == ( openCopy && edited ? SceneCopyResult::OUTDATED : SceneCopyResult::SAVED ) );
            CHECK( project.sceneSwitchPending() == ( openCopy && !edited ) );
        } );
    }

    TEST_CASE( "A scene opens with unsaved changes only if its saved state has an edit", "[editor][scene_save]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp = { 0u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" } } };
            const bool     edited = GENERATE( false, true );
            CAPTURE( edited );

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );
            if ( edited )
            {
                scene.edit( lamp, 5 );
            }
            REQUIRE( files.save( scene, true ) );

            Editor& editor = context.editor();
            editor.registerUndoEntry( UndoEntry<I32>{} );
            REQUIRE( editor.unsavedSceneChanges() );

            TestScene nextScene{ context, project, description };
            files.loadNode( nextScene, lamp );
            files.open( nextScene );
            CHECK( editor.unsavedSceneChanges() == edited );
            CHECK( nextScene.state( lamp ) == ( edited ? 5 : 0 ) );

            // The active scene is opened again
            editor.registerUndoEntry( UndoEntry<I32>{} );
            files.open( nextScene );
            CHECK( editor.unsavedSceneChanges() );
            nextScene.edit( lamp, 6 );
            REQUIRE( EditorTestAccess::SaveScene( editor, {}, {} ) );
            files.waitForSave();
            REQUIRE_FALSE( editor.unsavedSceneChanges() );
            files.open( nextScene );
            CHECK_FALSE( editor.unsavedSceneChanges() );

            // The saved edit is older than the scene's files now
            TestScene lastScene{ context, project, description };
            files.loadNode( lastScene, lamp );
            files.open( lastScene );
            CHECK_FALSE( editor.unsavedSceneChanges() );
            CHECK( lastScene.state( lamp ) == 6 );
        } );
    }

    TEST_CASE( "Animation layers and fades start in callbacks and end on Stop", "[scripting][animation][simulation_reset][blend]" )
    {
        WithAnimatedCharacter( []( PlaybackScene& scene, AnimationComponent*, AnimationComponent* part, AnimationComponent* other )
        {
            using Access = Attorney::AnimationSystemTestAccess;
            scene.beginSimulation();
            SceneScriptBindings bindings( scene.sceneGraph().get() );
            Script script( R"(
                local actor = findNode("Actor")
                assert(not crossfadeAnimation(actor, "greybox_clip_1", 0.25))
                assert(not playAnimationLayer(actor, 1, "greybox_clip_1", "head", 0.25, true))
                function animate()
                    assert(not pcall(crossfadeAnimation, actor, "greybox_clip_1", -1e-100))
                    assert(not pcall(playAnimationLayer, actor, 0, "greybox_clip_1", "", 0, true))
                    assert(not pcall(stopAnimationLayer, actor, 1, math.huge))
                    assert(crossfadeAnimation(actor, "greybox_clip_1", 0.25))
                    assert(playAnimationLayer(actor, 1, "greybox_clip_0", "head", 0, true))
                end
            )" );
            REQUIRE( bindings.registerWith( script ) );
            REQUIRE( bindings.evaluateBody( script ) );
            const U64 clipSource = part->animator()->poseSourceID();
            CHECK( part->animationIndex() == 0u );
            CHECK( Access::RenderedPose( *part )._source == clipSource );
            REQUIRE( script.call( script.findFunction( "animate" ) ) );
            REQUIRE( part->animationIndex() == 1u );
            const Animation::PoseKey blend = Access::RenderedPose( *part );
            REQUIRE( blend._source != clipSource );
            REQUIRE( Access::RenderedPose( *other ) == blend );

            // A hold selects the clip for that part alone.
            const bool holdPart = GENERATE( false, true );
            CAPTURE( holdPart );
            if ( holdPart )
            {
                part->holdAnimationAt( 0.f );
                CHECK( Access::RenderedPose( *part )._source == clipSource );
                CHECK( Access::RenderedPose( *other ) == blend );
            }

            scene.stop();
            for ( const AnimationComponent* component : { part, other } )
            {
                CHECK( component->animationIndex() == 0u );
                CHECK( Access::RenderedPose( *component )._source == clipSource );
            }
        } );
    }

    TEST_CASE( "A supplied pose ends on Stop, and for a part that holds a frame", "[animation][live][simulation_reset]" )
    {
        WithAnimatedCharacter( []( PlaybackScene& scene, AnimationComponent* root, AnimationComponent* part, AnimationComponent* other )
        {
            using Access = Attorney::AnimationSystemTestAccess;
            scene.beginSimulation();
            const U64 clipSource = part->animator()->poseSourceID();
            REQUIRE( AnimationComponent::SetCharacterPose( root->parentSGN(), part->animator()->skeleton().bindPose() ) );
            const Animation::PoseKey live = Access::RenderedPose( *part );
            REQUIRE( live._source != clipSource );
            REQUIRE( Access::RenderedPose( *other ) == live );

            const bool holdPart = GENERATE( false, true );
            CAPTURE( holdPart );
            if ( holdPart )
            {
                part->holdAnimationAt( 0.f );
                CHECK( Access::RenderedPose( *part )._source == clipSource );
                CHECK( Access::RenderedPose( *other ) == live );
            }

            scene.stop();
            for ( const AnimationComponent* component : { part, other } )
            {
                CHECK( Access::RenderedPose( *component )._source == clipSource );
            }
        } );
    }

    TEST_CASE( "A part added during Play takes the character's supplied pose at its first tick", "[animation][live][simulation_reset]" )
    {
        WithAnimatedCharacter( []( PlaybackScene& scene, AnimationComponent* root, AnimationComponent* part, AnimationComponent* )
        {
            using Access = Attorney::AnimationSystemTestAccess;
            scene.beginSimulation();
            REQUIRE( AnimationComponent::SetCharacterPose( root->parentSGN(), part->animator()->skeleton().bindPose() ) );

            AnimationComponent* const late = AddAnimatedPart( *root->parentSGN(), part->animator(), "Hand" );
            // Captures the new part's playback while the character's parts are visited
            AnimationComponent::SetCharacterSpeed( root->parentSGN(), 2.f );
            CHECK( late->animationSpeed() == 2.f );
            CHECK( Access::RenderedPose( *late ) != Access::RenderedPose( *part ) );

            AnimationSystem* const animation = scene.sceneGraph()->GetECSEngine().GetSystemManager()->GetSystem<AnimationSystem>();
            REQUIRE( animation != nullptr );
            animation->OnFrameStart();
            animation->PreUpdate( 16.f );
            CHECK( Access::RenderedPose( *late ) == Access::RenderedPose( *part ) );

            late->holdAnimationAt( 0.f );
            animation->PreUpdate( 16.f );
            CHECK( Access::RenderedPose( *late ) != Access::RenderedPose( *part ) );
            scene.stop();
        } );
    }

    TEST_CASE( "Character controls commit together after a scene script loads", "[scripting][animation][simulation_reset]" )
    {
        WithAnimatedCharacter( []( PlaybackScene& scene, AnimationComponent* root, AnimationComponent* part, AnimationComponent* other )
        {
            SceneGraph& graph = *scene.sceneGraph();
            ECSManager& ecs = graph.GetECSManager();
            scene.beginSimulation();
            SceneScriptBindings bindings( &graph );
            Script script( R"(
                local actor = findNode("Actor")
                assert(playAnimation(actor, "greybox_clip_1"))
                assert(not playAnimation(actor, "greybox_clip_1"))
                assert(not playAnimation(actor, "missing"))
                setAnimationPlaying(actor, false)
                setAnimationSpeed(actor, 2)
                setAnimationReverse(actor, true)
                setAnimationTimeOffset(actor, 0.5)
                finish()
            )" );
            REQUIRE( bindings.registerWith( script ) );
            const auto checkOriginal = [root, part, other]()
            {
                for ( const AnimationComponent* component : { root, part, other } )
                {
                    CHECK( component->playAnimations() == ( component != part ) );
                    CHECK( component->playInReverse() == ( component == part ) );
                    CHECK( component->animationSpeed() == ( component == part ? 1.f : 1.5f ) );
                    CHECK( component->timeOffset() == ( component == part ? 0.f : 0.25f ) );
                }
                CHECK( part->animationIndex() == 0u );
                CHECK( other->animationIndex() == 0u );
            };

            SECTION( "Stop restores the first clip's bounds before another animation tick" )
            {
                Animation::SkinBounds skin;
                skin._entries.emplace_back();
                skin._clipBounds = { CasterBounds( 4.f ), CasterBounds( 1.f ) };
                part->setSkinBounds( &skin );
                SCOPE_EXIT
                {
                    part->setSkinBounds( nullptr );
                };

                const BoundsComponent* const bounds = part->parentSGN()->get<BoundsComponent>();
                REQUIRE( bounds != nullptr );
                AnimationSystem* const animation = ecs.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>();
                REQUIRE( animation != nullptr );
                animation->PreUpdate( 16.f );
                REQUIRE( part->playAnimation( 1u ) );
                animation->Update( 16.f );
                ecs.resolveTransformsNow();
                REQUIRE( bounds->getBoundingBox() == skin._clipBounds[1] );

                scene.stop();
                CHECK( part->animationIndex() == 0u );
                CHECK( bounds->getBoundingBox() == skin._clipBounds[0] );
            }

            SECTION( "The first tick respects the saved overrides of each part" )
            {
                AnimationSystem* const animation = ecs.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>();
                REQUIRE( animation != nullptr );
                animation->PreUpdate( 16.f );
                animation->Update( 16.f );
                checkOriginal();
                for ( AnimationComponent* component : { part, other } )
                {
                    const auto change = Attorney::AnimationSystemTestAccess::TakeChange( *component );
                    REQUIRE( change.has_value() );
                    CHECK( change->_dataPair._first == 0u );
                }
            }

            SECTION( "A restarted script can set playback after the scene restores the defaults" )
            {
                SceneFiles files{ scene.context(), scene.parent() };
                const ResourcePath scripts = Scene::GetSceneFullPath( scene ) / "scripts";
                REQUIRE( createDirectory( scripts ) == FileError::NONE );
                constexpr std::string_view SOURCE = R"(
                    local actor = findNode("Actor")
                    setAnimationSpeed(actor, 3)
                    function updateScene(dt)
                        setAnimationSpeed(actor, 7)
                        setAnimationTimeOffset(actor, 10)
                    end
                )";
                REQUIRE( writeFile( scripts, "scene.luau", SOURCE.data(), SOURCE.size(), FileType::TEXT ) == FileError::NONE );
                REQUIRE( scene.restartScript() );
                REQUIRE( scene._script->update( 16000u ) );
                REQUIRE( part->animationSpeed() == 7.f );
                REQUIRE( part->timeOffset() == 10.f );
                scene.stop();
                CHECK( root->animationSpeed() == 3.f );
                CHECK( part->animationSpeed() == 3.f );
                CHECK( part->timeOffset() == 0.f );
                CHECK( other->timeOffset() == 0.25f );
                scene._script.reset();
            }

            SECTION( "A persistent part that joins the running scene keeps its settings" )
            {
                AnimationComponent* const late = AddAnimatedPart( *root->parentSGN(), part->animator(), "Hand" );
                SceneGraphNode* const added = late->parentSGN();
                AnimationComponent saved{ nullptr, scene.context() };
                saved.animationSpeed( 2.5f );
                saved.timeOffset( 0.75f );
                saved.playAnimations( false );
                saved.playInReverse( true );
                XML::Document document{};
                saved.saveToXML( document.root() );
                late->loadFromXML( document.root() );
                SECTION( "Stop before the first tick" )
                {
                    CHECK( late->animationSpeed() == 2.5f );
                }
                SECTION( "The script writes before the first tick" )
                {
                    REQUIRE( script.registerFunction( "finish", checkOriginal ) );
                    REQUIRE( bindings.evaluateBody( script ) );
                    REQUIRE( late->animationSpeed() == 2.f );
                }
                scene.stop();
                REQUIRE( graph.findNode( "Hand" ) == added );
                CHECK( late->animationSpeed() == 2.5f );
                CHECK( late->timeOffset() == 0.75f );
                CHECK_FALSE( late->playAnimations() );
                CHECK( late->playInReverse() );
                scene.beginSimulation();
                AnimationSystem* const animation = ecs.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>();
                REQUIRE( animation != nullptr );
                animation->PreUpdate( 16.f );
                CHECK( late->animationSpeed() == 2.5f );
                CHECK( late->timeOffset() == 0.75f );
            }

            SECTION( "A rejected body leaves the actor alone" )
            {
                REQUIRE_FALSE( bindings.evaluateBody( script ) );
                checkOriginal();
            }

            SECTION( "Stop discards playback changes made by the script" )
            {
                REQUIRE( script.registerFunction( "finish", checkOriginal ) );
                REQUIRE( bindings.evaluateBody( script ) );
                REQUIRE( part->animationIndex() == 1u );
                for ( const AnimationComponent* component : { root, part, other } )
                {
                    CHECK_FALSE( component->playAnimations() );
                    CHECK( component->animationSpeed() == 2.f );
                    CHECK( component->playInReverse() );
                    CHECK( component->timeOffset() == 0.5f );
                }

                scene.stop();
                checkOriginal();
                CHECK_FALSE( Attorney::AnimationSystemTestAccess::TakeChange( *part ) );

                AnimationSystem* const animation = ecs.ecsEngine().GetSystemManager()->GetSystem<AnimationSystem>();
                REQUIRE( animation != nullptr );
                animation->PreUpdate( 16.f );
                animation->Update( 16.f );
                checkOriginal();
                CHECK( part->parentTimeStamp() == 0.0 );
                CHECK( other->parentTimeStamp() == 24.0 );
            }
        } );
    }

    TEST_CASE( "A part that receives its animator after Play keeps its inherited settings on Stop", "[animation][simulation_reset]" )
    {
        WithAnimatedCharacter( []( PlaybackScene& scene, AnimationComponent* root, AnimationComponent* part, AnimationComponent* )
        {
            AnimationComponent* const late = AddAnimatedPart( *root->parentSGN(), nullptr, "Hand" );
            AnimationComponent* const standalone = AddAnimatedPart( *scene.sceneGraph()->getRoot(), nullptr, "Standalone" );
            standalone->animationSpeed( 2.f );
            scene.beginSimulation();
            AnimationComponent::SetCharacterSpeed( standalone->parentSGN(), 6.f );
            standalone->setAnimator( part->animator() );
            late->setAnimator( part->animator() );
            AnimationSystem* const animation = scene.sceneGraph()->GetECSEngine().GetSystemManager()->GetSystem<AnimationSystem>();
            REQUIRE( animation != nullptr );
            animation->PreUpdate( 16.f );
            REQUIRE( late->animationSpeed() == 1.5f );
            REQUIRE( late->timeOffset() == 0.25f );
            AnimationComponent::SetCharacterSpeed( root->parentSGN(), 8.f );
            scene.stop();
            CHECK( late->animationSpeed() == 1.5f );
            CHECK( late->timeOffset() == 0.25f );
            CHECK( standalone->animationSpeed() == 2.f );
        } );
    }

    TEST_CASE( "Only paused playback edits change the defaults restored by Stop", "[animation][editor][undo][simulation_reset]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithAnimatedCharacter( []( PlaybackScene& scene, AnimationComponent* root, AnimationComponent* part, AnimationComponent* other )
        {
            Editor& editor = scene.context().editor();
            scene.beginSimulation();
            EditorTestAccess::SetSimulationState( editor, SimulationState::PLAYING );
            AnimationComponent::SetCharacterSpeed( root->parentSGN(), 8.f );
            AnimationComponent::SetCharacterTimeOffset( root->parentSGN(), 10.f );

            auto& fields = root->editorComponent().fields();
            const auto speed = std::ranges::find_if( fields, []( const EditorComponentField& field )
            {
                return field._name == "Animation Speed";
            } );
            REQUIRE( speed != fields.end() );
            const F32 before = root->animationSpeed();
            const F32 after = 3.f;
            const auto checkStopped = [&]( const F32 expectedRoot, const F32 expectedPart )
            {
                scene.stop();
                const auto check = [&]()
                {
                    CHECK( root->animationSpeed() == expectedRoot );
                    CHECK( other->animationSpeed() == expectedRoot );
                    CHECK( part->animationSpeed() == expectedPart );
                    CHECK( root->timeOffset() == 0.25f );
                    CHECK( part->timeOffset() == 0.f );
                };
                check();
                scene.beginSimulation();
                check();
            };

            SECTION( "A change while playing is transient" )
            {
                speed->set( after );
                checkStopped( 1.5f, 1.f );
            }
            SECTION( "A part added while paused inherits authored settings after a script changed the root" )
            {
                EditorTestAccess::SetSimulationState( editor, SimulationState::PAUSED );
                AnimationComponent* const late = AddAnimatedPart( *root->parentSGN(), part->animator(), "Hand" );
                ECS::ECSEngine& engine = scene.sceneGraph()->GetECSEngine();
                engine.OnFrameStart();
                AnimationSystem* const animation = engine.GetSystemManager()->GetSystem<AnimationSystem>();
                REQUIRE( animation != nullptr );
                animation->PreUpdate( 16.f );
                CHECK( late->animationSpeed() == 1.5f );
                CHECK( late->timeOffset() == 0.25f );
                speed->set( after );
                checkStopped( after, after );
                CHECK( late->animationSpeed() == after );
                CHECK( late->timeOffset() == 0.25f );
            }
            SECTION( "Undo while paused remembers distinct part speeds from an edit before Play" )
            {
                scene.stop();
                EditorTestAccess::SetSimulationState( editor, SimulationState::STOPPED );
                const F32 original = root->animationSpeed();
                const auto edit = speed->_undoDataSetterFactory( &original, &after );
                edit( &after );
                scene.beginSimulation();
                EditorTestAccess::SetSimulationState( editor, SimulationState::PAUSED );
                edit( &original );
                checkStopped( 1.5f, 1.f );
            }
            SECTION( "Choosing a clip while paused" )
            {
                auto& partFields = part->editorComponent().fields();
                const auto clip = std::ranges::find_if( partFields, []( const EditorComponentField& field )
                {
                    return field._name == "Animation";
                } );
                REQUIRE( clip != partFields.end() );
                SECTION( "A different clip survives Stop without rebasing the scripted speed" )
                {
                    EditorTestAccess::SetSimulationState( editor, SimulationState::PAUSED );
                    clip->set( 1u );
                    checkStopped( 1.5f, 1.f );
                    CHECK( part->animationIndex() == 1u );
                    CHECK( other->animationIndex() == 1u );
                }
                SECTION( "Reselecting the scripted clip leaves mixed siblings and the saved clips alone" )
                {
                    SceneScriptBindings bindings( scene.sceneGraph().get() );
                    Script script( R"(assert(playAnimation(findNode("Actor"), "greybox_clip_1")))" );
                    REQUIRE( bindings.registerWith( script ) );
                    REQUIRE( bindings.evaluateBody( script ) );
                    REQUIRE( other->playAnimation( 0u ) );
                    REQUIRE( part->applyAnimationChangeToAllMeshes() );
                    REQUIRE( clip->get<U32>() == 1u );
                    EditorTestAccess::SetSimulationState( editor, SimulationState::PAUSED );
                    clip->set( 1u );
                    CHECK( other->animationIndex() == 0u );
                    checkStopped( 1.5f, 1.f );
                    CHECK( part->animationIndex() == 0u );
                    CHECK( other->animationIndex() == 0u );
                }
                CHECK( part->playInReverse() );
                CHECK_FALSE( other->playInReverse() );
            }
            SECTION( "The edit, undo and redo each survive Stop and the next Play" )
            {
                EditorTestAccess::SetSimulationState( editor, SimulationState::PAUSED );
                const auto edit = speed->_undoDataSetterFactory( &before, &after );
                edit( &after );
                checkStopped( after, after );
                edit( &before );
                checkStopped( 1.5f, 1.f );
                edit( &after );
                checkStopped( after, after );
            }
            SECTION( "Undo within a run restores the live speed and its separate default" )
            {
                EditorTestAccess::SetSimulationState( editor, SimulationState::PAUSED );
                const auto edit = speed->_undoDataSetterFactory( &before, &after );
                edit( &after );
                edit( &before );
                CHECK( part->animationSpeed() == 8.f );
                checkStopped( 1.5f, 1.f );
            }
        } );
    }

    TEST_CASE( "Undo restores each part's playback settings", "[animation][editor][undo]" )
    {
        WithAnimatedCharacter( []( PlaybackScene& scene, AnimationComponent* root, AnimationComponent* part, AnimationComponent* other )
        {
            scene.beginSimulation();
            part->animationSpeed( 0.f );

            const auto checkEdit = [root, part, other]<typename T>( const char* const name, const T value, const T originalPart, const auto& read )
            {
                auto& fields = root->editorComponent().fields();
                const auto field = std::ranges::find_if( fields, [name]( const EditorComponentField& candidate )
                {
                    return candidate._name == name;
                } );
                REQUIRE( field != fields.end() );
                REQUIRE( field->_undoDataSetterFactory );
                const T original = read( *root );
                const auto edit = field->_undoDataSetterFactory( &original, &value );
                if constexpr ( std::is_same_v<T, bool> )
                {
                    field->set( value );
                }
                else
                {
                    REQUIRE( field->_captureBeforeEdit );
                    const F32 preview = value * 0.5f;
                    edit( &preview );
                    edit( &value );
                }
                field->_onUndoRedo( name );

                CHECK( read( *root ) == value );
                CHECK( read( *part ) == value );
                CHECK( read( *other ) == value );

                UndoManager history{ 3u };
                UndoEntry<T> entry{};
                entry._ownerGUID    = field->_undoOwnerGUID;
                entry._name         = name;
                entry._oldVal       = original;
                entry._newVal       = value;
                entry._onChangedCbk = field->_onUndoRedo;
                entry._dataSetter   = [edit]( const T& input ) { edit( &input ); };
                history.registerUndoEntry( entry );

                SceneGraphNode* const replaced = other->parentSGN();
                replaced->RemoveComponents( to_base( ComponentType::ANIMATION ) );
                replaced->AddComponents( to_base( ComponentType::ANIMATION ), false );
                AnimationComponent* const replacement = replaced->get<AnimationComponent>();
                REQUIRE( replacement != nullptr );
                replacement->animationSpeed( 7.f );
                const T untouched = read( *replacement );

                REQUIRE( history.Undo() );
                CHECK( read( *root ) == original );
                CHECK( read( *part ) == originalPart );
                CHECK( read( *replacement ) == untouched );
                REQUIRE( history.Redo() );
                CHECK( read( *root ) == value );
                CHECK( read( *part ) == value );
                CHECK( read( *replacement ) == untouched );
                history.removeEntriesForOwner( entry._ownerGUID );
                CHECK_FALSE( history.Undo() );
            };

            SECTION( "Playing" )
            {
                checkEdit( "Play Animations", false, false, []( const AnimationComponent& component ) { return component.playAnimations(); } );
            }
            SECTION( "Direction" )
            {
                checkEdit( "Play Animations In Reverse", true, true, []( const AnimationComponent& component ) { return component.playInReverse(); } );
            }
            SECTION( "Speed" )
            {
                checkEdit( "Animation Speed", 3.f, 0.f, []( const AnimationComponent& component ) { return component.animationSpeed(); } );
            }
            SECTION( "Offset" )
            {
                checkEdit( "Time Offset", 4.f, 0.f, []( const AnimationComponent& component ) { return component.timeOffset(); } );
            }
        } );
    }

    TEST_CASE( "A scene script reads back the heat haze strength it will use", "[scripting][heat_haze]" )
    {
        WithProject( []( PlatformContext& context, Project& project )
        {
            Scene scene{ context, project, SceneEntry{ ._name = "HeatHazeScriptTest" } };
            SceneGraph& graph = *scene.sceneGraph();
            graph.load();
            SCOPE_EXIT
            {
                graph.unload();
            };

            SceneGraphNodeDescriptor descriptor{};
            descriptor._name          = "Haze";
            descriptor._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "Haze" } ) );
            descriptor._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::HEAT_HAZE );
            const HeatHazeComponent& haze = *graph.getRoot()->addChildNode( descriptor )->get<HeatHazeComponent>();

            std::vector<F32> read;
            SceneScriptBindings bindings( &graph );
            Script script( R"(
                local haze = findNode("Haze")
                setHeatHazeStrength(haze, 1000)
                report(getHeatHazeStrength(haze))
                setHeatHazeStrength(haze, 0 / 0)
                report(getHeatHazeStrength(haze))
            )" );
            REQUIRE( bindings.registerWith( script ) );
            const auto report = [&read, &haze, initial = haze.settings().strength()]( const F32 value )
            {
                read.push_back( value );
                CHECK( haze.settings().strength() == initial ); // Staged until the body succeeds
            };
            REQUIRE( script.registerFunction( "report", report ) );
            REQUIRE( bindings.evaluateBody( script ) );
            CHECK( read == std::vector<F32>{ Config::HeatHaze::MAX_STRENGTH, Config::HeatHaze::MAX_STRENGTH } );
            CHECK( haze.settings().strength() == Config::HeatHaze::MAX_STRENGTH );
        } );
    }

    TEST_CASE( "The saved state holds what the editor gave a node, not where the game moved it", "[editor][scene_save][transform_edit]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp  = { 0u };
            const NodePath crate = { 1u };
            TestNode description{ "ROOT", 0, false, { { "Lamp" }, { "Crate" } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );
            files.open( scene );

            Editor& editor = context.editor();
            SceneGraphNode& node = scene.node( lamp );
            TransformComponent& transform = *node.get<TransformComponent>();
            const TransformValues authored = TransformComponentTestAccess::PendingLocalValues( transform );
            const auto playTo = [&editor, &transform]( const F32 x )
            {
                editor.setSimulationState( SimulationState::PLAYING );
                transform.setPosition( x, 0.f, 0.f );
                editor.setSimulationState( SimulationState::PAUSED );
            };

            playTo( 7.f );
            transform.setScale( 2.f );
            EditorTestAccess::OnTransformEdited( editor, node, TransformType::SCALE );
            playTo( 8.f );

            TransformValues expected = authored;
            bool hasNewParent = false;
            SECTION( "The scale was edited after the node had moved" )
            {
                expected._scale = float3{ 2.f };
            }

            SECTION( "The edit was undone" )
            {
                transform.setScale( 1.f );
                EditorTestAccess::OnTransformRestored( editor, node, TransformType::SCALE, { ._default = authored, ._edit = authored } );
            }

            SECTION( "The node got another parent" )
            {
                SceneGraphNode& parent = scene.node( crate );
                parent.get<TransformComponent>()->setPosition( 3.f, 0.f, 0.f );
                EditorTestAccess::OnTransformEdited( editor, parent, TransformType::TRANSLATION );
                node.setParent( &parent, false, true );
                expected._scale = float3{ 2.f };
                expected._translation.x -= 3.f;
                description = TestNode{ "ROOT", 0, false, { { "Crate", 0, false, { { "Lamp" } } } } };
                hasNewParent = true;
            }

            const ByteBuffer state = scene.save();
            TestScene nextScene{ context, project, description };
            nextScene.load( state );
            SceneGraphNode& nextNode = hasNewParent ? nextScene.node( { 0u, 0u } ) : nextScene.node( lamp );
            CHECK( TransformComponentTestAccess::PendingLocalValues( *nextNode.get<TransformComponent>() ) == expected );
        } );
    }

    TEST_CASE( "A new parent leaves an edited node in its place in the saved state", "[editor][scene_save][transform_edit]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp  = { 0u };
            const NodePath crate = { 1u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" }, { "Crate" } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );
            files.open( scene );

            Editor& editor = context.editor();
            SceneGraphNode& node = scene.node( lamp );
            SECTION( "The game has not started" )
            {
                node.get<TransformComponent>()->setPosition( 7.f, 0.f, 0.f );
                EditorTestAccess::OnTransformEdited( editor, node, TransformType::TRANSLATION );
                REQUIRE_FALSE( scene.scene().simulationBaseline().active() );
            }

            SECTION( "The edit came from the last game save, and the game is paused" )
            {
                TestScene lastScene{ context, project, description };
                REQUIRE( files.save( lastScene ) );
                lastScene.edit( lamp, 7 );
                const ByteBuffer lastState = lastScene.save();

                files.open( scene );
                editor.setSimulationState( SimulationState::PLAYING );
                editor.setSimulationState( SimulationState::PAUSED );
                REQUIRE( scene.scene().simulationBaseline().active() );
                scene.load( lastState );
                REQUIRE( scene.state( lamp ) == 7 );
            }

            SceneGraphNode& parent = scene.node( crate );
            parent.get<TransformComponent>()->setPosition( 3.f, 0.f, 0.f );
            EditorTestAccess::OnTransformEdited( editor, parent, TransformType::TRANSLATION );
            node.setParent( &parent, false, true );

            const ByteBuffer state = scene.save();
            TestScene nextScene{ context, project, { "ROOT", 0, false, { { "Crate", 0, false, { { "Lamp" } } } } } };
            nextScene.load( state );
            CHECK( nextScene.state( { 0u, 0u } ) == 4 );
        } );
    }

    TEST_CASE( "An edit from the last game save stays in the saved state", "[editor][scene_save][transform_edit]" )
    {
        if constexpr ( !Config::Build::ENABLE_EDITOR )
        {
            SKIP( "Requires an editor build" );
        }
        WithProject( []( PlatformContext& context, Project& project )
        {
            const NodePath lamp  = { 0u };
            const NodePath crate = { 1u };
            const TestNode description{ "ROOT", 0, false, { { "Lamp" }, { "Crate" } } };

            SceneFiles files{ context, project };
            TestScene scene{ context, project, description };
            REQUIRE( files.save( scene ) );
            TestScene lastScene{ context, project, description };
            REQUIRE( files.save( lastScene ) );
            lastScene.edit( lamp, 4 );
            lastScene.edit( crate, 10 );
            const ByteBuffer lastState = lastScene.save();

            files.open( scene );
            files.loadNode( scene, lamp );
            Editor& editor = context.editor();
            editor.setSimulationState( SimulationState::PLAYING );
            editor.setSimulationState( SimulationState::PAUSED );
            REQUIRE( scene.scene().simulationBaseline().active() );
            scene.load( lastState );
            REQUIRE( scene.state( lamp ) == 4 );
            REQUIRE( scene.state( crate ) == 10 );

            SceneGraphNode& node = scene.node( lamp );
            TransformComponent& transform = *node.get<TransformComponent>();
            const auto defaultState = [&scene, &node]() { return to_I32( scene.scene().simulationDefaultTransform( node )._translation.x ); };

            SECTION( "A later edit is undone" )
            {
                const AuthoredTransform before = EditorTestAccess::GetAuthoredTransform( editor, node );
                transform.setPosition( 5.f, 0.f, 0.f );
                EditorTestAccess::OnTransformEdited( editor, node, TransformType::TRANSLATION );
                const AuthoredTransform after = EditorTestAccess::GetAuthoredTransform( editor, node );
                REQUIRE( defaultState() == 5 );

                transform.setPosition( 4.f, 0.f, 0.f );
                EditorTestAccess::OnTransformRestored( editor, node, TransformType::TRANSLATION, before );
                CHECK( defaultState() == 0 );
                TestScene undone{ context, project, description };
                undone.load( scene.save() );
                CHECK( undone.state( lamp ) == 4 );

                transform.setPosition( 5.f, 0.f, 0.f );
                EditorTestAccess::OnTransformRestored( editor, node, TransformType::TRANSLATION, after );
                CHECK( defaultState() == 5 );
                TestScene redone{ context, project, description };
                redone.load( scene.save() );
                CHECK( redone.state( lamp ) == 5 );
            }

            SECTION( "The scene file gets the default" )
            {
                REQUIRE( files.save( scene ) );
                const ByteBuffer state = scene.save();
                TestScene nextScene{ context, project, description };
                files.loadNode( nextScene, lamp );
                CHECK( nextScene.state( lamp ) == 0 );
                nextScene.load( state );
                CHECK( nextScene.state( lamp ) == 4 );
            }

            SECTION( "The node gets a parent that was edited too" )
            {
                node.setParent( &scene.node( crate ), false, true );
                CHECK( defaultState() == 0 );
                TestScene nextScene{ context, project, { "ROOT", 0, false, { { "Crate", 0, false, { { "Lamp" } } } } } };
                nextScene.load( scene.save() );
                CHECK( nextScene.state( { 0u } ) == 10 );
                CHECK( nextScene.state( { 0u, 0u } ) == -6 );
            }

            SECTION( "The node stays where it is if its place under the new parent is unknown" )
            {
                SceneGraphNode& parent = scene.node( crate );
                TransformComponent& parentTransform = *parent.get<TransformComponent>();
                TransformValues flat{};
                flat._scale.x = 0.f;
                const bool isDefaultFlat = GENERATE( false, true );
                CAPTURE( isDefaultFlat );
                if ( isDefaultFlat )
                {
                    scene.scene().rebaseSimulationDefault( parent, to_base( TransformType::SCALE ), flat );
                }
                else
                {
                    TransformComponentTestAccess::Edit( parentTransform, flat );
                }
                // The game has changed both nodes since
                parentTransform.setScale( 1.f );
                transform.setPosition( 9.f, 0.f, 0.f );

                node.setParent( &parent, false, true );
                CHECK( node.parent() == &scene.node( {} ) );
                CHECK( defaultState() == 0 );
                TestScene nextScene{ context, project, description };
                nextScene.load( scene.save() );
                CHECK( nextScene.state( lamp ) == 4 );
            }
        } );
    }
}
