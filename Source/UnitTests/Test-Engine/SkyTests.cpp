// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/PlatformContext.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Environment/Sky/Headers/CloudShadowMap.h"
#include "Environment/Sky/Headers/Sky.h"
#include "UnitTests/Test-Engine/XMLTestHelpers.h"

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

    TEST_CASE( "The cloud shadow map redraws every row after a change and then rests", "[sky]" )
    {
        constexpr U32 ROWS = Config::Sky::CLOUD_SHADOW_RESOLUTION;
        constexpr U32 STRIP = Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME;

        CloudShadowSchedule schedule;
        CloudShadowKey key{ ._coverage = 0.5f };
        REQUIRE( schedule.next( key ) == CloudShadowRows{ ._first = 0u, ._count = ROWS } );
        CHECK( schedule.next( key )._count == 0u );

        vector<U32> draws( ROWS, 0u );
        const auto run = [&]( const U32 frames )
        {
            for ( U32 frame = 0u; frame < frames; ++frame )
            {
                const CloudShadowRows rows = schedule.next( key );
                REQUIRE( rows._first + rows._count <= ROWS );
                for ( U32 row = 0u; row < rows._count; ++row )
                {
                    ++draws[rows._first + row];
                }
            }
        };

        SECTION( "One change redraws each row once" )
        {
            key._coverage = 0.6f;
            run( ROWS / STRIP + 5u );
            CHECK( std::all_of( draws.cbegin(), draws.cend(), []( const U32 count ) { return count == 1u; } ) );
        }
        SECTION( "A change halfway through still reaches every row" )
        {
            key._coverage = 0.6f;
            run( ROWS / STRIP / 2u );
            std::fill( draws.begin(), draws.end(), 0u );
            key._coverage = 0.7f;
            run( ROWS / STRIP + 5u );
            CHECK( std::all_of( draws.cbegin(), draws.cend(), []( const U32 count ) { return count == 1u; } ) );
        }
        SECTION( "Clouds that never stop changing do not starve any row" )
        {
            for ( U32 frame = 0u; frame < ROWS / STRIP; ++frame )
            {
                key._shapeOffset += 1.f;
                run( 1u );
            }
            CHECK( std::all_of( draws.cbegin(), draws.cend(), []( const U32 count ) { return count == 1u; } ) );
        }
        SECTION( "A low light that turns quickly never leaves a row far behind" )
        {
            // About 27 degrees above the horizon, where a small turn moves the shadows far
            F32 turned = 1.1f;
            key._directionToLight = { std::sin( turned ), std::cos( turned ), 0.f };
            key._layerHeights = { 1500.f, 4000.f };
            run( ROWS / STRIP );

            // The light turns ever faster and then slows down again. Each row remembers the light's slope from when it was drawn.
            constexpr U32 FRAMES = 480u;
            constexpr F32 METRES_ABOVE_TEXELS = 2500.f - Config::Sky::CLOUD_SHADOW_REFERENCE_METRES;
            vector<F32> drawnAt( ROWS, std::tan( turned ) );
            F32 worst = 0.f;
            U32 mostRows = 0u;
            for ( U32 frame = 0u; frame < FRAMES; ++frame )
            {
                turned += 0.0004f * std::sin( M_PI_f * to_F32( frame ) / to_F32( FRAMES ) );
                key._directionToLight = { std::sin( turned ), std::cos( turned ), 0.f };
                const CloudShadowRows rows = schedule.next( key );
                REQUIRE( rows._first + rows._count <= ROWS );
                mostRows = std::max( mostRows, rows._count );
                std::fill_n( drawnAt.begin() + rows._first, rows._count, std::tan( turned ) );
                worst = std::max( worst, std::tan( turned ) - *std::min_element( drawnAt.cbegin(), drawnAt.cend() ) );
            }
            CHECK( mostRows > STRIP );
            CHECK( mostRows <= Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );
            // Some slack: the light keeps turning while the rows that are behind are redrawn
            CHECK( worst * METRES_ABOVE_TEXELS < 2.f * Config::Sky::CLOUD_SHADOW_MAX_SHIFT );

            // Once it stands still, the rows that are behind follow and the map rests
            run( ROWS / STRIP );
            CHECK( schedule.next( key )._count == 0u );
        }
        SECTION( "A light that races keeps all rows together, and an ordinary one takes one strip per frame again" )
        {
            const U32 framesPerSecond = GENERATE( 20u, 60u, 240u );
            CAPTURE( framesPerSecond );

            constexpr U32 TICKS_PER_SECOND = 60u;
            constexpr F32 METRES_ABOVE_TEXELS = 2500.f - Config::Sky::CLOUD_SHADOW_REFERENCE_METRES;
            F32 turned = -0.4f;
            U32 frame = 0u;
            U32 tick = 0u;
            key._directionToLight = { std::sin( turned ), std::cos( turned ), 0.f };
            key._layerHeights = { 1500.f, 4000.f };
            run( ROWS / STRIP );

            vector<F32> drawnAt( ROWS, std::tan( turned ) );
            // The light moves with the simulation, not with the frames
            const auto turn = [&]( const F32 degreesPerTick, const F32 seconds, const auto& onFrame )
            {
                const U32 last = frame + to_U32( seconds * to_F32( framesPerSecond ) );
                for ( ; frame < last; ++frame )
                {
                    for ( ; tick < frame * TICKS_PER_SECOND / framesPerSecond; ++tick )
                    {
                        turned += Angle::to_RADIANS( Angle::DEGREES_F{ degreesPerTick } ).value;
                    }
                    key._directionToLight = { std::sin( turned ), std::cos( turned ), 0.f };
                    const CloudShadowRows rows = schedule.next( key );
                    REQUIRE( rows._first + rows._count <= ROWS );
                    std::fill_n( drawnAt.begin() + rows._first, rows._count, std::tan( turned ) );
                    onFrame( rows._count );
                }
            };

            U32 mostRows = 0u;
            const auto countRows = [&]( const U32 rows ) { mostRows = std::max( mostRows, rows ); };
            // A day of 20 minutes
            constexpr F32 ORDINARY = 0.005f;
            turn( ORDINARY, 4.f, countRows );
            CHECK( mostRows == STRIP );

            // Half the sky in 12 seconds and more. It takes a few moves to tell a race from a jump.
            constexpr F32 RACE = 0.19f;
            turn( RACE, 0.2f, countRows );
            F32 worst = 0.f;
            F32 before = std::tan( turned );
            F32 fastest = 0.f;
            turn( RACE, 3.f, [&]( const U32 )
            {
                const F32 now = std::tan( turned );
                fastest = std::max( fastest, now - before );
                before = now;
                worst = std::max( worst, now - *std::min_element( drawnAt.cbegin(), drawnAt.cend() ) );
            } );
            CHECK( worst * METRES_ABOVE_TEXELS < Config::Sky::CLOUD_SHADOW_RACE_MAX_SHIFT + 2.f * fastest * METRES_ABOVE_TEXELS );

            // The last move of the race may still count as one
            turn( ORDINARY, 0.2f, []( const U32 ) {} );
            mostRows = 0u;
            turn( ORDINARY, 4.f, countRows );
            CHECK( mostRows == STRIP );
        }
        SECTION( "Neither one jump of the light nor clouds that change shape fast count as a race" )
        {
            key._directionToLight = { std::sin( 0.5f ), std::cos( 0.5f ), 0.f };
            key._layerHeights = { 1500.f, 4000.f };
            run( ROWS / STRIP );

            U32 mostRows = 0u;
            key._directionToLight = { std::sin( 0.6f ), std::cos( 0.6f ), 0.f };
            for ( U32 frame = 0u; frame < 240u; ++frame )
            {
                key._shapeOffset += 20.f;
                mostRows = std::max( mostRows, schedule.next( key )._count );
            }
            CHECK( mostRows == Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );
        }
        SECTION( "An ordinary sun and slow clouds never take more than one strip per frame" )
        {
            F32 turned = 0.5f;
            key._directionToLight = { std::sin( turned ), std::cos( turned ), 0.f };
            key._layerHeights = { 1500.f, 4000.f };
            key._shapeOffset = Config::Sky::CLOUD_PATTERN_PERIOD_METRES - 50.f;
            run( ROWS / STRIP );

            // The sun moves once per game minute, here every 2.5 seconds, and the offset of the noise wraps on the way
            U32 mostRows = 0u;
            for ( U32 frame = 0u; frame < 1200u; ++frame )
            {
                if ( frame % 150u == 0u )
                {
                    turned += 0.0044f;
                }
                key._directionToLight = { std::sin( turned ), std::cos( turned ), 0.f };
                key._shapeOffset = AdvanceCloudShape( key._shapeOffset, Config::Sky::DEFAULT_CLOUD_SHAPE_SPEED, 1.f / 60.f );
                mostRows = std::max( mostRows, schedule.next( key )._count );
            }
            CHECK( mostRows == STRIP );
        }
    }

    TEST_CASE( "Cloud shadows fade out with a low sun", "[sky]" )
    {
        CHECK( CloudShadowStrength( 0.8f, 1.f ) == Catch::Approx( 0.8f ) );
        CHECK( CloudShadowStrength( 0.8f, 0.f ) == 0.f );
        CHECK( CloudShadowStrength( 0.8f, -0.5f ) == 0.f );
        CHECK( CloudShadowStrength( 0.f, 1.f ) == 0.f );
        CHECK( CloudShadowStrength( 0.8f, Config::Sky::CLOUD_HORIZON_FADE_HEIGHT ) == Catch::Approx( 0.8f ) );

        const F32 low = CloudShadowStrength( 0.8f, 0.1f );
        const F32 higher = CloudShadowStrength( 0.8f, 0.3f );
        CHECK( low > 0.f );
        CHECK( higher > low );
        CHECK( higher < 0.8f );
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

} //namespace Divide
