// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/RenderingComponent.h"
#include "Geometry/Shapes/Headers/SubMesh.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneStateCache.h"
#include "Managers/Headers/ProjectManager.h"
#include "Managers/Headers/RenderPassManager.h"
#include "Scenes/Headers/Scene.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Engine/TransformTestHelpers.h"
#include "Utility/Headers/XMLNode.h"

namespace Divide
{
    namespace
    {
        using Attorney::TransformComponentTestAccess;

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

            [[nodiscard]] I32 state( const NodePath path )
            {
                const SceneGraphNode* node = graph().getRoot();
                for ( const size_t index : path )
                {
                    REQUIRE( index < node->getChildren()._data.size() );
                    node = node->getChildren()._data[index];
                }
                return to_I32( TransformComponentTestAccess::PendingLocalValues( *node->get<TransformComponent>() )._translation.x );
            }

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

            Project project{ *kernel.projectManager(), ProjectID{ ._name = "SceneStateCacheTest" } };
            body( context, project );
        }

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
                                                                                       { "Casts Shadows", RenderOptions::CAST_SHADOWS } } ) );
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

            SECTION( "Nodes added later" )
            {
                nodes[0]->toggleRenderOption( option, false, false );
                CHECK( addNode( *bone, "Shoe", true )->get<RenderingComponent>()->renderOptionEnabled( option ) );
                CHECK_FALSE( addNode( *grass, "Tree", true )->get<RenderingComponent>()->renderOptionEnabled( option ) );
            }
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
}
