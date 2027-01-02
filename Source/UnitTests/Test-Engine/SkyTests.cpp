// Copyright (c) 2026 DIVIDE-Studio
#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/LoopTimingData.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "ECS/Components/Headers/EditorComponent.h"
#include "Environment/Sky/Headers/CloudDrift.h"
#include "Environment/Sky/Headers/CloudShadowMap.h"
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

            static void SceneUpdate( Sky& sky, const U64 deltaTimeUS, SceneState& sceneState )
            {
                sky.sceneUpdate( deltaTimeUS, nullptr, sceneState );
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

        using std::asin;
        using std::exp;
        using std::max;
        using std::pow;
        using std::sqrt;
#define in
#include "../../../Assets/Shaders/glsl/common/skyHorizon.cmn"
#undef in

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
            UnitTests::PutXML( input.root(), "SKY.Moonlight__Intensity", 0.3f );
            UnitTests::PutXML( input.root(), "SKY.Moonlight__Colour@r", 0.2f );
            UnitTests::PutXML( input.root(), "SKY.Moonlight__Colour@g", 0.4f );
            UnitTests::PutXML( input.root(), "SKY.Moonlight__Colour@b", 0.6f );
            UnitTests::PutXML( input.root(), "SKY.Moonlight__Colour@a", 1.f );
            UnitTests::PutXML( input.root(), "SKY.Night__Sky__Light", 2.5f );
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
            CHECK( sky.moonlightIntensity() == Catch::Approx( 0.3f ) );
            CHECK( sky.moonlightColour().r == Catch::Approx( 0.2f ) );
            CHECK( sky.moonlightColour().g == Catch::Approx( 0.4f ) );
            CHECK( sky.moonlightColour().b == Catch::Approx( 0.6f ) );
            CHECK( sky.nightSkyLight() == Catch::Approx( 2.5f ) );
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
        U64 timeUS = 0u;
        CloudShadowKey key{ ._coverage = 0.5f };
        // One tick of the simulation per frame
        const auto next = [&schedule, &key, &timeUS]() { return schedule.next( key, timeUS += FIXED_UPDATE_RATE_US ); };
        REQUIRE( next() == CloudShadowRows{ ._first = 0u, ._count = ROWS } );
        CHECK( next()._count == 0u );

        vector<U32> draws( ROWS, 0u );
        const auto run = [&next, &draws]( const U32 frames )
        {
            for ( U32 frame = 0u; frame < frames; ++frame )
            {
                const CloudShadowRows rows = next();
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
        SECTION( "A jump redraws every row at once, even halfway through a change" )
        {
            key._coverage = 0.6f;
            run( ROWS / STRIP / 2u );
            key._coverage = 0.7f;
            ++key._jumps;
            CHECK( next() == CloudShadowRows{ ._first = 0u, ._count = ROWS } );
            CHECK( next()._count == 0u );

            key._coverage = 0.8f;
            CHECK( next() == CloudShadowRows{ ._first = 0u, ._count = STRIP } );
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
            // About 21 degrees above the horizon, where a small turn moves the shadows far
            F32 turned = 1.2f;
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
                turned += 0.0002f * std::sin( M_PI_f * to_F32( frame ) / to_F32( FRAMES ) );
                key._directionToLight = { std::sin( turned ), std::cos( turned ), 0.f };
                const CloudShadowRows rows = next();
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
            CHECK( next()._count == 0u );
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
                mostRows = std::max( mostRows, next()._count );
            }
            CHECK( mostRows == STRIP );
        }
    }

    TEST_CASE( "All rows of the cloud shadow map follow a light that races", "[sky]" )
    {
        constexpr U32 ROWS = Config::Sky::CLOUD_SHADOW_RESOLUTION;
        constexpr U32 STRIP = Config::Sky::CLOUD_SHADOW_ROWS_PER_FRAME;
        constexpr F32 METRES_ABOVE_TEXELS = 2500.f - Config::Sky::CLOUD_SHADOW_REFERENCE_METRES;

        const auto direction = []( const F32 radians ) { return float3{ std::sin( radians ), std::cos( radians ), 0.f }; };

        CloudShadowSchedule schedule;
        CloudShadowKey key{ ._directionToLight = direction( -0.35f ), ._layerHeights = { 1500.f, 4000.f } };
        U64 timeUS = Time::SecondsToMicroseconds<U64>( 5u );
        REQUIRE( schedule.next( key, timeUS )._count == ROWS );

        SECTION( "Whether it moves smoothly or in steps, at any frame rate, and an ordinary one takes one strip per frame" )
        {
            const U32 framesPerSecond = GENERATE( 20u, 60u, 144u, 240u );
            const bool steps = GENERATE( false, true );
            // Simulated seconds per second. The last turns more than a third of the sky in 12 seconds.
            const F32 fast = GENERATE( 340.f, 500.f, 2700.f );
            CAPTURE( framesPerSecond, steps, fast );

            struct Seen
            {
                /// Metres
                F32 _farthestBehind = 0.f;
                F32 _longestMove = 0.f;
                U32 _mostRows = 0u;
            };

            F32 turned = -0.35f;
            F32 waiting = 0.f;
            U32 frame = 0u;
            U32 tick = 0u;
            vector<F32> drawnAt( ROWS, std::tan( turned ) );
            const auto play = [&schedule, &key, &timeUS, &turned, &waiting, &frame, &tick, &drawnAt, &direction, &framesPerSecond, &steps]
                              ( const F32 timeFactor, const F32 seconds )
            {
                Seen seen{};
                const U32 last = frame + to_U32( seconds * to_F32( framesPerSecond ) );
                for ( ; frame < last; ++frame )
                {
                    const F32 before = std::tan( turned );
                    for ( ; tick < frame * TICKS_PER_SECOND / framesPerSecond; ++tick )
                    {
                        timeUS += FIXED_UPDATE_RATE_US;
                        waiting += timeFactor / to_F32( TICKS_PER_SECOND );
                        // A sun in steps moves once it is more than 30 seconds behind
                        if ( !steps || waiting > 30.f )
                        {
                            turned += waiting * 2.f * M_PI_f / 86400.f;
                            waiting = 0.f;
                        }
                    }
                    key._directionToLight = direction( turned );
                    const CloudShadowRows rows = schedule.next( key, timeUS );
                    REQUIRE( rows._first + rows._count <= ROWS );
                    const F32 now = std::tan( turned );
                    std::fill_n( drawnAt.begin() + rows._first, rows._count, now );
                    seen._mostRows = std::max( seen._mostRows, rows._count );
                    seen._longestMove = std::max( seen._longestMove, ( now - before ) * METRES_ABOVE_TEXELS );
                    seen._farthestBehind = std::max( seen._farthestBehind, ( now - *std::min_element( drawnAt.cbegin(), drawnAt.cend() ) ) * METRES_ABOVE_TEXELS );
                }
                return seen;
            };

            constexpr F32 ORDINARY = 72.f;
            CHECK( play( ORDINARY, 4.f )._mostRows == STRIP );

            // It takes a move or two to notice either change
            play( fast, 0.3f );
            const Seen seen = play( fast, 2.f );
            CHECK( seen._mostRows > STRIP );
            CHECK( seen._farthestBehind < Config::Sky::CLOUD_SHADOW_RACE_MAX_SHIFT + 2.f * seen._longestMove );

            play( ORDINARY, 0.6f );
            CHECK( play( ORDINARY, 4.f )._mostRows == STRIP );
        }
        SECTION( "A jump after a rest is no race" )
        {
            // The clouds change shape fast at the same time
            const auto mostRows = [&schedule, &key, &timeUS]()
            {
                U32 most = 0u;
                for ( U32 frame = 0u; frame < 240u; ++frame )
                {
                    timeUS += FIXED_UPDATE_RATE_US;
                    key._shapeOffset += 20.f;
                    most = std::max( most, schedule.next( key, timeUS )._count );
                }
                return most;
            };
            key._directionToLight = direction( 1.f );
            CHECK( mostRows() == Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );

            // Nobody asks for rows while the light casts no shadows, at night for example
            timeUS += Time::SecondsToMicroseconds<U64>( 60u );
            key._directionToLight = direction( -1.f );
            CHECK( mostRows() == Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );
        }
        SECTION( "An edit while the scene is paused is no race" )
        {
            for ( U32 frame = 0u; frame < 20u; ++frame )
            {
                key._directionToLight = direction( -0.35f + 0.05f * to_F32( frame ) );
                CHECK( schedule.next( key, timeUS )._count <= Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );
            }
        }
        SECTION( "A race ends with an edit while the scene is paused, or with a scene time that starts again, and can go on afterwards" )
        {
            F32 turned = -0.35f;
            const auto mostRowsOfRace = [&schedule, &key, &timeUS, &turned, &direction]()
            {
                U32 most = 0u;
                for ( U32 frame = 0u; frame < 10u; ++frame )
                {
                    timeUS += FIXED_UPDATE_RATE_US;
                    turned += 0.006f;
                    key._directionToLight = direction( turned );
                    most = std::max( most, schedule.next( key, timeUS )._count );
                }
                return most;
            };
            REQUIRE( mostRowsOfRace() > Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );

            SECTION( "Pause" )
            {
                // A sun that moves in steps can rest for a tick before the pause
                if ( GENERATE( false, true ) )
                {
                    timeUS += FIXED_UPDATE_RATE_US;
                    CHECK( schedule.next( key, timeUS )._count <= ROWS );
                }
                for ( U32 frame = 0u; frame < 5u; ++frame )
                {
                    CHECK( schedule.next( key, timeUS )._count <= ROWS );
                }
                for ( U32 frame = 0u; frame < 20u; ++frame )
                {
                    turned += 0.05f;
                    key._directionToLight = direction( turned );
                    CHECK( schedule.next( key, timeUS )._count <= Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );
                }
                turned = -0.35f;
            }
            SECTION( "Start again" )
            {
                timeUS = FIXED_UPDATE_RATE_US;
                turned = -0.35f;
                key._directionToLight = direction( turned );
                CHECK( schedule.next( key, timeUS )._count <= Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );
            }
            CHECK( mostRowsOfRace() > Config::Sky::CLOUD_SHADOW_MAX_ROWS_PER_FRAME );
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

    namespace
    {
        /// The offsets wrap, so just before the end of the pattern is next to its start
        [[nodiscard]] F32 CloudDistance( const F32 a, const F32 b )
        {
            return std::abs( std::remainder( a - b, Config::Sky::CLOUD_PATTERN_PERIOD_METRES ) );
        }
    }

    TEST_CASE( "Clouds on a clock depend on its time, not on when it was first asked", "[sky]" )
    {
        constexpr U32 TICKS = 2u * 3600u * 60u;
        const float3 velocity{ 30.f, 15.f, -20.f };

        CloudClock early{};
        float3 reached{ VECTOR3_ZERO };
        for ( U32 tick = 0u; tick <= TICKS; ++tick )
        {
            reached = early.update( tick / 60.0, velocity );
        }
        CloudClock late{};
        CHECK( late.update( TICKS / 60.0, velocity ) == reached );
        CHECK( CloudDistance( reached.x, 30.f * 7200.f ) < 0.1f );
        CHECK( CloudDistance( reached.y, 15.f * 7200.f ) < 0.1f );
        CHECK( CloudDistance( reached.z, -20.f * 7200.f ) < 0.1f );

        // Back in time and forward again
        const float3 before = late.update( 10.0, velocity );
        CHECK( before.x == Catch::Approx( 300.f ) );
        CHECK( late.update( TICKS / 60.0, velocity ) == reached );

        // Another wind carries them on from where they are
        const float3 turned{ 0.f, 15.f, 40.f };
        const float3 after = late.update( TICKS / 60.0 + 1.0, turned );
        CHECK( CloudDistance( after.x, reached.x ) < 0.1f );
        CHECK( CloudDistance( after.y, reached.y + 15.f ) < 0.1f );
        CHECK( CloudDistance( after.z, reached.z + 40.f ) < 0.1f );
    }

    TEST_CASE( "The cloud coverage at a time follows the drift from its lower bound", "[sky]" )
    {
        CloudDrift drift{};
        drift._coveragePerSecond = 0.1f;
        drift._minCoverage = 0.2f;
        drift._maxCoverage = 0.4f;
        bool increasing = false;
        CHECK( CloudCoverageAt( drift, 0.0, increasing ) == Catch::Approx( 0.2f ) );
        CHECK( CloudCoverageAt( drift, 1.0, increasing ) == Catch::Approx( 0.3f ) );
        CHECK( CloudCoverageAt( drift, 2.0, increasing ) == Catch::Approx( 0.4f ) );
        CHECK( CloudCoverageAt( drift, 3.0, increasing ) == Catch::Approx( 0.3f ) );
        CHECK( CloudCoverageAt( drift, 401.0, increasing ) == Catch::Approx( 0.3f ) );
        CHECK( CloudCoverageAt( drift, -1.0, increasing ) == Catch::Approx( 0.3f ) );

        // The step by step drift goes on the same way
        for ( const D64 seconds : { 0.5, 1.5, 2.5, 3.5, 401.0, -0.5, -2.5 } )
        {
            CAPTURE( seconds );
            const F32 expected = CloudCoverageAt( drift, seconds + 0.25, increasing );
            const F32 released = CloudCoverageAt( drift, seconds, increasing );
            CHECK( DriftCloudCoverage( released, drift, increasing, 0.25f ) == Catch::Approx( expected ) );
        }

        drift._maxCoverage = drift._minCoverage;
        CHECK( CloudCoverageAt( drift, 5.0, increasing ) == drift._minCoverage );
    }

    TEST_CASE( "A cloud clock moves a sky's clouds and lets go of them where they are", "[sky]" )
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

        Project project{ *kernel.projectManager(), ProjectID{ ._name = "CloudClockTest" } };
        Scene scene{ context, project, SceneEntry{ ._name = "CloudClockTest" } };
        SceneState& state = *scene.state();
        const U64 deltaUS = Time::SecondsToMicroseconds<U64>( 1u );

        // One sky ran on its own before
        Sky early{ ResourceDescriptor<Sky>{ "cloud_clock_early" } };
        Sky late{ ResourceDescriptor<Sky>{ "cloud_clock_late" } };
        for ( U32 second = 0u; second < 5u; ++second )
        {
            Attorney::SkyTestAccess::SceneUpdate( early, deltaUS, state );
        }
        CHECK( early.cloudShapeOffset() > 0.f );

        for ( Sky* sky : { &early, &late } )
        {
            sky->setCloudClock( 1000.0 );
            Attorney::SkyTestAccess::SceneUpdate( *sky, deltaUS, state );
        }
        CHECK( late.cloudOffset().length() > 0.f );
        CHECK( late.cloudShapeOffset() > 0.f );
        CHECK( early.cloudOffset() == late.cloudOffset() );
        CHECK( early.cloudShapeOffset() == late.cloudShapeOffset() );

        // They wait for the next time
        const float2 offset = late.cloudOffset();
        const F32 shape     = late.cloudShapeOffset();
        Attorney::SkyTestAccess::SceneUpdate( late, deltaUS, state );
        CHECK( late.cloudOffset() == offset );
        CHECK( late.cloudShapeOffset() == shape );

        const float2 wind{ state.windDirX(), state.windDirZ() };
        const float2 moved = AdvanceCloudOffset( offset, wind, state.windSpeed(), late.atmosphere()._cloudWindSpeed, 1.f );
        late.setCloudClock( std::nullopt );
        Attorney::SkyTestAccess::SceneUpdate( late, deltaUS, state );
        CHECK( late.cloudOffset() == moved );
        CHECK( late.cloudShapeOffset() == AdvanceCloudShape( shape, late.atmosphere()._cloudShapeSpeed, 1.f ) );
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
            // A step of the sun is 0.02 degrees
            constexpr F32 STEP = 0.02f;
            const auto cloudLight = [&heightAt]( const F32 altitude )
            {
                const F32 height = heightAt( altitude );
                return std::pow( SKY_AFTERGLOW( height ), SKY_LIGHT_POWER( height ) ) * SKY_CLOUD_AFTERGLOW( height );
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

    TEST_CASE( "The horizon's brightness between two sky light captures follows the sky shader", "[sky]" )
    {
        // Luminances of the clear sky at the horizon, at a right angle to the sun, from the sky shader's formulas with the default settings
        struct Sample
        {
            F32 _altitude;
            F32 _luminance;
        };
        constexpr std::array<Sample, 15> SAMPLES
        {{
            { 60.f, 0.3089f }, { 30.f, 0.2290f }, { 20.f, 0.1818f }, { 10.f, 0.1115f }, { 8.f, 0.0914f }, { 6.f, 0.0678f }, { 4.f, 0.0469f }, { 2.f, 0.0290f },
            { 0.f, 0.0261f }, { -2.f, 0.0245f }, { -4.f, 0.0243f }, { -6.f, 0.0253f }, { -8.f, 0.0274f }, { -11.f, 0.0316f }, { -30.f, 0.0316f }
        }};
        for ( size_t i = 1u; i < SAMPLES.size(); ++i )
        {
            const Sample& captured = SAMPLES[i - 1u];
            const Sample& current  = SAMPLES[i];
            CAPTURE( captured._altitude, current._altitude );
            const auto lightAt = []( const Sample& sample )
            {
                return skyHorizonLight( std::sin( Angle::to_RADIANS( Angle::DEGREES_F{ sample._altitude } ).value ) );
            };
            CHECK( lightAt( current ) / lightAt( captured ) == Catch::Approx( current._luminance / captured._luminance ).epsilon( 0.03 ) );
        }
    }

} //namespace Divide
