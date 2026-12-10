/*
Copyright (c) 2018 DIVIDE-Studio
Copyright (c) 2009 Ionut Cava

This file is part of DIVIDE Framework.

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software
and associated documentation files (the "Software"), to deal in the Software
without restriction,
including without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense,
and/or sell copies of the Software, and to permit persons to whom the
Software is furnished to do so,
subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED,
INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A
PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM,
DAMAGES OR OTHER LIABILITY,
WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR
IN CONNECTION WITH THE SOFTWARE
OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

*/

#pragma once
#ifndef DVD_DISPLAY_WINDOW_H_
#define DVD_DISPLAY_WINDOW_H_

#include "Core/Headers/PlatformContextComponent.h"

#include "Platform/Headers/SDLEventListener.h"
#include "Platform/Video/Headers/CommandBuffer.h"
#include "Platform/Input/Headers/InputAggregatorInterface.h"

using SDL_Window = struct SDL_Window;

namespace Divide {

enum class WindowType : U8 {
    WINDOW = 0,
    FULLSCREEN = 1,
    FULLSCREEN_WINDOWED = 2,
    COUNT
};

[[nodiscard]] constexpr WindowType NextFullscreenToggleType(const WindowType type) noexcept
{
    switch (type)
    {
        case WindowType::WINDOW: return WindowType::FULLSCREEN_WINDOWED;
        case WindowType::FULLSCREEN_WINDOWED: return WindowType::FULLSCREEN;
        case WindowType::FULLSCREEN: return WindowType::WINDOW;
        case WindowType::COUNT:
        default: break;
    }

    return WindowType::COUNT;
}

[[nodiscard]] constexpr WindowType AppliedWindowType(const bool isFullscreen, const bool hasExclusiveMode) noexcept
{
    if (!isFullscreen)
    {
        return WindowType::WINDOW;
    }

    return hasExclusiveMode ? WindowType::FULLSCREEN : WindowType::FULLSCREEN_WINDOWED;
}

/// SDL display mode sizes are in points; scale by the mode's pixel density to get pixels.
[[nodiscard]] vec2<U16> DisplayModePixelSize(const SDL_DisplayMode& mode) noexcept;

/// `SDL_EVENT_WINDOW_RESIZED` is in window units; `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED` is in pixels.
/// Only the former may drive `DisplayWindow::setDimensions`.
[[nodiscard]] constexpr bool WindowEventDrivesWindowSize(const Uint32 eventType) noexcept
{
    return eventType == SDL_EVENT_WINDOW_RESIZED;
}

enum class CursorStyle : U8 {
    NONE = 0,
    ARROW,
    TEXT_INPUT,
    HAND,
    WAIT,
    RESIZE_ALL,
    RESIZE_NS,
    RESIZE_EW,
    RESIZE_NESW,
    RESIZE_NWSE,
    COUNT
};

enum class WindowEvent : U8 {
    HIDDEN = 0,
    SHOWN = 1,
    MINIMIZED = 2,
    MAXIMIZED = 3,
    RESTORED = 4,
    LOST_FOCUS = 5,
    GAINED_FOCUS = 6,
    MOUSE_HOVER_ENTER = 7,
    MOUSE_HOVER_LEAVE = 8,
    SIZE_CHANGED = 9,
    MOVED = 10,
    APP_LOOP = 11,
    CLOSE_REQUESTED = 12,
    FULLSCREEN_TOGGLED = 13,
    COUNT
};


namespace Names
{
    static const char* windowEvent[] = {
      "HIDDEN",
      "SHOWN",
      "MINIMIZED",
      "MAXIMIZED",
      "RESTORED",
      "LOST_FOCUS",
      "GAINED_FOCUS",
      "MOUSE_HOVER_ENTER",
      "MOUSE_HOVER_LEAVE",
      "SIZE_CHANGED",
      "MOVED",
      "APP_LOOP",
      "CLOSE_REQUESTED",
      "FULLSCREEN_TOGGLED",
      "UNKNOWN"
    };
} // namespace Names

static_assert(std::size(Names::windowEvent) == to_base(WindowEvent::COUNT) + 1u, "WindowEvent name array out of sync!");

enum class WindowFlags : U16 {
    VSYNC = toBit(1),
    HAS_FOCUS = toBit(2),
    IS_HOVERED = toBit(3),
    MINIMIZED = toBit(4),
    MAXIMIZED = toBit(5),
    HIDDEN = toBit(6),
    DECORATED = toBit(7),
    COUNT = 8
};
DIVIDE_ENUM_FLAGS(WindowFlags);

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

class WindowManager;
class PlatformContext;

struct WindowDescriptor;

enum class ErrorCode : I8;

// Platform specific window
class DisplayWindow final : public GUIDWrapper,
                            public PlatformContextComponent,
                            public SDLEventListener {
public:

    struct UserData
    {
        SDL_GLContext _glContext{ nullptr };
        bool _ownsContext{ false };
    };

    struct WindowEventArgs {
        I64 _windowGUID = -1;
        bool _flag = false;
        Input::KeyCode _key = Input::KeyCode::KC_UNASSIGNED;
        const char* _text = nullptr;
        I32 _mod = 0;
        I32 x = -1, y = -1;
        I32 id = -1;
    };

    struct EventListener 
    {
        DELEGATE<bool, const WindowEventArgs&> _cbk;
        string _name;
    };

    virtual ~DisplayWindow() override;
    DisplayWindow(WindowManager& parent, PlatformContext& context);

public:
    ErrorCode init(const WindowDescriptor& descriptor);

    ErrorCode destroyWindow();

    [[nodiscard]] inline SDL_Window* getRawWindow() const noexcept;

    [[nodiscard]] SDL_DisplayID currentDisplayIndex() const noexcept;

    [[nodiscard]] inline bool isHovered() const noexcept;
    [[nodiscard]] inline bool hasFocus() const noexcept;

    [[nodiscard]] inline bool minimized() const noexcept;
                         void minimized(bool state) noexcept;

    [[nodiscard]] inline bool maximized() const noexcept;
                         void maximized(bool state) noexcept;

    [[nodiscard]] inline bool hidden() const noexcept;
                         void hidden(bool state) noexcept;

    [[nodiscard]] inline bool decorated() const noexcept;
                         void decorated(bool state) noexcept;

    /// With custom chrome a borderless window can be dragged from its drag area and resized from its edges
    [[nodiscard]] inline bool customChrome() const noexcept;
                         void customChrome(bool state) noexcept;
    /// Area, in window coordinates, that moves the window when dragged. An empty area disables dragging
                         void customChromeDragArea(const Rect<I32>& area) noexcept;

    [[nodiscard]] inline bool fullscreen() const noexcept;

    inline void changeType(WindowType newType);
    inline void changeToPreviousType();

                         void opacity(U8 opacity) noexcept;
    [[nodiscard]] inline U8   prevOpacity() const noexcept;

    /// width and height get adjusted to the closest supported value
    [[nodiscard]] bool setDimensions(U16 width, U16 height);
    [[nodiscard]] bool setDimensions(vec2<U16> dimensions);

    /// Centering is also easier via SDL
    void centerWindowPosition();

    void bringToFront() const noexcept;

    [[nodiscard]] vec2<U16> getDimensions() const noexcept;
    [[nodiscard]] vec2<U16> getPreviousDimensions() const noexcept;

    [[nodiscard]] Rect<I32> getBorderSizes() const noexcept;
    [[nodiscard]] vec2<U16> getDrawableSize() const noexcept;
    [[nodiscard]] int2 getPosition(bool global = false, bool offset = false) const;

           void setPosition(I32 x, I32 y, bool global = false, bool offset = false);
    inline void setPosition(int2 position, bool global = false);

    [[nodiscard]] inline const char* title() const noexcept;
    template<typename... Args>
    void title(const char* format, Args&& ...args) noexcept;

    [[nodiscard]] WindowHandle handle() const noexcept;

    inline void addEventListener(WindowEvent windowEvent, const EventListener& listener);
    inline void clearEventListeners(WindowEvent windowEvent);

    void notifyListeners(WindowEvent event, const WindowEventArgs& args);

    inline void destroyCbk(const DELEGATE<void>& destroyCbk);

    [[nodiscard]] inline Rect<I32> windowViewport() const noexcept;

    [[nodiscard]] inline const Rect<I32>& renderingViewport() const noexcept;
    void renderingViewport(const Rect<I32>& viewport) noexcept;

    [[nodiscard]] bool mouseGrabState() const noexcept;
    void mouseGrabState(bool state) const noexcept;

    [[nodiscard]] bool onSDLEvent(SDL_Event event) override;


    [[nodiscard]] GFX::CommandBufferQueue& getCurrentCommandBufferQueue();

    /// The display on which this window was initially created on
    PROPERTY_R(U32, initialDisplay, 0u);
    PROPERTY_R(U32, flags, 0u);
    PROPERTY_R(WindowType, type, WindowType::COUNT);
    PROPERTY_R(U8, opacity, U8_MAX);
    PROPERTY_R(Uint32, windowID, 0u);
    PROPERTY_RW(UserData, userData);
    POINTER_R(DisplayWindow, parentWindow, nullptr);

private:
    void restore() noexcept;
    /// Changing from one window type to another
    /// should also change display dimensions and position
    void handleChangeWindowType(WindowType newWindowType);
    void syncTypeWithSDL() noexcept;
    void updateDrawableSize() noexcept;

private:
    using EventListeners = vector<EventListener>;
    std::array<EventListeners, to_base(WindowEvent::COUNT)> _eventListeners;
    DELEGATE<void> _destroyCbk;
    FColour4  _clearColour;
    Rect<I32> _renderingViewport;

    vec2<U16> _prevDimensions;
    vec2<U16> _drawableSize;

    WindowManager& _parent;
    SDL_Window* _sdlWindow = nullptr;
    WindowChromeState _chrome;

    WindowType _previousType = WindowType::COUNT;
    U8 _prevOpacity = 255u;
    
    std::array<GFX::CommandBufferQueue, Config::MAX_FRAMES_IN_FLIGHT> _commandBufferQueues;
    /// Did we generate the window move event?
    bool _internalMoveEvent = false;
    bool _internalResizeEvent = false;

    static I64 s_cursorWindowGUID;

}; //DisplayWindow

}; //namespace Divide

#include "DisplayWindow.inl"

#endif //DVD_DISPLAY_WINDOW_H_
