// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/RenderResolution.h"
#include "Core/Headers/WindowManager.h"
#include "Platform/Headers/DisplayWindow.h"

namespace Divide
{
    TEST_CASE( "Resolution steps reverse across mixed aspect ratios and equal pixel counts", "[window][resolution]" )
    {
        DisplayManager::OutputDisplayPropertiesContainer modes;
        const vec2<U16> small{ 1280, 720 };
        const vec2<U16> tall{ 1280, 1024 };
        const vec2<U16> wide{ 1600, 900 };
        const vec2<U16> portrait{ 900, 1600 };
        for ( const auto size : { wide, small, portrait, tall, tall, wide } )
        {
            DisplayManager::OutputDisplayProperties mode{};
            mode._resolution = size;
            mode._internalMode.displayID = 1;
            modes.push_back( mode );
        }
        modes.back()._internalMode.displayID = 2;
        modes.back()._resolution = { 1440, 960 };

        const std::array ordered{ small, tall, portrait, wide };
        for ( size_t i = 1; i < ordered.size(); ++i )
        {
            const auto* up = AdjacentDisplayMode( modes, 1, ordered[i - 1], true );
            REQUIRE( up != nullptr );
            CHECK( up->_resolution == ordered[i] );
            const auto* down = AdjacentDisplayMode( modes, 1, ordered[i], false );
            REQUIRE( down != nullptr );
            CHECK( down->_resolution == ordered[i - 1] );
        }
        CHECK_FALSE( AdjacentDisplayMode( modes, 1, small, false ) );
        CHECK_FALSE( AdjacentDisplayMode( modes, 1, wide, true ) );
    }

    TEST_CASE( "Render viewport stays centred in drawable pixels", "[window][resolution]" )
    {
        CHECK( FitRenderViewport( { 1920, 1080 }, { 800, 600 } ) == Rect<I32>{ 240, 0, 1440, 1080 } );
        CHECK( FitRenderViewport( { 1280, 1024 }, { 1920, 1080 } ) == Rect<I32>{ 0, 152, 1280, 720 } );
        CHECK( FitRenderViewport( { 1920, 1080 }, { 1280, 720 } ) == Rect<I32>{ 0, 0, 1920, 1080 } );
    }

    TEST_CASE( "Split-screen views tile the main viewport with equal sizes", "[window][resolution][split-screen]" )
    {
        const Rect<I32> main{ 40, 20, 1920, 1080 };
        PlayerViewports views{};

        ComputePlayerViewports( main, 0u, SplitScreenLayout::TOP_BOTTOM, views );
        for ( const Rect<I32>& view : views )
        {
            CHECK( view.z == 0 );
            CHECK( view.w == 0 );
        }

        for ( U8 count = 1u; count <= Config::MAX_LOCAL_PLAYER_COUNT; ++count )
        {
            const U32 playerCount = count;
            CAPTURE( playerCount );
            ComputePlayerViewports( main, count, SplitScreenLayout::TOP_BOTTOM, views );
            for ( U8 i = 0u; i < count; ++i )
            {
                const Rect<I32>& view = views[i];
                CHECK( view.z == views[0].z );
                CHECK( view.w == views[0].w );
                CHECK( view.z > 0 );
                CHECK( view.w > 0 );
                CHECK( view.x >= main.x );
                CHECK( view.y >= main.y );
                CHECK( view.x + view.z <= main.x + main.z );
                CHECK( view.y + view.w <= main.y + main.w );
                for ( U8 j = 0u; j < i; ++j )
                {
                    const Rect<I32>& other = views[j];
                    const bool apart = view.x >= other.x + other.z || other.x >= view.x + view.z ||
                                       view.y >= other.y + other.w || other.y >= view.y + view.w;
                    CHECK( apart );
                }
            }
            for ( U8 i = count; i < Config::MAX_LOCAL_PLAYER_COUNT; ++i )
            {
                CHECK( views[i].z == 0 );
            }
        }

        ComputePlayerViewports( main, 1u, SplitScreenLayout::TOP_BOTTOM, views );
        CHECK( views[0] == main );
    }

    TEST_CASE( "Two split-screen players stack top and bottom", "[window][resolution][split-screen]" )
    {
        const Rect<I32> main{ 0, 0, 1920, 1080 };
        PlayerViewports views{};
        ComputePlayerViewports( main, 2u, SplitScreenLayout::TOP_BOTTOM, views );

        // Viewport origins are bottom-left, so player one is the upper view.
        CHECK( views[0] == Rect<I32>{ 0, 540, 1920, 540 } );
        CHECK( views[1] == Rect<I32>{ 0, 0, 1920, 540 } );
    }

    TEST_CASE( "Two split-screen players can sit side by side", "[window][resolution][split-screen]" )
    {
        const Rect<I32> main{ 40, 20, 1920, 1080 };
        PlayerViewports views{};
        ComputePlayerViewports( main, 2u, SplitScreenLayout::SIDE_BY_SIDE, views );

        // Player one is on the left.
        CHECK( views[0] == Rect<I32>{ 40, 20, 960, 1080 } );
        CHECK( views[1] == Rect<I32>{ 1000, 20, 960, 1080 } );
    }

    TEST_CASE( "The split-screen layout setting only affects two players", "[window][resolution][split-screen]" )
    {
        const Rect<I32> main{ 0, 0, 1920, 1080 };
        for ( U8 count = 1u; count <= Config::MAX_LOCAL_PLAYER_COUNT; ++count )
        {
            if ( count == 2u )
            {
                continue;
            }
            const U32 playerCount = count;
            CAPTURE( playerCount );
            PlayerViewports stacked{};
            PlayerViewports sideBySide{};
            ComputePlayerViewports( main, count, SplitScreenLayout::TOP_BOTTOM, stacked );
            ComputePlayerViewports( main, count, SplitScreenLayout::SIDE_BY_SIDE, sideBySide );
            CHECK( stacked == sideBySide );
        }

        // A bad value in the configuration falls back to the default layout.
        CHECK( SplitScreenLayoutFromSetting( 1u ) == SplitScreenLayout::SIDE_BY_SIDE );
        CHECK( SplitScreenLayoutFromSetting( 200u ) == SplitScreenLayout::TOP_BOTTOM );
    }

    TEST_CASE( "A short last split-screen row is centred", "[window][resolution][split-screen]" )
    {
        if constexpr ( Config::MAX_LOCAL_PLAYER_COUNT >= 3u )
        {
            const Rect<I32> main{ 0, 0, 1920, 1080 };
            PlayerViewports views{};
            ComputePlayerViewports( main, 3u, SplitScreenLayout::TOP_BOTTOM, views );

            CHECK( views[0] == Rect<I32>{ 0, 540, 960, 540 } );
            CHECK( views[1] == Rect<I32>{ 960, 540, 960, 540 } );
            CHECK( views[2] == Rect<I32>{ 480, 0, 960, 540 } );
        }
    }

    TEST_CASE( "Four split-screen players fill a two by two grid", "[window][resolution][split-screen]" )
    {
        if constexpr ( Config::MAX_LOCAL_PLAYER_COUNT >= 4u )
        {
            const Rect<I32> main{ 0, 0, 1920, 1080 };
            PlayerViewports views{};
            ComputePlayerViewports( main, 4u, SplitScreenLayout::TOP_BOTTOM, views );

            CHECK( views[0] == Rect<I32>{ 0, 540, 960, 540 } );
            CHECK( views[1] == Rect<I32>{ 960, 540, 960, 540 } );
            CHECK( views[2] == Rect<I32>{ 0, 0, 960, 540 } );
            CHECK( views[3] == Rect<I32>{ 960, 0, 960, 540 } );
        }
    }

    TEST_CASE( "Debug panels stay inside their split-screen view", "[window][resolution][split-screen]" )
    {
        const Rect<I32> fullView{ 0, 0, 1920, 1080 };
        CHECK( ComputeDebugPanelViewport( fullView, 5, 0 ) == Rect<I32>{ 1622, 5, 293, 159 } );

        const Rect<I32> upperRight{ 960, 540, 960, 540 };
        CHECK( ComputeDebugPanelViewport( upperRight, 5, 0 ) == Rect<I32>{ 1782, 545, 133, 69 } );
        CHECK( ComputeDebugPanelViewport( upperRight, 5, 5 ) == Rect<I32>{ 1092, 545, 133, 69 } );
        CHECK( ComputeDebugPanelViewport( upperRight, 5, 6 ) == Rect<I32>{ 1782, 619, 133, 69 } );
    }

    TEST_CASE( "Mouse positions reach the interface in rendering resolution pixels", "[window][resolution][input]" )
    {
        // Same size: nothing to do
        CHECK( WindowToRenderPosition( { 700, 300 }, { 1920, 1080 }, { 1920, 1080 }, { 1920, 1080 } ) == int2{ 700, 300 } );
        // Rendering at half the window size
        CHECK( WindowToRenderPosition( { 700, 300 }, { 1920, 1080 }, { 1920, 1080 }, { 960, 540 } ) == int2{ 350, 150 } );
        // A window with two drawable pixels per unit
        CHECK( WindowToRenderPosition( { 700, 300 }, { 960, 540 }, { 1920, 1080 }, { 1920, 1080 } ) == int2{ 1400, 600 } );

        // 4:3 in a 16:9 window leaves a bar of 240 pixels on each side
        CHECK( WindowToRenderPosition( { 960, 540 }, { 1920, 1080 }, { 1920, 1080 }, { 800, 600 } ) == int2{ 400, 300 } );
        CHECK( WindowToRenderPosition( { 240, 0 }, { 1920, 1080 }, { 1920, 1080 }, { 800, 600 } ) == int2{ 0, 0 } );
        CHECK( WindowToRenderPosition( { 10, 0 }, { 1920, 1080 }, { 1920, 1080 }, { 800, 600 } ) == int2{ 0, 0 } );
        CHECK( WindowToRenderPosition( { 1919, 1079 }, { 1920, 1080 }, { 1920, 1080 }, { 800, 600 } ) == int2{ 799, 599 } );

        // A minimised window has no size to convert with
        CHECK( WindowToRenderPosition( { 5, 6 }, { 0, 0 }, { 0, 0 }, { 800, 600 } ) == int2{ 5, 6 } );
    }

    TEST_CASE( "Resolution round trips preserve camera framing without a simulation tick", "[camera][resolution]" )
    {
        Camera camera{ "resolution-test", Camera::Mode::FREE_FLY };
        const float2 planes{ 0.25f, 300.f };
        const F32 aspect = 16.f / 9.f;
        camera.setProjection( aspect, 72.f, planes );
        const auto original = camera.projectionMatrix();
        for ( U32 i = 0; i < 32; ++i )
        {
            ResizePerspectiveCamera( camera, 4.f / 3.f );
            CHECK( camera.snapshot()._aspectRatio == 4.f / 3.f );
            const Camera& paused = camera;
            const auto combined = mat4<F32>::Multiply( paused.projectionMatrix(), paused.viewMatrix() );
            CHECK( paused.viewProjectionMatrix().mat[5] == Catch::Approx( combined.mat[5] ).margin( 0.00001f ) );
            CHECK( camera.projectionMatrix().mat[0] == Catch::Approx( original.mat[0] ).margin( 0.00001f ) );
            ResizePerspectiveCamera( camera, aspect );
        }
        CHECK( camera.snapshot()._zPlanes == planes );
        for ( size_t i = 0; i < 16; ++i )
        {
            CHECK( camera.projectionMatrix().mat[i] == Catch::Approx( original.mat[i] ).margin( 0.00001f ) );
        }
        camera.setProjection( float4{ -1.f, 1.f, -1.f, 1.f }, planes );
        ResizePerspectiveCamera( camera, 1.f );
        CHECK( camera.snapshot()._isOrthoCamera );
    }

    TEST_CASE( "Fullscreen toggle cycles windowed -> borderless -> exclusive -> windowed", "[window][fullscreen]" )
    {
        REQUIRE( NextFullscreenToggleType( WindowType::WINDOW ) == WindowType::FULLSCREEN_WINDOWED );
        REQUIRE( NextFullscreenToggleType( WindowType::FULLSCREEN_WINDOWED ) == WindowType::FULLSCREEN );
        REQUIRE( NextFullscreenToggleType( WindowType::FULLSCREEN ) == WindowType::WINDOW );
        REQUIRE( NextFullscreenToggleType( WindowType::COUNT ) == WindowType::COUNT );
    }

    TEST_CASE( "Fullscreen toggle visits every WindowType exactly once per cycle", "[window][fullscreen]" )
    {
        constexpr size_t typeCount = to_base( WindowType::COUNT );

        for ( size_t start = 0u; start < typeCount; ++start )
        {
            std::array<bool, typeCount> visited{};
            WindowType type = static_cast<WindowType>( start );

            for ( size_t step = 0u; step < typeCount; ++step )
            {
                INFO( "start " << start << ", step " << step );
                REQUIRE( type != WindowType::COUNT );
                CHECK_FALSE( visited[to_base( type )] );
                visited[to_base( type )] = true;
                type = NextFullscreenToggleType( type );
            }

            CHECK( type == static_cast<WindowType>( start ) );
        }
    }

    TEST_CASE( "AppliedWindowType can report every WindowType", "[window][fullscreen]" )
    {
        constexpr size_t typeCount = to_base( WindowType::COUNT );
        std::array<bool, typeCount> reachable{};

        for ( const bool isFullscreen : { false, true } )
        {
            for ( const bool hasExclusiveMode : { false, true } )
            {
                const WindowType type = AppliedWindowType( isFullscreen, hasExclusiveMode );
                REQUIRE( type != WindowType::COUNT );
                reachable[to_base( type )] = true;
            }
        }

        for ( size_t i = 0u; i < typeCount; ++i )
        {
            INFO( "WindowType " << i << " is never reported" );
            CHECK( reachable[i] );
        }
    }

    TEST_CASE( "AppliedWindowType follows SDL's applied fullscreen state", "[window][fullscreen]" )
    {
        CHECK( AppliedWindowType( false, false ) == WindowType::WINDOW );
        CHECK( AppliedWindowType( false, true )  == WindowType::WINDOW );
        CHECK( AppliedWindowType( true, true )   == WindowType::FULLSCREEN );
        CHECK( AppliedWindowType( true, false )  == WindowType::FULLSCREEN_WINDOWED );
    }

    TEST_CASE( "Only window-unit resize events drive setDimensions", "[window][fullscreen]" )
    {
        CHECK( WindowEventDrivesWindowSize( SDL_EVENT_WINDOW_RESIZED ) );
        CHECK_FALSE( WindowEventDrivesWindowSize( SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ) );
        CHECK_FALSE( WindowEventDrivesWindowSize( SDL_EVENT_WINDOW_MOVED ) );
        CHECK_FALSE( WindowEventDrivesWindowSize( SDL_EVENT_WINDOW_ENTER_FULLSCREEN ) );
    }

    TEST_CASE( "DisplayModePixelSize scales display mode points by pixel density", "[window][fullscreen]" )
    {
        SDL_DisplayMode mode{};
        mode.w = 1920;
        mode.h = 1080;

        mode.pixel_density = 2.f;
        CHECK( DisplayModePixelSize( mode ) == vec2<U16>{ 3840u, 2160u } );

        mode.pixel_density = 1.f;
        CHECK( DisplayModePixelSize( mode ) == vec2<U16>{ 1920u, 1080u } );

        mode.pixel_density = 0.f;
        CHECK( DisplayModePixelSize( mode ) == vec2<U16>{ 1920u, 1080u } );

        mode.w = 1280;
        mode.h = 720;
        mode.pixel_density = 1.5f;
        CHECK( DisplayModePixelSize( mode ) == vec2<U16>{ 1920u, 1080u } );
    }

    TEST_CASE( "ResolveFullscreenMode picks closest resolution on the target display", "[window][fullscreen]" )
    {
        DisplayManager::OutputDisplayPropertiesContainer modes;

        DisplayManager::OutputDisplayProperties modeA{};
        modeA._resolution = { 1280u, 720u };
        modeA._internalMode.displayID = 1;
        modeA._internalMode.w = 1280;
        modeA._internalMode.h = 720;
        modes.push_back( modeA );

        DisplayManager::OutputDisplayProperties modeB{};
        modeB._resolution = { 1920u, 1080u };
        modeB._internalMode.displayID = 1;
        modeB._internalMode.w = 1920;
        modeB._internalMode.h = 1080;
        modes.push_back( modeB );

        DisplayManager::OutputDisplayProperties otherDisplay{};
        otherDisplay._resolution = { 1920u, 1080u };
        otherDisplay._internalMode.displayID = 2;
        otherDisplay._internalMode.w = 1920;
        otherDisplay._internalMode.h = 1080;
        modes.push_back( otherDisplay );

        SDL_DisplayMode resolved{};
        REQUIRE( WindowManager::ResolveFullscreenMode( modes, 1, { 1900u, 1060u }, resolved ) );
        CHECK( resolved.displayID == 1 );
        CHECK( resolved.w == 1920 );
        CHECK( resolved.h == 1080 );

        REQUIRE( WindowManager::ResolveFullscreenMode( modes, 1, { 1280u, 720u }, resolved ) );
        CHECK( resolved.w == 1280 );
        CHECK( resolved.h == 720 );

        SDL_DisplayMode fallback{};
        fallback.displayID = 3;
        fallback.w = 800;
        fallback.h = 600;
        REQUIRE( WindowManager::ResolveFullscreenMode( modes, 99, { 1920u, 1080u }, resolved, &fallback ) );
        CHECK( resolved.displayID == 3 );
        CHECK( resolved.w == 800 );
        CHECK( resolved.h == 600 );

        CHECK_FALSE( WindowManager::ResolveFullscreenMode( modes, 99, { 1920u, 1080u }, resolved, nullptr ) );
    }
} //namespace Divide
