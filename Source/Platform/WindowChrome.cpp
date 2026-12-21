// Copyright (c) 2026 DIVIDE-Studio

#include "Headers/WindowChrome.h"

#include "EngineConfig.h"

namespace Divide
{
    SDL_HitTestResult SDLCALL CustomChromeHitTest( SDL_Window* window, const SDL_Point* point, void* data )
    {
        const WindowChromeState& chrome = *static_cast<const WindowChromeState*>( data );
        if ( !chrome._enabled.load( std::memory_order_relaxed ) )
        {
            return SDL_HITTEST_NORMAL;
        }

        const SDL_WindowFlags flags = SDL_GetWindowFlags( window );
        if ( (flags & SDL_WINDOW_FULLSCREEN) != 0u || (flags & SDL_WINDOW_BORDERLESS) == 0u )
        {
            return SDL_HITTEST_NORMAL;
        }

        if ( (flags & SDL_WINDOW_RESIZABLE) != 0u && (flags & SDL_WINDOW_MAXIMIZED) == 0u )
        {
            I32 width  = 0;
            I32 height = 0;
            if ( SDL_GetWindowSize( window, &width, &height ) )
            {
                constexpr I32 BORDER = Config::Window::CUSTOM_CHROME_RESIZE_BORDER;
                const bool left   = point->x < BORDER;
                const bool right  = point->x >= width - BORDER;
                const bool top    = point->y < BORDER;
                const bool bottom = point->y >= height - BORDER;
                if ( top )
                {
                    return left ? SDL_HITTEST_RESIZE_TOPLEFT : right ? SDL_HITTEST_RESIZE_TOPRIGHT : SDL_HITTEST_RESIZE_TOP;
                }
                if ( bottom )
                {
                    return left ? SDL_HITTEST_RESIZE_BOTTOMLEFT : right ? SDL_HITTEST_RESIZE_BOTTOMRIGHT : SDL_HITTEST_RESIZE_BOTTOM;
                }
                if ( left )
                {
                    return SDL_HITTEST_RESIZE_LEFT;
                }
                if ( right )
                {
                    return SDL_HITTEST_RESIZE_RIGHT;
                }
            }
        }

        const I32 x = point->x - chrome._dragAreaX.load( std::memory_order_relaxed );
        const I32 y = point->y - chrome._dragAreaY.load( std::memory_order_relaxed );
        if ( x >= 0 && y >= 0 &&
             x < chrome._dragAreaWidth.load( std::memory_order_relaxed ) &&
             y < chrome._dragAreaHeight.load( std::memory_order_relaxed ) )
        {
            return SDL_HITTEST_DRAGGABLE;
        }

        return SDL_HITTEST_NORMAL;
    }
} // namespace Divide
