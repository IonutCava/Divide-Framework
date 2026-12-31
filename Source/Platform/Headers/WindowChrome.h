// Copyright (c) 2026 DIVIDE-Studio

#pragma once
#ifndef DVD_WINDOW_CHROME_H_
#define DVD_WINDOW_CHROME_H_

#include "PlatformDataTypes.h"

#include <SDL3/SDL_video.h>

namespace Divide
{
    /// A borderless window has no title bar, so the application reports where it can be dragged from.
    /// Read by the hit test the operating system runs on every mouse move over the window.
    struct WindowChromeState
    {
        std::atomic<I32> _dragAreaX{ 0 };
        std::atomic<I32> _dragAreaY{ 0 };
        std::atomic<I32> _dragAreaWidth{ 0 };
        std::atomic<I32> _dragAreaHeight{ 0 };
        std::atomic<bool> _enabled{ false };
    };

    /// Pass a WindowChromeState that lives at least as long as the SDL hit test.
    SDL_HitTestResult SDLCALL CustomChromeHitTest( SDL_Window* window, const SDL_Point* point, void* data );
}

#endif // DVD_WINDOW_CHROME_H_
