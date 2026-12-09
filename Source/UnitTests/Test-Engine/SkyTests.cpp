// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Environment/Sky/Headers/Sky.h"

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
        };
    }

    namespace
    {
        [[nodiscard]] boost::property_tree::ptree MakeTunedSkyXML()
        {
            boost::property_tree::ptree input;
            input.put( "SKY.Cloud__Ray__Count", 64u );
            input.put( "SKY.Turbidity__Factor", 42.f );
            input.put( "SKY.Cloud__Coverage", 0.75f );
            input.put( "SKY.Enable__Procedural__Clouds", false );
            input.put( "SKY.Use__Day__Skybox", false );
            input.put( "SKY.Moon__Scale", 0.25f );
            input.put( "SKY.Cloud__height__range__(m).<xmlattr>.x", 1000.f );
            input.put( "SKY.Cloud__height__range__(m).<xmlattr>.y", 2300.f );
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
        sky.loadFromXML( MakeTunedSkyXML() );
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
        sky.loadFromXML( MakeTunedSkyXML() );

        CheckTunedSky( sky );
    }

    TEST_CASE( "Sky XML saved by the editor loads back unchanged", "[sky][scene_loading]" )
    {
        platformInitRunListener::PlatformInit();
        Application app;
        PlatformContext context{ app };
        Sky source{ ResourceDescriptor<Sky>{ "sky_xml_save_source" } };
        source.loadFromXML( MakeTunedSkyXML() );
        Attorney::SkyTestAccess::PostLoad( source, context );

        boost::property_tree::ptree saved;
        source.saveToXML( saved );

        // Coverage guard: every serialised value field is written, so a field that misses the save path fails here by name.
        const EditorComponent* editorComponent = source.editorComponent();
        REQUIRE( editorComponent != nullptr );
        for ( const EditorComponentField& field : editorComponent->fields() )
        {
            if ( field._serialise &&
                 ( field._type == EditorComponentFieldType::PUSH_TYPE || field._type == EditorComponentFieldType::SLIDER_TYPE ) )
            {
                const std::string entryName = std::string{ "SKY." } + Util::MakeXMLSafe( field._name ).c_str();
                CAPTURE( entryName );
                CHECK( saved.get_child_optional( entryName ).has_value() );
            }
        }

        Sky reloaded{ ResourceDescriptor<Sky>{ "sky_xml_save_reload" } };
        reloaded.loadFromXML( saved );
        Attorney::SkyTestAccess::PostLoad( reloaded, context );
        CheckTunedSky( reloaded );

        boost::property_tree::ptree resaved;
        reloaded.saveToXML( resaved );
        CHECK( resaved == saved );
    }

} //namespace Divide
