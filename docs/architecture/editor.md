# Editor windows

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Scope and ownership

- `Source/Editor/Editor.cpp` owns the ImGui contexts, creates the docked
  windows and renders the editor dockspace.
- `Source/Editor/Widgets/DockedWindow.cpp` opens each window before invoking
  its content; `NodePreviewWindow` and `SceneViewWindow` provide the preview
  and scene tabs.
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
- `Util::ThemeColours` provides accent, playing (green), paused (amber) and
  danger (red) colours with separate shades for light and dark surfaces.
- Dialog buttons use `Util::CancelButton` (red: Cancel, No) and `Util::ConfirmButton`
  (green: Yes, OK, Save, Create, Done) from `Source/Editor/Headers/Utils.h`.
  Single-button information dialogs keep the neutral button.

## Scene view toolbar

- `SceneViewWindow` (`Source/Editor/Widgets/DockedWindows/SceneViewWindow.cpp`) draws
  one toolbar above the viewport and one below it.
- Above: the STEP buttons (`+1 frame`, `+1 s`) on the left, enabled while paused; the
  Play/Pause toggle and a state chip (`Playing` green, `Paused` amber) in the centre.
  `+1 s` advances exactly `TICKS_PER_SECOND` fixed simulation ticks.
- Below: labelled TOOLS, SPACE, AXIS and VIEW sections, plus the grid toggle.
  Toolbar sections wrap onto a new line when there is insufficient horizontal space.
- The viewport has a border in the selected palette's playing or paused colour,
  drawn over the image bounds that `NodePreviewWindow::drawInternal` records.

## Teardown without a rendering API

Headless contexts may create the editor without initializing a rendering API.
Release rendering resources only when initialization acquired them, and do not
call resource-pool accessors that require a live graphics device during
headless teardown.

## Docking invariants

Keep ImGui window identities stable and separate from any changing title text.
Respect saved docking and selection state; initialization should not keep
overriding later user choices.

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
Queued and displayed lines are `OutputLogQueue::Entry` values with
`Str<OutputLogQueue::TEXT_CAPACITY>` inline text. The console callback, the
drain, and the 1024-entry display ring (about 0.5 MiB while the window exists)
copy them without heap allocation once the queue has its blocks. Lines longer
than `OutputLogQueue::MAX_TEXT_LENGTH` characters are cut and end with
`OutputLogQueue::TRUNCATION_MARKER`, plus the original trailing newline;
`console.log` and `errors.log` keep the full text.
The Solution Explorer plots the history of rolling frame-time averages in a
fixed-size ring.
