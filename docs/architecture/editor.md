# Editor windows

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Scope and ownership

- `Source/Editor/Editor.cpp` owns the ImGui contexts, creates the docked
  windows and renders the editor dockspace.
- `Source/Editor/Widgets/DockedWindow.cpp` opens each window before invoking
  its content; `NodePreviewWindow` and `SceneViewWindow` provide the preview
  and scene views.
- `Source/Editor/Widgets/DockedWindows/PropertyWindow.cpp`,
  `Source/Editor/Headers/Utils.inl`, and `Source/Editor/UndoManager.cpp`
  handle property editing and undo/redo.
- `Source/Editor/Widgets/DockedWindows/OutputWindow.cpp` receives console
  entries through `OutputLogQueue`.
- ImGui persists window positions and docking in `imgui.ini`.
- `Source/Editor/Widgets/MenuBar.cpp` draws **File > Options**, including the
  **Render GPU** list. It reads `GFXDevice::GetGPUSelection()` and saves through
  `GFXDevice::SetPreferredGPU()`; see
  [GPU selection](gpu-resources.md#gpu-selection).

## Menu bar

- `MenuBar::draw` (`Source/Editor/Widgets/MenuBar.cpp`) draws the main menu bar as a
  title band about 3.4 font heights tall. `MenuBar::drawTitleBand` paints a gradient
  in the playback state colour (red with no active scene, amber Paused, green Playing).
  On light surfaces it starts at full state colour and fades to transparent over the
  same upper-left span as the dark theme. The logo is on the left, with menu labels on
  the top row.
- The logo is a button that opens the About dialog (`MenuBar::drawAboutDialog`), also
  reachable from Help > About.
- `MenuBar::drawTitleBandControls` centres `Kernel::frameStatus()` on the top row as
  `[Project / Scene] - [Build] - [Render API] - [FPS | Frame | GPU]`. A diagnostics
  popup exposes frame index, runtime, interpolation alpha and update count. Its
  button is outside the draggable area. With a positive FPS limit, timings use
  the limit's frame budget and allow 2% pacing jitter before warning. Without
  a cap, `Util::BudgetColour` uses the `Config::TARGET_FRAME_RATE` budget.
  `Frame` is the wall-clock time of the whole frame, so
  it includes waits for presentation, the frame cap and the GPU. `GPU` is the
  render backend's most recent completed frame timing. OpenGL runs its
  nonblocking elapsed-time query independently of detailed performance
  statistics. Pending samples retain the last reading. If a frame misses its
  main-window flush, the next frame discards the unfinished query rather than
  reporting a duration across both frames. The colours show which
  measurements cross the budget. CPU elapsed time alone cannot distinguish CPU work
  from a wait. Each number is right-aligned in a slot sized from the widest digit.
  FPS reserves three integer digits plus its decimal part, and the timing bracket
  ends with two spaces before `]`.
- When the main window is windowed without an operating system title bar it also
  draws the minimise, maximise/restore and quit buttons on the right (the quit glyph
  turns white on its danger-coloured hover fill so it reads in the light theme), and reports the empty stretch between the menus and
  those buttons as the window's drag area (see
  [Window modes](window-modes.md#title-bar-and-custom-chrome)). While a popup or a
  floating editor window overlaps that stretch the drag area is empty, so clicks on
  them reach Dear ImGui. Quit asks the same question as File > Quit.
- The Light/Dark/System theme selector sits at the right end of the band, directly left
  of the minimise button with a visible gap (or with a matching inset from the band's
  right edge with a native title bar or fullscreen). Its icons are centred in spaced
  buttons. Its bounds are reserved from the status text and drag area, and it is hidden
  when the window is too narrow to fit it beside the menus. The window buttons and the
  selector stay usable while the viewport has focus (the editor is read-only).
  The selector is disabled while the options dialog is open so a theme change cannot
  race with the dialog's cancel rollback. `Editor` passes that state to `MenuBar::draw`.
- Dear ImGui opens a menu's dropdown just below the menu bar's clip rectangle, which
  would be under the whole band. `MenuBar::drawTitleBand` ends that rectangle under the
  label row while the menus are submitted, and `MenuBar::drawTitleBandControls` restores
  it, so dropdowns open directly under their labels. This relies on
  `ImGuiWindow::ClipRect` (`imgui_internal.h`); recheck it when Dear ImGui is updated.

## Theme and DPI scaling

- The menu bar's sun, moon and monitor buttons select Divide Light, Divide Dark
  and System. They stay available while the viewport is focused, but are disabled
  while Editor Options is open to avoid changing the theme behind that dialog.
  Editor Options offers the same three choices.
  `Editor.xml` saves the selected `theme` by name, including System. A saved
  `themeIndex`, a numeric name, and a missing or unrecognised name default to System.
- `Editor::init` reads `SDL_GetSystemTheme` on the main thread after SDL video starts.
  `Application::onSDLEvent` queues a refresh on `SDL_EVENT_SYSTEM_THEME_CHANGED`.
  `Application::step` reads SDL's preference on the main thread.
  System resolves to Divide Light for a light preference and Divide Dark for dark
  or unknown. The editor applies the resolved palette before its next ImGui frame
  through `Util::ApplyEditorTheme`, with no per-frame SDL queries.
- Monitor scale comes from `SDL_GetDisplayContentScale` (`WindowManager`). The editor
  sets `ImGuiStyle::FontScaleDpi` to it and scales style sizes from the unscaled
  theme, so changing theme or monitor never compounds the scale. Fonts load at their
  base size; Dear ImGui rasterises them on demand at the scaled size. The gizmo context
  shares the font atlas and gets the same `FontScaleDpi`.
- UI scale: a user percentage (`EditorUIScale::MIN_PERCENT` 75 to `MAX_PERCENT` 200,
  default 100, with discrete steps in `EditorUIScale::PRESETS`) sits left of the theme
  buttons in the menu bar as a labelled `"Scale"` preset dropdown separated from the
  theme selector by a vertical divider and wider gap, and also appears in Editor Options
  with a Reset button. The effective `FontScaleDpi` is `monitorDPI * percent / 100`
  (`EditorUIScale::EffectiveScale`), always applied through `Editor::applyUIScale` ->
  `Util::ApplyEditorTheme`, which rebuilds from the unscaled theme, so DPI, theme and
  user scale never compound. The title-bar control hides itself when the title band is
  too narrow. `Editor.xml` stores it as `uiScalePercent`; missing or out-of-range values
  clamp to the range (default 100), and valid non-preset percentages display as-is.
  Options Defaults reset it; Cancel undoes it.
  Only the main viewport queues monitor DPI changes (`Platform_OnChangedViewport`)
  for the next frame. Detached panels share that scale and cannot override it.
- `Util::ThemeColours` provides accent, playing (green), paused (amber) and
  danger (red) colours with separate shades for light and dark surfaces.
- Dialog buttons use `Util::CancelButton` (red: Cancel, No) and `Util::ConfirmButton`
  (green: Yes, OK, Save, Create, Done) from `Source/Editor/Headers/Utils.h`.
  Single-button information dialogs keep the neutral button.

## Scene view toolbar

- `SceneViewWindow` (`Source/Editor/Widgets/DockedWindows/SceneViewWindow.cpp`) draws
  one toolbar above the viewport and one below it.
- Above: a left-aligned state chip (`Playing` green, `Paused` amber), a centred
  group of Play, Pause and Step (`+1 frame`, `+1 s`) buttons, and the active camera
  on the right. Narrow views wrap these groups without overlapping.
  Step is enabled only when paused.
  `+1 s` advances exactly `TICKS_PER_SECOND` fixed simulation ticks.
- Below: labelled TOOLS, SPACE, AXIS and VIEW sections, plus the grid toggle.
  Toolbar sections wrap onto a new line when there is insufficient horizontal space.
- The viewport has a border in the selected palette's playing or paused colour,
  drawn over the image bounds that `NodePreviewWindow::drawInternal` records.
- A right-aligned CAMERA chip on the top toolbar names the camera the scene view
  actually renders through, from `Editor::effectiveSceneViewCamera`: the live
  player camera or editor override (`SceneViewCamera::ResolvePlayer` picks the
  player). It is not inferred from the play flag. With no project, scene or player
  it shows a dim "No camera". Long names are truncated in a fixed buffer (full name
  in the tooltip); nothing allocates per frame.
- The bottom status bar shows the live render resolution, not the size of the
  window or the scaled image inside Scene View.
- WarScene draws its diagnostics on a translucent dark background in the scene
  itself, so the text also stays readable outside the editor.

## Solution Explorer cameras and docked panels

- The Solution Explorer lists existing camera shortcuts under a collapsible
  "Cameras (n)" tree node, open by default. It is UI-only: no scene graph or
  camera ownership change. The existing name filter still applies (the group is hidden
  when nothing matches) and the selected camera is highlighted; selection is unchanged.
- Hierarchy and Diagnostics are separate dockable windows, not mutually exclusive
  tabs. Diagnostics contains the FPS histogram and limiter, performance statistics,
  physics and day/night controls. Its initial dock sits below the hierarchy.
  Existing layouts without Diagnostics receive this additional split when the
  hierarchy has its own dock; layouts that share it with Scene View are left intact.
  Once saved, Diagnostics docking is left to the user.
- `OutputWindow::backgroundUpdateInternal` drains the log queue every frame even when
  the window is hidden behind another tab. The Content Explorer drops its unused child
  menu bars and sizes file columns from the available width to save space.
- While playing, `Editor::onKeyInternal` forwards keys to ImGui and consumes them only
  for text input, visible nav focus or Options; the gizmo and undo shortcuts stay
  gated on the simulation being paused. Key releases follow the consumption decision
  made for their corresponding press.

## Sliders in a changing layout

`Util::AnchoredSliderInt` keeps the mouse drag range fixed at the bounds
where the drag began. The grab still draws inside the current frame. Keep
one `Util::AnchoredSliderState` per slider across frames. Keyboard and text
input use the current layout.

## Teardown without a rendering API

Headless contexts may create the editor without initializing a rendering API.
Release rendering resources only when initialization acquired them, and do not
call resource-pool accessors that require a live graphics device during
headless teardown.

## Docking invariants

Keep ImGui window identities stable and separate from any changing title text.
Respect saved docking and selection state; initialization should not keep
overriding later user choices.

The default bottom row uses about 13.5% of the workspace height. Application
Output, Content Explorer and Node Preview occupy separate columns. On first use,
move a missing Preview or a legacy Scene View tab beside Content Explorer.
Persist `previewLayoutInitialized` in the editor settings so later user docking
choices, including rejoining Scene View, survive autosave and restart.

Scene View displays the composited game frame, including the in-game GUI; see
the [GPU resource colour-space convention](gpu-resources.md#colour-space-convention)
for the render target and sampling contract.

The scene and node-preview cameras are separate; see
[Scene loading](scene-loading.md) for the distinction between paused editor
and Play-mode camera selection.

## Property edits and undo

`EditorComponent` fields carry their owner GUID and an undo/redo notification.
`PropertyEditState` records one edit from activation through deactivation.
Reset actions remain separate, and unchanged values do not enter history.
`DrawVec` InputScalar `+`/`-` step presses that never activate the text field
are treated as immediate commits (same path as the component reset button) so
they still register undo.

`UndoManager` bounds its history, clears redo when a new edit is registered,
and invokes field notifications after applying an undo or redo. Removing a
component removes its callbacks from both stacks. Scene-owned temp fields
(fog colour, shadow bias/variance) set `EditorComponentField::_undoOwnerGUID`
to `Scene::getGUID()`; `Editor::onChangeScene` calls
`UndoManager::removeEntriesForOwner` for the previous scene so undo cannot
touch freed `SceneState`. Material PropertyWindow temp fields (metallic,
roughness, occlusion, parallax, colours, and other material-capturing undo
entries) use the owning `EditorComponent` GUID the same way so component
removal clears them before the material instance is destroyed.
`RenderingComponent::instantiateMaterial` also clears that GUID via
`Attorney::EditorEditorComponent::clearUndoForOwner` before replacing a
previous material instance (first instantiate with no prior handle skips this).

Camera field setters resolve the pooled camera by name hash and check its
GUID before writing. Undo and redo leave a missing or replacement camera
untouched, even when a new player reuses the previous camera name.

A material factor field stays editable while its shader still uses it. It is
read-only only when `Material::textureReplacesFactor` reports that the bound
texture overwrites the factor: a separate metalness, roughness or occlusion
texture, or a specular texture with the `REPLACE` operation. Base colour,
emissive and packed metallic-roughness factors combine with their textures,
so they stay editable, and so do their Apply-all buttons.

Emissive strength edits scale nonnegative RGB channels without overflowing
the ratio for tiny colours. A nonblack tint keeps a minimum strength of
`1e-4`, while undo restores the original colour, including exact black.

Render-state undo and redo read the current block for the original material,
stage, pass and variant. They change only the edited field or colour write
channel so later updates such as double-sided culling survive both operations.
Preserve the field's full value, setter, and notifications when adding undo
support.

## Viewport picking (planned)

Today viewport clicks in edit mode pick any node type that is not ignored, but
drag selection only picks nodes with an enabled `SelectionComponent`.
[Decision 0015](../decisions/0015-selection-picking.md)
plans to let the editor pick every 3D node except the types excluded by a
pick-filter popover on the `SceneViewWindow` toolbar (terrain, water, sky,
vegetation, and infinite planes by default), saved with the editor settings.
Excluded nodes stay selectable in the Solution Explorer.

## Gizmo and console updates

Spatial-change notifications may originate from scene workers.
`GizmoSelectionRefresh` coalesces them, and `Editor::update` refreshes the
selection on the main thread once the gizmo is no longer being manipulated.
The pending refresh is retained during manipulation.

The output window's console callback queues complete entries in a bounded
`OutputLogQueue`; the UI thread drains them into its display ring. Overflow
retains the newest entries. Console callback locking and lifetime constraints are described in
[Threading](threading.md#console-output).
The compact monospace log shows severity counts for retained entries, independent
of the search and severity filters. Clearing or overwriting entries updates the counts.
Displayed lines use the active theme's text, paused, danger, and accent colours;
the scrolling region uses the theme's frame background for contrast.
Queued and displayed lines are `OutputLogQueue::Entry` values with
`Str<OutputLogQueue::TEXT_CAPACITY>` inline text. The console callback, the
drain, and the 1024-entry display ring (about 0.5 MiB while the window exists)
copy them without heap allocation once the queue has its blocks. Lines longer
than `OutputLogQueue::MAX_TEXT_LENGTH` characters are cut and end with
`OutputLogQueue::TRUNCATION_MARKER`, plus the original trailing newline;
`console.log` and `errors.log` keep the full text.
Solution Explorer separates the Hierarchy from an Inspector tab containing
performance, physics and day/night controls. The history of rolling frame-time
averages uses a fixed-size ring. A single row below the histogram combines the
Limit FPS checkbox, slider and numeric input (10-320 FPS). Disabling the cap
retains the last positive value for this editor session. The controls stay
available when Performance Stats is collapsed.

Performance Stats uses the same stage mapping for the headings, current and
peak draw calls, and visible nodes. Node Preview has its own column.
The pencil counts recorded draw commands for the stage, before backend
submission. The eye counts render-bin entries for the last view of that stage,
before GPU occlusion culling. Neither is a unique scene-object count.

The FPS limit applies to the entire main loop. A positive limit waits for the
remaining time in the current frame using SDL's monotonic clock. Over-budget
frames incur no wait. Zero or a negative value disables the cap. The title
reports a rolling average over 120 frames, so changes take time to settle.

## Persistent preview contract

Application Output, Content Explorer and Node Preview share the bottom row in that order.
The preview stays open when empty. The last explicit scene or mesh selection wins.
An empty scene selection clears a scene subject but does not cancel a pending or
loaded asset, including during pause, step or unrelated node destruction.
Mouse input in Node Preview never reaches Scene View, the gizmo or scene input
actions, so no click there can pick, drag-select or clear the selection. See
[Node Preview mouse routing](#node-preview-mouse-routing).
Selecting a mesh previews it without spawning. Double-click opens the spawn dialog
and Shift-click retains direct spawning. Preview-only objects must stay out of scene
saves, gameplay, picking and the main view. Frame a new subject once and retain orbit
and zoom until the subject changes. Show only the subject hierarchy with a neutral
studio background and environment highlights. Never sample main-view screen reflections.
Skip empty draws, reuse one preview target and resize it to the panel when
the splitter is released, not on each intermediate drag position.
The GPU time target is under 0.5 ms for a typical static mesh during interaction.
The attachment budget is one colour and one depth image at the panel dimensions.
A populated preview redraws each frame so animated geometry and edited materials
stay live. The empty state issues no preview render pass.

`Editor::selectionChangeCallback` tracks the selected GUID independently of
hierarchy expansion. `ContentExplorerWindow::frameEnded` coalesces mesh requests
and creates a detached hierarchy after loading. Its preview-only children bypass
scene indexes, physics, navigation, networking and scene-selection callbacks.
The editor retires this hierarchy before the owning scene unloads.

`NODE_PREVIEW_STUDIO` in the material shaders uses a fixed three-light setup and
roughness-dependent softbox reflections. The preview target stays linear until
ImGui composition. The preview has no SSR history of its own, so it uses the
studio environment for glossy reflections and leaves the main view's SSR alone.

### Node Preview mouse routing

`Editor::routeIsolatedMouseButton` checks the original event position and platform
window against the visible preview panel, including the tab, margins and empty
state. A floating window above it takes precedence. ImGui receives the press
position before the button, even if the cursor has already moved. `PreviewMouseRouting`
keeps each button's release with its press, even outside the panel. Focus loss
ends camera control and suppresses late releases. Scene-origin releases still
reach their owner. This check precedes focus changes, gizmo input and remappable
scene actions, including during a [scene input lock](input.md#input-consumer-order-and-lock).
Right-drag orbits the preview camera and the wheel changes its radius directly;
neither requires scene focus or changes the player camera.
