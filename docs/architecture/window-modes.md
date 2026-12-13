# Window modes

<!-- Copyright (c) 2026 DIVIDE-Studio -->

## Scope and ownership

- `Source/Core/WindowManager.cpp`: SDL video init, display mode enumeration,
  the stored exclusive mode (`WindowManager::fullscreenMode()`) and the
  fullscreen toggle (`WindowManager::toggleFullScreen()`, registered as a scene
  input action in `Source/Scenes/Scene.cpp`).
- `Source/Platform/DisplayWindow.cpp`: the SDL window, its `WindowType`, the
  type change (`DisplayWindow::changeType()`) and the drawable size.
- `Source/Core/Kernel.cpp`: `Kernel::startSplashScreen()`,
  `Kernel::restoreMainWindowGeometry()` and `Kernel::stopSplashScreen()`, which
  switch the main window to `WINDOW` for the splash, restore the configured
  geometry, and then drop the splash.
- `Source/UnitTests/Test-Engine/FullscreenToggleTests.cpp`: toggle order,
  applied-type mapping, pixel sizes and mode resolution.

All of this runs on the application main thread.

## Window types and configuration

`WindowType` in `Source/Platform/Headers/DisplayWindow.h` has three values:
`WINDOW`, `FULLSCREEN_WINDOWED` (borderless desktop fullscreen) and `FULLSCREEN`
(exclusive mode). `XML/config.xml` selects the startup type with
`runtime.windowedMode` (0, 1, 2), the exclusive mode with `runtime.resolution`,
the windowed size with `runtime.windowSize` and the display with
`runtime.targetDisplay`. The toggle cycles
`WINDOW -> FULLSCREEN_WINDOWED -> FULLSCREEN -> WINDOW`
(`NextFullscreenToggleType`).

## Startup

1. `WindowManager::init` enumerates every display's fullscreen modes into
   `DisplayManager` and picks the stored exclusive mode with
   `WindowManager::ResolveFullscreenMode`: the closest mode to
   `runtime.resolution` on the target display, else that display's current mode.
2. The main window is created hidden. For `FULLSCREEN`, `DisplayWindow::init`
   applies the stored mode before the window is shown; if SDL has no exclusive
   mode for the window, the type becomes `FULLSCREEN_WINDOWED`.
3. The splash switches to `WINDOW`. `restoreMainWindowGeometry` restores the
   windowed size and position first, then switches back to the startup type, so
   leaving fullscreen later returns to `runtime.windowSize`. The splash is kept
   visible through the restore and only dropped once the final-size window shows
   a scene frame. The temporary windowed splash shows `divideSplash.jpg`; a
   fullscreen splash uses the editor theme's background colour when available,
   otherwise a neutral charcoal (see
   [Scene loading](scene-loading.md#startup-splash-handoff)).

## Type changes

`DisplayWindow::handleChangeWindowType` sets the exclusive mode (or clears it
for borderless) before asking SDL to enter fullscreen. Entering `FULLSCREEN`
first calls `WindowManager::refreshExclusiveFullscreenMode`, which re-resolves
the stored mode when the window is on a different display.

SDL applies fullscreen requests asynchronously on X11, Wayland and macOS. After
the request the window calls `SDL_SyncWindow` and then sets its type from SDL's
applied state (`AppliedWindowType`: no fullscreen flag is `WINDOW`, a
fullscreen mode is `FULLSCREEN`, otherwise `FULLSCREEN_WINDOWED`). If the sync
times out the requested type is kept, and the `SDL_EVENT_WINDOW_ENTER_FULLSCREEN`
and `SDL_EVENT_WINDOW_LEAVE_FULLSCREEN` handlers re-read SDL's state. The window
type therefore follows what the window system applied, including changes made
outside the engine.

## Title bar and custom chrome

- `runtime.windowTitleBar` in `config.xml` (default `false`) decides whether the
  main window keeps the operating system title bar in windowed mode.
  `Kernel::restoreMainWindowGeometry` applies it after the splash screen.
- Without the title bar the window is borderless and `DisplayWindow::customChrome`
  is on. `CustomChromeHitTest` (`Source/Platform/DisplayWindow.cpp`), installed with
  `SDL_SetWindowHitTest`, then gives a resizable, non-maximised window resize grips
  `Config::Window::CUSTOM_CHROME_RESIZE_BORDER` wide along its edges, and moves the
  window when the area set with `DisplayWindow::customChromeDragArea` is dragged.
- The editor's menu bar owns that drag area and the minimise, maximise/restore and
  quit buttons (see [Editor windows](editor.md#menu-bar)). With the editor closed,
  or in builds without the editor, there is no drag area and there are no window
  buttons: the window can be resized by its edges, but moving, minimising and closing
  it is left to the keyboard, the operating system or the game's own UI. Set
  `windowTitleBar` to keep the operating system controls.
- The window title is always the framework name. Build, renderer, scene and frame
  statistics go to `Kernel::frameStatus()`, which the editor shows in its menu bar.
- `DisplayWindow::maximized()` follows `SDL_EVENT_WINDOW_MAXIMIZED` and
  `SDL_EVENT_WINDOW_RESTORED`, so it stays correct when the operating system
  maximises or restores the window.

## Minimised windows

While the main window is minimised `Kernel::mainLoopScene` skips the scene update
and render passes and calls `SDLEventManager::waitForEvents`. That blocks until an
SDL event arrives, a task pool queues a main-thread completion
(`SDLEventManager::wakeWaitingThread`, called from `TaskPool`), or
`Config::Window::MINIMIZED_EVENT_WAIT_MS` elapses. A wake request made while the loop
is not waiting is kept, so the next wait returns at once. Each wake-up still runs the
frame start and end events, which can present an empty frame (OpenGL swaps every
time), and `Kernel::idle`. The wait only stops the loop from spinning a core while
nothing changes.

## Sizes and units

- `DisplayWindow::getDrawableSize()` is in pixels and drives swapchains and
  render targets. In `FULLSCREEN` it is the exclusive mode scaled by its
  `pixel_density` (`DisplayModePixelSize`); otherwise it is
  `SDL_GetWindowSizeInPixels`.
- `DisplayWindow::getDimensions()` and `DisplayWindow::getPreviousDimensions()`
  are in window units (points on HiDPI displays), matching `SDL_GetWindowSize`
  and `SDL_SetWindowSize`. In `FULLSCREEN_WINDOWED`, previous dimensions are the
  current window size; they are never the drawable pixel size.
- `SDL_EVENT_WINDOW_RESIZED` carries window units and may call
  `setDimensions`. `SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED` carries pixels and only
  refreshes the drawable size and notifies listeners (`WindowEventDrivesWindowSize`).
  Feeding pixel sizes into `setDimensions` on a scaled display leaves borderless
  or retargets the exclusive mode.

## Failure handling

SDL failures while applying the exclusive mode at creation, resizing the window
or changing its type are logged with `Console::errorfn`, and the engine keeps
running in whatever state SDL applied. Failing to create the window at all is
still an init error. A refused exclusive mode falls back to borderless on both
creation and later toggles. Splash resizes are attempted once.
`WindowManager::toggleFullScreen` treats a `COUNT` window type as a programming
error.

## Budget

Window modes add no per-frame work beyond the drawable-size query already made
for each window event. A type change is user-triggered and blocks the main
thread inside `SDL_SyncWindow`. In SDL 3.4.20 that wait is about 100 ms on X11
(longer while a display mode switch is pending), up to 2.5 s on macOS, and until
the compositor has answered on Wayland. SDL's Windows driver has no sync step,
so the call returns at once there.
Display modes are enumerated once at startup, one `DisplayManager`
entry per mode. Nothing is allocated per frame.

## Known limitations

- `runtime.targetDisplay` is an index into `SDL_GetDisplays`, but the window is
  positioned with `SDL_WINDOWPOS_CENTERED_DISPLAY`, which takes a display ID, so
  the window may open on a different display than the one used to pick the
  exclusive mode. Entering `FULLSCREEN` re-resolves the mode for the window's
  current display.
- The hit test compares window coordinates with a drag area the editor measures in
  Dear ImGui units. They match on Windows; a platform where they differ needs a
  conversion in `MenuBar::drawTitleBandControls`.
- While the operating system runs a window move or resize, the thread that pumps
  events is blocked, so no frame is presented until the mouse is released. On Vulkan
  the present that follows a resize reports `VK_SUBOPTIMAL_KHR` once, a validation
  performance warning, before the swapchain is recreated. A supervised smoke run
  treats that warning as a failure, so do not resize the window during one.
- Only Windows has been tested at runtime. The X11, Wayland and macOS paths
  follow SDL's documented asynchronous behavior and are covered by the type
  reconciliation above.

## Render resolution changes

Resolution steps select the adjacent distinct resolution by pixel count on the current display,
breaking ties by width. Only advertised sizes participate. The first and last
sizes do not wrap. Perspective cameras retain their horizontal field of view
and clipping planes, including paused editor and node preview cameras.
Orthographic bounds stay unchanged. The presentation viewport fits the render
aspect inside the drawable in pixels, centred to within one pixel. Editor input
maps directly from the displayed scene rectangle. These calculations allocate
nothing and run on size changes or input events.

On OpenGL, framebuffer recreation invalidates each attachment at its actual
binding index and resets the cached draw policy to match the disabled draw
buffers. The next pass must restore its colour writes even if it requests the
same mask as before the resize. To check this, pause WarScene, step down and
back up with Ctrl +/−, and verify that the scene remains visible at both sizes.
Successful presents alone cannot detect a black scene texture.
