// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Environment/Sky/Headers/Sky.h"
#include "Geometry/Shapes/Predefined/Headers/Sphere3D.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Managers/Headers/ProjectManager.h"
#include "Scenes/Headers/Scene.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

#include "../../../Assets/Shaders/glsl/common/skyGround.cmn"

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
            UnitTests::PutXML( input.root(), "SKY.Ground__Albedo@r", 0.5f );
            UnitTests::PutXML( input.root(), "SKY.Ground__Albedo@g", 0.4f );
            UnitTests::PutXML( input.root(), "SKY.Ground__Albedo@b", 0.3f );
            UnitTests::PutXML( input.root(), "SKY.Ground__Albedo@a", 1.f );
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
            CHECK( sky.groundAlbedo().r == Catch::Approx( 0.5f ) );
            CHECK( sky.groundAlbedo().g == Catch::Approx( 0.4f ) );
            CHECK( sky.groundAlbedo().b == Catch::Approx( 0.3f ) );
            CHECK( sky.atmosphere()._cloudLayerMinMaxHeight.min == Catch::Approx( 1000.f ) );
            CHECK( sky.atmosphere()._cloudLayerMinMaxHeight.max == Catch::Approx( 2300.f ) );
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

    TEST_CASE( "The sky light's ground reflects no more light than it receives", "[sky][lighting]" )
    {
        using std::max;
        const auto smoothstep = []( const F32 low, const F32 high, const F32 value )
        {
            const F32 t = std::clamp( (value - low) / (high - low), 0.f, 1.f );
            return t * t * (3.f - 2.f * t);
        };

        // White ground under an even sky and no sun is as bright as that sky
        CHECK_THAT( SKY_GROUND_RADIANCE( 1.f, 0.f, 1.f, 0.7f ), Catch::Matchers::WithinRel( 0.7f, 1e-5f ) );
        // The light it sends up, pi times its radiance, is the sunlight that lands on it
        CHECK_THAT( SKY_GROUND_RADIANCE( 1.f, 4.f, 0.5f, 0.f ) * M_PI_f, Catch::Matchers::WithinRel( 2.f, 1e-4f ) );
        CHECK_THAT( SKY_GROUND_RADIANCE( 0.25f, 4.f, 0.5f, 0.f ) * M_PI_f, Catch::Matchers::WithinRel( 0.5f, 1e-4f ) );
        // A sun below the horizon adds nothing and takes nothing away
        CHECK( SKY_GROUND_RADIANCE( 1.f, 4.f, -0.5f, 0.2f ) == SKY_GROUND_RADIANCE( 1.f, 0.f, 0.f, 0.2f ) );

        // The sky above the horizon stays untouched, and straight down is all ground
        CHECK( SKY_GROUND_WEIGHT( 1.f ) == 0.f );
        CHECK( SKY_GROUND_WEIGHT( 0.f ) == 0.f );
        CHECK( SKY_GROUND_WEIGHT( -1.f ) == 1.f );
    }

} //namespace Divide
