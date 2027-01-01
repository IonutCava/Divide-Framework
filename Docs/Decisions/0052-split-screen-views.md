# 0052 · Split-screen views

<!-- Copyright (c) 2026 DIVIDE-Studio -->

Partly adopted. The [Kernel](../../Source/Core/Kernel.cpp) lays out the views and gives each camera its view's shape, and [GFXDevice](../../Source/Platform/Video/GFXDevice.cpp) sizes the screen targets to one view. The [configuration](../../Source/Core/Headers/Configuration.h) holds the layout setting. The per-view state audit and device binding are still design intent.

## Context

A scene can hold up to `Config::MAX_LOCAL_PLAYER_COUNT` local players. Each view is rendered at full screen resolution and then scaled into its viewport, so two views cost about twice the pixels of one. Systems that read the player camera during the scene update or once per frame serve only one view; with two players the first view loses most of its terrain. Input devices bind to the first free player in arrival order, so a gamepad drives the same player as the keyboard.

## Decision

- **Layout.** Every view in a layout has the same size. Two players split top and bottom by default; a runtime setting chooses side by side. Three or four players use the existing grid.
- **Resolution.** A view renders at its viewport size, scaled by the render resolution setting. Screen-sized targets match the view size and the views take turns using them. State carried between frames, such as previous colour, previous depth and camera history, stays per player.
- **Projection.** Each player camera takes its viewport's aspect ratio and keeps the configured horizontal field of view.
- **Per-view state.** Anything derived from a camera is computed for the view being drawn, or is kept per player index. A system that cannot work per view covers all local views together and says so where it does it.
- **Devices.** Input devices bind to local players explicitly. The game assigns them, through its lobby, and the engine keeps the binding. A device with no binding drives no player, except that a scene with one local player accepts every device.

## Consequences

Two half-height views cost about the same pixels as one full view. Per-view work, such as culling, shadow cascades and terrain tessellation, still repeats for each view. Changing the player count or the layout resizes the screen-sized targets, which causes a brief hitch. Systems that follow one camera need an audit and a per-view or all-views rule. Frame-time budgets for two to four views are stated per hardware tier in the task, not here.
