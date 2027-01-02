// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/Application.h"
#include "Core/Headers/ByteBuffer.h"
#include "Core/Headers/Configuration.h"
#include "Core/Headers/Kernel.h"
#include "Core/Headers/PlatformContext.h"
#include "Core/Headers/RenderResolution.h"
#include "Core/Resources/Headers/ResourceCache.h"
#include "Dynamics/Entities/Units/Headers/Player.h"
#include "Graphs/Headers/SceneGraph.h"
#include "Managers/Headers/ProjectManager.h"
#include "Networking/Headers/Client.h"
#include "Platform/File/Headers/FileManagement.h"
#include "Rendering/Camera/Headers/Camera.h"
#include "Scenes/Headers/PhysicsPlayTools.h"
#include "Scenes/Headers/Scene.h"
#include "Scenes/Headers/SceneInput.h"
#include "UnitTests/Test-Engine/GFXDeviceTestAccess.h"
#include "UnitTests/Test-Engine/KernelTestAccess.h"
#include "Utility/Headers/XMLParser.h"

namespace Divide
{
    namespace
    {
        constexpr F32 WIDESCREEN = 16.f / 9.f;
        constexpr F32 ULTRAWIDE = 21.f / 9.f;

        class PlayerScene final : public Scene
        {
          public:
            PlayerScene( PlatformContext& context, Project& project )
                : Scene( context, project, SceneEntry{ ._name = "PlayerScene" } )
            {
                sceneGraph()->load();
            }

            ~PlayerScene() override
            {
                // Destroying a node resets the selection of every player left, which needs an active project
                _scenePlayers.fill( nullptr );
                sceneGraph()->unload();
            }

            [[nodiscard]] const Camera& addPlayer()
            {
                const U8 slot = playerCount();
                addPlayerInternal( false );
                REQUIRE( _scenePlayers[slot] != nullptr );
                return *_scenePlayers[slot]->camera();
            }

            void removePlayer( const PlayerIndex slot )
            {
                removePlayerInternal( slot );
                _parent.parent().idle();
                REQUIRE( _scenePlayers[slot] == nullptr );
            }

            void startMouseGestures( const PlayerIndex idx )
            {
                REQUIRE( lockCameraToPlayerMouse( idx, true ) );
                _dragSelectData[idx]._isDragging = true;
                PhysicsPlayTools::PlayerState& tools = physicsPlayTools()->player( idx );
                tools.enable( true );
                tools.pressGrab( int2( 1, 1 ) );
                REQUIRE( hasMouseGesture( idx ) );
            }

            [[nodiscard]] bool hasMouseGesture( const PlayerIndex idx ) const
            {
                return cameraLookLock().isLocked( idx ) || _dragSelectData[idx]._isDragging || physicsGrabActive( idx );
            }

            using Scene::load;
            using Scene::save;
        };

        /// Runs the test with an engine that has everything a player needs except a window and a project
        template<typename Body>
        void WithProjectManager( Body&& body )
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
            context.networking()._client = std::make_unique<Networking::Client>();

            TaskPool& loader = context.taskPool( TaskPoolType::ASSET_LOADER );
            REQUIRE( loader.init( 1u ) );
            SCOPE_EXIT { loader.shutdown(); };
            ResourceCache::Init( RenderAPI::None, context );
            SCOPE_EXIT { ResourceCache::Stop(); };

            std::atomic_uint loadTasks{ 0u };
            Attorney::GFXDeviceTestAccess::CreateImShaders( context.gfx(), loadTasks );
            WAIT_FOR_CONDITION( loadTasks.load() == 0u );
            SCOPE_EXIT
            {
                Attorney::GFXDeviceTestAccess::DestroyImShaders( context.gfx() );
                ResourceCache::OnFrameStart();
            };

            Camera::InitPool();
            SCOPE_EXIT { Camera::DestroyPool(); };

            body( *kernel.projectManager() );
        }
    }

    TEST_CASE( "Field of view converts between horizontal and vertical through the tangent", "[camera][fov]" )
    {
        const auto vertical = []( const F32 horizontalFoV, const D64 aspectRatio )
        {
            return F32{ Angle::to_VerticalFoV( Angle::DEGREES_F{ horizontalFoV }, aspectRatio ) };
        };
        const auto horizontal = []( const F32 verticalFoV, const D64 aspectRatio )
        {
            return F32{ Angle::to_HorizontalFoV( Angle::DEGREES_F{ verticalFoV }, aspectRatio ) };
        };

        CHECK( vertical( 90.f, 16.0 / 9.0 ) == Catch::Approx( 58.7155f ) );
        CHECK( vertical( 90.f, 4.0 / 3.0 ) == Catch::Approx( 73.7398f ) );
        CHECK( vertical( 90.f, 9.0 / 16.0 ) == Catch::Approx( 121.2845f ) );
        CHECK( horizontal( 58.7155f, 16.0 / 9.0 ) == Catch::Approx( 90.f ) );

        // A square view has one field of view, which cube faces rely on
        for ( const F32 angle : { 40.f, 90.f, 140.f } )
        {
            CHECK( vertical( angle, 1.0 ) == Catch::Approx( angle ) );
            CHECK( horizontal( angle, 1.0 ) == Catch::Approx( angle ) );
        }
    }

    TEST_CASE( "A camera returns the horizontal field of view it was given", "[camera][fov]" )
    {
        Camera camera{ "fov-test", Camera::Mode::FREE_FLY };
        for ( const F32 aspectRatio : { 32.f / 9.f, 21.f / 9.f, WIDESCREEN, 4.f / 3.f, 1.f, 9.f / 16.f } )
        {
            for ( const F32 horizontalFoV : { 40.f, 78.f, 90.f, 110.f, 140.f } )
            {
                CAPTURE( aspectRatio, horizontalFoV );
                camera.setAspectRatio( aspectRatio );
                camera.setHorizontalFoV( horizontalFoV );
                CHECK( F32{ camera.getHorizontalFoV() } == Catch::Approx( horizontalFoV ) );
            }
        }
    }

    TEST_CASE( "Players see equally wide whether their field of view was saved or set", "[camera][fov]" )
    {
        // WarScene's first player loads a saved vertical field of view. Every player added later copies the default camera, which
        // the scene sets to 110 degrees horizontally.
        const float2 zPlanes{ 0.1f, 1000.f };
        Camera saved{ "saved-player", Camera::Mode::FREE_FLY };
        saved.setProjection( 1.77f, 77.7975693f, zPlanes );
        ResizePerspectiveCamera( saved, WIDESCREEN );

        Camera defaultCamera{ "default-camera", Camera::Mode::FREE_FLY };
        defaultCamera.setProjection( WIDESCREEN, 60.f, zPlanes );
        defaultCamera.setHorizontalFoV( 110.f );
        Camera added{ "added-player", Camera::Mode::FREE_FLY };
        added.fromCamera( defaultCamera );

        CHECK( F32{ added.getHorizontalFoV() } == Catch::Approx( 110.f ) );
        CHECK( F32{ added.snapshot()._fov } == Catch::Approx( F32{ saved.snapshot()._fov } ) );
    }

    TEST_CASE( "A saved camera takes the shape of the window and sees equally wide in it", "[camera][fov]" )
    {
        const float2 zPlanes{ 0.1f, 1000.f };
        Camera source{ "saved-window", Camera::Mode::FREE_FLY };
        source.setProjection( 1.77f, 60.f, zPlanes );
        XML::Document document{};
        source.saveToXML( document.root() );

        Camera loaded{ "saved-window", Camera::Mode::FREE_FLY };
        loaded.setProjection( ULTRAWIDE, 45.f, zPlanes );
        loaded.loadFromXML( document.root() );
        Camera view{ "view", Camera::Mode::FREE_FLY };
        view.setProjection( ULTRAWIDE, 45.f, zPlanes );
        FitSavedCamera( loaded, view );

        CHECK( loaded.snapshot()._aspectRatio == ULTRAWIDE );
        CHECK( F32{ loaded.getHorizontalFoV() } == Catch::Approx( F32{ source.getHorizontalFoV() } ) );
        const mat4<F32>& projection = loaded.projectionMatrix();
        CHECK( std::abs( projection.mat[5] / projection.mat[0] ) == Catch::Approx( ULTRAWIDE ) );
    }

    TEST_CASE( "A saved camera without a usable shape takes shape and field of view from the window", "[camera][fov]" )
    {
        const float2 zPlanes{ 0.1f, 1000.f };
        Camera view{ "view", Camera::Mode::FREE_FLY };
        view.setProjection( WIDESCREEN, 60.f, zPlanes );

        for ( const F32 aspectRatio : { 0.f, -1.77f } )
        {
            CAPTURE( aspectRatio );
            Camera loaded{ "broken-shape", Camera::Mode::FREE_FLY };
            loaded.setProjection( ULTRAWIDE, 45.f, zPlanes );
            XML::Document document{};
            loaded.saveToXML( document.root() );
            document.root().child( "camera" ).child( "broken-shape" ).child( "aspectRatio" ).setValue( aspectRatio );
            loaded.loadFromXML( document.root() );
            REQUIRE_FALSE( loaded.snapshot()._aspectRatio > 0.f );
            FitSavedCamera( loaded, view );

            CHECK( loaded.snapshot()._aspectRatio == WIDESCREEN );
            CHECK( F32{ loaded.snapshot()._fov } == 60.f );
        }
    }

    TEST_CASE( "A player joins a scene with a camera in the shape of the window", "[camera][fov][scene]" )
    {
        WithProjectManager( []( ProjectManager& manager )
        {
            const ResourcePath projects = Paths::g_projectsLocation;
            const ResourcePath folder = getTemporaryDirectory() / ( "divide-player-camera-" + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) );
            Paths::g_projectsLocation = folder;
            SCOPE_EXIT
            {
                Paths::g_projectsLocation = projects;
                const FileError removed = removeDirectory( folder );
                DIVIDE_UNUSED( removed );
            };

            const float2 zPlanes{ 0.1f, 1000.f };
            Project project{ manager, ProjectID{ ._name = "PlayerCameraTest" } };
            Camera saved{ "Player_Cam_0", Camera::Mode::FREE_FLY };
            saved.setProjection( 1.77f, 60.f, zPlanes );
            XML::Document document{};
            saved.saveToXML( document.root() );
            REQUIRE( createDirectory( Scene::GetSceneRootFolder( project ) ) == FileError::NONE );
            REQUIRE( XML::writeXML( Scene::GetSceneRootFolder( project ) / "PlayerScene.xml", document ) );

            Camera& window = *Camera::GetUtilityCamera( Camera::UtilityCamera::DEFAULT );
            window.setProjection( ULTRAWIDE, 45.f, zPlanes );

            PlayerScene scene{ manager.platformContext(), project };
            const Camera& first = scene.addPlayer();
            CHECK( first.snapshot()._aspectRatio == ULTRAWIDE );
            CHECK( F32{ first.getHorizontalFoV() } == Catch::Approx( F32{ saved.getHorizontalFoV() } ) );

            const Camera& second = scene.addPlayer();
            CHECK( second.snapshot()._aspectRatio == ULTRAWIDE );
            CHECK( F32{ second.snapshot()._fov } == Catch::Approx( 45.f ) );
        } );
    }

    TEST_CASE( "The players who stay keep their view, input and saved camera when another one leaves", "[scene][camera]" )
    {
        WithProjectManager( []( ProjectManager& manager )
        {
            using ManagerAccess = Attorney::ProjectManagerTestAccess;

            ManagerAccess::SetProject( manager, std::make_unique<Project>( manager, ProjectID{ ._name = "PlayerSlotTest" } ) );
            SCOPE_EXIT
            {
                ManagerAccess::SetProject( manager, nullptr );
            };

            const PlayerIndex left = GENERATE( PlayerIndex{ 0u }, PlayerIndex{ 1u } );
            CAPTURE( left );
            const PlayerIndex firstStaying = left == 0u ? 1u : 0u;

            PlayerScene scene{ manager.platformContext(), *manager.activeProject() };
            ManagerAccess::SetActiveScene( manager, scene );
            for ( U8 i = 0u; i < 3u; ++i )
            {
                DIVIDE_UNUSED( scene.addPlayer() );
                CHECK( manager.playerSlot( i ) == i );
            }
            const Camera* first = scene.playerCamera( firstStaying, true );
            Camera*       last  = scene.playerCamera( 2u, true );

            ManagerAccess::SetPlayerPass( manager, left );
            scene.removePlayer( left );
            REQUIRE( manager.activePlayerCount() == 2u );
            CHECK( manager.playerSlot( 0u ) == firstStaying );
            CHECK( manager.playerSlot( 1u ) == 2u );
            CHECK( manager.playerSlot( 2u ) == Config::MAX_LOCAL_PLAYER_COUNT );
            CHECK( scene.playerCamera( left, true ) == nullptr );
            CHECK( scene.playerCamera( firstStaying, true ) == first );
            CHECK( scene.playerCamera( 2u, true ) == last );
            CHECK( scene.playerCamera( Config::MAX_LOCAL_PLAYER_COUNT, true ) == nullptr );

            ManagerAccess::RefreshPlayerPass( manager );
            CHECK( scene.playerCamera() == first );
            ManagerAccess::SetPlayerPass( manager, 2u );
            ManagerAccess::RefreshPlayerPass( manager );
            CHECK( scene.playerCamera() == last );

            const float3 savedEye{ 1.f, 2.f, 3.f };
            last->setEye( savedEye );
            ByteBuffer state{};
            REQUIRE( scene.save( state ) );
            last->setEye( float3{ 9.f, 9.f, 9.f } );
            REQUIRE( scene.load( state ) );
            CHECK( last->snapshot()._eye == savedEye );
        } );
    }

    TEST_CASE( "A player who loses the mouse or leaves stops looking, selecting and grabbing", "[scene][input]" )
    {
        WithProjectManager( []( ProjectManager& manager )
        {
            using ManagerAccess = Attorney::ProjectManagerTestAccess;
            using Input::InputDeviceType;

            const ProjectID projectID{ ._name = "MouseOwnerTest" };
            ManagerAccess::SetProject( manager, std::make_unique<Project>( manager, projectID ) );
            SCOPE_EXIT
            {
                ManagerAccess::SetProject( manager, nullptr );
            };

            PlayerScene scene{ manager.platformContext(), *manager.activeProject() };
            ManagerAccess::SetActiveScene( manager, scene );
            DIVIDE_UNUSED( scene.addPlayer() );

            SECTION( "The only player leaves" )
            {
                scene.startMouseGestures( 0u );
                scene.removePlayer( 0u );
                CHECK_FALSE( scene.hasMouseGesture( 0u ) );
            }
            SECTION( "Another player gets the mouse" )
            {
                DIVIDE_UNUSED( scene.addPlayer() );
                scene.startMouseGestures( 0u );
                REQUIRE( scene.input()->bindDevice( 1u, InputDeviceType::MOUSE, 0u ) );
                CHECK_FALSE( scene.hasMouseGesture( 0u ) );
            }
            SECTION( "The mouse is taken away" )
            {
                DIVIDE_UNUSED( scene.addPlayer() );
                scene.startMouseGestures( 0u );
                scene.input()->unbindDevice( InputDeviceType::MOUSE, 0u );
                CHECK_FALSE( scene.hasMouseGesture( 0u ) );
            }
            SECTION( "Another device or player changes nothing" )
            {
                scene.startMouseGestures( 0u );
                DIVIDE_UNUSED( scene.addPlayer() );
                REQUIRE( scene.input()->bindDevice( 1u, InputDeviceType::GAMEPAD, 0u ) );
                CHECK( scene.hasMouseGesture( 0u ) );
            }
        } );
    }

    TEST_CASE( "Input mappings can be changed after their first use", "[scene][input]" )
    {
        WithProjectManager( []( ProjectManager& manager )
        {
            using ManagerAccess = Attorney::ProjectManagerTestAccess;
            using Input::Joystick;
            using Input::JoystickElementType;
            using Input::KeyCode;
            using Input::MouseButton;

            const ProjectID projectID{ ._name = "InputMappingTest" };
            ManagerAccess::SetProject( manager, std::make_unique<Project>( manager, projectID ) );
            SCOPE_EXIT
            {
                ManagerAccess::SetProject( manager, nullptr );
            };

            PlayerScene scene{ manager.platformContext(), *manager.activeProject() };
            ManagerAccess::SetActiveScene( manager, scene );
            SceneInput& input = *scene.input();

            constexpr JoystickElementType BUTTON = JoystickElementType::BUTTON_PRESS;
            PressReleaseActions::Entry entry;
            entry.pressIDs().insert( U16{ 1u } );

            // One device at a time: a change to any mapping clears the cache of all of them
            for ( size_t count = 1u; count < 3u; ++count )
            {
                CAPTURE( count );
                REQUIRE( input.addKeyMapping( KeyCode::KC_A, entry ) );
                const PressReleaseActionCbks* key = input.getKeyMapping( KeyCode::KC_A );
                REQUIRE( key != nullptr );
                CHECK( key->_entries.size() == count );
            }
            for ( size_t count = 1u; count < 3u; ++count )
            {
                CAPTURE( count );
                REQUIRE( input.addMouseMapping( MouseButton::MB_Left, entry ) );
                const PressReleaseActionCbks* mouse = input.getMouseMapping( MouseButton::MB_Left );
                REQUIRE( mouse != nullptr );
                CHECK( mouse->_entries.size() == count );
            }
            for ( size_t count = 1u; count < 3u; ++count )
            {
                CAPTURE( count );
                REQUIRE( input.addJoystickMapping( Joystick::JOYSTICK_1, BUTTON, 1u, entry ) );
                const PressReleaseActionCbks* joystick = input.getJoystickMapping( Joystick::JOYSTICK_1, BUTTON, 1u );
                REQUIRE( joystick != nullptr );
                CHECK( joystick->_entries.size() == count );
            }

            REQUIRE( input.getKeyMapping( KeyCode::KC_A ) != nullptr );
            CHECK( input.removeKeyMapping( KeyCode::KC_A ) );
            CHECK( input.getKeyMapping( KeyCode::KC_A ) == nullptr );
            CHECK_FALSE( input.removeKeyMapping( KeyCode::KC_A ) );

            REQUIRE( input.getMouseMapping( MouseButton::MB_Left ) != nullptr );
            CHECK( input.removeMouseMapping( MouseButton::MB_Left ) );
            CHECK( input.getMouseMapping( MouseButton::MB_Left ) == nullptr );
            CHECK_FALSE( input.removeMouseMapping( MouseButton::MB_Left ) );

            REQUIRE( input.getJoystickMapping( Joystick::JOYSTICK_1, BUTTON, 1u ) != nullptr );
            CHECK_FALSE( input.removeJoystickMapping( Joystick::JOYSTICK_2, BUTTON, 1u ) );
            CHECK( input.removeJoystickMapping( Joystick::JOYSTICK_1, BUTTON, 1u ) );
            CHECK( input.getJoystickMapping( Joystick::JOYSTICK_1, BUTTON, 1u ) == nullptr );
            CHECK_FALSE( input.removeJoystickMapping( Joystick::JOYSTICK_1, BUTTON, 1u ) );
        } );
    }
} // namespace Divide
