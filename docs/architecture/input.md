# Input and mouse capture

<!-- Copyright (c) 2026 DIVIDE-Studio -->

See the [index](index.md) for debugging routes and note-maintenance guidance.

## Scope and entry points

- `SDLEventManager::pollEvents` (`Source/Platform/SDLEventManager.cpp`) pumps SDL events on the main thread from `Kernel` (`Source/Core/Kernel.cpp`). Window events reach `DisplayWindow::onSDLEvent` (`Source/Platform/DisplayWindow.cpp`); device input reaches `InputHandler::onSDLEvent` (`Source/Platform/Input/InputHandler.cpp`) and then the scene's `SceneInput` (`Source/Scenes/SceneInput.cpp`).
- `SceneInput::getPlayerIndexForDevice` maps a device to a local player. `SceneInput::onDeviceAddOrRemoveInternal` gives each added device the first free player slot, so several mice can drive different players.
- Camera look is `Scene::lockCameraToPlayerMouse` (`Source/Scenes/Scene.cpp`), bound to the `lockCameraToMouse` / `releaseCameraFromMouse` input actions.

## Input consumer order and lock

- `Kernel` offers each input event to its consumers in `InputConsumerType` order (`Source/Core/Headers/InputConsumerLock.h`): the editor, the GUI, then the scene (`ProjectManager`). The first consumer that returns `true` consumes the event.
- A consumer receives events only while its own `processInput()` flag is set and the kernel lock does not shut it out (`Kernel::acceptsInput`). The flag belongs to the consumer's owner: the editor clears it while closed, and `ProjectManager` clears it until a scene is loaded.
- `Kernel::lockInputToConsumer( owner )` shuts out every consumer except `owner`; `COUNT` shuts out all of them. `Kernel::unlockInputFromConsumer( owner )` lets back in every consumer that the matching lock shut out. Locking again while locked changes nothing, so one unlock always releases a lock that was repeated every frame.
- The lock lives in `InputConsumerLock`, never in `processInput()`. A release therefore cannot re-enable a consumer whose owner turned it off, and a lock cannot leave a consumer off after its release.
- `Kernel::onMouseButtonInternal` checks [isolated editor buttons](editor.md#node-preview-mouse-routing) before consumer dispatch or coordinate remapping. Hiding the editor cancels preview gestures; their late releases are still discarded while editor input is disabled. A new press in the preview during a scene drag is discarded with its release, not sent to either scene actions or editor controls.
- A locked-out consumer still sees mouse events through `InputAggregatorInterface::onLockedOutMouseMoved` and `onLockedOutMouseButton`, which may not react to or consume them. The editor uses them to keep converting window coordinates to scene-view coordinates (`Editor::remapAbsolutePosition`), so a scene that locks input still receives positions in its own space. It also forwards button releases, never presses, to its ImGui contexts: ImGui saw the press that started a drag, and without the release it would drop the first press after the drag as a duplicate. `GUI::onLockedOutMouseButton` forwards releases to CEGUI for the same reason.
- Scene drag selection is the current user: a focused Scene View locks input in `Scene::beginDragSelection` so even the first motion across a panel boundary belongs to the scene. `Scene::updateSelectionData` locks input on drag updates, and `Scene::endDragSelection` unlocks it. A release without a matching start cannot pick or clear selection. Its line-of-sight check (`ProjectManager::getNodesInScreenRect`) ignores ray hits flagged `inside`. A ray that starts inside a volume, such as the sky dome or a neighbour's bounds, is not blocked by it. Hover picking (`Scene::findHoverTarget`) skips the same hits.
- Budget: lock, unlock and the per-event check are O(1) bit operations on one byte, with no allocation.
- `Source/UnitTests/Test-Engine/InputConsumerLockTests.cpp` covers every lock owner, including `COUNT`.

## Mouse capture ownership

Two SDL mouse states have separate owners. Neither owner saves or restores the other's state.

| State | Owner | Set | Cleared |
|---|---|---|---|
| Mouse grab (`DisplayWindow::mouseGrabState`) | Fullscreen | `SDL_EVENT_WINDOW_ENTER_FULLSCREEN` in `DisplayWindow::onSDLEvent` | `SDL_EVENT_WINDOW_LEAVE_FULLSCREEN` |
| Relative mouse mode (`WindowManager::ToggleRelativeMouseMode`) | Camera look | First player lock | Last player unlock |

## Camera look invariants

- `CameraLookLock` (`Source/Scenes/Headers/CameraLookLock.h`) is the only record of which players hold camera look. `Scene::cameraLookLock()` exposes it to readers such as `SceneInput::onMouseMovedInternal`, which turns relative motion into camera angles only for locked players.
- Relative mode is shared by every local player. Only `CameraLookLock::Transition::FIRST_LOCK` enables it and only `LAST_UNLOCK` disables it.
- The first lock records the focused window, or `WindowManager::mainWindow()` when none reports focus, and the global cursor position. The last unlock disables relative mode on that recorded window through `WindowManager::getWindowByID`, never on the window focused at unlock time. `DisplayWindow` clears `HAS_FOCUS` before it notifies `LOST_FOCUS` listeners, so the focused window is usually `nullptr` during a focus-loss unlock.
- `Scene::onChangeFocus(false)` and `Scene::onRemoveActive` call `Scene::unlockAllCameraLook`, which unlocks every local-player index that `CameraLookLock` reports as locked, including slots with no `Player` yet. Input can lock a free slot when a second mouse maps there before a player is created. `Kernel`'s `LOST_FOCUS` listener and `Editor::updateEditorFocus` (`Source/Editor/Editor.cpp`) both call `onChangeFocus`. Regaining focus does not lock again. The player presses the look button again.
- `Scene::onPlayerRemove` unlocks the player before it releases the player's state.
- Releasing the look button (`Scene::CameraUnlockCursor::RESTORE_LOOK_START`) warps the cursor back to where look started. Focus-loss and player-removal unlocks pass `LEAVE_IN_PLACE`, because the cursor may already be over another application.

## Action dispatch

- `SceneInput::getKeyMapping`, `getMouseMapping` and `getJoystickMapping` resolve a binding to its callbacks once and cache the result in an `InputBindingCache`. They return a pointer into the cache, or `nullptr` for an unmapped element. Looking up a cached binding allocates nothing; the actions it runs may still allocate.
- A binding's callbacks are built before they are added to the cache, so a callback copy that flushes the cache cannot leave a partial entry.
- The pointer stays valid until `SceneInput::flushCache()`. The caches are node-based so that resolving another binding never moves an entry that is being dispatched.
- `flushCache()` called from inside an input callback (for example `Scene::registerInputActions`) retires the current caches instead of freeing them. Running dispatches keep their callbacks, later lookups, including nested dispatches, resolve from the current mappings, and the retired caches are freed when the outermost dispatch returns.
- Callers that add or remove mappings must call `flushCache()` afterwards; the cache is not invalidated per key.

## Determinism

Lock state changes only in response to input actions, focus events, and player removal, all on the main thread. Replaying the same input and focus event stream gives the same `CameraLookLock` transitions. Simulation state never reads the recorded window ID or the cursor restore position. Those values only drive SDL calls.

## Budget

Locking and unlocking cost nothing per frame. They run only when an input or focus event arrives, and each call does O(1) work with no allocation. Memory is one byte for `CameraLookLock` plus the recorded window ID and cursor position in `Scene`.

## Tests and limitations

- `Source/UnitTests/Test-Engine/CameraLookLockTests.cpp` covers the transitions for every local player index and every release order.
- The SDL side effects (relative mode, cursor warp) need a live window, so no unit test covers them. Verify them by hand: start camera look, alt-tab, return, and confirm that the cursor did not jump and that the title-bar close button responds.
- `SceneInput` logs key and mouse-button events (`g_recordInput`) per local player in a fixed ring (`SceneInput::InputLog`, the newest `INPUT_LOG_CAPACITY` events, no heap use). It is a recent-history buffer, not a recording: the engine has no replay path yet.
