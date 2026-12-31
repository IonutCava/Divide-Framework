// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "AI/Headers/AIManager.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMesh.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshConfig.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshConfigParser.h"
#include "AI/PathFinding/NavMeshes/Headers/NavMeshAtomicFile.h"
#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/TaskPool.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/NavigationComponent.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Graphs/Headers/SceneGraphNode.h"
#include "Managers/Headers/ProjectManager.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Scenes/Headers/Scene.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"

#include <cstdio>
#include <limits>
#include <string>

namespace Divide
{
    namespace
    {
        std::filesystem::path MakeTempDir( const char* name )
        {
            const std::filesystem::path dir = getTemporaryDirectory().fileSystemPath() / name;
            const FileError removeError = removeDirectory( ResourcePath{ dir } );
            DIVIDE_UNUSED( removeError );
            const FileError createError = createDirectory( ResourcePath{ dir } );
            DIVIDE_UNUSED( createError );
            return dir;
        }

        std::string ReadAll( const std::filesystem::path& path )
        {
            std::string result;
            if ( FILE* file = std::fopen( path.string().c_str(), "rb" ) )
            {
                char buffer[64];
                size_t read = 0u;
                while ( (read = std::fread( buffer, 1u, sizeof buffer, file )) > 0u )
                {
                    result.append( buffer, read );
                }
                std::fclose( file );
            }
            return result;
        }

        bool HasTemporaryFile( const std::filesystem::path& target )
        {
            const std::string prefix = target.filename().string() + ".tmp.";
            vector<DirectoryEntry> entries;
            REQUIRE( listDirectory( ResourcePath{ target.parent_path() }, false, entries ) == FileError::NONE );
            for ( const DirectoryEntry& entry : entries )
            {
                if ( entry._path.fileSystemPath().string().starts_with( prefix ) )
                {
                    return true;
                }
            }
            return false;
        }

        using AgentRadius = AI::AIEntity::PresetAgentRadius;
        constexpr AgentRadius REQUEST_RADIUS = AgentRadius::AGENT_RADIUS_SMALL;
        constexpr AgentRadius OTHER_RADIUS   = AgentRadius::AGENT_RADIUS_LARGE;

        /// A slab that stands in for a terrain. The test decides when it has loaded
        class RequestGround final : public SceneNode
        {
          public:
            static constexpr U32 COMPONENTS = to_base( ComponentType::TRANSFORM ) |
                                              to_base( ComponentType::BOUNDS ) |
                                              to_base( ComponentType::NAVIGATION );

            RequestGround()
                : SceneNode( ResourceDescriptorBase{ "NavMeshRequestGround" }, SceneNodeType::TYPE_TERRAIN, COMPONENTS )
            {
                setBounds( BoundingBox{ float3{ -8.f, -0.5f, -8.f }, float3{ 8.f, 0.5f, 8.f } } );
                setState( ResourceState::RES_LOADING );
            }

            void finishLoading()
            {
                setState( ResourceState::RES_LOADED );
            }
        };

        class RequestScene final : public Scene
        {
          public:
            RequestScene( PlatformContext& context, Project& project )
                : Scene( context, project, SceneEntry{ ._name = "NavMeshRequest" } )
            {
                sceneGraph()->load();
            }

            ~RequestScene() override
            {
                aiManager()->destroy();
                sceneGraph()->unload();
            }

            void addGround( RequestGround& groundInOut )
            {
                SceneGraphNodeDescriptor descriptor{};
                descriptor._name          = "Ground";
                descriptor._nodeHandle    = { ._handle  = { ._generation = 0u, ._index = 0u },
                                              ._nodePtr = &groundInOut,
                                              ._type    = groundInOut.type(),
                                              ._deleter = [](){} };
                descriptor._componentMask = RequestGround::COMPONENTS;
                descriptor._usageContext  = NodeUsageContext::NODE_STATIC;
                const SceneGraphNode* node = sceneGraph()->getRoot()->addChildNode( descriptor );
                REQUIRE( node != nullptr );
                using NavigationContext = NavigationComponent::NavigationContext;
                node->get<NavigationComponent>()->navigationContext( NavigationContext::NODE_OBSTACLE );
            }

            void finishLoading()
            {
                loadComplete( true );
            }

            void tick( const U32 count )
            {
                for ( U32 i = 0u; i < count; ++i )
                {
                    sceneGraph()->GetECSEngine().OnFrameStart();
                    sceneGraph()->sceneUpdate( FIXED_UPDATE_RATE_US, *state() );
                    aiManager()->update( FIXED_UPDATE_RATE_US );
                }
            }

            /// Waits for the background build and applies its result
            void finishBuild()
            {
                context().taskPool( TaskPoolType::HIGH_PRIORITY ).waitForAllTasks( true );
            }

            [[nodiscard]] AI::NavMeshStatus status( const AgentRadius radius = REQUEST_RADIUS ) const
            {
                return aiManager()->navMeshStatus( radius );
            }
        };

        /// Runs body( scene ) with an empty scene that is still loading and a temporary folder for the mesh files
        template<typename Body>
        void WithRequestScene( Body&& body )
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
            TaskPool& builder = context.taskPool( TaskPoolType::HIGH_PRIORITY );
            REQUIRE( builder.init( 2u ) );
            SCOPE_EXIT
            {
                builder.shutdown();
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

            const ResourcePath projects = Paths::g_projectsLocation;
            const ResourcePath cache    = Paths::g_cacheLocation;
            const ResourcePath folder{ MakeTempDir( "divide_navmesh_request" ) };
            Paths::g_projectsLocation = folder / "Projects";
            Paths::g_cacheLocation    = folder / "Cache";
            SCOPE_EXIT
            {
                Paths::g_projectsLocation = projects;
                Paths::g_cacheLocation    = cache;
                const FileError removeError = removeDirectory( folder );
                DIVIDE_UNUSED( removeError );
            };

            using ManagerAccess = Attorney::ProjectManagerTestAccess;
            ProjectManager& manager = *kernel.projectManager();
            ManagerAccess::CreateRecast( manager );
            const ProjectID projectID{ ._name = "NavMeshRequestTest" };
            ManagerAccess::SetProject( manager, std::make_unique<Project>( manager, projectID ) );
            SCOPE_EXIT
            {
                ManagerAccess::SetProject( manager, nullptr );
            };

            RequestScene scene{ context, *manager.activeProject() };
            ManagerAccess::SetActiveScene( manager, scene );
            body( scene );
        }
    }

    TEST_CASE( "NavigationMeshConfig rejects invalid cell dimensions and keeps defaults", "[ai][navmesh]" )
    {
        using AI::NavigationMeshConfig;

        const NavigationMeshConfig defaults{};
        const F32 invalidValues[] = { 0.f,
                                      -1.f,
                                      std::numeric_limits<F32>::quiet_NaN(),
                                      std::numeric_limits<F32>::infinity(),
                                      -std::numeric_limits<F32>::infinity() };

        for ( const F32 value : invalidValues )
        {
            NavigationMeshConfig config{};
            CHECK_FALSE( config.setCellSize( value ) );
            CHECK_FALSE( config.setCellHeight( value ) );
            CHECK( config.getCellSize() == defaults.getCellSize() );
            CHECK( config.getCellHeight() == defaults.getCellHeight() );
            CHECK( config.base_getWalkableHeight() == defaults.base_getWalkableHeight() );
            CHECK( config.base_getWalkableRadius() == defaults.base_getWalkableRadius() );
        }

        NavigationMeshConfig config{};
        CHECK( config.setCellSize( 0.5f ) );
        CHECK( config.setCellHeight( 0.25f ) );
        CHECK( config.getCellSize() == 0.5f );
        CHECK( config.getCellHeight() == 0.25f );
    }

    TEST_CASE( "NavigationMeshConfig parser rejects trailing input and unsafe limits", "[ai][navmesh]" )
    {
        F32 cellSize = 0.f;
        CHECK( AI::NavigationMeshConfigParser::TryParseFloat( "0.25  ", cellSize ) );
        CHECK( cellSize == 0.25f );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseFloat( "0.25oops", cellSize ) );

        I32 tileSize = 0;
        CHECK( AI::NavigationMeshConfigParser::TryParseInt( "48\t", tileSize ) );
        CHECK( tileSize == 48 );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseInt( "48px", tileSize ) );

        I32 size = 0;
        CHECK( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "25.0  ", size ) );
        CHECK( size == 25 );
        CHECK( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "-3", size ) );
        CHECK( size == -3 );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "25.5", size ) );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "25.0px", size ) );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "2147483648.0", size ) );
        CHECK_FALSE( AI::NavigationMeshConfigParser::TryParseIntegralDecimal( "nan", size ) );

        AI::NavigationMeshConfig config{};
        const AI::NavigationMeshConfig defaults{};
        config.setRegionMinSize( AI::NavigationMeshConfig::MAX_REGION_SIZE + 1 );
        config.setRegionMergeSize( AI::NavigationMeshConfig::MAX_REGION_SIZE + 1 );
        CHECK( config.getRegionMinSize() == defaults.getRegionMinSize() );
        CHECK( config.getRegionMergeSize() == defaults.getRegionMergeSize() );
        CHECK( config.base_getMinRegionArea() == defaults.base_getMinRegionArea() );
        CHECK( config.base_getMergeRegionArea() == defaults.base_getMergeRegionArea() );

        config.setAgentMaxSlope( 90.f );
        CHECK( config.getAgentMaxSlope() == defaults.getAgentMaxSlope() );
        config.setAgentMaxSlope( 0.f );
        CHECK( config.getAgentMaxSlope() == 0.f );
        config.setAgentMaxSlope( -1.f );
        CHECK( config.getAgentMaxSlope() == 0.f );
        config.setTileSize( 17 );
        CHECK( config.getTileSize() == defaults.getTileSize() );
    }

    TEST_CASE( "Navigation triangle classification retains walkable obstacle tops", "[ai][navmesh]" )
    {
        using namespace AI::Navigation;
        const F32 vertices[] = {
            0.f, 0.f, 0.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f,
            2.f, 0.f, 0.f, 2.f, 0.f, 1.f, 3.f, 1.f, 0.f
        };
        const I32 triangles[] = { 0, 1, 2, 3, 4, 5 };
        const SamplePolyAreas types[] = { SamplePolyAreas::SAMPLE_AREA_OBSTACLE, SamplePolyAreas::SAMPLE_AREA_OBSTACLE };
        U8 areas[2]{};
        rcContext context;
        MarkNavigationTriangles( &context, 0.f, vertices, 6, triangles, 2, types, areas );
        CHECK( areas[0] == to_U8( to_base( SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) + 1u ) );
        CHECK( areas[1] == RC_NULL_AREA );

        areas[0] = areas[1] = RC_NULL_AREA;
        MarkNavigationTriangles( &context, 60.f, vertices, 6, triangles, 2, types, areas );
        CHECK( areas[0] == to_U8( to_base( SamplePolyAreas::SAMPLE_POLYAREA_GROUND ) + 1u ) );
        CHECK( areas[1] == areas[0] );
    }

    TEST_CASE( "WriteFileAtomically replaces the target only after a complete write", "[ai][navmesh]" )
    {
        const std::filesystem::path dir = MakeTempDir( "divide_navmesh_atomic_write" );
        const std::filesystem::path target = dir / "mesh.nm";

        const auto writeText = []( const char* text )
        {
            return [text]( FILE* file ) { return std::fputs( text, file ) >= 0; };
        };

        REQUIRE( AI::Navigation::WriteFileAtomically( ResourcePath{ target }, writeText( "first" ) ) );
        CHECK( ReadAll( target ) == "first" );

        // A failing writer must preserve the previous contents and leave no temporary file behind
        CHECK_FALSE( AI::Navigation::WriteFileAtomically( ResourcePath{ target }, []( FILE* file )
        {
            std::fputs( "partial", file );
            return false;
        } ) );
        CHECK( ReadAll( target ) == "first" );

        CHECK_FALSE( HasTemporaryFile( target ) );

        REQUIRE( AI::Navigation::WriteFileAtomically( ResourcePath{ target }, writeText( "second" ) ) );
        CHECK( ReadAll( target ) == "second" );
        CHECK_FALSE( HasTemporaryFile( target ) );

        // Missing directory: nothing to write into, no file created
        CHECK_FALSE( AI::Navigation::WriteFileAtomically( ResourcePath{ dir / "missing" / "mesh.nm" }, writeText( "x" ) ) );

        const FileError removeError = removeDirectory( ResourcePath{ dir } );
        DIVIDE_UNUSED( removeError );
    }

    TEST_CASE( "A requested navigation mesh is built once the scene, its terrain and its bounds are ready", "[ai][navmesh]" )
    {
        // The ground outlives the scene that holds it
        RequestGround ground;
        WithRequestScene( [&ground]( RequestScene& scene )
        {
            AI::AIManager& manager = *scene.aiManager();
            scene.addGround( ground );
            CHECK( scene.status() == AI::NavMeshStatus::NONE );

            REQUIRE( manager.requestNavMesh( REQUEST_RADIUS ) );
            scene.tick( 3u );
            CHECK( scene.status() == AI::NavMeshStatus::WAITING );

            scene.finishLoading();
            scene.tick( 3u );
            CHECK( scene.status() == AI::NavMeshStatus::WAITING );

            ground.finishLoading();
            scene.tick( 1u );
            CHECK( scene.status() == AI::NavMeshStatus::WAITING );
            scene.tick( 1u );
            CHECK( scene.status() == AI::NavMeshStatus::BUILDING );
            CHECK_FALSE( manager.requestNavMesh( REQUEST_RADIUS ) );

            scene.finishBuild();
            CHECK( scene.status() == AI::NavMeshStatus::READY );
            const AI::Navigation::NavigationMesh* mesh = manager.getNavMesh( REQUEST_RADIUS );
            REQUIRE( mesh != nullptr );
            CHECK( mesh->isComplete() );

            // The mesh stays in use while the next one is built
            REQUIRE( manager.requestNavMesh( REQUEST_RADIUS ) );
            scene.tick( 2u );
            CHECK( scene.status() == AI::NavMeshStatus::BUILDING );
            CHECK( manager.getNavMesh( REQUEST_RADIUS ) == mesh );
            CHECK( mesh->isComplete() );
            scene.finishBuild();
            CHECK( scene.status() == AI::NavMeshStatus::READY );
            CHECK( manager.getNavMesh( REQUEST_RADIUS ) != mesh );
        } );
    }

    TEST_CASE( "Repeated navigation mesh requests do not delay each other", "[ai][navmesh]" )
    {
        RequestGround ground;
        ground.finishLoading();
        WithRequestScene( [&ground]( RequestScene& scene )
        {
            AI::AIManager& manager = *scene.aiManager();
            scene.addGround( ground );
            scene.finishLoading();

            SECTION( "Both radii are requested before every update" )
            {
                for ( U32 i = 0u; i < 2u; ++i )
                {
                    CHECK( manager.requestNavMesh( REQUEST_RADIUS ) );
                    CHECK( manager.requestNavMesh( OTHER_RADIUS ) );
                    scene.tick( 1u );
                }
                CHECK( scene.status( REQUEST_RADIUS ) == AI::NavMeshStatus::BUILDING );
                CHECK( scene.status( OTHER_RADIUS ) == AI::NavMeshStatus::BUILDING );
            }
            SECTION( "The second radius is requested later" )
            {
                CHECK( manager.requestNavMesh( REQUEST_RADIUS ) );
                scene.tick( 1u );
                CHECK( manager.requestNavMesh( OTHER_RADIUS ) );
                scene.tick( 1u );
                CHECK( scene.status( REQUEST_RADIUS ) == AI::NavMeshStatus::BUILDING );
                CHECK( scene.status( OTHER_RADIUS ) == AI::NavMeshStatus::WAITING );
                scene.tick( 1u );
                CHECK( scene.status( OTHER_RADIUS ) == AI::NavMeshStatus::BUILDING );
            }

            scene.finishBuild();
            CHECK( scene.status( REQUEST_RADIUS ) == AI::NavMeshStatus::READY );
            CHECK( scene.status( OTHER_RADIUS ) == AI::NavMeshStatus::READY );
        } );
    }

    TEST_CASE( "A navigation mesh edit is refused while a requested mesh replaces the current one", "[ai][navmesh]" )
    {
        RequestGround ground;
        ground.finishLoading();
        WithRequestScene( [&ground]( RequestScene& scene )
        {
            AI::AIManager& manager = *scene.aiManager();
            scene.addGround( ground );
            scene.finishLoading();
            REQUIRE( manager.requestNavMesh( REQUEST_RADIUS ) );
            scene.tick( 2u );
            scene.finishBuild();
            REQUIRE( scene.status() == AI::NavMeshStatus::READY );

            SceneGraphNode* root = scene.sceneGraph()->getRoot();
            const BoundingBox changedBounds{ float3{ -1.f, -1.f, -1.f }, float3{ 1.f, 1.f, 1.f } };
            REQUIRE( manager.requestNavMesh( REQUEST_RADIUS ) );
            scene.tick( 2u );
            REQUIRE( scene.status() == AI::NavMeshStatus::BUILDING );
            CHECK_FALSE( manager.requestNavMeshRegionRebuild( REQUEST_RADIUS, root, changedBounds ) );

            scene.finishBuild();
            REQUIRE( scene.status() == AI::NavMeshStatus::READY );
            CHECK( manager.requestNavMeshRegionRebuild( REQUEST_RADIUS, root, changedBounds ) );
            scene.finishBuild();
            CHECK( scene.status() == AI::NavMeshStatus::READY );
        } );
    }

    TEST_CASE( "A navigation mesh request is refused while an edit for its radius is queued", "[ai][navmesh]" )
    {
        RequestGround ground;
        ground.finishLoading();
        WithRequestScene( [&ground]( RequestScene& scene )
        {
            AI::AIManager& manager = *scene.aiManager();
            scene.addGround( ground );
            scene.finishLoading();
            REQUIRE( manager.requestNavMesh( REQUEST_RADIUS ) );
            REQUIRE( manager.requestNavMesh( OTHER_RADIUS ) );
            scene.tick( 2u );
            scene.finishBuild();
            REQUIRE( scene.status( REQUEST_RADIUS ) == AI::NavMeshStatus::READY );
            REQUIRE( scene.status( OTHER_RADIUS ) == AI::NavMeshStatus::READY );

            U32 firstEditReports  = 0u;
            U32 queuedEditReports = 0u;
            const auto onFirstEdit = [&manager, &firstEditReports]( const bool /*success*/ )
            {
                ++firstEditReports;
                CHECK_FALSE( manager.requestNavMesh( OTHER_RADIUS ) );
            };
            const auto onQueuedEdit = [&manager, &queuedEditReports]( const bool /*success*/ )
            {
                ++queuedEditReports;
                CHECK( manager.requestNavMesh( OTHER_RADIUS ) );
            };

            SceneGraphNode* root = scene.sceneGraph()->getRoot();
            const BoundingBox changedBounds{ float3{ -1.f, -1.f, -1.f }, float3{ 1.f, 1.f, 1.f } };
            REQUIRE( manager.requestNavMeshRegionRebuild( REQUEST_RADIUS, root, changedBounds, onFirstEdit ) );
            REQUIRE( manager.requestNavMeshRegionRebuild( OTHER_RADIUS, root, changedBounds, onQueuedEdit ) );
            CHECK( scene.status( OTHER_RADIUS ) == AI::NavMeshStatus::BUILDING );
            CHECK_FALSE( manager.requestNavMesh( OTHER_RADIUS ) );

            scene.finishBuild();
            CHECK( firstEditReports == 1u );
            CHECK( queuedEditReports == 1u );
            CHECK( scene.status( OTHER_RADIUS ) == AI::NavMeshStatus::WAITING );
        } );
    }

    TEST_CASE( "A requested navigation mesh that fails is not built again", "[ai][navmesh]" )
    {
        WithRequestScene( []( RequestScene& scene )
        {
            AI::AIManager& manager = *scene.aiManager();
            scene.finishLoading();

            // An empty scene has nothing to walk on
            REQUIRE( manager.requestNavMesh( REQUEST_RADIUS ) );
            scene.tick( 2u );
            scene.finishBuild();
            CHECK( scene.status() == AI::NavMeshStatus::FAILED );
            CHECK( manager.getNavMesh( REQUEST_RADIUS ) == nullptr );

            scene.tick( 3u );
            CHECK( scene.status() == AI::NavMeshStatus::FAILED );

            REQUIRE( manager.requestNavMesh( REQUEST_RADIUS ) );
            CHECK( scene.status() == AI::NavMeshStatus::WAITING );
        } );
    }

    TEST_CASE( "Destroying a navigation mesh cancels its request", "[ai][navmesh]" )
    {
        RequestGround ground;
        ground.finishLoading();
        WithRequestScene( [&ground]( RequestScene& scene )
        {
            AI::AIManager& manager = *scene.aiManager();
            scene.addGround( ground );
            scene.finishLoading();
            REQUIRE( manager.requestNavMesh( REQUEST_RADIUS ) );

            const bool isBuilding = GENERATE( false, true );
            const bool destroysAll = GENERATE( false, true );
            CAPTURE( isBuilding, destroysAll );
            scene.tick( isBuilding ? 2u : 1u );
            REQUIRE( scene.status() == (isBuilding ? AI::NavMeshStatus::BUILDING : AI::NavMeshStatus::WAITING) );

            if ( destroysAll )
            {
                manager.destroy();
            }
            else
            {
                // False: there was no finished mesh to destroy
                CHECK_FALSE( manager.destroyNavMesh( REQUEST_RADIUS ) );
            }
            CHECK( scene.status() == AI::NavMeshStatus::NONE );

            scene.tick( 3u );
            scene.finishBuild();
            CHECK( scene.status() == AI::NavMeshStatus::NONE );
            CHECK( manager.getNavMesh( REQUEST_RADIUS ) == nullptr );
        } );
    }
}  // namespace Divide
