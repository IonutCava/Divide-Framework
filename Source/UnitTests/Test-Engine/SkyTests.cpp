// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Environment/Sky/Headers/CloudDrift.h"
#include "Environment/Sky/Headers/Sky.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Managers/Headers/ProjectManager.h"
#include "Scenes/Headers/Scene.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

#define SKY_SATURATE(X) std::clamp((X), 0.f, 1.f)
#define SKY_SMOOTHSTEP(LO, HI, X) SkyTestSmoothStep((LO), (HI), (X))
#include "../../../Assets/Shaders/glsl/common/skyTwilight.cmn"

namespace Divide
{
    namespace Attorney
    {
        class SkyTestAccess
        {
        public:
            // Mirrors SceneNodeSceneGraph::postLoad: Sky::postLoad(sgn) registers the editor fields, then finishPostLoad() runs.
            static void PostLoad( Sky& sky, PlatformContext& context )
            {
                sky.registerEditorFields( context );
                sky.finishPostLoad();
            }

            // Adds the node that shows the geometry
            static void PostLoad( Sky& sky, const Handle<Sphere3D> geometry, SceneGraphNode& node )
            {
                sky._sky = geometry;
                sky.postLoad( &node );
            }
        };
    }

    namespace
    {
        [[nodiscard]] F32 SkyTestSmoothStep( const F32 edge0, const F32 edge1, const F32 x ) noexcept
        {
            const F32 t = SKY_SATURATE( ( x - edge0 ) / ( edge1 - edge0 ) );
            return t * t * ( 3.f - 2.f * t );
        }

        [[nodiscard]] XML::Document MakeTunedSkyXML()
        {
            XML::Document input;
            UnitTests::PutXML( input.root(), "SKY.Cloud__Ray__Count", 64u );
            UnitTests::PutXML( input.root(), "SKY.Turbidity__Factor", 42.f );
            UnitTests::PutXML( input.root(), "SKY.Cloud__Coverage", 0.75f );
            UnitTests::PutXML( input.root(), "SKY.Enable__Procedural__Clouds", false );
            UnitTests::PutXML( input.root(), "SKY.Use__Day__Skybox", false );
            UnitTests::PutXML( input.root(), "SKY.Moon__Scale", 0.25f );
            UnitTests::PutXML( input.root(), "SKY.Moon__Colour@r", 0.75f );
            UnitTests::PutXML( input.root(), "SKY.Moon__Colour@g", 0.9f );
            UnitTests::PutXML( input.root(), "SKY.Moon__Colour@b", 1.2f );
            UnitTests::PutXML( input.root(), "SKY.Moon__Colour@a", 1.f );
            UnitTests::PutXML( input.root(), "SKY.Cloud__height__range____m__@x", 1000.f );
            UnitTests::PutXML( input.root(), "SKY.Cloud__height__range____m__@y", 2300.f );
            return input;
        }

        void CheckTunedSky( const Sky& sky )
        {
            CHECK( sky.rayCount() == 64u );
            CHECK( sky.atmosphere()._turbidity == Catch::Approx( 42.f ) );
            CHECK( sky.atmosphere()._cloudCoverage == Catch::Approx( 0.75f ) );
            CHECK_FALSE( sky.enableProceduralClouds() );
            CHECK_FALSE( sky.useDaySkybox() );
            CHECK( sky.moonScale() == Catch::Approx( 0.25f ) );
            CHECK( sky.moonColour().r == Catch::Approx( 0.75f ) );
            CHECK( sky.moonColour().g == Catch::Approx( 0.9f ) );
            CHECK( sky.moonColour().b == Catch::Approx( 1.2f ) );
            CHECK( sky.atmosphere()._cloudLayerMinMaxHeight.min == Catch::Approx( 1000.f ) );
            CHECK( sky.atmosphere()._cloudLayerMinMaxHeight.max == Catch::Approx( 2300.f ) );
        }
    }

    TEST_CASE( "Clouds travel with the scene wind", "[sky]" )
    {
        SECTION( "The offset moves along the wind at the cloud speed" )
        {
            const float2 offset = AdvanceCloudOffset( VECTOR2_ZERO, float2{ 3.f, -4.f }, 2.f, 10.f, 0.5f );
            CHECK( offset.x == Catch::Approx( 6.f ) );
            CHECK( offset.y == Catch::Approx( -8.f ) );
        }
        SECTION( "No wind direction, speed or time keeps the clouds still" )
        {
            const float2 start{ 12.f, -7.f };
            CHECK( AdvanceCloudOffset( start, VECTOR2_ZERO, 1.f, 30.f, 1.f ) == start );
            CHECK( AdvanceCloudOffset( start, float2{ 1.f, 0.f }, 0.f, 30.f, 1.f ) == start );
            CHECK( AdvanceCloudOffset( start, float2{ 1.f, 0.f }, 1.f, 30.f, 0.f ) == start );
        }
        SECTION( "The offset wraps where the cloud pattern repeats" )
        {
            constexpr F32 period = Config::Sky::CLOUD_PATTERN_PERIOD_METRES;
            const float2 offset = AdvanceCloudOffset( float2{ period - 1.f, -(period - 1.f) }, float2{ 1.f, -1.f }, 1.f, 3.f * std::numbers::sqrt2_v<F32>, 1.f );
            CHECK( offset.x == Catch::Approx( 2.f ).margin( 0.01f ) );
            CHECK( offset.y == Catch::Approx( -2.f ).margin( 0.01f ) );
        }
        SECTION( "Their shape changes with time, whatever the wind, and wraps with the pattern" )
        {
            constexpr F32 period = Config::Sky::CLOUD_PATTERN_PERIOD_METRES;
            CHECK( AdvanceCloudShape( 100.f, 15.f, 2.f ) == Catch::Approx( 130.f ) );
            CHECK( AdvanceCloudShape( 100.f, 0.f, 2.f ) == 100.f );
            CHECK( AdvanceCloudShape( 100.f, 15.f, 0.f ) == 100.f );
            CHECK( AdvanceCloudShape( period - 1.f, 3.f, 1.f ) == Catch::Approx( 2.f ).margin( 0.01f ) );
        }
    }

    TEST_CASE( "Sky settings in scene XML apply when loaded before the node's post-load", "[sky][scene_loading]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        Sky sky{ ResourceDescriptor<Sky>{ "sky_xml_load_order_test" } };

        // Scene::addSky order: the resource reads its XML before the node is inserted and post-loaded.
        sky.loadFromXML( MakeTunedSkyXML().root() );
        Attorney::SkyTestAccess::PostLoad( sky, context );

        CheckTunedSky( sky );
        CHECK( sky.defaultAtmosphere()._turbidity == Catch::Approx( 42.f ) );
        CHECK( sky.defaultAtmosphere()._cloudCoverage == Catch::Approx( 0.75f ) );
    }

    TEST_CASE( "Sky XML loaded after post-load applies immediately", "[sky][scene_loading]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        Sky sky{ ResourceDescriptor<Sky>{ "sky_xml_reload_test" } };

        Attorney::SkyTestAccess::PostLoad( sky, context );
        sky.loadFromXML( MakeTunedSkyXML().root() );

        CheckTunedSky( sky );
    }

    TEST_CASE( "Scenes that share a sky each keep its geometry", "[sky][scene_loading][resources]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};
        Application app;
        Kernel kernel{ EngineCommandLine{}, app };
        PlatformContext& context = kernel.platformContext();
        SCOPE_EXIT
        {
            Attorney::KernelTestAccess::ReleaseUninitializedManagers( kernel );
            Attorney::GFXDeviceTestAccess::DestroyNoneAPIIfUninitialized( context.gfx() );
            context.terminate();
        };
        context.config().rendering.decals.enabled = false;
        REQUIRE( Attorney::GFXDeviceTestAccess::CreateNoneAPI( context.gfx() ) == ErrorCode::NO_ERR );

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

        ResourceDescriptor<Sphere3D> descriptor{ "shared_sky_geometry_test" };
        descriptor.flag( true ); // No default material
        descriptor.ID( 4u );     // Resolution
        Handle<Sphere3D> geometry          = CreateResource( descriptor );
        const Handle<Sphere3D> geometryKey = geometry;
        REQUIRE( Get( geometryKey ) != nullptr );
        {
            Sky sky{ ResourceDescriptor<Sky>{ "shared_sky_test" } };
            Project project{ *kernel.projectManager(), ProjectID{ ._name = "SharedSkyTest" } };
            Scene leaving{ context, project, SceneEntry{ ._name = "Leaving" } };
            Scene next{ context, project, SceneEntry{ ._name = "Next" } };
            for ( Scene* scene : { &leaving, &next } )
            {
                scene->sceneGraph()->load();
                SceneGraphNodeDescriptor node{};
                node._name          = "Sky";
                node._nodeHandle    = FromHandle( CreateResource( ResourceDescriptor<TransformNode>{ "Sky" } ) );
                node._componentMask = to_base( ComponentType::TRANSFORM ) | to_base( ComponentType::BOUNDS );
                Attorney::SkyTestAccess::PostLoad( sky, geometry, *scene->sceneGraph()->getRoot()->addChildNode( node ) );
            }

            leaving.sceneGraph()->unload();
            ResourceCache::OnFrameStart();
            CHECK( Get( geometryKey ) != nullptr );
            CHECK( next.sceneGraph()->findNode( "Sky_geometry" ) != nullptr );
            next.sceneGraph()->unload();

            // The sky still has its own
            ResourceCache::OnFrameStart();
            CHECK( Get( geometryKey ) != nullptr );
        }
        DestroyResource( geometry );
        ResourceCache::OnFrameStart();
        CHECK( Get( geometryKey ) == nullptr );
    }

    TEST_CASE( "Sky XML saved by the editor loads back unchanged", "[sky][scene_loading]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        Sky source{ ResourceDescriptor<Sky>{ "sky_xml_save_source" } };
        source.loadFromXML( MakeTunedSkyXML().root() );
        Attorney::SkyTestAccess::PostLoad( source, context );

        XML::Document saved;
        source.saveToXML( saved.root() );

        // Coverage guard: every serialised value field is written, so a field that misses the save path fails here by name.
        const EditorComponent* editorComponent = source.editorComponent();
        REQUIRE( editorComponent != nullptr );
        for ( const EditorComponentField& field : editorComponent->fields() )
        {
            if ( field._serialise &&
                 ( field._type == EditorComponentFieldType::PUSH_TYPE || field._type == EditorComponentFieldType::SLIDER_TYPE ) )
            {
                const std::string entryName{ Util::MakeXMLSafe( field._name ).c_str() };
                CAPTURE( entryName );
                CHECK( saved.root().child( "SKY" ).child( entryName ).valid() );
            }
        }

        Sky reloaded{ ResourceDescriptor<Sky>{ "sky_xml_save_reload" } };
        reloaded.loadFromXML( saved.root() );
        Attorney::SkyTestAccess::PostLoad( reloaded, context );
        CheckTunedSky( reloaded );

        XML::Document resaved;
        reloaded.saveToXML( resaved.root() );
        CHECK( resaved.toString( XML::Indent::TAB ) == saved.toString( XML::Indent::TAB ) );
    }

    TEST_CASE( "Cloud drift sweeps coverage between the scene's bounds", "[sky]" )
    {
        CloudDrift drift{};
        drift._coveragePerSecond = 0.1f;
        drift._minCoverage = 0.2f;
        drift._maxCoverage = 0.4f;

        SECTION( "Coverage turns around at each bound and stays within the range" )
        {
            F32 coverage = 0.3f;
            bool increasing = true;
            F32 lowest = coverage;
            F32 highest = coverage;
            U32 turns = 0u;
            for ( U32 step = 0u; step < 200u; ++step )
            {
                const bool before = increasing;
                coverage = DriftCloudCoverage( coverage, drift, increasing, 0.1f );
                turns += before != increasing ? 1u : 0u;
                lowest = std::min( lowest, coverage );
                highest = std::max( highest, coverage );
            }
            CHECK( turns >= 8u );
            CHECK( lowest >= drift._minCoverage );
            CHECK( highest <= drift._maxCoverage );
        }
        SECTION( "Coverage outside the range moves back without a jump" )
        {
            bool increasing = true;
            const F32 next = DriftCloudCoverage( 0.9f, drift, increasing, 0.1f );
            CHECK_FALSE( increasing );
            CHECK( next == Catch::Approx( 0.89f ) );
        }
        SECTION( "A step longer than the range stops at its bounds" )
        {
            bool increasing = true;
            CHECK( DriftCloudCoverage( 0.3f, drift, increasing, 10.f ) == drift._maxCoverage );
            CHECK( DriftCloudCoverage( drift._maxCoverage, drift, increasing, 10.f ) == drift._minCoverage );
            CHECK( DriftCloudCoverage( drift._minCoverage, drift, increasing, 10.f ) == drift._maxCoverage );
        }
        SECTION( "Equal bounds hold the coverage still" )
        {
            drift._minCoverage = drift._maxCoverage = 0.f;
            F32 coverage = 0.f;
            bool increasing = true;
            for ( U32 step = 0u; step < 4u; ++step )
            {
                coverage = DriftCloudCoverage( coverage, drift, increasing, 0.1f );
                CHECK( coverage == 0.f );
            }
        }
        SECTION( "A zero rate keeps the sky's coverage" )
        {
            drift._coveragePerSecond = 0.f;
            bool increasing = true;
            CHECK( DriftCloudCoverage( 0.115f, drift, increasing, 10.f ) == 0.115f );
        }
    }

    TEST_CASE( "Cloud drift settings load from scene XML and save back", "[sky][scene_loading]" )
    {
        platformInitRunListener::PlatformInit();
        const platformInitRunListener::LocalizationScope localization{};

        SECTION( "A scene without the node keeps the default weather" )
        {
            XML::Document tree;
            CHECK( LoadCloudDrift( tree.root() ) == CloudDrift{} );
        }
        SECTION( "Saved settings load back unchanged" )
        {
            CloudDrift drift{};
            drift._coveragePerSecond = 0.002f;
            drift._minCoverage = 0.05f;
            drift._maxCoverage = 0.25f;
            XML::Document tree;
            SaveCloudDrift( tree.root(), drift );
            CHECK( LoadCloudDrift( tree.root() ) == drift );
        }
        SECTION( "Invalid settings fall back to the defaults" )
        {
            for ( const auto& [min, max, rate] : { std::tuple{ 0.6f, 0.4f, 0.01f }, std::tuple{ 0.1f, 1.5f, 0.01f }, std::tuple{ 0.1f, 0.4f, -1.f } } )
            {
                XML::Document tree;
                UnitTests::PutXML( tree.root(), "dayNight.clouds@minCoverage", min );
                UnitTests::PutXML( tree.root(), "dayNight.clouds@maxCoverage", max );
                UnitTests::PutXML( tree.root(), "dayNight.clouds@driftPerSecond", rate );
                CHECK( LoadCloudDrift( tree.root() ) == CloudDrift{} );
            }
        }
    }

    TEST_CASE( "The sky's day and night pictures fade with the sun and never switch", "[sky]" )
    {
        const auto weightsAt = []( const F32 altitudeDegrees )
        {
            const F32 night = SKY_NIGHT_WEIGHT( std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ altitudeDegrees } ).value ) );
            return std::pair{ SKY_DAY_PICTURE_WEIGHT( night ), SKY_NIGHT_PICTURE_WEIGHT( night ) };
        };

        // The full day keeps its picture and the full night its own, untouched by the fade
        for ( const F32 altitude : { 90.f, 45.f, 10.f, 8.7f } )
        {
            CAPTURE( altitude );
            CHECK( weightsAt( altitude ) == std::pair{ 1.f, 0.f } );
        }
        for ( const F32 altitude : { -1.2f, -5.f, -15.f, -90.f } )
        {
            CAPTURE( altitude );
            CHECK( weightsAt( altitude ) == std::pair{ 0.f, 1.f } );
        }

        // Each fade spans several degrees, so a step this small changes little. A picture that switched would change by 1.
        constexpr F32 STEP = 0.25f;
        F32 largest  = 0.f;
        U32 wrongWay = 0u;
        for ( F32 altitude = 15.f; altitude > -15.f; altitude -= STEP )
        {
            const auto [day, night]         = weightsAt( altitude );
            const auto [nextDay, nextNight] = weightsAt( altitude - STEP );
            largest   = std::max( { largest, std::abs( nextDay - day ), std::abs( nextNight - night ) } );
            wrongWay += nextDay > day || nextNight < night ? 1u : 0u;
        }
        CHECK( wrongWay == 0u );
        CHECK( largest < 0.12f );
    }

} //namespace Divide
