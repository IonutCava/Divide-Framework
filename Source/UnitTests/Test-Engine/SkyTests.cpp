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

#define SKY_SATURATE(X) std::clamp((X), 0.f, 1.f)
#define SKY_SMOOTHSTEP(LO, HI, X) SkyTestSmoothStep((LO), (HI), (X))
#define SKY_MAX( A, B ) std::max( (A), (B) )
#define SKY_EXP( X ) std::exp( (X) )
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

    TEST_CASE( "The sky's pictures and stars fade with the sun and never switch", "[sky]" )
    {
        const auto weightsAt = []( const F32 altitudeDegrees )
        {
            const F32 height = std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ altitudeDegrees } ).value );
            return std::pair{ SKY_DAY_PICTURE_WEIGHT( SKY_NIGHT_WEIGHT( height ) ), SKY_STAR_WEIGHT( height ) };
        };

        // The full day keeps its picture and the full night its own, untouched by the fade
        for ( const F32 altitude : { 90.f, 45.f, 10.f, 8.7f } )
        {
            CAPTURE( altitude );
            CHECK( weightsAt( altitude ) == std::pair{ 1.f, 0.f } );
        }
        for ( const F32 altitude : { -6.1f, -15.f, -90.f } )
        {
            CAPTURE( altitude );
            CHECK( weightsAt( altitude ) == std::pair{ 0.f, 1.f } );
        }
        // Neither stars nor the night picture show while the sun is up
        for ( const F32 altitude : { 5.f, 1.f, 0.f } )
        {
            CAPTURE( altitude );
            CHECK( weightsAt( altitude ).second == 0.f );
        }
        CHECK( weightsAt( -3.f ).second == Catch::Approx( 0.5f ).margin( 0.01f ) );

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

    TEST_CASE( "The afterglow fades from the light of a low sun to the night without a step", "[sky]" )
    {
        const auto heightAt = []( const F32 altitudeDegrees )
        {
            return std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ altitudeDegrees } ).value );
        };

        SECTION( "A sun above 2 degrees gets no afterglow" )
        {
            for ( const F32 altitude : { 90.f, 45.f, 10.f, 3.f, 2.01f } )
            {
                CAPTURE( altitude );
                const F32 height = heightAt( altitude );
                CHECK( SKY_LIT_SUN_HEIGHT( height ) == height );
                CHECK( SKY_AFTERGLOW( height ) == 1.f );
                CHECK( SKY_CLOUD_AFTERGLOW( height ) == 1.f );
                CHECK( SKY_CLOUD_AFTERGLOW_TINT( height ) == 1.f );
                CHECK( SKY_SUNSET_WEIGHT( height ) == 0.f );
                CHECK( SKY_GLOW_WEIGHT( height, 0.f, 1.f ) == 0.f );
            }
        }
        SECTION( "The full night is as dark as without it" )
        {
            for ( const F32 altitude : { -11.f, -30.f, -90.f } )
            {
                CAPTURE( altitude );
                const F32 height = heightAt( altitude );
                CHECK( SKY_NIGHT_WEIGHT( height ) == 1.f );
                CHECK( SKY_AFTERGLOW( height ) == 0.f );
                CHECK( SKY_CLOUD_AFTERGLOW( height ) == 0.f );
            }
        }
        SECTION( "Every step of the sun darkens it a little, through the horizon too" )
        {
            // The atmosphere raises its light to a power that is steepest at 0. A step of the sun is 0.02 degrees.
            constexpr F32 STEP = 0.02f;
            const auto cloudLight = [&heightAt]( const F32 altitude )
            {
                const F32 height = heightAt( altitude );
                return std::pow( SKY_AFTERGLOW( height ), 1.f / 2.4f ) * SKY_CLOUD_AFTERGLOW( height );
            };

            F32 largestCloudStep     = 0.f;
            F32 largestAfterglowStep = 0.f;
            F32 largestSunsetStep    = 0.f;
            U32 wrongWay             = 0u;
            for ( F32 altitude = 3.f; altitude > -12.f; altitude -= STEP )
            {
                const F32 cloudStep     = cloudLight( altitude ) - cloudLight( altitude - STEP );
                const F32 afterglowStep = SKY_AFTERGLOW( heightAt( altitude ) ) - SKY_AFTERGLOW( heightAt( altitude - STEP ) );
                const F32 sunsetStep    = SKY_SUNSET_WEIGHT( heightAt( altitude - STEP ) ) - SKY_SUNSET_WEIGHT( heightAt( altitude ) );
                largestCloudStep     = std::max( largestCloudStep, cloudStep );
                largestAfterglowStep = std::max( largestAfterglowStep, afterglowStep );
                largestSunsetStep    = std::max( largestSunsetStep, sunsetStep );
                wrongWay            += cloudStep < 0.f || afterglowStep < 0.f || sunsetStep < 0.f ? 1u : 0u;
            }
            CHECK( wrongWay == 0u );
            CHECK( largestCloudStep < 0.01f );
            CHECK( largestAfterglowStep < 0.01f );
            CHECK( largestSunsetStep < 0.02f );
            // The clouds still show some sun when it sets
            CHECK( cloudLight( 0.f ) > 0.3f );
        }
        SECTION( "A cloud keeps its share of the clear sky's light, and its own colour once it is twice as bright" )
        {
            const F32 clearSky = GENERATE( 0.02f, 0.05f, 0.2f );
            const F32 alpha    = GENERATE( 0.3f, 1.f );
            const F32 height   = heightAt( GENERATE( 5.f, 0.f, -3.f, -20.f ) );
            CAPTURE( clearSky, alpha, height );
            const F32 leastShare = SKY_CLOUD_SHARE( height ) * alpha;
            const F32 leastLight = leastShare * clearSky;
            const auto lightOf = [&]( const F32 ownLight )
            {
                return ownLight + clearSky * SKY_CLOUD_FILL( ownLight, clearSky, leastShare );
            };
            CHECK( lightOf( 0.f ) == Catch::Approx( leastLight ) );
            CHECK( SKY_CLOUD_FILL( 2.f * leastLight, clearSky, leastShare ) == Catch::Approx( 0.f ).margin( 0.0001f ) );
            CHECK( SKY_CLOUD_FILL( 5.f * leastLight, clearSky, leastShare ) == 0.f );
            CHECK( SKY_CLOUD_FILL( 0.f, clearSky, 0.f ) == 0.f );

            // Neighbouring parts of a cloud differ only in their own light. The result must follow it without a bend, which would
            // show as an edge. A hard maximum changes the slope from 0 to 1 at once.
            constexpr F32 STEP = 0.05f;
            F32 previousSlope = 0.f;
            F32 largestBend   = 0.f;
            bool falls        = false;
            for ( U32 i = 0u; i < 60u; ++i )
            {
                const F32 share = to_F32( i ) * STEP;
                const F32 slope = ( lightOf( ( share + STEP ) * leastLight ) - lightOf( share * leastLight ) ) / ( STEP * leastLight );
                largestBend     = std::max( largestBend, std::abs( slope - previousSlope ) );
                falls           = falls || slope < -0.001f;
                previousSlope   = slope;
            }
            CHECK_FALSE( falls );
            CHECK( previousSlope == Catch::Approx( 1.f ).margin( 0.01f ) );
            CHECK( largestBend < 0.05f );
        }
        SECTION( "The light added to a cloud is warm while sunlight reaches it and grey afterwards" )
        {
            constexpr F32 CLEAR_SKY = 0.02f;
            const F32 bright = GENERATE( 0.002f, 0.02f, 0.2f );
            CAPTURE( bright );
            CHECK( SKY_CLOUD_WARMTH( bright, CLEAR_SKY, heightAt( 2.f ) ) > 0.6f );
            CHECK( SKY_CLOUD_WARMTH( bright, CLEAR_SKY, heightAt( -5.1f ) ) == 0.f );
            // No sunlight, no colour to take over, and nothing to divide by. The shader's Luminance() never returns 0.
            CHECK( SKY_CLOUD_WARMTH( 0.f, CLEAR_SKY, heightAt( 2.f ) ) == 0.f );
            CHECK( SKY_CLOUD_WARMTH( 0.f, 0.f, heightAt( 2.f ) ) == 0.f );

            F32 previous = SKY_CLOUD_WARMTH( bright, CLEAR_SKY, heightAt( 20.f ) );
            for ( F32 altitude = 20.f; altitude > -12.f; altitude -= 0.1f )
            {
                CAPTURE( altitude );
                const F32 warmth = SKY_CLOUD_WARMTH( bright, CLEAR_SKY, heightAt( altitude ) );
                CHECK( warmth <= previous );
                CHECK( previous - warmth < 0.05f );
                previous = warmth;
            }
        }
        SECTION( "Clouds are as light as the sky at sunset and darker at night" )
        {
            CHECK( SKY_CLOUD_SHARE( heightAt( 0.f ) ) == 1.f );
            CHECK( SKY_CLOUD_SHARE( heightAt( -1.f ) ) == Catch::Approx( 1.f ).margin( 0.01f ) );
            // A high sun lights the clouds itself
            CHECK( SKY_CLOUD_SHARE( heightAt( 20.f ) ) < 0.03f );
            // Dark enough to stand out from the sky, and far from black
            for ( const F32 altitude : { -6.1f, -10.5f, -30.f, -90.f } )
            {
                CAPTURE( altitude );
                CHECK( SKY_CLOUD_SHARE( heightAt( altitude ) ) > 0.4f );
                CHECK( SKY_CLOUD_SHARE( heightAt( altitude ) ) < 0.8f );
            }

            constexpr F32 STEP = 0.02f;
            F32 largest  = 0.f;
            U32 wrongWay = 0u;
            for ( F32 altitude = 20.f; altitude > -12.f; altitude -= STEP )
            {
                const F32 step    = SKY_CLOUD_SHARE( heightAt( altitude ) ) - SKY_CLOUD_SHARE( heightAt( altitude - STEP ) );
                largest           = std::max( largest, std::abs( step ) );
                // It grows until sunset and falls after it. One step crosses the horizon.
                const bool sunUp  = altitude - STEP >= 0.f;
                const bool sunSet = altitude <= 0.f;
                wrongWay         += ( sunUp && step > 0.f ) || ( sunSet && step < 0.f ) ? 1u : 0u;
            }
            CHECK( wrongWay == 0u );
            CHECK( largest < 0.005f );
        }
        SECTION( "A thick cloud overhead never goes dark and lights up again as the sun sets" )
        {
            // Luminances from the sky shader's formulas with the sky's default settings, looking straight up. The cloud fills the
            // lowest 800 metres of the layer from 1500 to 4000 metres with an even density of 0.3.
            struct Sample
            {
                F32 _altitude;
                F32 _clearSky;
                F32 _cloud;
            };
            constexpr std::array<Sample, 15> SAMPLES
            {{
                { 15.f, 0.1119f, 0.0277f }, { 10.f, 0.0893f, 0.0162f }, { 8.f, 0.0758f, 0.0110f }, { 6.f, 0.0577f, 0.0062f }, { 5.f, 0.0490f, 0.0046f },
                { 4.f, 0.0405f, 0.0033f }, { 3.f, 0.0322f, 0.0022f }, { 2.f, 0.0242f, 0.0013f }, { 1.f, 0.0215f, 0.0009f }, { 0.f, 0.0192f, 0.0005f },
                { -1.f, 0.0174f, 0.0002f }, { -3.f, 0.0162f, 0.f }, { -5.f, 0.0170f, 0.f }, { -7.f, 0.0181f, 0.f }, { -11.f, 0.0218f, 0.f }
            }};

            F32 darkest = std::numeric_limits<F32>::max();
            for ( const Sample& sample : SAMPLES )
            {
                CAPTURE( sample._altitude );
                const F32 light = sample._cloud + sample._clearSky * SKY_CLOUD_FILL( sample._cloud, sample._clearSky, SKY_CLOUD_SHARE( heightAt( sample._altitude ) ) );
                darkest         = std::min( darkest, light );
                CHECK( light < 1.3f * darkest );
            }
        }
    }

} //namespace Divide
