// Copyright (c) 2026 DIVIDE-Studio

#include "UnitTests/unitTestCommon.h"

#include "Core/Headers/DisplayManager.h"
#include "Core/Headers/WindowManager.h"
#include "Platform/Headers/DisplayWindow.h"

namespace Divide
{
    TEST_CASE( "Fullscreen toggle cycles windowed -> borderless -> exclusive -> windowed", "[window][fullscreen]" )
    {
        REQUIRE( NextFullscreenToggleType( WindowType::WINDOW ) == WindowType::FULLSCREEN_WINDOWED );
        REQUIRE( NextFullscreenToggleType( WindowType::FULLSCREEN_WINDOWED ) == WindowType::FULLSCREEN );
        REQUIRE( NextFullscreenToggleType( WindowType::FULLSCREEN ) == WindowType::WINDOW );
        REQUIRE( NextFullscreenToggleType( WindowType::COUNT ) == WindowType::COUNT );

        WindowType type = WindowType::WINDOW;
        type = NextFullscreenToggleType( type );
        REQUIRE( type == WindowType::FULLSCREEN_WINDOWED );
        type = NextFullscreenToggleType( type );
        REQUIRE( type == WindowType::FULLSCREEN );
        type = NextFullscreenToggleType( type );
        REQUIRE( type == WindowType::WINDOW );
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
